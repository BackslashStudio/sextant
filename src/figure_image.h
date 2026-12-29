#pragma once
#include "color_norm.h"
#include "colormaps.h"
#include "plot_objects.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

namespace sextant::figure_image {

inline std::pair<double, double> bounds(const FigureImageData& d, const FigureImageOptions& o) {
    double lo = std::numeric_limits<double>::infinity(), hi = -lo;
    const bool log = o.norm.kind == ColorNorm::Kind::Log;
    if (d.channels == 1 && (!o.vmin || !o.vmax)) {
        for (double v : d.data) {
            if (!std::isfinite(v) || (log && v <= 0)) continue;
            lo = std::min(lo, v);
            hi = std::max(hi, v);
        }
    }
    if (lo > hi) lo = hi = log ? 1.0 : 0.0;
    return {o.vmin.value_or(lo), o.vmax.value_or(hi)};
}

// A journal appearance may have been validated against different pixels.
inline void reconcile(FigureImageOptions& incoming, const FigureImageData& data, const FigureImageOptions& current) {
    incoming.xo = current.xo;
    incoming.yo = current.yo;
    if (data.channels != 1) return;
    const auto [lo, hi] = bounds(data, incoming);
    if (!std::isfinite(lo) || !std::isfinite(hi) || !norm_fits(incoming.norm, lo, hi)) {
        incoming.norm = current.norm;
        incoming.vmin = current.vmin;
        incoming.vmax = current.vmax;
    }
}

inline void validate(const FigureImageData& d, const FigureImageOptions& o) {
    if (o.origin != "upper" && o.origin != "lower")
        throw std::invalid_argument("Figure image origin must be upper or lower");
    if (!(o.alpha >= 0 && o.alpha <= 1))
        throw std::invalid_argument("Figure image alpha must be in [0, 1]");
    if (d.channels == 1) {
        const auto [lo, hi] = bounds(d, o);
        if (!std::isfinite(lo) || !std::isfinite(hi))
            throw std::invalid_argument("Figure image bounds must be finite");
        check_norm(o.norm, lo, hi, "Figure image");
    }
}

// Both outputs consume top-down straight RGBA8. Origin changes row order,
// never the lower-left anchor. A masked sample leaves a transparent pixel.
inline std::vector<std::uint8_t> raster(const FigureImagePlot& p, int left, int bottom, int width, int height) {
    const auto& d = *p.data;
    const auto& o = p.opts;
    const auto [lo, hi] = bounds(d, o);
    const auto kind = norm_in_force(o.norm, lo, hi);
    const auto* lut = colormaps::get(o.cmap);
    const bool cyclic = o.cmap.is_cyclic();
    const std::size_t w = width, h = height;
    std::vector<std::uint8_t> pixels(w * h * 4);
    for (std::size_t y = 0; y < h; ++y) {
        const auto from_bottom = bottom + h - 1 - y;
        const auto row = o.origin == "upper" ? d.rows - 1 - from_bottom : from_bottom;
        for (std::size_t x = 0; x < w; ++x) {
            const auto* src = d.data.data() + (row * d.cols + left + x) * d.channels;
            auto* dst = pixels.data() + (y * w + x) * 4;
            if (d.channels == 1) {
                double t = norm_t(kind, o.norm, lo, hi, *src);
                if (std::isnan(t)) continue;
                // A finite outlier can overflow a tiny span. Saturate before
                // the LUT's non-finite fallback, without changing cyclic maps.
                if (!cyclic && std::isfinite(*src)) t = std::clamp(t, 0.0, 1.0);
                const auto k = colormaps::index(t, cyclic) * 4;
                std::copy_n(&lut[k], 3, dst);
                dst[3] = static_cast<std::uint8_t>(std::lround(lut[k + 3] * o.alpha));
            } else {
                if (std::any_of(src, src + d.channels, [](double v) { return std::isnan(v); })) continue;
                const auto byte = [](double v) { return static_cast<std::uint8_t>(std::lround(v * 255)); };
                for (int i = 0; i < 3; ++i) dst[i] = byte(std::clamp(src[i], 0.0, 1.0));
                dst[3] = byte(o.alpha * (d.channels == 4 ? std::clamp(src[3], 0.0, 1.0) : 1.0));
            }
        }
    }
    return pixels;
}

template<class Draw>
void draw(const std::vector<FigureImagePlot>& plots, FigureImageLayer layer, int width, int height, Draw emit) {
    std::vector<std::size_t> order;
    for (std::size_t i = 0; i < plots.size(); ++i) {
        const auto& p = plots[i];
        if (p.opts.layer != layer || !p.opts.visible || !p.opts.alpha) continue;
        if (p.opts.xo >= width || p.opts.yo >= height || p.opts.xo <= -p.data->cols || p.opts.yo <= -p.data->rows) continue;
        order.push_back(i);
    }
    std::stable_sort(order.begin(), order.end(), [&](auto a, auto b) {
        return plots[a].opts.zorder < plots[b].opts.zorder;
    });
    for (const auto i : order) {
        // Clip before allocating a texture; even a one-row source can exceed GL limits.
        const auto& p = plots[i];
        const int x = std::max(0, p.opts.xo), y = std::max(0, p.opts.yo);
        const int left = x - p.opts.xo, bottom = y - p.opts.yo;
        const int w = std::min(width - x, p.data->cols - left);
        const int h = std::min(height - y, p.data->rows - bottom);
        emit(x, height - h - y, w, h, raster(p, left, bottom, w, h));
    }
}

} // namespace sextant::figure_image
