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
        const double s_lo = scale.fwd(lo), s_hi = scale.fwd(hi);
        const bool rising = axis.back() > axis.front();
        const double a = std::max(std::min(lo, hi), std::min(axis.front(), axis.back()));
        const double b = std::min(std::max(lo, hi), std::max(axis.front(), axis.back()));
        if (!(a < b) || !std::isfinite(s_lo) || !std::isfinite(s_hi) || s_lo == s_hi) return {};

        // On a symlog axis the curvature changes at the threshold, so cut there.
        const double cut = scale.kind == Scale::Symlog ? scale.linthresh : 0.0;
        const auto box = [&](double v) {
            return static_cast<float>(Transform3D::axis_to_box(scale.fwd(v), s_lo, s_hi, side));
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
                if (curved) k = std::log(std::abs(v1)) - std::log(std::abs(v0));
                if (std::abs(k) < 1e-5) k = 0.0;
                const float p0 = box(v0), p1 = box(v1);
                // Adjacent knots may coincide after narrowing. Neither the
                // shader nor the pick ray can interpolate a zero-width piece.
                if (p0 != p1) {
                    out.push_back({p0, p1, static_cast<int>(i), static_cast<float>(k),
                                   static_cast<float>(axis_fraction(v0, axis[i], axis[i + 1])),
                                   static_cast<float>(axis_fraction(v1, axis[i], axis[i + 1]))});
                }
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
        const double s_lo = scale.fwd(lo), s_hi = scale.fwd(hi);
        double first = 0.0, last = 0.0;
        bool any = false;
        for (const double v : axis) {
            if (!scale.valid(v)) continue;
            if (!any) first = v;
            last = v;
            any = true;
        }
        if (!any || s_hi == s_lo) return 0.0;
        // Use the whole grid, not the clipped pieces. Either span may
        // overflow independently, so halve both in that case.
        const double from = scale.fwd(first), to = scale.fwd(last);
        const double grid = to - from, view = s_hi - s_lo;
        const double ratio = std::isfinite(grid) && std::isfinite(view) ? grid / view
            : (to * 0.5 - from * 0.5) / (s_hi * 0.5 - s_lo * 0.5);
        return std::abs(ratio * side);
    }

    double visible_volume_extent(const VolumePlot& v, const Transform3D& tf) {
        // Reject before scanning. Use the original axes: the first positive
        // sample on a log axis may be inside an averaged block.
        const CowVec<double>* axes[3] = {&v.x, &v.y, &v.z};
        const double sides[] = {tf.aspect.x, tf.aspect.y, tf.aspect.z};
        const double lows[] = {tf.xmin, tf.ymin, tf.zmin}, highs[] = {tf.xmax, tf.ymax, tf.zmax};
        for (int a = 0; a < 3; ++a) {
            const auto& axis = axes[a]->get();
            const double left = std::max(std::min(axis.front(), axis.back()), tf.low(a));
            const double right = std::min(std::max(axis.front(), axis.back()), tf.high(a));
            if (!(left < right)) return 0.0;
            const auto& scale = tf.scale(a);
            const double lo = scale.fwd(lows[a]), hi = scale.fwd(highs[a]);
            if (!std::isfinite(lo) || !std::isfinite(hi) || lo == hi) return 0.0;
            const auto box = [&](double x) {
                return static_cast<float>(Transform3D::axis_to_box(scale.fwd(x), lo, hi, sides[a]));
            };
            if (box(left) == box(right)) return 0.0;
        }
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

    namespace {
        // The GPU reads stored units. Picking uses the identity store and keeps
        // doubles, including for curves on a narrow range far from zero.
        double curve_coordinate(double v, const ValueColoring& vc, const VolumeStore& store) {
            switch (vc.kind) {
                case ColorNorm::Kind::Linear: return (v - store.offset) / store.scale;
                case ColorNorm::Kind::Log:
                    return v > 0.0 ? std::log(v / store.scale) : std::numeric_limits<double>::quiet_NaN();
                case ColorNorm::Kind::TwoSlope: return vc.t(v);
                case ColorNorm::Kind::Boundaries: {
                    // Past the ends, on at the end bands' slope.
                    const auto& b = vc.norm->bounds;
                    const auto up = std::upper_bound(b.begin(), b.end(), v) - b.begin() - 1;
                    const auto i = static_cast<std::size_t>(
                        std::clamp<std::ptrdiff_t>(up, 0, static_cast<std::ptrdiff_t>(b.size()) - 2));
                    // A band can straddle zero and be wider than DBL_MAX.
                    constexpr double half_max = std::numeric_limits<double>::max() * 0.5;
                    const bool large = b[i] < -half_max || b[i + 1] > half_max || std::abs(v) > half_max;
                    const double fraction = large ? (v * 0.5 - b[i] * 0.5) / (b[i + 1] * 0.5 - b[i] * 0.5)
                                                  : (v - b[i]) / (b[i + 1] - b[i]);
                    return static_cast<double>(i) + fraction;
                }
            }
            return 0.0;
        }

        template<class T>
        T opacity_curve(const VolumeOptions& o, const ValueColoring& vc, const VolumeStore& store,
                        std::vector<std::array<T, 2>>& curve) {
            const auto q = [&](double v) { return curve_coordinate(v, vc, store); };
            const bool bands = vc.kind == ColorNorm::Kind::Boundaries;
            const double q0 = q(bands ? vc.norm->bounds.front() : vc.vmin);
            const double q1 = q(bands ? vc.norm->bounds.back() : vc.vmax);
            if (o.opacity.empty()) {
                curve = {{static_cast<T>(q0), 0.0f}, {static_cast<T>(q1), kVolumeRampPeak}};
                // One value everywhere sits at the ramp's start.
                if (q0 == q1) curve.resize(1);
            } else {
                curve.reserve(o.opacity.size());
                for (const auto& p : o.opacity)
                    if (const double at = q(p.value); !std::isnan(at))
                        curve.push_back({static_cast<T>(at), p.alpha});
                if (curve.empty()) curve.push_back({0.0f, o.opacity.back().alpha});
            }
            const auto coord = [](const auto& p) { return p[0]; };
            if (!std::ranges::is_sorted(curve, {}, coord)) // vmin > vmax can descend
                std::ranges::stable_sort(curve, {}, coord);

            double step = bands ? 0.5 : std::abs(q1 - q0) / 16.0;
            for (std::size_t i = 1; i < curve.size(); ++i)
                if (const double gap = curve[i][0] - curve[i - 1][0]; gap > 0.0) step = std::min(step, gap / 2.0);
            return static_cast<T>(step > 0.0 ? step : 1.0);
        }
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

        t.step = opacity_curve(o, vc, store, t.curve);
        return t;
    }

    namespace {
        using Ray = Projector3D::Ray3;

        double component(Vec3 v, int a) { return a == 0 ? v.x : a == 1 ? v.y : v.z; }

        // As in the volume shader, ignore a final sliver starting within
        // eight depth steps or 1e-4 box units of the answering surface.
        double last_start(const Projector3D& proj, const Ray& ray, double end, double unit) {
            if (!std::isfinite(end)) return end;
            const auto clip = proj.clip_matrix(1, 1); // z and w do not depend on viewport size
            const auto row = [&](int i, Vec3 v) { return clip[i] * v.x + clip[i + 4] * v.y + clip[i + 8] * v.z; };
            const double oz = row(2, ray.origin) + clip[14], ow = row(3, ray.origin) + clip[15];
            const double dz = row(2, ray.dir), dw = row(3, ray.dir);
            // Project the hit, move towards the eye in NDC (twice window z),
            // then solve (oz + t dz) / (ow + t dw) = z for the ray depth.
            const double z = (oz + end * dz) / (ow + end * dw) - 2 * 8.0 / 16777216.0;
            return std::min(end - 1e-4 / unit, (z * ow - oz) / (dz - z * dw));
        }

        struct RayField {
            const VolumePlot& plot;
            std::size_t object;
            double extent, depth, start, stop;
            std::array<std::vector<VolumePiece>, 3> pieces;
            ValueColoring coloring;
            std::vector<std::array<double, 2>> curve;
            double step = 0;

            // Partition the shared ray at every cell face and scale change.
            // Unlike a texture, this always addresses the original sample grid.
            bool enter(const Transform3D& tf, const Ray& ray, std::vector<double>& cuts) {
                const double lo[]{tf.xmin, tf.ymin, tf.zmin}, hi[]{tf.xmax, tf.ymax, tf.zmax};
                const double side[]{tf.aspect.x, tf.aspect.y, tf.aspect.z};
                const CowVec<double>* axes[]{&plot.x, &plot.y, &plot.z};
                for (int a = 0; a < 3; ++a) {
                    auto& axis = pieces[a];
                    axis = volume_pieces(axes[a]->get(), lo[a], hi[a], side[a], tf.scale(a));
                    if (axis.empty()) return false;
                    const double left = axis.front().p0, right = axis.back().p1;
                    const double o = component(ray.origin, a), d = component(ray.dir, a);
                    if (d == 0) {
                        if (o < left || o > right) return false;
                    } else {
                        const double t0 = (left - o) / d, t1 = (right - o) / d;
                        start = std::max(start, std::min(t0, t1));
                        stop = std::min(stop, std::max(t0, t1));
                    }
                    if (!(start < stop)) return false;
                }
                cuts.push_back(start);
                cuts.push_back(stop);
                for (int a = 0; a < 3; ++a) {
                    const double o = component(ray.origin, a), d = component(ray.dir, a);
                    if (d == 0) continue;
                    for (const auto& p : pieces[a]) {
                        const double t = (p.p0 - o) / d;
                        if (t > start && t < stop) cuts.push_back(t);
                    }
                }
                coloring = volume_coloring(plot);
                step = opacity_curve(plot.opts, coloring, {}, curve);
                return true;
            }

            double opacity(double value) const {
                if (curve.empty() || !std::isfinite(value) || coloring.masks(value)) return 0;
                const double q = curve_coordinate(value, coloring, {});
                if (std::isnan(q)) return 0;
                if (curve.size() == 1 || q <= curve.front()[0]) return curve.front()[1];
                if (q >= curve.back()[0]) return curve.back()[1];
                // Try a uniform table index first. Check the bracket: a curve
                // need not be uniform, even if its data values are evenly spaced.
                const double u = (q - curve.front()[0]) / (curve.back()[0] - curve.front()[0]);
                std::size_t i = u >= 0 && u < 1 ? static_cast<std::size_t>(u * (curve.size() - 1)) : 0;
                if (i + 1 >= curve.size() || !(curve[i][0] <= q && q < curve[i + 1][0])) {
                    // Keep both ends in range even for a non-finite coordinate.
                    i = 0;
                    std::size_t hi = curve.size() - 1;
                    while (hi - i > 1) {
                        const auto mid = std::midpoint(i, hi);
                        if (curve[mid][0] <= q) i = mid;
                        else hi = mid;
                    }
                }
                const auto& a = curve[i];
                const auto& b = curve[i + 1];
                return std::lerp(a[1], b[1], (q - a[0]) / (b[0] - a[0]));
            }
        };

        // Between consecutive cuts, each active field uses just eight samples.
        struct RayCell {
            const RayField* field;
            VolumePiece axis[3];
            double from[3], to[3], corners[8];
            bool linear;

            bool load(const RayField& f, Vec3 start, Vec3 stop) {
                field = &f;
                linear = true;
                for (int a = 0; a < 3; ++a) {
                    const auto& pieces = f.pieces[a];
                    const double mid = std::midpoint(component(start, a), component(stop, a));
                    const auto it = std::ranges::upper_bound(pieces, mid, {}, &VolumePiece::p0);
                    const auto& p = axis[a] = it == pieces.begin() ? pieces.front() : it[-1];
                    if (p.p0 == p.p1) return false;
                    const auto fraction = [&](Vec3 pos) {
                        const double w = std::clamp((component(pos, a) - p.p0) / (p.p1 - p.p0), 0.0, 1.0);
                        return p.k == 0 ? std::lerp(static_cast<double>(p.f0), static_cast<double>(p.f1), w) : w;
                    };
                    from[a] = fraction(start);
                    to[a] = fraction(stop);
                    if (p.k != 0) linear = false;
                }
                const auto& v = f.plot;
                for (std::size_t m = 0; m < 8; ++m) {
                    const std::size_t i = axis[0].cell + (m >> 2), j = axis[1].cell + ((m >> 1) & 1);
                    const std::size_t k = axis[2].cell + (m & 1);
                    corners[m] = v.values[(i * v.y.size() + j) * v.z.size() + k];
                    if (!std::isfinite(corners[m])) return false;
                }
                return true;
            }

            double value(double u) const {
                double f[3];
                for (int a = 0; a < 3; ++a) f[a] = from[a] + u * (to[a] - from[a]);
                if (!linear) {
                    for (int a = 0; a < 3; ++a) {
                        const auto& p = axis[a];
                        const double k = p.k;
                        if (k == 0) continue;
                        const double w = k > 1 ? (std::exp(k * (f[a] - 1)) - std::exp(-k)) / -std::expm1(-k)
                                               : std::expm1(k * f[a]) / std::expm1(k);
                        f[a] = std::lerp(static_cast<double>(p.f0), static_cast<double>(p.f1), w);
                    }
                }
                // Convex weights avoid overflowing the difference of two samples.
                double z[4];
                for (int i = 0; i < 4; ++i) z[i] = (1 - f[2]) * corners[2 * i] + f[2] * corners[2 * i + 1];
                return (1 - f[0]) * ((1 - f[1]) * z[0] + f[1] * z[1]) + f[0] * ((1 - f[1]) * z[2] + f[1] * z[3]);
            }

            int subdivisions(double len) const {
                const auto q = [&](double u) {
                    const double at = curve_coordinate(value(u), field->coloring, {});
                    return std::isnan(at) ? -1e30 : at;
                };
                const double rate = std::max(len * 64 / field->extent, std::abs(q(1) - q(0)) / field->step);
                return static_cast<int>(std::clamp(std::ceil(rate), 1.0, 64.0));
            }
        };

        // Nearest in box space is separable. Prefer a visible sample on each
        // axis, even if the adjacent cell corner is closer but clipped away.
        std::size_t nearest_sample(const VolumePlot& v, const Transform3D& tf, Vec3 point) {
            const auto nearest = [&](int a, const CowVec<double>& axis, auto box) {
                std::size_t best = 0;
                double distance = std::numeric_limits<double>::infinity();
                bool visible = false;
                for (std::size_t i = 0; i < axis.size(); ++i) {
                    const double x = axis[i];
                    if (!tf.scale(a).valid(x)) continue;
                    const bool inside = x >= tf.low(a) && x <= tf.high(a);
                    const double d = std::abs((tf.*box)(x) - component(point, a));
                    if (inside != visible ? inside : d < distance) {
                        best = i;
                        visible = inside;
                        distance = d;
                    }
                }
                return best;
            };
            const auto i = nearest(0, v.x, &Transform3D::box_x), j = nearest(1, v.y, &Transform3D::box_y);
            return (i * v.y.size() + j) * v.z.size() + nearest(2, v.z, &Transform3D::box_z);
        }
    }

    std::optional<VolumeHit> volume_ray_hit(std::span<const VolumePlot> volumes, std::span<const std::size_t> group,
                                            const Projector3D& proj, float x, float y, double end) {
        const auto& tf = proj.transform();
        const Ray ray = proj.ray_from_pixel(x, y);
        const double unit = length(ray.dir);
        const auto at = [&](double t) { return ray.origin + ray.dir * t; };
        std::vector<RayField> fields;
        std::vector<double> cuts;
        fields.reserve(group.size());
        for (auto i : group) {
            const auto& v = volumes[i];
            if (!(v.opts.alpha > 0)) continue;
            const double extent = visible_volume_extent(v, tf);
            if (!(extent > 0)) continue;
            const double depth = std::clamp<double>(extent * v.opts.opacity_depth,
                std::numeric_limits<float>::min(), std::numeric_limits<float>::max());
            RayField field{v, i, extent, depth, proj.ray_near(), end};
            if (field.enter(tf, ray, cuts)) fields.push_back(std::move(field));
        }
        if (fields.empty()) return std::nullopt;
        std::ranges::sort(cuts);
        std::vector<RayCell> cells(fields.size());
        // Rank equal lengths, not whole cells or adaptive steps. Integrate
        // attenuation over the actual distance. The reference is one fine
        // step (64 intervals with up to 64 subdivisions) across the box.
        const double reference = std::max({tf.aspect.x, tf.aspect.y, tf.aspect.z}) / 4096;
        const double limit = last_start(proj, ray, end, unit);
        double trans = 1, best = 0;
        const RayField* winner = nullptr;
        Vec3 point{};
        for (std::size_t k = 1; k < cuts.size() && trans >= 1e-3; ++k) {
            const double t = cuts[k - 1], next = cuts[k];
            if (!(next > t)) continue;
            if (t >= limit) break;
            const double len = (next - t) * unit;
            std::size_t active = 0;
            int n = 0;
            for (const auto& f : fields) {
                if (t < f.start || t >= f.stop) continue;
                auto& cell = cells[active];
                if (!cell.load(f, at(t), at(next))) continue;
                n = std::max(n, cell.subdivisions(len));
                ++active;
            }
            if (!n) continue;
            const double ds = len / n;
            for (int j = 0; j < n; ++j) {
                const double u = (j + 0.5) / n;
                double total = 0, peak = 0;
                int solids = 0;
                const RayField* strongest = nullptr;
                for (std::size_t m = 0; m < active; ++m) {
                    const auto& cell = cells[m];
                    const auto& f = *cell.field;
                    const double alpha = f.opacity(cell.value(u)) * f.plot.opts.alpha;
                    if (!(alpha > 0)) continue;
                    if (alpha >= 1) {
                        if (solids == 0) strongest = &f;
                        ++solids;
                    } else if (!solids) {
                        const double weight = (alpha < 1e-3 ? alpha * (1 + 0.5 * alpha) : -std::log(1 - alpha)) / f.depth;
                        total += weight;
                        if (weight > peak) { peak = weight; strongest = &f; }
                    }
                }
                if (!strongest) continue;
                // 1 - exp(-x) <= x: often the foreground has already won.
                if (solids || trans * peak * reference > best) {
                    const double share = solids ? 1.0 / solids : -std::expm1(-total * reference) * (peak / total);
                    if (trans * share > best) {
                        best = trans * share;
                        winner = strongest;
                        point = at(t + u * (next - t));
                    }
                }
                if (solids) { trans = 0; break; }
                trans *= std::exp(-total * ds);
            }
        }
        if (!winner || trans > 0.95) return std::nullopt;
        return VolumeHit{winner->object, nearest_sample(winner->plot, tf, point)};
    }
}
