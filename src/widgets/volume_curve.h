#pragma once

#include "../colormaps.h"
#include "../renderer/volume.h"
#include "../volume_validation.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <random>
#include <span>
#include <vector>

namespace sextant {

struct VolumeHistogram {
    // Cumulative histogram: the rank of a value is the number below it.
    // Fixed-width bins would lose detail when the user narrows the limits.
    std::vector<double> sorted;
};

namespace volume_curve {

inline double fraction(double v, double lo, double hi) {
    if (lo == hi) return 0;
    const double s = std::isinf(hi - lo) || std::isinf(v - lo) ? 0.5 : 1.0;
    return (v * s - lo * s) / (hi * s - lo * s);
}

// Continuous along the bar, including *within* each constant-colour band.
// Keep positions outside the bar so a segment crossing its edge can be clipped.
inline double position(const ValueColoring& vc, double v) {
    if (vc.kind == ColorNorm::Kind::Boundaries) {
        const auto& b = vc.norm->bounds;
        const auto upper = std::upper_bound(b.begin() + 1, b.end() - 1, v);
        const auto i = static_cast<std::size_t>(upper - b.begin() - 1);
        return (static_cast<double>(i) + fraction(v, b[i], b[i + 1])) / static_cast<double>(b.size() - 1);
    }
    if (vc.vmin == vc.vmax && v != vc.vmin) return v < vc.vmin ? -INFINITY : INFINITY;
    if (vc.kind == ColorNorm::Kind::Linear) return fraction(v, vc.vmin, vc.vmax);
    return vc.t(v);
}

inline double value_at(const ValueColoring& vc, double t) {
    t = std::clamp(t, 0., 1.);
    if (vc.kind == ColorNorm::Kind::Boundaries) {
        const auto& b = vc.norm->bounds;
        const double u = t * static_cast<double>(b.size() - 1);
        const auto i = std::min(static_cast<std::size_t>(u), b.size() - 2);
        return std::lerp(b[i], b[i + 1], u - static_cast<double>(i));
    }
    if (t == 0 || vc.vmin == vc.vmax) return vc.vmin;
    if (t == 1) return vc.vmax;
    if (vc.kind == ColorNorm::Kind::Log)
        return std::exp(std::lerp(std::log(vc.vmin), std::log(vc.vmax), t));
    if (vc.kind == ColorNorm::Kind::TwoSlope) {
        const double center = vc.norm->center;
        return t < 0.5 ? std::lerp(vc.vmin, center, 2 * t) : std::lerp(center, vc.vmax, 2 * t - 1);
    }
    return std::lerp(vc.vmin, vc.vmax, t);
}

using Points = std::vector<VolumeOpacity>;
inline Points ramp(const ValueColoring& vc) {
    const double lo = value_at(vc, 0), hi = value_at(vc, 1);
    if (lo == hi) return {{lo, 0}};
    if (lo > hi) return {{hi, kVolumeRampPeak}, {lo, 0}};
    return {{lo, 0}, {hi, kVolumeRampPeak}};
}

// Return a polyline in bar coordinates, extending the end alphas and
// interpolating where a segment crosses a limit. Do not move the handles.
inline Points visible_curve(const Points& points, const ValueColoring& vc) {
    if (points.empty()) return visible_curve(ramp(vc), vc);
    if (vc.kind != ColorNorm::Kind::Boundaries && vc.vmin == vc.vmax) {
        const auto right = std::ranges::lower_bound(points, vc.vmin, {}, &VolumeOpacity::value);
        float alpha = right == points.end() ? points.back().alpha : right->alpha;
        if (right != points.begin() && right != points.end() && right->value != vc.vmin) {
            const auto left = right - 1;
            if (vc.kind != ColorNorm::Kind::Log || left->value > 0) {
                const double t = vc.kind == ColorNorm::Kind::Log
                    ? fraction(std::log(vc.vmin), std::log(left->value), std::log(right->value))
                    : fraction(vc.vmin, left->value, right->value);
                alpha = std::lerp(left->alpha, right->alpha, static_cast<float>(t));
            }
        }
        return {{0, alpha}, {1, alpha}};
    }
    Points line;
    line.reserve(points.size() + 2);
    const bool reversed = value_at(vc, 0) > value_at(vc, 1);
    VolumeOpacity prev{};
    bool have_prev = false;
    for (std::size_t i = 0; i < points.size(); ++i) {
        const auto& p = points[reversed ? points.size() - 1 - i : i];
        const double x = position(vc, p.value);
        if (std::isnan(x)) continue;
        auto at = [&](double edge) {
            if (!have_prev || !std::isfinite(prev.value)) return p.alpha;
            if (!std::isfinite(x)) return prev.alpha;
            return std::lerp(prev.alpha, p.alpha, static_cast<float>(fraction(edge, prev.value, x)));
        };
        if (x > 0 && line.empty()) line.push_back({0, at(0)});
        if (x > 1) {
            line.push_back({1, at(1)});
            return line;
        }
        prev = {x, p.alpha};
        have_prev = true;
        if (x >= 0) line.push_back(prev);
    }
    // Log ignores non-positive handles; if all are masked, the last alpha wins.
    if (line.empty()) line.push_back({0, have_prev ? prev.alpha : points.back().alpha});
    if (line.back().value < 1) line.push_back({1, line.back().alpha});
    return line;
}

inline int hit(std::span<const VolumeOpacity> points, const ValueColoring& vc,
               double x, double y, double rx, double ry) {
    int nearest = -1;
    double best = 1;
    for (std::size_t i = 0; i < points.size(); ++i) {
        const double t = position(vc, points[i].value);
        if (!(t >= 0 && t <= 1)) continue;
        const double dx = (x - t) / rx, dy = (y - points[i].alpha) / ry;
        const double d = dx * dx + dy * dy;
        if (d <= best) {
            nearest = static_cast<int>(i);
            best = d;
        }
    }
    return nearest;
}

inline bool insert(Points& points, VolumeOpacity p) {
    if (points.size() >= max_volume_opacity_points || volume_opacity_error({&p, 1}).message) return false;
    const auto at = std::ranges::lower_bound(points, p.value, {}, &VolumeOpacity::value);
    if (at != points.end() && at->value == p.value) return false;
    points.insert(at, p);
    return true;
}

inline bool move_point(Points& points, std::size_t i, VolumeOpacity p) {
    if (i >= points.size() || !std::isfinite(p.value) || !std::isfinite(p.alpha)) return false;
    if (i) p.value = std::max(p.value, std::nextafter(points[i - 1].value, INFINITY));
    if (i + 1 < points.size()) p.value = std::min(p.value, std::nextafter(points[i + 1].value, -INFINITY));
    p.alpha = std::clamp(p.alpha, 0.f, 1.f);
    if (p == points[i]) return false;
    points[i] = p;
    return true;
}

inline bool remove_point(Points& points, std::size_t i) {
    if (i >= points.size()) return false;
    points.erase(points.begin() + static_cast<std::ptrdiff_t>(i));
    return true;
}

inline constexpr std::size_t sample_budget = 1u << 17;

// A fixed stride can sample only one slice. Jitter inside each stratum,
// carrying the remainder instead of multiplying the stratum index by n.
template <class F>
void sample_indices(std::size_t n, F visit) {
    if (n <= sample_budget) {
        for (std::size_t i = 0; i < n; ++i) visit(i);
        return;
    }
    std::mt19937_64 rng{42};
    const auto width = n / sample_budget, remainder = n % sample_budget;
    std::size_t start = 0, carry = 0;
    for (std::size_t j = 0; j < sample_budget; ++j) {
        carry += remainder;
        const auto length = width + carry / sample_budget;
        carry %= sample_budget;
        visit(start + static_cast<std::size_t>(rng() % length));
        start += length;
    }
}

inline const VolumeHistogram& histogram(const VolumePlot& p) {
    auto& field = *p.field;
    std::call_once(field.histogram_init, [&] {
        auto h = std::make_shared<VolumeHistogram>();
        h->sorted.reserve(std::min(p.values.size(), sample_budget));
        sample_indices(p.values.size(), [&](std::size_t i) {
            const double v = p.values[i];
            if (std::isfinite(v)) h->sorted.push_back(v);
        });
        std::ranges::sort(h->sorted);
        field.histogram = std::move(h);
    });
    return *field.histogram;
}

// A boundary band has one colour across its full width.
inline int bar_color_index(const ValueColoring& vc, Colormap cmap, double x) {
    return colormaps::index(vc.t(value_at(vc, x)), cmap.is_cyclic());
}

// Query the cached cumulative counts at bar edges. No scan, even after a zoom.
inline std::array<unsigned, 96> bars(const VolumePlot& p, const ValueColoring& vc) {
    std::array<unsigned, 96> result{};
    const auto& data = histogram(p).sorted;
    const auto [lo, hi] = std::minmax({value_at(vc, 0), value_at(vc, 1)});
    const auto begin = std::ranges::lower_bound(data, lo);
    const auto end = std::ranges::upper_bound(data, hi);
    auto fill = [&](auto first, const auto& last) {
        const auto x = [&](double v) { return position(vc, v); };
        for (std::size_t i = 0; i < result.size(); ++i) {
            const double edge = static_cast<double>(i + 1) / static_cast<double>(result.size());
            const auto next = i + 1 == result.size() ? last : std::ranges::lower_bound(first, last, edge, {}, x);
            result[i] = static_cast<unsigned>(next - first);
            first = next;
        }
    };
    if (lo == value_at(vc, 0)) fill(begin, end);
    else fill(std::make_reverse_iterator(end), std::make_reverse_iterator(begin));
    return result;
}

} // namespace volume_curve
} // namespace sextant
