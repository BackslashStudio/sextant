#pragma once
#include "plot_objects.h"
#include <sextant/style.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <type_traits>
#include <utility>
#include <vector>

namespace sextant {

// An arrow cap's length over its width: an equilateral head, sqrt(3)/2.
inline constexpr double kArrowLengthRatio = 0.8660254037844386;

// One whisker and its caps as line segments, shared by the raster path, the
// SVG writer and plane sheets.
//
// Works in any 2D frame aligned with the data axes (pixels, or a plane's
// (u, v)). `vertical` picks the whisker's axis; (cx, cy) is the point;
// `lo_end`/`hi_end` are the end coordinates (equal to the point's = nothing on
// that side). `unit_along`/`unit_across` are frame units per pixel, since
// `capsize` is in pixels.
//
// `seg(x0, y0, x1, y1)` receives the stem, then each present cap: a flat
// crossbar `capsize` long, or a chevron `capsize` wide and kArrowLengthRatio x
// `capsize` long, shrunk if the stem is shorter.
template <class Seg>
void whisker_segments(double cx, double cy, double lo_end, double hi_end,
                      bool vertical, double unit_along, double unit_across,
                      float capsize, CapStyle style, Seg&& seg)
{
    const double c      = vertical ? cy : cx;
    const double across = vertical ? cx : cy;
    auto emit = [&](double a0, double b0, double a1, double b1) {   // (along, across)
        if (vertical) seg(b0, a0, b1, a1);
        else          seg(a0, b0, a1, b1);
    };
    if (lo_end == c && hi_end == c) return;
    emit(lo_end, across, hi_end, across);

    if (!(capsize > 0.0f)) return;
    const double half = 0.5 * capsize * unit_across;
    auto cap = [&](double end) {
        if (end == c) return;
        if (style == CapStyle::Flat) {
            emit(end, across - half, end, across + half);
            return;
        }
        const double len   = kArrowLengthRatio * capsize * std::fabs(unit_along);
        const double avail = std::fabs(end - c);
        const double k     = len > avail ? avail / len : 1.0;
        const double base  = end - (end > c ? 1.0 : -1.0) * len * k;
        emit(base, across - half * k, end, across);
        emit(base, across + half * k, end, across);
    };
    cap(lo_end);
    cap(hi_end);
}

// Project each end separately: offsets can become asymmetric in pixels
// (GL and SVG) or plane scale space. `ux` and `uy` are frame units per pixel.
// Draw cross strokes independently and last so medians stay visible even
// with coincident quartiles or overlapping boxes.
template <class T, class ProjectX, class ProjectY, class Seg, class Box, class Cross>
void error_bar_shapes(const CowVec<double>& xs, const CowVec<double>& ys,
                      const ErrorBarStore& err, const ErrorBarOptions& style,
                      ProjectX project_x, ProjectY project_y, T ux, T uy, Seg seg, Box box, Cross cross)
{
    // Float frames are pixels. Keep distant ends (even signed infinities)
    // beyond the viewport, not on its edge where a cap or outline would show.
    // Bound both signs before taking rectangle differences or stroke lengths.
    // Plane sheets use doubles in scale space, not pixels.
    auto bounded = [](T v) {
        if constexpr (std::is_same_v<T, float>) {
            constexpr float guard = 0x1p22f; // still subpixel precision
            return std::clamp(v, -guard, guard);
        } else {
            return v;
        }
    };
    auto px = [&](double x) { return bounded(project_x(x)); };
    auto py = [&](double y) { return bounded(project_y(y)); };
    const bool has_box = err.has_x_box() || err.has_y_box();
    const bool split = has_box && style.whisker_from_box;
    const bool vertical = err.has_y_cap() || (!err.has_x_cap() && err.has_y_box());
    const T half = T{0.5} * std::max(style.boxwidth, 0.0f);
    const std::size_t n = std::min(xs.size(), ys.size());
    std::vector<std::array<T, 4>> lines;
    for (std::size_t i = 0; i < n; ++i) {
        const double x = xs[i], y = ys[i];
        if (!std::isfinite(x) || !std::isfinite(y)) continue;
        const T cx = px(x), cy = py(y);
        if (!std::isfinite(cx) || !std::isfinite(cy)) continue;

        T x0 = cx - half * ux, x1 = cx + half * ux;
        T y0 = cy - half * uy, y1 = cy + half * uy;
        if (err.has_x_box()) {
            const ErrOffsets e = err.x_box(i);
            x0 = px(x - e.lo);
            x1 = px(x + e.hi);
            if (x0 > x1) std::swap(x0, x1);
        }
        if (err.has_y_box()) {
            const ErrOffsets e = err.y_box(i);
            y0 = py(y - e.lo);
            y1 = py(y + e.hi);
            if (y0 > y1) std::swap(y0, y1);
        }

        auto whisker = [&](bool along_y, T lo, T hi) {
            const T along = along_y ? uy : ux, across = along_y ? ux : uy;
            if (!split) {
                whisker_segments(cx, cy, lo, hi, along_y, along, across, style.capsize, style.capstyle, seg);
                return;
            }
            // Use the projected interval, not the data direction: either axis
            // may be reversed. Starting a new stem at the edge also limits an
            // arrowhead to the length outside the box.
            const T a = along_y ? y0 : x0, b = along_y ? y1 : x1;
            // An end on an edge that is a pixel width away can round past it; an
            // edge from data goes through the end's own projection.
            const bool from_data = along_y ? err.has_y_box() : err.has_x_box();
            const T slack = from_data ? T{0} : std::fabs(along) * T(1e-3);
            for (T end : {lo, hi}) {
                if (end >= a - slack && end <= b + slack) continue;
                const T edge = end < a ? a : b;
                whisker_segments(along_y ? cx : edge, along_y ? edge : cy, edge, end,
                                 along_y, along, across, style.capsize, style.capstyle, seg);
            }
        };
        if (style.linewidth > 0.0f) {
            if (err.has_y_cap()) {
                const ErrOffsets e = err.y_cap(i);
                whisker(true, py(y - e.lo), py(y + e.hi));
            }
            if (err.has_x_cap()) {
                const ErrOffsets e = err.x_cap(i);
                whisker(false, px(x - e.lo), px(x + e.hi));
            }
            if (has_box && x0 != x1 && y0 != y1) box(x0, y0, x1, y1);
        }
        if (has_box && style.box_line > 0.0f) {
            if (vertical && x0 != x1) lines.push_back({x0, cy, x1, cy});
            if (!vertical && y0 != y1) lines.push_back({cx, y0, cx, y1});
        }
    }
    for (const auto& [ax, ay, bx, by] : lines) cross(ax, ay, bx, by);
}

} // namespace sextant
