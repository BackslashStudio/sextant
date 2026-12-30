#pragma once
#include "sextant/style.h"
#include "axis_scale.h"
#include "axis_fraction.h"
#include <algorithm>
#include <optional>

namespace sextant {
    // Where an axis line sits along one other coordinate. In data space, because
    // an interior axis reserves no label room and must be known before sizing.
    struct AxisPlacement {
        // The value on the other coordinate.
        double pos = 0.0;

        // Strictly inside the limits: ticks and labels go inside the frame.
        bool interior = false;

        // At the high end: ticks and labels go on the far side (up/right).
        bool high = false;
    };

    // `lo`/`hi` are resolved limits (pin already folded in when auto). A pin
    // outside them clamps to the frame edge. `s` is the scale of the axis `lo`
    // and `hi` belong to: Mid is the middle of the frame, not of the values.
    inline AxisPlacement place_axis(AxisPosition p, const std::optional<double>& pin,
                                    double lo, double hi, const AxisScale& s = {}) {
        AxisPlacement a;
        if (pin) {
            a.pos = std::clamp(*pin, std::min(lo, hi), std::max(lo, hi));
            // An automatic end is mapped back from scale space, which can
            // round it just past the pin that set it.
            if (!s.linear()) {
                const double eps = 1e-12 * std::fabs(s.fwd(hi) - s.fwd(lo));
                for (const double end : {lo, hi})
                    if (std::fabs(s.fwd(a.pos) - s.fwd(end)) <= eps) a.pos = end;
            }
        } else {
            switch (p) {
                case AxisPosition::Mid:
                    a.pos = s.linear() ? axis_value(lo, hi, 0.5) : s.inv((s.fwd(lo) + s.fwd(hi)) * 0.5);
                    break;
                case AxisPosition::High: a.pos = hi;
                    break;
                // Auto == Low in 2D.
                default: a.pos = lo;
                    break;
            }
        }
        // A degenerate range leaves both flags false (Low).
        a.interior = a.pos > std::min(lo, hi) && a.pos < std::max(lo, hi);
        a.high = lo != hi && !a.interior && a.pos == hi;
        return a;
    }

    // One coordinate of a 3D axis line's position; two place an axis.
    struct AxisCoord3D {
        // Data-space position; meaningless when `camera` is true.
        AxisPlacement at;

        // Auto without a pin: plan_box3d() picks the silhouette edge.
        bool camera = false;
    };

    // Low/High are absolute (a fixed box face) and don't follow the camera. The
    // caller converts to box space with its Transform3D.
    inline AxisCoord3D place_axis3d(AxisPosition p, const std::optional<double>& pin,
                                    double lo, double hi, const AxisScale& s = {}) {
        AxisCoord3D c;
        // A pin wins over the enum and clamps per coordinate.
        if (p == AxisPosition::Auto && !pin) {
            c.camera = true;
            return c;
        }
        c.at = place_axis(p, pin, lo, hi, s);
        return c;
    }

    // Fold an origin pin into automatic (unpadded) bounds, so the view widens to
    // show it with the usual padding.
    inline void widen_for_origin(const std::optional<double>& pin, bool limits_auto,
                                 double& lo, double& hi) {
        if (!limits_auto || !pin || !std::isfinite(*pin)) return;
        lo = std::min(lo, *pin);
        hi = std::max(hi, *pin);
    }
} // namespace sextant
