#include "renderer/volume.h"
#include <algorithm>
#include <cmath>
#include <limits>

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

    double volume_extent(std::span<const double> axis, double lo, double hi, double side,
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

    VolumeStore volume_store(std::span<const double> values, bool half) {
        VolumeStore st;
        st.half = half;
        double lo = std::numeric_limits<double>::max(), hi = -lo;
        for (const double v : values) {
            if (!std::isfinite(v)) {
                st.gaps = true;
                continue;
            }
            lo = std::min(lo, v);
            hi = std::max(hi, v);
        }
        if (lo > hi) lo = hi = 0.0;
        if (half) {
            // The largest magnitude at 2^15: 2^29 below it keeps full precision.
            const double top = std::max(std::abs(lo), std::abs(hi));
            st.scale = top > 0.0 ? top / 32768.0 : 1.0;
        } else {
            st.offset = lo;
            st.scale = hi > lo ? hi - lo : 1.0;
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
