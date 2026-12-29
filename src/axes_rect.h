#pragma once
#include "sextant/style.h"
#include <cmath>
#include <stdexcept>

namespace sextant {

inline bool valid_axes_rect(AxesRect r) {
    return std::isfinite(r.left) && std::isfinite(r.bottom) &&
           std::isfinite(r.width) && std::isfinite(r.height) && r.width > 0 && r.height > 0;
}

inline void check_axes_rect(AxesRect r) {
    if (!valid_axes_rect(r))
        throw std::invalid_argument("AxesRect: coordinates must be finite and dimensions positive");
}

inline const AxesRect& free_position(const std::optional<AxesRect>& rect) {
    if (!rect) throw std::invalid_argument("position: only free axes have a position");
    return *rect;
}

inline void set_free_position(std::optional<AxesRect>& position, AxesRect rect) {
    free_position(position);
    check_axes_rect(rect);
    position = rect;
}

} // namespace sextant
