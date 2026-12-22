#include "renderer/volume.h"
#include "coord_transform3d.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>
#include <numeric>

namespace sextant {
    std::vector<VolumePiece> volume_pieces(std::span<const double> axis, double lo, double hi,
                                           double side, const AxisScale& scale) {
        const double s_lo = scale.fwd(lo), span = scale.fwd(hi) - s_lo;
        const bool rising = axis.back() > axis.front();
        const double a = std::max(std::min(lo, hi), std::min(axis.front(), axis.back()));
        const double b = std::min(std::max(lo, hi), std::max(axis.front(), axis.back()));
        if (!(a < b) || !std::isfinite(span) || span == 0.0) return {};

        // On a symlog axis the curvature changes at the threshold, so cut there.
        const double cut = scale.kind == Scale::Symlog ? scale.linthresh : 0.0;
        const auto box = [&](double v) {
            return static_cast<float>(((scale.fwd(v) - s_lo) / span - 0.5) * side);
        };
        std::vector<VolumePiece> out;
        out.reserve(axis.size() + 2);
        const std::size_t cells = axis.size() - 1;
        for (std::size_t c = 0; c < cells; ++c) {
            const std::size_t i = rising ? c : cells - 1 - c; // ascending in data
            const double low = std::min(axis[i], axis[i + 1]), high = std::max(axis[i], axis[i + 1]);
            const double from = std::max(low, a), to = std::min(high, b);
            if (!(from < to)) continue;
            double v0 = from;
            for (const double stop : {-cut, cut, to}) {
                if (!(stop > v0) || stop > to) continue;
                const double v1 = stop;
                double k = 0.0;
                const bool curved = scale.kind == Scale::Log ||
                    (scale.kind == Scale::Symlog && (v0 >= cut || v1 <= -cut));
                if (curved) k = std::log(v1 / v0);
                if (std::abs(k) < 1e-5) k = 0.0;
                const double width = axis[i + 1] - axis[i];
                out.push_back({box(v0), box(v1), static_cast<int>(i), static_cast<float>(k),
                               static_cast<float>((v0 - axis[i]) / width),
                               static_cast<float>((v1 - axis[i]) / width)});
                v0 = v1;
            }
        }
        if (lo > hi) {
            // Inverted limits: walk the pieces the other way.
            std::ranges::reverse(out);
            for (auto& p : out) {
                std::swap(p.p0, p.p1);
                std::swap(p.f0, p.f1);
                p.k = -p.k;
            }
        }
        return out;
    }

    // Whole axis, starting at the smallest positive sample on a log scale.
    static double volume_extent(std::span<const double> axis, double lo, double hi, double side,
                                const AxisScale& scale) {
        const double span = scale.fwd(hi) - scale.fwd(lo);
        double first = 0.0, last = 0.0;
        bool any = false;
        for (const double v : axis) {
            if (!scale.valid(v)) continue;
            if (!any) first = v;
            last = v;
            any = true;
        }
        if (!any || span == 0.0) return 0.0;
        return std::abs((scale.fwd(last) - scale.fwd(first)) / span * side);
    }

    double visible_volume_extent(const VolumePlot& v, const Transform3D& tf) {
        // Reject before scanning. Use the original axes: the first positive
        // sample on a log axis may be inside an averaged block.
        const CowVec<double>* axes[3] = {&v.x, &v.y, &v.z};
        for (int a = 0; a < 3; ++a) {
            const auto& axis = axes[a]->get();
            const double span = tf.scale(a).fwd(tf.high(a)) - tf.scale(a).fwd(tf.low(a));
            if (!std::isfinite(span) || span == 0.0 ||
                std::max(axis.front(), axis.back()) <= tf.low(a) ||
                std::min(axis.front(), axis.back()) >= tf.high(a)) return 0.0;
        }
        const double sides[3] = {tf.aspect.x, tf.aspect.y, tf.aspect.z};
        double extent = 0.0;
        for (int a = 0; a < 3; ++a)
            extent = std::max(extent, volume_extent(axes[a]->get(), tf.low(a), tf.high(a), sides[a], tf.scale(a)));
        return extent;
    }

