#pragma once
#include <cmath>

namespace sextant {
    // Finite opposite extremes can overflow either subtraction. Halving all
    // three operands keeps the ratio, including on a reversed axis.
    inline double axis_fraction(double value, double lo, double hi) {
        const double delta = value - lo, span = hi - lo;
        if (std::isfinite(span) && std::isfinite(delta)) return delta / span;
        return (value * 0.5 - lo * 0.5) / (hi * 0.5 - lo * 0.5);
    }

    inline double axis_value(double lo, double hi, double fraction) {
        const double span = hi - lo;
        return std::isfinite(span) ? lo + fraction * span : std::lerp(lo, hi, fraction);
    }
}
