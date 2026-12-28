#pragma once
#include "sextant/style.h"   // SuptitleOptions, for suptitle_band_height()
#include <algorithm>
#include <cmath>
#include <string>

namespace sextant {

struct PlotRect {
    float x, y;   // top-left in window pixels (y=0 at top)
    float w, h;
};

// Bounding pixel rectangle, rounded outward only after clipping. The input
// y coordinates and the output origin must use the same convention.
struct PixelRect { int x, y, w, h; };

inline PixelRect pixel_clip(double x0, double y0, double x1, double y1, int w, int h) {
    x0 = std::max(0.0, x0);
    y0 = std::max(0.0, y0);
    x1 = std::min(x1, static_cast<double>(w));
    y1 = std::min(y1, static_cast<double>(h));
    if (!(x1 > x0 && y1 > y0)) return {};
    const int x = static_cast<int>(std::floor(x0)), y = static_cast<int>(std::floor(y0));
    return {x, y, static_cast<int>(std::ceil(x1)) - x, static_cast<int>(std::ceil(y1)) - y};
}

inline PlotRect figure_intersection(const PlotRect& r, float w, float h) {
    if (r.x >= 0 && r.y >= 0 && r.x + r.w <= w && r.y + r.h <= h) return r;
    const float x = std::max(0.0f, r.x), y = std::max(0.0f, r.y);
    return {x, y, std::max(0.0f, std::min(w, r.x + r.w) - x),
                  std::max(0.0f, std::min(h, r.y + r.h) - y)};
}

// Height of the figure-wide suptitle band (0 when there is none), derived from
// the font size; 36 px at the 21 px default. Shared by raster and SVG paths.
constexpr float kSuptitlePad = 15.0f;

inline float suptitle_band_height(const std::string& text, const SuptitleOptions& opts) {
    return text.empty() ? 0.0f : opts.fontsize + kSuptitlePad;
}

// Inset of a Left/Right-aligned suptitle from the figure edge.
constexpr float kSuptitleSideMargin = 10.0f;

// Suptitle anchor x, shared by raster and SVG; each applies the alignment in
// its own way.
inline float suptitle_anchor_x(float fig_w, const SuptitleOptions& opts) {
    float x = fig_w * 0.5f;
    if      (opts.align == HAlign::Left)  x = kSuptitleSideMargin;
    else if (opts.align == HAlign::Right) x = fig_w - kSuptitleSideMargin;
    return x + opts.offset_x;
}

// Vertical centre of the text in the band; offset_y doesn't resize the band.
inline float suptitle_center_y(float band_height, const SuptitleOptions& opts) {
    return band_height * 0.5f + opts.offset_y;
}

} // namespace sextant