    namespace {
        // floor(i * n / count), without multiplying a potentially long input axis by i.
        std::size_t block_start(std::size_t i, std::size_t n, std::size_t count) {
            return i * (n / count) + i * (n % count) / count;
        }
    }

    VolumeGrid volume_grid(const VolumePlot& v, std::size_t side_limit, std::uint64_t bytes) {
        // Cap each axis separately, then shorten the longest remaining side one
        // sample at a time until the texture fits. Partition by sample count,
        // placing each knot midway between its block's outer coordinates except
        // for the two endpoints, which stay exactly at the original extremes.
        VolumeGrid grid;
        const CowVec<double>* axes[]{&v.x, &v.y, &v.z};
        auto& size = grid.size;
        for (std::size_t a = 0; a < 3; ++a) size[a] = std::min(axes[a]->size(), side_limit);
        const auto count = [&] { return static_cast<std::uint64_t>(size[0]) * size[1] * size[2]; };
        if (count() > bytes / 4) {
            const bool gaps = std::ranges::any_of(v.values, [](double value) { return !std::isfinite(value); });
            const auto samples = bytes / (gaps ? 4 : 2);
            while (count() > samples) --*std::ranges::max_element(size);
        }
        for (std::size_t a = 0; a < 3; ++a) {
            const auto& axis = axes[a]->get();
            if (size[a] == axis.size()) continue;
            auto& out = grid.axes[a];
            out.resize(size[a]);
            out.front() = axis.front();
            out.back() = axis.back();
            for (std::size_t i = 1; i + 1 < size[a]; ++i) {
                const auto first = block_start(i, axis.size(), size[a]);
                const auto last = block_start(i + 1, axis.size(), size[a]) - 1;
                out[i] = std::midpoint(axis[first], axis[last]);
            }
        }
        return grid;
    }

    double VolumeGrid::mean(const VolumePlot& v, std::size_t i, std::size_t j, std::size_t k) const {
        const auto [nx, ny, nz] = size;
        const auto x0 = block_start(i, v.x.size(), nx), x1 = block_start(i + 1, v.x.size(), nx);
        const auto y0 = block_start(j, v.y.size(), ny), y1 = block_start(j + 1, v.y.size(), ny);
        const auto z0 = block_start(k, v.z.size(), nz), z1 = block_start(k + 1, v.z.size(), nz);
        const auto count = (x1 - x0) * (y1 - y0) * (z1 - z0);
        // Compensate cancellation before dividing: even a tiny positive
        // residual would make a zero block visible under a log norm.
        const auto sum = [&](int shift) {
            double total = 0.0, correction = 0.0;
            for (auto x = x0; x < x1; ++x)
                for (auto y = y0; y < y1; ++y)
                    for (auto z = z0; z < z1; ++z) {
                        double value = v.values[(x * v.y.size() + y) * v.z.size() + z];
                        if (!std::isfinite(value)) return std::numeric_limits<double>::quiet_NaN();
                        if (shift) value = std::scalbn(value, -shift);
                        const double next = total + value;
                        if (!std::isfinite(next)) return next;
                        correction += std::abs(total) >= std::abs(value) ? (total - next) + value : (value - next) + total;
                        total = next;
                    }
            return total + correction;
        };
        const double total = sum(0);
        if (!std::isinf(total)) return total / static_cast<double>(count);
        // Only on overflow, give the sum enough exponent headroom for every term.
        const int shift = static_cast<int>(std::bit_width(count - 1));
        return std::scalbn(sum(shift) / static_cast<double>(count), shift);
    }

    VolumeStore volume_store(const VolumePlot& v, const VolumeGrid& grid, bool half) {
        VolumeStore st;
        st.half = half;
        double lo = std::numeric_limits<double>::max(), hi = -lo;
        grid.for_each_sample(v, [&](double value) {
            if (!std::isfinite(value)) {
                st.gaps = true;
                return;
            }
            lo = std::min(lo, value);
            hi = std::max(hi, value);
        });
        if (lo > hi) lo = hi = 0.0;
        if (half) {
            // The largest magnitude at 2^15: 2^29 below it keeps full precision.
            const double top = std::max(std::abs(lo), std::abs(hi));
            st.scale = top > 0.0 ? top / 32768.0 : 1.0;
        } else {
            st.offset = lo;
            if (hi > lo) st.scale = hi - lo;
            else if (grid.reduced()) {
                // A constant mean still needs the full ramp in stored units.
                const auto& range = volume_field_range(v);
                if (range.hi > range.lo) st.scale = range.hi - range.lo;
            }
        }
        return st;
    }

