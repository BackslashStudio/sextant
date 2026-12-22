#pragma once

#include "color_norm.h"
#include "sextant/axes3d.h"
#include <cmath>
#include <cstddef>
#include <span>

namespace sextant {

// The opacity curve and the norm bounds share one texture width.
inline constexpr std::size_t max_volume_opacity_points = kMaxNormBounds;

inline bool valid_opacity_depth(float depth) {
    return std::isfinite(depth) && depth > 0.0f;
}

struct VolumeOpacityError {
    const char* message = nullptr;
    std::size_t index = 0;
};

inline VolumeOpacityError volume_opacity_error(std::span<const VolumeOpacity> points) {
    if (points.size() > max_volume_opacity_points)
        return {"at most 16384 opacity points", max_volume_opacity_points};
    for (std::size_t i = 0; i < points.size(); ++i) {
        const auto& p = points[i];
        if (!std::isfinite(p.value) || (i && !(p.value > points[i - 1].value)))
            return {"opacity values must be finite and strictly increasing", i};
        if (!(p.alpha >= 0.0f && p.alpha <= 1.0f))
            return {"opacity alphas must be in 0..1", i};
    }
    return {};
}

} // namespace sextant