    VolumeTransfer volume_transfer(const VolumeOptions& o, const ValueColoring& vc, const VolumeStore& store) {
        VolumeTransfer t;
        const auto stored = [&](double v) { return (v - store.offset) / store.scale; };
        const double span = vc.vmax - vc.vmin;
        const std::vector<double>* bounds = nullptr;
        switch (vc.kind) {
            case ColorNorm::Kind::Linear:
                if (span != 0.0)
                    t.n = {static_cast<float>(store.scale / span),
                           static_cast<float>((store.offset - vc.vmin) / span), 0.0f};
                break;
            case ColorNorm::Kind::Log: {
                t.norm = 1;
                const double l = std::log(vc.vmin), d = std::log(vc.vmax) - l;
                if (d != 0.0)
                    t.n = {static_cast<float>(1.0 / d), static_cast<float>((std::log(store.scale) - l) / d), 0.0f};
                t.n[2] = static_cast<float>(store.offset / store.scale);
                break;
            }
            case ColorNorm::Kind::TwoSlope:
                t.norm = 2;
                t.n = {static_cast<float>(stored(vc.vmin)), static_cast<float>(stored(vc.norm->center)),
                       static_cast<float>(stored(vc.vmax))};
                break;
            case ColorNorm::Kind::Boundaries: {
                t.norm = 3;
                bounds = &vc.norm->bounds;
                const std::size_t n = bounds->size();
                for (std::size_t i = 0; i < n; ++i)
                    t.bands.push_back({static_cast<float>(stored((*bounds)[i])),
                                       static_cast<float>(norm_band_t(std::min(i, n - 2), n - 1))});
                break;
            }
        }

        // NaN for a value with no place on the colorbar (<= 0 under log).
        const auto q = [&](double v) -> double {
            switch (vc.kind) {
                case ColorNorm::Kind::Linear: return stored(v);
                case ColorNorm::Kind::Log:
                    return v > 0.0 ? std::log(v / store.scale) : std::numeric_limits<double>::quiet_NaN();
                case ColorNorm::Kind::TwoSlope: return vc.t(v);
                case ColorNorm::Kind::Boundaries: {
                    // Past the ends, on at the end bands' slope.
                    const auto& b = *bounds;
                    const auto up = std::upper_bound(b.begin(), b.end(), v) - b.begin() - 1;
                    const auto i = static_cast<std::size_t>(
                        std::clamp<std::ptrdiff_t>(up, 0, static_cast<std::ptrdiff_t>(b.size()) - 2));
                    return static_cast<double>(i) + (v - b[i]) / (b[i + 1] - b[i]);
                }
            }
            return 0.0;
        };
        const double q0 = q(bounds ? bounds->front() : vc.vmin), q1 = q(bounds ? bounds->back() : vc.vmax);
        if (o.opacity.empty()) {
            t.curve = {{static_cast<float>(q0), 0.0f}, {static_cast<float>(q1), kVolumeRampPeak}};
            // One value everywhere sits at the ramp's start.
            if (q0 == q1) t.curve.resize(1);
        } else {
            for (const auto& p : o.opacity)
                if (const double at = q(p.value); !std::isnan(at))
                    t.curve.push_back({static_cast<float>(at), p.alpha});
            if (t.curve.empty()) t.curve.push_back({0.0f, o.opacity.back().alpha});
        }
        std::ranges::stable_sort(t.curve, {}, [](const auto& p) { return p[0]; }); // vmin > vmax descends

        double step = std::abs(q1 - q0) / 16.0;
        if (bounds) step = 0.5;
        for (std::size_t i = 1; i < t.curve.size(); ++i)
            if (const double gap = t.curve[i][0] - t.curve[i - 1][0]; gap > 0.0) step = std::min(step, gap / 2.0);
        t.step = static_cast<float>(step > 0.0 ? step : 1.0);
        return t;
    }
}
