#pragma once
#include "sextant/style.h"
#include "sextant/axes3d.h"
#include "sextant/axes.h"
#include "sextant/object_id.h"
#include "axis_scale.h"
#include "axis_fraction.h"
#include "color_norm.h"
#include "cow_vec.h"
#include "tick_style.h"
#include "tick.h"
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace sextant {

// Names a plot object's per-kind vector; objects are addressed as (kind, index).
// The first five are 2D (also held by planes); then the native 3D kinds,
// always addressed at the axes (plane -1). Text is held by both 2D and 3D
// axes (never by a plane); AxLine and AxSpan by 2D axes only (a plane's sheet
// holds none); Fill, Quiver, Poly, Circle, Wedge, HeatmapTri and Contour by 2D
// axes and planes; Quiver3D by 3D axes; Pie by 2D axes only (a plane's sheet
// holds none). Append new kinds to keep values stable.
enum class PlotKind { Line, Scatter, Bar, Heatmap, ScatterZ, Bar3D, Surface, Scatter3D, Line3D,
                      SurfaceTri, Text, AxLine, AxSpan, Fill, Quiver, Poly, Circle, Wedge, HeatmapTri,
                      Contour, Quiver3D, Pie, Stack, BarStack, Isosurface, IsosurfaceTet, Volume };

// A plot object's (or a plane's) identity, the public ObjectId
// (sextant/object_id.h): kept by set_*_data(), unchanged by
// removing or reordering its siblings, never reused in a process. Edits carry
// it beside their index (figure_edits.h), so an edit follows its object rather
// than its position. 0 = none: objects of hand-built snapshots, and edits made
// without a drawn snapshot, which are addressed by index alone.

// What an edit carries when the snapshot it was made over had nothing at its
// index: it matches no object, so the edit drops.
inline constexpr ObjectId kNoObject = ~ObjectId{0};

inline ObjectId next_object_id() {
    static std::atomic<ObjectId> counter{0};
    return counter.fetch_add(1, std::memory_order_relaxed) + 1;
}

// Bulk data below is CowVec so snapshot copies share buffers (see cow_vec.h).
// Every plot object carries a `data_stamp`, as TitleStamps does for titles:
// plotting it and each set_*_data() take a fresh next_snapshot_generation(), so
// a Data-panel op recorded over an older copy is dropped rather than replayed
// onto the caller's newer data.

// Resolved error-bar distances at one point, each >= 0; 0 = nothing that side.
struct ErrOffsets {
    double lo = 0.0, hi = 0.0;
    bool any() const { return lo > 0.0 || hi > 0.0; }
};

// The caller's ErrorBar, stored as given. The accessors resolve it: one end
// given reads as symmetric, negatives as magnitudes, non-finite as 0.
struct ErrorBarStore {
    CowVec<double> x_cap_lo, x_cap_hi, x_box_lo, x_box_hi;
    CowVec<double> y_cap_lo, y_cap_hi, y_box_lo, y_box_hi;

    bool has_x_cap() const { return !x_cap_lo.empty() || !x_cap_hi.empty(); }
    bool has_y_cap() const { return !y_cap_lo.empty() || !y_cap_hi.empty(); }
    bool has_x_box() const { return !x_box_lo.empty() || !x_box_hi.empty(); }
    bool has_y_box() const { return !y_box_lo.empty() || !y_box_hi.empty(); }
    bool empty() const {
        return !has_x_cap() && !has_y_cap() && !has_x_box() && !has_y_box();
    }

    ErrOffsets x_cap(std::size_t i) const { return pair(x_cap_lo, x_cap_hi, i); }
    ErrOffsets y_cap(std::size_t i) const { return pair(y_cap_lo, y_cap_hi, i); }
    ErrOffsets x_box(std::size_t i) const { return pair(x_box_lo, x_box_hi, i); }
    ErrOffsets y_box(std::size_t i) const { return pair(y_box_lo, y_box_hi, i); }

private:
    static ErrOffsets pair(const CowVec<double>& lo, const CowVec<double>& hi,
                           std::size_t i) {
        return { mag(lo.empty() ? hi : lo, i), mag(hi.empty() ? lo : hi, i) };
    }
    static double mag(const CowVec<double>& v, std::size_t i) {
        return i < v.size() && std::isfinite(v[i]) ? std::fabs(v[i]) : 0.0;
    }
};

// The caller's ErrorBar3D, stored as given and resolved like ErrorBarStore.
// Indexed by axis (0 = x, 1 = y, 2 = z).
struct ErrorBar3DStore {
    CowVec<double> cap_lo[3], cap_hi[3], box_lo[3], box_hi[3];

    bool has_cap(int a) const { return !cap_lo[a].empty() || !cap_hi[a].empty(); }
    bool has_box(int a) const { return !box_lo[a].empty() || !box_hi[a].empty(); }
    bool any_box() const { return has_box(0) || has_box(1) || has_box(2); }
    bool empty() const {
        for (int a = 0; a < 3; ++a)
            if (has_cap(a) || has_box(a)) return false;
        return true;
    }

    ErrOffsets cap(int a, std::size_t i) const { return pair(cap_lo[a], cap_hi[a], i); }
    ErrOffsets box(int a, std::size_t i) const { return pair(box_lo[a], box_hi[a], i); }

private:
    static ErrOffsets pair(const CowVec<double>& lo, const CowVec<double>& hi,
                           std::size_t i) {
        return { mag(lo.empty() ? hi : lo, i), mag(hi.empty() ? lo : hi, i) };
    }
    static double mag(const CowVec<double>& v, std::size_t i) {
        return i < v.size() && std::isfinite(v[i]) ? std::fabs(v[i]) : 0.0;
    }
};

// Every plot object below with a `color` option holds it set, so drawing and the
// panels dereference it: a plotting call fills it from the color cycle, and an
// object built here (tests, internal copies) starts with the old fixed default.
struct LinePlot {
    CowVec<double> x, y;
    ErrorBarStore   err;
    LineOptions    opts{.color = Color::Blue};
    unsigned long long data_stamp = 0;
    ObjectId id = 0;

    std::size_t count() const { return x.size(); }

    // Drawn segments: `loop` adds a closing one; fewer than two points = none.
    std::size_t segment_count() const {
        if (count() < 2) return 0;
        return opts.loop ? count() : count() - 1;
    }

    // The point indices segment `s` joins; the closing segment wraps to 0.
    void segment_ends(std::size_t s, std::size_t& a, std::size_t& b) const {
        a = s;
        b = (s + 1 == count()) ? 0 : s + 1;
    }

    // set_<kind>_visible()'s next_snapshot_generation(), 0 = never called; a
    // panel style edit made over an older one keeps `opts.visible` (see
    // assign_plot_opts()). Last, so the plotting calls' positional braces
    // leave it 0.
    unsigned long long visible_stamp = 0;
    unsigned long long zorder_stamp = 0;
    // A program replacement (including a style import) drops older edits.
    // refresh_stamp changes what the panel must re-read, but never makes
    // a pending panel edit lose (data changes, window imports, undo/redo).
    unsigned long long opts_stamp = 0, refresh_stamp = 0;
};

struct ScatterPlot {
    CowVec<double> x, y;
    ErrorBarStore   err;
    ScatterOptions opts{.color = Color::Blue};
    unsigned long long data_stamp = 0;
    ObjectId id = 0;
    // Per-point diameters (ScatterOptions::sizes, taken at the call); empty =
    // opts.size for all. See marker_size_at().
    CowVec<double> sizes;

    unsigned long long visible_stamp = 0;
    unsigned long long zorder_stamp = 0;
    unsigned long long opts_stamp = 0, refresh_stamp = 0;
};

// A missing centre must not spoil the width of every other bar.
inline double resolved_bar_width(std::span<const double> centers, double fraction) {
    std::optional<double> first;
    for (double x: centers) {
        if (!std::isfinite(x)) continue;
        if (first) {
            const double spacing = std::abs(x - *first);
            if (std::isfinite(spacing)) return spacing * fraction;
            // Opposite finite centres can still have a representable width.
            return std::abs(x * 0.5 - *first * 0.5) * (2.0 * fraction);
        }
        first = x;
    }
    return fraction;
}

// bar_width is in data units, already resolved (spacing x width fraction for
// bar(), bin width x fraction for hist()).
struct BarPlot {
    CowVec<double> centers;
    CowVec<double> heights;
    double         bar_width = 1.0;
    ErrorBarStore   err;
    BarOptions     opts{.color = Color::Blue};
    unsigned long long data_stamp = 0;
    ObjectId id = 0;
    // Each bar's base (BarOptions::bottom, taken at the call and spread to one
    // per bar); empty = 0 for all. See base_at().
    CowVec<double> bottom;
    CowVec<double> widths;
    CowVec<Color> colors;
    // Panel data changes invalidate GPU geometry without expiring undo's data_stamp.
    unsigned long long edit_stamp = 0;

    // The column is keyed by its data/edit stamps. Ignore the unused scalar
    // in that case (even a NaN from the spacing must not force uploads).
    double width_key() const { return widths.empty() ? bar_width : 0.0; }
    double width_at(std::size_t i) const { return widths.empty() ? bar_width : widths[i]; }
    const Color& color_at(std::size_t i) const { return colors.empty() ? *opts.color : colors[i]; }
    bool horizontal() const { return opts.orientation == Orientation::Horizontal; }
    double base_at(std::size_t i) const { return i < bottom.size() ? bottom[i] : 0.0; }
    double tip_at(std::size_t i) const { return base_at(i) + heights[i]; }
    bool gap_at(std::size_t i) const {
        // A finite tip requires a finite base and height, and a representable sum.
        return !std::isfinite(centers[i]) || !std::isfinite(width_at(i)) || !std::isfinite(tip_at(i));
    }

    unsigned long long visible_stamp = 0;
    unsigned long long zorder_stamp = 0;
    unsigned long long opts_stamp = 0, refresh_stamp = 0;
};

// The bars' tips (base + height), as a column: `heights` itself without bases.
inline CowVec<double> bar_tips(const BarPlot& p) {
    if (p.bottom.empty()) return p.heights;
    std::vector<double> t(p.heights.size());
    for (std::size_t i = 0; i < t.size(); ++i) t[i] = p.tip_at(i);
    return t;
}

// Two columns of point coordinates (shared, not copied).
struct XYColumns {
    CowVec<double> x, y;
};

// Where a bar's error bars hang and its hover point sits: its tip, at (center,
// tip) standing or (tip, center) lying.
inline XYColumns bar_anchors(const BarPlot& p) {
    CowVec<double> centers = p.centers, tips = bar_tips(p);
    // Error limits grow independently on each axis. Mask both coordinates
    // of a gap, sharing the original columns until there is one.
    for (std::size_t i = 0; i < p.centers.size(); ++i)
        if (p.gap_at(i)) centers.mut()[i] = tips.mut()[i] = std::numeric_limits<double>::quiet_NaN();
    if (p.horizontal()) return {std::move(tips), std::move(centers)};
    return {std::move(centers), std::move(tips)};
}

// A bar's outline color: `edgecolor` faded by `alpha`.
inline Color bar_edge(const BarPlot& p) {
    Color c = p.opts.edgecolor;
    c.a *= std::clamp(p.opts.alpha, 0.0f, 1.0f);
    return c;
}

// X slowest. rows and cols describe the raster (ny and nx), not the stride. The
// grid spans xrange x yrange uniformly (ranges are outer edges), or, for a
// heatmap_rec(), runs through x_edges / y_edges; use the accessors below for
// cell positions. Rows count from yrange.lo; the origin flip is applied where
// data is read (a mesh is always "lower").
struct HeatmapPlot {
    CowVec<float>  data;
    int            rows = 0, cols = 0;
    Range          xrange{ 0.0, 1.0 }, yrange{ 0.0, 1.0 };
    HeatmapOptions opts;
    unsigned long long data_stamp = 0;
    ObjectId id = 0;

    std::size_t index(int x, int y) const {
        return static_cast<std::size_t>(x) * rows + y;
    }

    // An even grid's cell size; a mesh's average.
    double cell_w() const { return cell_size(xrange, cols); }
    double cell_h() const { return cell_size(yrange, rows); }

    // Cell index (fractional; a centre is j + 0.5) -> data space. A mesh is
    // linear within each cell.
    double x_at(double col) const {
        return x_edges.empty() ? grid_at(xrange, cols, col) : edge_at(x_edges, col);
    }
    double y_at(double row) const {
        return y_edges.empty() ? grid_at(yrange, rows, row) : edge_at(y_edges, row);
    }

    // Edge k exactly (0..cols, 0..rows): the mesh's own, or the range's ends.
    double x_edge(int k) const {
        if (!x_edges.empty()) return x_edges[static_cast<std::size_t>(k)];
        return k == cols ? xrange.hi : x_at(k);
    }
    double y_edge(int k) const {
        if (!y_edges.empty()) return y_edges[static_cast<std::size_t>(k)];
        return k == rows ? yrange.hi : y_at(k);
    }

    // Data space -> fractional cell index. A degenerate range returns 0.
    double col_at(double x) const {
        if (!x_edges.empty()) return index_at(x_edges, x);
        return xrange.hi != xrange.lo ? axis_fraction(x, xrange.lo, xrange.hi) * cols : 0.0;
    }
    double row_at(double y) const {
        if (!y_edges.empty()) return index_at(y_edges, y);
        return yrange.hi != yrange.lo ? axis_fraction(y, yrange.lo, yrange.hi) * rows : 0.0;
    }

    unsigned long long visible_stamp = 0;
    unsigned long long zorder_stamp = 0;
    unsigned long long opts_stamp = 0, refresh_stamp = 0;

    // 1: `data` is nx x ny values through opts.cmap. 3 or 4: an
    // imshow_rgb() image, nx x ny x channels colours in [0, 1]; the
    // colormap, colorbar and contours of opts are unused.
    int channels = 1;
    bool colormapped() const { return channels == 1; }

    // A heatmap_rec(): cols + 1 and rows + 1 edges, strictly monotone; empty
    // for an even grid. xrange / yrange are their first and last.
    CowVec<double> x_edges, y_edges;
    bool mesh() const { return !x_edges.empty(); }

private:
    static double cell_size(Range r, int count) {
        if (count <= 0) return 0.0;
        const double span = r.hi - r.lo;
        return std::isfinite(span) ? span / count : r.hi / count - r.lo / count;
    }
    static double grid_at(Range r, int count, double f) {
        if (count <= 0) return r.lo;
        const double span = r.hi - r.lo;
        return std::isfinite(span) ? r.lo + f * (span / count) : std::lerp(r.lo, r.hi, f / count);
    }
    // Cell f's edge position, extrapolating past either end.
    static double edge_at(const CowVec<double>& e, double f) {
        const std::size_t n = e.size() - 1;
        const double i = std::clamp(std::floor(f), 0.0, static_cast<double>(n - 1));
        const std::size_t k = static_cast<std::size_t>(i);
        return axis_value(e[k], e[k + 1], f - i);
    }
    // edge_at()'s inverse, for either direction of the edges.
    static double index_at(const CowVec<double>& e, double v) {
        const std::size_t n = e.size() - 1;
        const auto it = e[n] > e[0] ? std::upper_bound(e.begin(), e.end(), v)
                                    : std::upper_bound(e.begin(), e.end(), v, std::greater<double>());
        const std::size_t k = std::min<std::size_t>(
            static_cast<std::size_t>(std::max<std::ptrdiff_t>(it - e.begin() - 1, 0)), n - 1);
        return static_cast<double>(k) + axis_fraction(v, e[k], e[k + 1]);
    }
};

// Continuous-color scatter: z is mapped through opts.cmap/vmin/vmax.
struct ScatterZPlot {
    CowVec<double>  x, y, z;
    ErrorBarStore    err;
    ScatterZOptions opts;
    unsigned long long data_stamp = 0;
    ObjectId id = 0;
    CowVec<double>  sizes;   // as ScatterPlot::sizes

    unsigned long long visible_stamp = 0;
    unsigned long long zorder_stamp = 0;
    unsigned long long opts_stamp = 0, refresh_stamp = 0;
};

// True when scatter_z point i has no colour under its norm (z <= 0 under
// log, outside the boundaries): hidden as a point with no size is. A
// scatter3d's z is a coordinate; its colour mask is ValueColoring's.
template <class P>
bool marker_norm_masked(const P& p, std::size_t i) {
    if constexpr (requires { p.z; p.opts.norm; } && !requires { p.colors; }) {
        const ColorNorm::Kind kind = norm_in_force(p.opts.norm, p.opts.vmin, p.opts.vmax);
        return kind != ColorNorm::Kind::Linear && i < p.z.size() && norm_masks(kind, p.opts.norm, p.z[i]);
    } else {
        return false;
    }
}

// A marker's pixel diameter: its own from `sizes` when the series has them,
// else the series' `size`. A per-point size that is NaN or <= 0 hides that
// point (not drawn, not hovered): 0 is returned, which the GPU draws as nothing.
// So does a scatter_z point its norm leaves without a colour.
template <class P>
float marker_size_at(const P& p, std::size_t i) {
    if (marker_norm_masked(p, i)) return 0.0f;
    if (p.sizes.empty()) return p.opts.size;
    const float s = i < p.sizes.size() ? static_cast<float>(p.sizes[i]) : 0.0f;
    return s > 0.0f ? s : 0.0f;
}

// True when point i is hidden by its own size (see marker_size_at()) or its
// norm. A series without `sizes` hides nothing by size, whatever its `size`.
template <class P>
bool marker_hidden(const P& p, std::size_t i) {
    return (!p.sizes.empty() && !(i < p.sizes.size() && static_cast<float>(p.sizes[i]) > 0.0f))
           || marker_norm_masked(p, i);
}

// A line with markers (LineOptions::marker) draws them as this scatter: the
// line's points (shared, not copied), its color and alpha, filled, no outline,
// out of the legend. Every scatter path skips a point with a non-finite
// coordinate, so a line's gaps get no marker.
inline bool has_line_markers(const LinePlot& p) {
    return p.opts.marker != MarkerStyle::None && p.opts.markersize > 0.0f;
}

inline ScatterPlot line_markers(const LinePlot& p) {
    ScatterPlot s;
    s.x = p.x;
    s.y = p.y;
    s.opts.color = p.opts.color;
    s.opts.alpha = p.opts.alpha;
    s.opts.marker = p.opts.marker;
    s.opts.size = p.opts.markersize;
    s.opts.show_legend = false;
    s.opts.zorder = p.opts.zorder;
    s.data_stamp = p.data_stamp;
    s.id = p.id;
    return s;
}

// Box axis index (into x, y, z) of each grid direction, for every consumer to
// agree on.
struct Axis3Map { int u = 0, v = 1, h = 2; };

inline Axis3Map axis_map(PlaneOrientation o) {
    switch (o) {
        case PlaneOrientation::YZ: return { 1, 2, 0 };
        case PlaneOrientation::ZX: return { 2, 0, 1 };
        case PlaneOrientation::XY: break;
    }
    return { 0, 1, 2 };
}

// Bars on a u x v grid; bar (i, j) is heights[i * v.size() + j]. u_width/v_width
// are resolved data-space footprints. `bottoms` is empty or indexed like
// `heights`.
struct Bar3DPlot {
    CowVec<double> u, v;
    CowVec<double> heights;
    CowVec<double> bottoms;
    double         u_width = 1.0, v_width = 1.0;
    PlaneOrientation orient = PlaneOrientation::XY;
    Bar3DOptions   opts{.color = Color::Blue};
    unsigned long long data_stamp = 0;
    ObjectId id = 0;

    std::size_t count() const { return u.size() * v.size(); }
    std::size_t index_of(std::size_t i, std::size_t j) const { return i * v.size() + j; }

    double height_at(std::size_t k) const { return k < heights.size() ? heights[k] : 0.0; }
    double bottom_at(std::size_t k) const {
        return k < bottoms.size() ? bottoms[k] : opts.bottom;
    }

    // Extent along the standing axis, low end first (negative heights hang down).
    double h_lo(std::size_t k) const { return std::min(bottom_at(k), bottom_at(k) + height_at(k)); }
    double h_hi(std::size_t k) const { return std::max(bottom_at(k), bottom_at(k) + height_at(k)); }

    unsigned long long visible_stamp = 0;
    unsigned long long zorder_stamp = 0;
    unsigned long long opts_stamp = 0, refresh_stamp = 0;
};

// A surface over a u x v grid, laid out like Bar3DPlot. Draws the
// (|u|-1) x (|v|-1) cells between samples; cell (i, j) spans samples (i, j)
// to (i+1, j+1).
struct SurfacePlot {
    CowVec<double> u, v;
    CowVec<double> heights;
    PlaneOrientation orient = PlaneOrientation::XY;
    SurfaceOptions opts{.color = Color::Blue};
    unsigned long long data_stamp = 0;
    ObjectId id = 0;

    std::size_t count() const { return u.size() * v.size(); }
    std::size_t index_of(std::size_t i, std::size_t j) const { return i * v.size() + j; }
    double height_at(std::size_t k) const { return k < heights.size() ? heights[k] : 0.0; }

    std::size_t cell_rows() const { return u.size() > 1 ? u.size() - 1 : 0; }
    std::size_t cell_cols() const { return v.size() > 1 ? v.size() - 1 : 0; }
    std::size_t cell_count() const { return cell_rows() * cell_cols(); }

    unsigned long long visible_stamp = 0;
    unsigned long long zorder_stamp = 0;
    unsigned long long opts_stamp = 0, refresh_stamp = 0;
};

// A 3D colormapped kind's colormap range under options `o` (the panel passes
// its own copy): o.vmin/vmax when they differ, else the first `n` of `v`'s own
// range (under a log norm, from the smallest above 0); 0..1 when there is none.
template <class O, class V>
bool value_range_3d(const O& o, const V& v, std::size_t n, double& vmin, double& vmax) {
    if (o.vmin != o.vmax) {
        vmin = o.vmin;
        vmax = o.vmax;
        return true;
    }
    const bool log = o.norm.kind == ColorNorm::Kind::Log;
    double lo =  std::numeric_limits<double>::max();
    double hi = -std::numeric_limits<double>::max();
    for (std::size_t k = 0; k < n && k < v.size(); ++k) {
        if constexpr (std::is_same_v<O, IsosurfaceOptions> || std::is_same_v<O, VolumeOptions>) {
            if (!std::isfinite(v[k])) continue;
        }
        if (log && !(v[k] > 0.0)) continue;
        lo = std::min(lo, v[k]);
        hi = std::max(hi, v[k]);
    }
    const bool found = lo <= hi;
    vmin = found ? lo : 0.0;
    vmax = found ? hi : 1.0;
    return found;
}

// How a 3D colormapped kind colours a value: its resolved range and the norm in
// force (linear for a flat plot, so nothing is masked). Holds a pointer to the
// norm, which must outlive it.
struct ValueColoring {
    double vmin = 0.0, vmax = 1.0;
    ColorNorm::Kind kind = ColorNorm::Kind::Linear;
    const ColorNorm* norm = nullptr; // set when kind != Linear

    ValueColoring() = default;
    // Linear over vmin..vmax.
    ValueColoring(double lo, double hi) : vmin(lo), vmax(hi) {}
    ValueColoring(double lo, double hi, const ColorNorm& n)
        : vmin(lo), vmax(hi), kind(norm_in_force(n, lo, hi)), norm(&n) {}

    // The colormap position, not yet clamped or wrapped; NaN when the value has
    // no colour. Linear keeps the kinds' own arithmetic (vmin == vmax: 0).
    double t(double v) const {
        if (kind != ColorNorm::Kind::Linear) return norm_t(kind, *norm, vmin, vmax, v);
        const double span = vmax - vmin;
        return span != 0.0 ? (v - vmin) / span : 0.0;
    }
    // True when the norm leaves `v` without a colour (not NaN alone).
    bool masks(double v) const {
        return kind != ColorNorm::Kind::Linear && norm_masks(kind, *norm, v);
    }
};

// Colormap range for a surface: opts.vmin/vmax, or the data range when equal.
// Shared by the raster path, SVG path and colorbar.
inline void surface_value_range(const SurfacePlot& s, const SurfaceOptions& o, double& vmin, double& vmax) {
    value_range_3d(o, s.heights, s.count(), vmin, vmax);
}
inline void surface_value_range(const SurfacePlot& s, double& vmin, double& vmax) {
    surface_value_range(s, s.opts, vmin, vmax);
}
inline ValueColoring surface_coloring(const SurfacePlot& s) {
    double lo = 0.0, hi = 1.0;
    surface_value_range(s, lo, hi);
    return s.opts.colormap ? ValueColoring(lo, hi, s.opts.norm) : ValueColoring(lo, hi);
}

// Snapshots of the same field can render simultaneously, including a
// vector export without a GL context. Share only immutable data-space meshes.
struct IsosurfaceMesh;
inline unsigned long long next_snapshot_generation();
struct IsosurfaceMeshes {
    // A panel cell edit changes the field seen by the GPU, but must not
    // supersede other journal entries as a program data setter would.
    const unsigned long long field_stamp = next_snapshot_generation();
    std::mutex mutex;
    std::size_t extractions = 0; // across all renderers and vector exports of this field
    std::map<double, std::weak_ptr<const IsosurfaceMesh>> levels;
    struct Range {
        std::once_flag init;
        double lo = 0, hi = 1;
        bool found = false;
    } linear, positive;
};

// A level edit leaves the field and the other levels' meshes reusable.
struct IsosurfacePlot {
    CowVec<double> x, y, z, values, levels;
    IsosurfaceOptions opts{.color = Color::Blue};
    std::shared_ptr<IsosurfaceMeshes> meshes = std::make_shared<IsosurfaceMeshes>();
    unsigned long long data_stamp = 0, levels_stamp = 0;
    // Either setter supersedes a pending slider edit; only a field change invalidates meshes.
    unsigned long long levels_revision() const { return std::max(data_stamp, levels_stamp); }
    ObjectId id = 0;
    unsigned long long visible_stamp = 0;
    unsigned long long zorder_stamp = 0;
    unsigned long long opts_stamp = 0, refresh_stamp = 0;
};

struct IsosurfaceTetPlot : IsosurfacePlot {
    CowVec<std::uint32_t> tets;
};

// Keep the concrete field type for extraction and the per-kind index for picks.
template <class F>
void for_each_isosurface(const std::vector<IsosurfacePlot>& grids,
                         const std::vector<IsosurfaceTetPlot>& tets, F&& visit) {
    for (std::size_t i = 0; i < grids.size(); ++i) visit(grids[i], i, PlotKind::Isosurface);
    for (std::size_t i = 0; i < tets.size(); ++i) visit(tets[i], i, PlotKind::IsosurfaceTet);
}

// Scanning a volume on every orbit or slider frame would defeat the mesh cache.
inline const IsosurfaceMeshes::Range& isosurface_field_range(const IsosurfacePlot& s, bool positive = false) {
    auto& range = positive ? s.meshes->positive : s.meshes->linear;
    std::call_once(range.init, [&] {
        IsosurfaceOptions o;
        if (positive) o.norm = ColorNorm::log();
        range.found = value_range_3d(o, s.values, s.values.size(), range.lo, range.hi);
    });
    return range;
}

inline ValueColoring isosurface_coloring(const IsosurfacePlot& s, const IsosurfaceOptions& o) {
    if (!o.colormap) return {};
    if (o.vmin != o.vmax) return {o.vmin, o.vmax, o.norm};
    const auto& range = isosurface_field_range(s, o.norm.kind == ColorNorm::Kind::Log);
    return {range.lo, range.hi, o.norm};
}
inline ValueColoring isosurface_coloring(const IsosurfacePlot& s) {
    return isosurface_coloring(s, s.opts);
}

// What is worked out once per field, shared by the snapshots of a volume.
struct VolumeHistogram;
struct VolumeField {
    const unsigned long long stamp = next_snapshot_generation();
    std::atomic_flag size_warned{};
    struct Range {
        double lo = 0, hi = 1;
        bool found = false;
    } linear, positive;
    std::once_flag histogram_init;
    std::shared_ptr<const VolumeHistogram> histogram;

    // A panel edit can turn off explicit limits or change norm on the window
    // thread. Collect both ranges together on the caller's thread instead.
    explicit VolumeField(std::span<const double> values) {
        auto add = [](Range& r, double v) {
            if (!r.found) r = {v, v, true};
            else {
                r.lo = std::min(r.lo, v);
                r.hi = std::max(r.hi, v);
            }
        };
        for (double v : values) {
            if (!std::isfinite(v)) continue;
            add(linear, v);
            if (v > 0) add(positive, v);
        }
    }
};

// Shared by an axes' volumes across snapshots, renderers and raster groups.
struct VolumeWarnings {
    std::mutex mutex;
    std::set<int> batched;

    bool first_batch(int zorder) {
        std::lock_guard lock(mutex);
        return batched.insert(zorder).second;
    }
};

struct VolumePlot {
    std::shared_ptr<VolumeWarnings> warnings;
    CowVec<double> x, y, z, values;
    VolumeOptions opts;
    std::shared_ptr<VolumeField> field;
    unsigned long long data_stamp = 0;
    ObjectId id = 0;
    unsigned long long visible_stamp = 0;
    unsigned long long zorder_stamp = 0;
    unsigned long long opts_stamp = 0, refresh_stamp = 0;
};

// The field's own finite range; under a log norm, of its values above 0.
inline const VolumeField::Range& volume_field_range(const VolumePlot& s, bool positive = false) {
    return positive ? s.field->positive : s.field->linear;
}

inline ValueColoring volume_coloring(const VolumePlot& s, const VolumeOptions& o) {
    if (o.vmin != o.vmax) return {o.vmin, o.vmax, o.norm};
    const auto& range = volume_field_range(s, o.norm.kind == ColorNorm::Kind::Log);
    return {range.lo, range.hi, o.norm};
}
inline ValueColoring volume_coloring(const VolumePlot& s) { return volume_coloring(s, s.opts); }

// A sheet on a triangulated mesh: vertices plus `tri` (three indices per
// triangle, row-major). Delaunay output from ingest is stored here too. Indices
// are never uploaded (the mesh is expanded per face). `colors` is per vertex
// and empty for a flat mesh.
struct SurfaceTriPlot {
    CowVec<double> x, y, z;
    CowVec<std::uint32_t> tri;
    CowVec<double> colors;
    SurfaceTriOptions opts{.color = Color::Blue};
    unsigned long long data_stamp = 0;
    ObjectId id = 0;

    std::size_t count() const { return x.size(); }               // vertices
    std::size_t face_count() const { return tri.size() / 3; }
    bool colormapped() const { return !colors.empty(); }
    double color_at(std::size_t i) const { return i < colors.size() ? colors[i] : 0.0; }

    // The vertex indices of face `f`; all consumers use this. Out-of-range
    // indices read as 0 (guard for hand-built snapshots).
    void face_verts(std::size_t f, std::size_t& a, std::size_t& b,
                    std::size_t& c) const {
        const std::size_t k = f * 3;
        const std::size_t n = count();
        auto at = [&](std::size_t i) -> std::size_t {
            if (i >= tri.size()) return 0;
            const std::size_t v = tri[i];
            return v < n ? v : 0;
        };
        a = at(k); b = at(k + 1); c = at(k + 2);
    }

    // Data-space position of vertex `i`.
    Vec3 vertex(std::size_t i) const {
        return { i < x.size() ? x[i] : 0.0,
                 i < y.size() ? y[i] : 0.0,
                 i < z.size() ? z[i] : 0.0 };
    }

    unsigned long long visible_stamp = 0;
    unsigned long long zorder_stamp = 0;
    unsigned long long opts_stamp = 0, refresh_stamp = 0;
};

// Colormap range for a mesh's `colors`, as surface_value_range().
inline void surface_tri_value_range(const SurfaceTriPlot& s, const SurfaceTriOptions& o, double& vmin,
                                    double& vmax) {
    value_range_3d(o, s.colors, s.colors.size(), vmin, vmax);
}
inline void surface_tri_value_range(const SurfaceTriPlot& s, double& vmin, double& vmax) {
    surface_tri_value_range(s, s.opts, vmin, vmax);
}
inline ValueColoring surface_tri_coloring(const SurfaceTriPlot& s) {
    double lo = 0.0, hi = 1.0;
    surface_tri_value_range(s, lo, hi);
    return s.colormapped() ? ValueColoring(lo, hi, s.opts.norm) : ValueColoring(lo, hi);
}

// Markers at points in the scene. `colors` is empty for a flat series.
struct Scatter3DPlot {
    CowVec<double> x, y, z;
    CowVec<double> colors;
    ErrorBar3DStore err;
    Scatter3DOptions opts{.color = Color::Blue};
    unsigned long long data_stamp = 0;
    ObjectId id = 0;
    CowVec<double> sizes;    // as ScatterPlot::sizes

    std::size_t count() const { return x.size(); }
    bool colormapped() const { return !colors.empty(); }
    double color_at(std::size_t i) const { return i < colors.size() ? colors[i] : 0.0; }

    unsigned long long visible_stamp = 0;
    unsigned long long zorder_stamp = 0;
    unsigned long long opts_stamp = 0, refresh_stamp = 0;
};

// Colormap range for a scatter3d's `colors`, as surface_value_range().
inline void scatter3d_value_range(const Scatter3DPlot& s, const Scatter3DOptions& o, double& vmin,
                                  double& vmax) {
    value_range_3d(o, s.colors, s.colors.size(), vmin, vmax);
}
inline void scatter3d_value_range(const Scatter3DPlot& s, double& vmin, double& vmax) {
    scatter3d_value_range(s, s.opts, vmin, vmax);
}
inline ValueColoring scatter3d_coloring(const Scatter3DPlot& s) {
    double lo = 0.0, hi = 1.0;
    scatter3d_value_range(s, lo, hi);
    return s.colormapped() ? ValueColoring(lo, hi, s.opts.norm) : ValueColoring(lo, hi);
}

// True when scatter3d point i has no colour under its norm (see
// ValueColoring::masks()): not drawn or hovered, as a point with no size.
inline bool scatter3d_masked(const Scatter3DPlot& s, const ValueColoring& c, std::size_t i) {
    return i < s.colors.size() && c.masks(s.colors[i]);
}

// A path through the scene: data like Scatter3DPlot, drawn as the segments
// between points. `colors` belongs to points; a segment ramps between its ends.
struct Line3DPlot {
    CowVec<double> x, y, z;
    CowVec<double> colors;
    ErrorBar3DStore err;
    Line3DOptions opts{.color = Color::Blue};
    unsigned long long data_stamp = 0;
    ObjectId id = 0;

    std::size_t count() const { return x.size(); }
    bool colormapped() const { return !colors.empty(); }
    double color_at(std::size_t i) const { return i < colors.size() ? colors[i] : 0.0; }

    // Drawn segments: `loop` adds a closing one; fewer than two points = none.
    std::size_t segment_count() const {
        if (count() < 2) return 0;
        return opts.loop ? count() : count() - 1;
    }

    // The point indices segment `s` joins; the closing segment wraps to 0.
    // All consumers use this.
    void segment_ends(std::size_t s, std::size_t& a, std::size_t& b) const {
        a = s;
        b = (s + 1 == count()) ? 0 : s + 1;
    }

    unsigned long long visible_stamp = 0;
    unsigned long long zorder_stamp = 0;
    unsigned long long opts_stamp = 0, refresh_stamp = 0;
};

// Colormap range for a line3d's `colors`, as surface_value_range().
inline void line3d_value_range(const Line3DPlot& l, const Line3DOptions& o, double& vmin, double& vmax) {
    value_range_3d(o, l.colors, l.colors.size(), vmin, vmax);
}
inline void line3d_value_range(const Line3DPlot& l, double& vmin, double& vmax) {
    line3d_value_range(l, l.opts, vmin, vmax);
}
inline ValueColoring line3d_coloring(const Line3DPlot& l) {
    double lo = 0.0, hi = 1.0;
    line3d_value_range(l, lo, hi);
    return l.colormapped() ? ValueColoring(lo, hi, l.opts.norm) : ValueColoring(lo, hi);
}

// True when segment `s`'s colours leave it undrawn: an end the norm gives no
// colour.
inline bool line3d_segment_masked(const Line3DPlot& l, const ValueColoring& c, std::size_t s) {
    std::size_t a = 0, b = 0;
    l.segment_ends(s, a, b);
    return c.masks(l.color_at(a)) || c.masks(l.color_at(b));
}

// True when vertex `i` draws nothing under the norm: no colour of its own, or
// (a path of two or more points) no drawn segment it ends. Never under a
// linear norm, so a lone point keeps its hover.
inline bool line3d_vertex_masked(const Line3DPlot& l, const ValueColoring& c, std::size_t i) {
    if (c.kind == ColorNorm::Kind::Linear) return false;
    if (c.masks(l.color_at(i))) return true;
    const std::size_t n = l.segment_count();
    if (n == 0) return false;
    // The segments ending at i: i itself, and the one before (wrapping on a loop).
    if (i < n && !line3d_segment_masked(l, c, i)) return false;
    if (i > 0) return line3d_segment_masked(l, c, i - 1);
    return !l.opts.loop || line3d_segment_masked(l, c, n - 1);
}

// Axes3D::quiver3d(): an arrow per point; quiver_geometry.h places them and
// renderer/quiver3d.h shapes them. `c` is empty for a flat field.
struct Quiver3DPlot {
    CowVec<double> x, y, z, u, v, w;
    CowVec<double> c;
    Quiver3DOptions opts{.color = Color::Blue, .amp = 1.0};
    unsigned long long data_stamp = 0;
    ObjectId id = 0;

    std::size_t count() const { return std::min({x.size(), y.size(), z.size(), u.size(), v.size(), w.size()}); }
    double amp() const { return opts.amp.value_or(1.0); }
    bool colormapped() const { return !c.empty(); }
    double color_at(std::size_t i) const { return i < c.size() ? c[i] : 0.0; }

    unsigned long long visible_stamp = 0;
    unsigned long long zorder_stamp = 0;
    unsigned long long opts_stamp = 0, refresh_stamp = 0;
};

// Colormap range for a quiver3d's `c` under options `o` (the panel passes its
// own copy): vmin/vmax when they differ, else the finite values' own range
// (under a log norm, from the smallest above 0).
inline void quiver3d_value_range(const Quiver3DPlot& q, const Quiver3DOptions& o, double& vmin, double& vmax) {
    if (o.vmin != o.vmax) {
        vmin = o.vmin;
        vmax = o.vmax;
        return;
    }
    const bool log = o.norm.kind == ColorNorm::Kind::Log;
    double lo =  std::numeric_limits<double>::max();
    double hi = -std::numeric_limits<double>::max();
    for (std::size_t i = 0; i < q.c.size(); ++i) {
        const double c = q.c[i];
        if (!std::isfinite(c) || (log && !(c > 0.0))) continue;
        lo = std::min(lo, c);
        hi = std::max(hi, c);
    }
    if (lo > hi) { lo = 0.0; hi = 1.0; }
    vmin = lo;
    vmax = hi;
}
inline void quiver3d_value_range(const Quiver3DPlot& q, double& vmin, double& vmax) {
    quiver3d_value_range(q, q.opts, vmin, vmax);
}

// A text's string and placement, the part a Data-panel op replaces.
//   2D:  (x, y) the text; with `arrow`, (px, py) the point it points at (data).
//   3D:  (x, y, z) the data point it is drawn at (x and y in Coords::Data), or
//        with x and y frame fractions a text2d() (z unused); with `arrow`,
//        (x, y, z) is the point and the text sits (dx, dy) pixels from it, y up.
struct TextContent {
    std::string text;
    Pos x, y;
    double z = 0.0;
    bool arrow = false;
    double px = 0.0, py = 0.0;
    double dx = 0.0, dy = 0.0;
};

// A text's appearance, the part a style edit replaces (ArrowOptions is read
// only with `arrow`).
struct TextStyle {
    TextOptions  text;
    ArrowOptions arrow;
};

template<class Data, class Options>
struct FigureObjectPlot {
    ObjectId id;
    Data data;
    Options opts;
    unsigned long long data_stamp = 0, order_import = 0;
    unsigned long long opts_stamp = 0, refresh_stamp = 0;
    unsigned long long visible_stamp = 0, zorder_stamp = 0;
};

using FigureTextPlot = FigureObjectPlot<FigureTextData, TextOptions>;
using FigureImagePlot = FigureObjectPlot<std::shared_ptr<const FigureImageData>, FigureImageOptions>;

struct TextPlot {
    TextContent content;
    TextStyle   opts;
    unsigned long long data_stamp = 0;
    ObjectId id = 0;

    unsigned long long visible_stamp = 0;
    unsigned long long zorder_stamp = 0; // Axes3D text only
    unsigned long long opts_stamp = 0, refresh_stamp = 0;
};

// A cell decoration, not a data series. Resolve the cross-cell reference
// only within one snapshot, after both frames have been fitted.
struct InsetIndicator {
    CellId inset;
    std::optional<AxesRect> bounds;
    InsetIndicatorOptions opts;
    ObjectId id;
    unsigned long long visible_stamp = 0;
};

// Axes::axline(): `value` on the axis the orientation names (y for Horizontal).
struct AxLinePlot {
    double        value = 0.0;
    AxLineOptions opts{.color = Color::Blue};
    unsigned long long data_stamp = 0;
    ObjectId id = 0;

    // Whether `value` is an x value (a Vertical line).
    bool on_x() const { return opts.orientation == Orientation::Vertical; }

    unsigned long long visible_stamp = 0;
    unsigned long long zorder_stamp = 0;
    unsigned long long opts_stamp = 0, refresh_stamp = 0;

    // A sloped line (mode != Value): `value`, `orientation`, `from` and `to` are
    // unused. PointSlope reads x, y and slope; TwoPoints x, y, x2 and y2.
    AxLineMode mode = AxLineMode::Value;
    Pos x, y, x2, y2;
    double slope = 0.0;
    bool sloped() const { return mode != AxLineMode::Value; }
};

// Axes::axspan(): lo..hi on the axis the orientation names, as AxLinePlot.
struct AxSpanPlot {
    double        lo = 0.0, hi = 1.0;
    AxSpanOptions opts{.color = Color::Blue};
    unsigned long long data_stamp = 0;
    ObjectId id = 0;

    bool on_x() const { return opts.orientation == Orientation::Vertical; }

    unsigned long long visible_stamp = 0;
    unsigned long long zorder_stamp = 0;
    unsigned long long opts_stamp = 0, refresh_stamp = 0;
};

// A polar fill or polygon as the SVG writer draws it (polar_geometry.h, set
// only by polar_sheet(); the GL path is PolarRenderer): in the frame's unit space, already clipped to the r limits
// and the θ span and cut into chords. `tris` holds three (x, y) points per
// triangle, which never overlap; `rings` the outline of each piece (nonzero
// fill, SVG's polygons); `strokes` the edge as stroked, NaN between runs,
// `closed` when it was never cut (so the seam joins).
struct PolarArea {
    struct Path {
        std::vector<double> x, y;
        bool closed = false;
    };
    std::vector<float> tris;
    std::vector<Path> rings, strokes;
};

// Axes::fill(): the area between y1 and y2 along x, one value of each
// per point. `x` is the run coordinate, on the y axis when the fill is
// Vertical (and y1/y2 then on x). fill_geometry.h turns it into regions.
struct FillPlot {
    CowVec<double> x, y1, y2;
    FillOptions    opts{.color = Color::Blue};
    unsigned long long data_stamp = 0;
    ObjectId id = 0;
    // FillOptions::exclude, taken at the call: one per point, nonzero = left
    // out (a column of numbers, so the Data panel edits it as the others);
    // empty = none.
    CowVec<double> exclude;

    bool vertical() const { return opts.orientation == Orientation::Vertical; }
    bool excluded(std::size_t i) const { return i < exclude.size() && exclude[i] != 0.0; }

    unsigned long long visible_stamp = 0;
    unsigned long long zorder_stamp = 0;
    unsigned long long opts_stamp = 0, refresh_stamp = 0;
    // Polar SVG only: the area as drawn, which the writer takes instead of the points.
    std::shared_ptr<const PolarArea> polar_area;
};

// Axes::stack(): the layers as given (`ys`, bottom first, one value per point
// of `x` each) and, derived from them by stack_rebuild() whenever the data or
// the options change, `layers`: one fill per layer between the stacked curves
// (stack_curves.h), carrying the stack's id and data_stamp. Drawing, hover,
// limits and the legend read the layers as fills; the visible and zorder that
// count are the stack's own (opts), not the layers'. opts.colors holds one
// color per layer (the cycle's, resolved at the call).
struct StackPlot {
    CowVec<double> x;
    std::vector<CowVec<double>> ys;
    StackOptions opts;
    unsigned long long data_stamp = 0;
    ObjectId id = 0;
    std::shared_ptr<const std::vector<FillPlot>> layers;

    bool vertical() const { return opts.orientation == Orientation::Vertical; }
    std::size_t layer_count() const { return ys.size(); }

    unsigned long long visible_stamp = 0;
    unsigned long long zorder_stamp = 0;
    unsigned long long opts_stamp = 0, refresh_stamp = 0, layers_stamp = 0;
};

// Derives `p.layers` from its data and options (stack_plot.cpp).
void stack_rebuild(StackPlot& p);

// The fills of a stack, empty before stack_rebuild().
inline std::span<const FillPlot> stack_layers(const StackPlot& p) {
    if (!p.layers) return {};
    return *p.layers;
}

// Axes::bar_stack(): the layers' heights as given (bottom layer first, one per
// position of `x`) and `bottom` (BarStackOptions::bottom spread to one per
// bar, empty = 0), and, derived by bar_stack_rebuild() whenever the data or
// the options change, `layers`: one bar per layer, its bases the running sums
// (positive and negative heights each on their own side), carrying the
// stack's id and data_stamp. Drawing, hover, limits and the legend read the
// layers; read-back, visibility, zorder and the count are the stack's own.
// opts.colors holds one color per layer (resolved at the call), opts.bottom
// is always empty (moved into `bottom`).
struct BarStackPlot {
    CowVec<double> x;
    std::vector<CowVec<double>> heights;
    CowVec<double> bottom;
    BarStackOptions opts;
    unsigned long long data_stamp = 0;
    ObjectId id = 0;
    std::shared_ptr<const std::vector<BarPlot>> layers;

    bool horizontal() const { return opts.orientation == Orientation::Horizontal; }
    std::size_t layer_count() const { return heights.size(); }

    unsigned long long visible_stamp = 0;
    unsigned long long zorder_stamp = 0;
    unsigned long long opts_stamp = 0, refresh_stamp = 0, layers_stamp = 0;
};

// Derives `p.layers` from its data and options (stack_plot.cpp).
void bar_stack_rebuild(BarStackPlot& p);

// The bars of a bar stack, empty before bar_stack_rebuild().
inline std::span<const BarPlot> bar_stack_layers(const BarStackPlot& p) {
    if (!p.layers) return {};
    return *p.layers;
}

// Axes::quiver(): one arrow per point, from (x, y) along (u, v). `opts.amp`
// is always set (resolved at the call). quiver_geometry.h places the arrows.
struct QuiverPlot {
    CowVec<double> x, y, u, v;
    QuiverOptions  opts{.color = Color::Blue, .amp = 1.0};
    unsigned long long data_stamp = 0;
    ObjectId id = 0;
    // The values the arrows' colors map (quiver(x, y, u, v, c)); empty = flat.
    CowVec<double> c;

    std::size_t count() const { return std::min({x.size(), y.size(), u.size(), v.size()}); }
    double amp() const { return opts.amp.value_or(1.0); }
    bool colormapped() const { return !c.empty(); }

    unsigned long long visible_stamp = 0;
    unsigned long long zorder_stamp = 0;
    unsigned long long opts_stamp = 0, refresh_stamp = 0;
};

// Axes::shape_poly(): the vertices in `opts.space`; shape_geometry.h turns it
// into triangles.
// The last ear clipping of a polygon (shape_geometry.h poly_geometry()), shared
// by every copy of the plot (snapshots, hover, export). It is trusted only when
// the vertices and `key` match the call exactly, so it never needs invalidating.
struct PolyTriCache {
    std::mutex m;
    std::vector<double> key;           // the space and view the clipping depends on
    std::vector<double> raw;           // x then y it was cut from
    std::vector<std::uint32_t> kept;   // raw index of each vertex after dropping repeats
    std::vector<std::uint32_t> tris;   // three kept-vertex indices per triangle
};

struct PolyPlot {
    CowVec<double> x, y;
    PolyOptions    opts{.color = Color::Blue};
    unsigned long long data_stamp = 0;
    ObjectId id = 0;

    unsigned long long visible_stamp = 0;
    unsigned long long zorder_stamp = 0;
    unsigned long long opts_stamp = 0, refresh_stamp = 0;
    std::shared_ptr<PolyTriCache> tri = std::make_shared<PolyTriCache>();
};

// Axes::shape_circle(): centre and radius, each with its own space.
struct CirclePlot {
    Pos cx, cy, r;
    CircleOptions opts{.color = Color::Blue};
    unsigned long long data_stamp = 0;
    ObjectId id = 0;

    unsigned long long visible_stamp = 0;
    unsigned long long zorder_stamp = 0;
    unsigned long long opts_stamp = 0, refresh_stamp = 0;
};

// Axes::shape_wedge(): a circle's numbers, the sweep (degrees, counter-clockwise
// from +x) and the hole's radius in r's space.
struct WedgePlot {
    Pos cx, cy, r;
    double theta1 = 0.0, theta2 = 90.0, inner = 0.0;
    WedgeOptions opts{.color = Color::Blue};
    unsigned long long data_stamp = 0;
    ObjectId id = 0;

    unsigned long long visible_stamp = 0;
    unsigned long long zorder_stamp = 0;
    unsigned long long opts_stamp = 0, refresh_stamp = 0;
};

// Axes::pie(): the slices' values, labels and explodes (each empty or one per
// value), kept out of opts as a wedge's inner is; opts.colors holds at least
// one color (the cycle's, resolved at the call).
struct PiePlot {
    CowVec<double> values;
    std::vector<std::string> labels;
    std::vector<double> explode;
    PieOptions opts;
    unsigned long long data_stamp = 0;
    ObjectId id = 0;

    unsigned long long visible_stamp = 0;
    unsigned long long zorder_stamp = 0;
    unsigned long long opts_stamp = 0, refresh_stamp = 0;
};

// Axes::heatmap_tri(): one value per vertex over triangles (three vertex
// indices each into x / y / values), coloured per pixel through opts.cmap.
struct HeatmapTriPlot {
    CowVec<double> x, y, values;
    CowVec<std::uint32_t> tri;
    HeatmapTriOptions opts;
    unsigned long long data_stamp = 0;
    ObjectId id = 0;

    unsigned long long visible_stamp = 0;
    unsigned long long zorder_stamp = 0;
    unsigned long long opts_stamp = 0, refresh_stamp = 0;

    // Under a boundary norm, each band's colormap position instead of the
    // norm's own spread (NaN: the band is not drawn). Set only on a contourf's
    // fill (ContourGeometry); empty for a heatmap_tri.
    std::vector<double> band_t;
};

// A contour's derived drawing data (contour_plot.h): its triangles, resolved
// levels and colours, and traced lines.
struct ContourGeometry;

// Axes::contour(): z[i * y.size() + j] at (x[i], y[j]). `geom` is rebuilt by
// contour_rebuild() whenever the data or the options change (ingest,
// set_contour_data(), a style edit).
struct ContourPlot {
    CowVec<double> x, y, z;
    ContourOptions opts;
    unsigned long long data_stamp = 0;
    ObjectId id = 0;

    unsigned long long visible_stamp = 0;
    unsigned long long zorder_stamp = 0;
    unsigned long long opts_stamp = 0, refresh_stamp = 0;
    // Only the ContourData overload sets the levels and filled flag together.
    unsigned long long bands_stamp = 0;

    std::shared_ptr<const ContourGeometry> geom;
};

// Derives `p.geom` from its data and options (contour_plot.cpp).
void contour_rebuild(ContourPlot& p);

// The reference kinds, fills and quivers are optional so a view built over the
// first five alone (tests) still reads as before.
struct AllPlotData {
    const std::vector<LinePlot>&     lines;
    const std::vector<ScatterPlot>&  scatters;
    const std::vector<BarPlot>&      bars;
    const std::vector<HeatmapPlot>&  heatmaps;
    const std::vector<ScatterZPlot>& scatter_z;
    const std::vector<AxLinePlot>*   axlines = nullptr;
    const std::vector<AxSpanPlot>*   axspans = nullptr;
    const std::vector<FillPlot>*     fills = nullptr;
    const std::vector<QuiverPlot>*   quivers = nullptr;
    const std::vector<PolyPlot>*     polys = nullptr;
    const std::vector<CirclePlot>*   circles = nullptr;
    const std::vector<WedgePlot>*    wedges = nullptr;
    const std::vector<HeatmapTriPlot>* heatmap_tris = nullptr;
    const std::vector<ContourPlot>*    contours = nullptr;
    const std::vector<PiePlot>*        pies = nullptr;
    const std::vector<StackPlot>*      stacks = nullptr;
    const std::vector<BarStackPlot>*   bar_stacks = nullptr;
};

// Caller-side stamps of an axes' titles: each set_*title() takes a fresh
// next_snapshot_generation(), 0 = never set (or cleared by cla()). A panel
// title edit carries the stamps of the snapshot it was typed over and is
// applied only to a title not set since, so a stale edit never overwrites a
// newer set_*title().
struct TitleStamps {
    unsigned long long title = 0, xtitle = 0, ytitle = 0, ztitle = 0;

    // For edits built without a snapshot (tests): applies over anything.
    static constexpr TitleStamps any() {
        constexpr auto m = ~0ull;
        return { m, m, m, m };
    }
};

// The same, for the axis limits: set_xlim()/set_ylim()/set_zlim() stamp their
// axis, cla() resets. Pan/zoom and the Limits fields record the stamps of the
// snapshot they worked over, so the view survives refresh() until the program
// sets that axis itself.
struct LimitStamps {
    unsigned long long x = 0, y = 0, z = 0;

    static constexpr LimitStamps any() {
        constexpr auto m = ~0ull;
        return { m, m, m };
    }
};

// The same, for the setter groups that have no stamp of their own: each setter
// stamps its group (grid() -> grid, set_axes_style() -> style, ...), cla()
// resets them. An edit addressed to a plot object needs none: it carries the
// object's ObjectId, which a cla() and re-plot never hands to another object.
struct StyleStamps {
    unsigned long long style = 0, grid = 0, legend = 0, colorbar = 0;
    unsigned long long xticks = 0, yticks = 0, zticks = 0;
    unsigned long long box = 0;     // 3D only
    unsigned long long aspect = 0;  // 3D set_box_aspect(), 2D set_aspect()
    unsigned long long axis = 0;    // set_axis_visible(), set_xaxis_visible(), ...

    static constexpr StyleStamps any() {
        constexpr auto m = ~0ull;
        return { m, m, m, m, m, m, m, m, m, m };
    }
};

// Figure-level: suptitle() -> suptitle (its text), set_suptitle_style() and
// suptitle()'s font size -> suptitle_style, set_margins() -> margins,
// set_background() -> background, set_subplot_gaps() -> both gap stamps.
struct FigureStamps {
    unsigned long long suptitle = 0, suptitle_style = 0, margins = 0, background = 0;

    unsigned long long col_gap = 0, row_gap = 0, legend = 0;

    unsigned long long supxtitle = 0, supxtitle_style = 0, supytitle = 0, supytitle_style = 0;

    static constexpr FigureStamps any() {
        constexpr auto m = ~0ull;
        return { m, m, m, m, m, m, m, m, m, m, m };
    }
};

struct SharedTitles {
    std::string x, y;
    SharedTitleOptions x_opts, y_opts;
};

struct FigureLegend {
    bool enabled = false;
    LegendOptions opts;
    bool reverse = false;
};

// Adapter spacing overrides pixels with fractions of the mean track size.
struct GridSpacing {
    std::optional<float> width, height;
};

// Axes::set_aspect(): y units drawn `ratio` times as long as x units, 0 = auto.
struct AxesAspect {
    double ratio = 0.0;
    Adjustable adjustable = Adjustable::Box;

    // Whether layout widens limits for it (Adjustable::Datalim with a ratio).
    bool datalim() const { return ratio > 0.0 && adjustable == Adjustable::Datalim; }
    bool operator==(const AxesAspect&) const = default;
};

// Default padding at each end of an automatic axis, as a fraction of its span.
inline constexpr double kAutoScalePad = 0.05;

namespace detail {
    // Caller and snapshot hold independent copies; no handle or host link crosses threads.
    struct SecondaryStamps {
        unsigned long long title = 0, visible = 0, ticks = 0, count = 0, format = 0, style = 0;
    };

    struct SecondaryData {
        unsigned long long id = next_snapshot_generation();
        SecondaryStamps stamps;
        SecondaryData(AxisTransform t, bool horizontal, bool math)
            : transform(std::move(t)), x(horizontal), mathtext(math) {}
        AxisTransform transform;
        bool x, mathtext;
        bool visible = true;
        AxisScale scale;
        std::optional<std::vector<Tick>> ticks;
        int count = kDefaultTickCount;
        std::string format, title;
        SecondaryAxisStyle style;
        // Frozen navigation furniture is reusable only for this configuration.
        unsigned long long layout_stamp = next_snapshot_generation();

        // Trim a primary interval in place; false for an empty or disconnected view.
        bool intersect(double& lo, double& hi) const;
        bool table_endpoint(double x_value) const {
            return transform.kind_ == AxisTransform::Kind::Table && !transform.x_.empty()
                   && (x_value == transform.x_.front() || x_value == transform.x_.back());
        }
    };
}

// Everything the render thread needs from Axes::Impl: decoration and limits
// copied, plot data shared via CowVec. Built by Axes::Impl::build_snapshot().
struct RenderSnapshot {
    std::vector<detail::SecondaryData> secondary;
    const detail::SecondaryData* secondary_at(bool x) const {
        for (const auto& edge : secondary) if (edge.x == x) return &edge;
        return nullptr;
    }
    detail::SecondaryData* secondary_at(bool x) {
        for (auto& edge : secondary) if (edge.x == x) return &edge;
        return nullptr;
    }
    std::vector<InsetIndicator> indicators;
    std::vector<LinePlot>     lines;
    std::vector<ScatterPlot>  scatters;
    std::vector<BarPlot>      bars;
    std::vector<HeatmapPlot>  heatmaps;
    std::vector<ScatterZPlot> scatter_z;
    // A plane's sheet holds none (planes have no text API).
    std::vector<TextPlot>     texts;
    // Nor reference lines and spans (Axes::axline()/axspan()).
    std::vector<AxLinePlot>   axlines;
    std::vector<AxSpanPlot>   axspans;
    // Axes::fill(), on axes and planes alike.
    std::vector<FillPlot>     fills;
    // Axes::quiver(), likewise.
    std::vector<QuiverPlot>   quivers;
    // Axes::shape_poly(), shape_circle(), shape_wedge(), likewise.
    std::vector<PolyPlot>     polys;
    std::vector<CirclePlot>   circles;
    std::vector<WedgePlot>    wedges;
    // Axes::heatmap_tri(), likewise.
    std::vector<HeatmapTriPlot> heatmap_tris;
    // Axes::contour(), likewise.
    std::vector<ContourPlot> contours;
    // Axes::pie(), likewise; always empty on a plane's sheet.
    std::vector<PiePlot> pies;
    // Axes::stack(), on axes and planes alike.
    std::vector<StackPlot> stacks;
    // Axes::bar_stack(), likewise.
    std::vector<BarStackPlot> bar_stacks;

    // Font sizes live in axes_style.
    std::string title, xtitle, ytitle;
    TitleStamps title_stamps;

    bool          grid_enabled   = false;
    GridOptions   grid_opts;
    bool          legend_enabled = false;
    bool          legend_reverse = false;
    LegendOptions   legend_opts;
    ColorbarOptions colorbar_opts;
    AxesStyle     axes_style;

    double xmin = 0, xmax = 1, ymin = 0, ymax = 1;
    bool   xlim_auto = true, ylim_auto = true;
    double xmargin = kAutoScalePad, ymargin = kAutoScalePad;
    int xtick_count = kDefaultTickCount, ytick_count = kDefaultTickCount;
    LimitStamps limit_stamps;
    StyleStamps style_stamps;

    // Axes::set_xscale()/set_yscale(); a plane's sheet keeps Linear.
    AxisScale xscale, yscale;
    // Axes::sharex()/sharey(): the share group's id, 0 = not shared. Members
    // hold the same limits, stamp, margin, tick count and scale (copy_shared_x/y()).
    unsigned long long xshare = 0, yshare = 0;
    // Axes::set_xtick_format()/set_ytick_format(); empty = the scale's default.
    std::string xtick_format, ytick_format;
    // Axes::set_aspect(); a twin's is never set (layout reads the cell's own).
    AxesAspect aspect;
    // Axes::set_axis_visible(): false hides the spines, ticks and their labels,
    // the x/y titles, the grid and the background fill; axes_style keeps what
    // was set, so turning it back on restores it.
    bool axis_on = true;
    // Axes::set_xaxis_visible()/set_yaxis_visible(): false hides that axis'
    // spine, marks, labels, title and grid lines (drawn: axis_on && xaxis_on).
    bool xaxis_on = true, yaxis_on = true;

    // Explicit ticks; absent = generate_ticks().
    std::optional<std::vector<Tick>> xticks_override, yticks_override;

    AllPlotData all() const {
        return { lines, scatters, bars, heatmaps, scatter_z, &axlines, &axspans, &fills, &quivers, &polys, &circles, &wedges, &heatmap_tris, &contours, &pies, &stacks, &bar_stacks };
    }
};

// A polar axes' view (PolarAxes): what navigation changes. Angles in degrees.
struct PolarView {
    // The screen angle of θ = 0, counterclockwise from east.
    double theta_offset = 0.0;
    // +1 counterclockwise, -1 clockwise.
    int    direction = 1;
    double thetamin = 0.0, thetamax = 360.0;
    // r's limits: automatic (polar_auto_rlim()), or [rmin, rmax].
    bool   rauto = true;
    double rmin = 0.0, rmax = 1.0;
    bool operator==(const PolarView&) const = default;
};

// A polar axes' rings, spokes and their labels.
struct PolarStyle {
    // The θ (degrees) the r labels sit along.
    double rlabel_position = 22.5;
    // set_rticks(), set_rtick_format() ("" = %g), set_thetagrids() (degrees);
    // absent = generated.
    std::optional<std::vector<Tick>> rticks_override;
    std::string rtick_format;
    std::optional<std::vector<Tick>> thetagrids_override;
};

// Setter stamps, as StyleStamps: view = the θ and r setters, style = the
// PolarStyle ones.
struct PolarStamps {
    unsigned long long view = 0, style = 0;

    static constexpr PolarStamps any() {
        constexpr auto m = ~0ull;
        return { m, m };
    }
};

// A polar axes for the render thread (PolarAxes::Impl::build_snapshot()):
// its objects, title, legend and look on a 2D snapshot whose limits, ticks,
// scales and aspect are unused, and its own view and style.
struct RenderSnapshotPolar {
    RenderSnapshot objects;
    PolarView view;
    PolarStyle style;
    PolarStamps stamps;
    ObjectId id = 0;
};

// What a share group holds in common, copied from one member to another;
// written once for Axes::Impl and RenderSnapshot (the same field names).
template <class D, class S>
void copy_shared_x(D& d, const S& s) {
    d.xmin = s.xmin; d.xmax = s.xmax; d.xlim_auto = s.xlim_auto;
    d.limit_stamps.x = s.limit_stamps.x;
    d.xmargin = s.xmargin;
    d.xtick_count = s.xtick_count;
    d.xscale = s.xscale;
}
template <class D, class S>
void copy_shared_y(D& d, const S& s) {
    d.ymin = s.ymin; d.ymax = s.ymax; d.ylim_auto = s.ylim_auto;
    d.limit_stamps.y = s.limit_stamps.y;
    d.ymargin = s.ymargin;
    d.ytick_count = s.ytick_count;
    d.yscale = s.yscale;
}

// One 2D plane in a 3D scene. `sheet` is the Plane2D's Axes::Impl snapshot;
// only its plot vectors and colorbar/legend options are read (limits, ticks and
// title are the parent's).
struct PlaneSnapshot {
    PlaneOrientation orient = PlaneOrientation::XY;
    // Position along the plane's normal axis, in data units.
    double           offset = 0.0;
    Plane2DOptions   opts;
    // Set when the plane is made and by set_offset()/set_alpha(); a plane edit
    // records it (as StyleStamps).
    unsigned long long placement_stamp = 0;
    unsigned long long zorder_stamp = 0;
    unsigned long long refresh_stamp = 0;
    // The plane's identity (see ObjectId); plane-addressed edits carry it.
    ObjectId id = 0;
    // Bumped when a Data-panel style edit patches `sheet` on the render thread
    // (which leaves data_generation alone); the plane's raster keys on it.
    unsigned long long style_generation = 0;
    RenderSnapshot   sheet;
};

// Everything the render thread needs from Axes3D::Impl. 2D kinds appear only
// via `planes`.
struct RenderSnapshot3D {
    std::vector<Bar3DPlot> bars3d;
    std::vector<SurfacePlot> surfaces;
    std::vector<Scatter3DPlot> scatter3d;
    std::vector<Line3DPlot> lines3d;
    std::vector<SurfaceTriPlot> surface_tri;
    std::vector<IsosurfacePlot> isosurfaces;
    std::vector<IsosurfaceTetPlot> isosurface_tets;
    std::vector<VolumePlot> volumes;
    const IsosurfacePlot& isosurface_at(PlotKind kind, std::size_t index) const {
        return kind == PlotKind::IsosurfaceTet ? isosurface_tets[index] : isosurfaces[index];
    }
    std::vector<TextPlot> texts;
    std::vector<Quiver3DPlot> quivers3d;
    // In insertion order; draw order is resolved per frame, this only breaks ties.
    std::vector<PlaneSnapshot> planes;

    // Font sizes live in axes_style.
    std::string title, xtitle, ytitle, ztitle;
    TitleStamps title_stamps;

    // On by default, unlike 2D.
    bool        grid_enabled = true;
    GridOptions grid_opts;

    // Legend and colorbar belong to the cell (drawn beside the frame, not in
    // the scene). The legend is enabled per axes; colorbars are requested by
    // individual plot objects, including those on planes. Styling is the axes'.
    bool            legend_enabled = false;
    bool            legend_reverse = false;
    LegendOptions   legend_opts;
    ColorbarOptions colorbar_opts;

    AxesStyle   axes_style;
    Box3DStyle  box_style;
    BoxAspect   aspect;
    // Axes3D::set_aspect(); Auto draws `aspect` (box3d_aspect()).
    Aspect3D    aspect_mode = Aspect3D::Auto;
    // Axes3D::set_xaxis_visible()/...: false hides that axis' line, marks,
    // labels, title and grid lines.
    bool xaxis_on = true, yaxis_on = true, zaxis_on = true;
    Camera3D    camera;
    // As TitleStamps, for the camera: set_camera()/set_view()/set_projection()/
    // set_fov() take a fresh stamp, cla() resets it to 0.
    unsigned long long camera_stamp = 0;
    // set_default_camera()'s camera; when `default_camera_set`, Home's camera (the
    // double-click and Edit > Home), else Home is the program's camera.
    Camera3D    default_camera;
    bool        default_camera_set = false;

    double xmin = 0, xmax = 1, ymin = 0, ymax = 1, zmin = 0, zmax = 1;
    bool   xlim_auto = true, ylim_auto = true, zlim_auto = true;
    // Axes3D::set_xscale()/set_yscale()/set_zscale(); limits stay in data units.
    AxisScale xscale, yscale, zscale;
    LimitStamps limit_stamps;
    StyleStamps style_stamps;

    std::optional<std::vector<Tick>> xticks_override, yticks_override, zticks_override;
    // Axes3D::set_xtick_format()/...; empty = the scale's default.
    std::string xtick_format, ytick_format, ztick_format;

    // Plane access matching Axes3D::Impl's, so one apply_axes3d_edit() and
    // apply_plot_data_ops() serve both sides of the thread boundary.
    std::size_t     plane_count() const              { return planes.size(); }
    PlaneSnapshot&  plane_at(std::size_t i)          { return planes[i]; }
    const PlaneSnapshot& plane_at(std::size_t i) const { return planes[i]; }
};

// Where an object is: its kind and its index within that kind's vector.
struct ObjectRef {
    PlotKind    kind  = PlotKind::Line;
    std::size_t index = 0;
};

// The public name of a location: PickKind has no Text, AxLine or AxSpan, so
// those give nothing.
inline std::optional<ObjectLocation> to_location(const std::optional<ObjectRef>& r) {
    if (!r) return std::nullopt;
    PickKind k = PickKind::None;
    switch (r->kind) {
        case PlotKind::Line:      k = PickKind::Line;      break;
        case PlotKind::Scatter:   k = PickKind::Scatter;   break;
        case PlotKind::Bar:       k = PickKind::Bar;       break;
        case PlotKind::Heatmap:   k = PickKind::Heatmap;   break;
        case PlotKind::ScatterZ:  k = PickKind::ScatterZ;  break;
        case PlotKind::Bar3D:     k = PickKind::Bar3D;     break;
        case PlotKind::Surface:   k = PickKind::Surface;   break;
        case PlotKind::Scatter3D: k = PickKind::Scatter3D; break;
        case PlotKind::Line3D:    k = PickKind::Line3D;    break;
        case PlotKind::SurfaceTri:k = PickKind::SurfaceTri;break;
        case PlotKind::Fill:      k = PickKind::Fill;      break;
        case PlotKind::Quiver:    k = PickKind::Quiver;    break;
        case PlotKind::Poly:      k = PickKind::Poly;      break;
        case PlotKind::Circle:    k = PickKind::Circle;    break;
        case PlotKind::Wedge:     k = PickKind::Wedge;     break;
        case PlotKind::HeatmapTri:k = PickKind::HeatmapTri;break;
        case PlotKind::Contour:   k = PickKind::Contour;   break;
        case PlotKind::Quiver3D:  k = PickKind::Quiver3D;  break;
        case PlotKind::Pie:       k = PickKind::Pie;       break;
        case PlotKind::Stack:     k = PickKind::Stack;     break;
        case PlotKind::BarStack:  k = PickKind::BarStack;  break;
        case PlotKind::Isosurface:k = PickKind::Isosurface;break;
        case PlotKind::IsosurfaceTet: k = PickKind::IsosurfaceTet; break;
        case PlotKind::Volume:    k = PickKind::Volume;    break;
        case PlotKind::Text: case PlotKind::AxLine: case PlotKind::AxSpan: return std::nullopt;
    }
    return ObjectLocation{ k, r->index };
}

inline constexpr PlotKind kPlotKinds2D[] = { PlotKind::Line, PlotKind::Scatter, PlotKind::Bar,
                                             PlotKind::Heatmap, PlotKind::ScatterZ, PlotKind::Text,
                                             PlotKind::AxLine, PlotKind::AxSpan, PlotKind::Fill,
                                             PlotKind::Quiver, PlotKind::Poly, PlotKind::Circle,
                                             PlotKind::Wedge, PlotKind::HeatmapTri, PlotKind::Contour,
                                             PlotKind::Pie, PlotKind::Stack, PlotKind::BarStack };
inline constexpr PlotKind kPlotKinds3D[] = { PlotKind::Bar3D, PlotKind::Surface,
                                             PlotKind::Scatter3D, PlotKind::Line3D,
                                             PlotKind::SurfaceTri, PlotKind::Text,
                                             PlotKind::Quiver3D, PlotKind::Isosurface, PlotKind::IsosurfaceTet,
                                             PlotKind::Volume };

// Calls `f` with the vector holding `kind` in a 2D holder (RenderSnapshot,
// Axes::Impl, a plane's sheet) and returns its result, or `none` for a kind
// the holder has not. `f` returns one type for every vector.
template <class S, class F, class R>
    requires requires(S& s) { s.lines; s.scatter_z; }
R with_kind(S& s, PlotKind kind, F&& f, R none) {
    switch (kind) {
        case PlotKind::Line:     return f(s.lines);
        case PlotKind::Scatter:  return f(s.scatters);
        case PlotKind::Bar:      return f(s.bars);
        case PlotKind::Heatmap:  return f(s.heatmaps);
        case PlotKind::ScatterZ: return f(s.scatter_z);
        case PlotKind::Text:     return f(s.texts);
        case PlotKind::AxLine:   return f(s.axlines);
        case PlotKind::AxSpan:   return f(s.axspans);
        case PlotKind::Fill:     return f(s.fills);
        case PlotKind::Quiver:   return f(s.quivers);
        case PlotKind::Poly:     return f(s.polys);
        case PlotKind::Circle:   return f(s.circles);
        case PlotKind::Wedge:    return f(s.wedges);
        case PlotKind::HeatmapTri: return f(s.heatmap_tris);
        case PlotKind::Contour:  return f(s.contours);
        case PlotKind::Pie:      return f(s.pies);
        case PlotKind::Stack:    return f(s.stacks);
        case PlotKind::BarStack: return f(s.bar_stacks);
        default:                 return none;
    }
}

// The same for a 3D holder (RenderSnapshot3D, Axes3D::Impl): its own kinds.
template <class S, class F, class R>
    requires requires(S& s) { s.bars3d; s.surface_tri; }
R with_kind(S& s, PlotKind kind, F&& f, R none) {
    switch (kind) {
        case PlotKind::Bar3D:      return f(s.bars3d);
        case PlotKind::Surface:    return f(s.surfaces);
        case PlotKind::Scatter3D:  return f(s.scatter3d);
        case PlotKind::Line3D:     return f(s.lines3d);
        case PlotKind::SurfaceTri: return f(s.surface_tri);
        case PlotKind::Isosurface: return f(s.isosurfaces);
        case PlotKind::IsosurfaceTet: return f(s.isosurface_tets);
        case PlotKind::Volume:     return f(s.volumes);
        case PlotKind::Text:       return f(s.texts);
        case PlotKind::Quiver3D:   return f(s.quivers3d);
        default:                   return none;
    }
}

namespace objects_detail {
template <class V>
std::optional<std::size_t> index_of(const V& v, ObjectId id) {
    for (std::size_t i = 0; i < v.size(); ++i)
        if (v[i].id == id) return i;
    return std::nullopt;
}

// Moves v[from] to position `to` (clamped to the last), keeping the others' order.
template <class V>
void move_to(V& v, std::size_t from, std::size_t to) {
    if (from >= v.size()) return;
    const std::size_t dst = std::min(to, v.size() - 1);
    const auto at = [&v](std::size_t i) { return v.begin() + static_cast<std::ptrdiff_t>(i); };
    if (from < dst)      std::rotate(at(from), at(from + 1), at(dst + 1));
    else if (dst < from) std::rotate(at(dst), at(from), at(from + 1));
}
} // namespace objects_detail

// The id of object `index` of `kind`, kNoObject when there is none.
template <class S>
ObjectId object_id_at(const S& s, PlotKind kind, int index) {
    return with_kind(s, kind, [index](const auto& v) {
        return index >= 0 && static_cast<std::size_t>(index) < v.size()
                   ? v[static_cast<std::size_t>(index)].id : kNoObject;
    }, kNoObject);
}

// The visible_stamp of the object at (kind, index); ~0 (older than nothing) if
// there is none.
template <class S>
unsigned long long visible_stamp_at(const S& s, PlotKind kind, int index) {
    return with_kind(s, kind, [index](const auto& v) {
        return index >= 0 && static_cast<std::size_t>(index) < v.size()
                   ? v[static_cast<std::size_t>(index)].visible_stamp : ~0ull;
    }, ~0ull);
}

namespace objects_detail {
// Outside the lambda below: Clang 18 crashes on `if constexpr (requires ...)` inside a
// capturing generic lambda.
template <class V>
unsigned long long zorder_stamp_of(const V& v, int index) {
    if constexpr (requires { v[0].zorder_stamp; })
        return index >= 0 && static_cast<std::size_t>(index) < v.size()
                   ? v[static_cast<std::size_t>(index)].zorder_stamp : ~0ull;
    else
        return ~0ull;
}

template <class V>
unsigned long long opts_stamp_of(const V& v, int index) {
    if constexpr (requires { v[0].opts_stamp; })
        return index >= 0 && static_cast<std::size_t>(index) < v.size()
                   ? v[static_cast<std::size_t>(index)].opts_stamp : ~0ull;
    else
        return ~0ull;
}
} // namespace objects_detail

// The opts_stamp of the object at (kind, index); ~0 if there is none.
template <class S>
unsigned long long opts_stamp_at(const S& s, PlotKind kind, int index) {
    return with_kind(s, kind, [index](const auto& v) {
        return objects_detail::opts_stamp_of(v, index);
    }, ~0ull);
}

// The zorder_stamp of the object at (kind, index); ~0 if there is none, or the
// kind has no zorder.
template <class S>
unsigned long long zorder_stamp_at(const S& s, PlotKind kind, int index) {
    return with_kind(s, kind, [index](const auto& v) {
        return objects_detail::zorder_stamp_of(v, index);
    }, ~0ull);
}

// Where object `id` is among `kinds` of a holder, if anywhere.
template <class S, std::size_t N>
std::optional<ObjectRef> find_object_in(const S& s, const PlotKind (&kinds)[N], ObjectId id) {
    if (id == 0 || id == kNoObject) return std::nullopt;
    for (PlotKind k : kinds) {
        const auto i = with_kind(s, k, [id](const auto& v) {
            return objects_detail::index_of(v, id);
        }, std::optional<std::size_t>{});
        if (i) return ObjectRef{ k, *i };
    }
    return std::nullopt;
}

// A plot object taken out by remove_object(), for putting back:
// where it was among its kind, and the whole object, its id included.
using PlotObject2D = std::variant<LinePlot, ScatterPlot, BarPlot, HeatmapPlot, ScatterZPlot,
                                  TextPlot, AxLinePlot, AxSpanPlot, FillPlot, QuiverPlot,
                                  PolyPlot, CirclePlot, WedgePlot, HeatmapTriPlot, ContourPlot, PiePlot,
                                  StackPlot, BarStackPlot>;
using PlotObject3D = std::variant<Bar3DPlot, SurfacePlot, Scatter3DPlot, Line3DPlot,
                                  SurfaceTriPlot, TextPlot, Quiver3DPlot, IsosurfacePlot, IsosurfaceTetPlot,
                                  VolumePlot>;
template <class Object>
struct RemovedObject {
    std::size_t index = 0;
    Object      object;
};

// Removes object `id` from its kind's vector and returns it; nothing if it is
// not there.
template <class Object, class S, std::size_t N>
std::optional<RemovedObject<Object>> remove_object_in(S& s, const PlotKind (&kinds)[N],
                                                      ObjectId id) {
    using R = std::optional<RemovedObject<Object>>;
    const auto at = find_object_in(s, kinds, id);
    if (!at) return std::nullopt;
    return with_kind(s, at->kind, [&at](auto& v) -> R {
        const auto it = v.begin() + static_cast<std::ptrdiff_t>(at->index);
        RemovedObject<Object> r{ at->index, Object(std::move(*it)) };
        v.erase(it);
        return r;
    }, R{});
}

// Puts a removed object back at its index (clamped to the end of its kind),
// with its id; false if an object with that id is there already.
template <class S, std::size_t N, class Object>
bool restore_object_in(S& s, const PlotKind (&kinds)[N], RemovedObject<Object> r) {
    const ObjectId id = std::visit([](const auto& p) { return p.id; }, r.object);
    if (find_object_in(s, kinds, id)) return false;
    return std::visit([&](auto& p) {
        using P = std::decay_t<decltype(p)>;
        bool done = false;
        for (PlotKind k : kinds)
            done = done || with_kind(s, k, [&](auto& v) {
                if constexpr (std::is_same_v<typename std::decay_t<decltype(v)>::value_type, P>) {
                    const std::size_t at = std::min(r.index, v.size());
                    v.insert(v.begin() + static_cast<std::ptrdiff_t>(at), std::move(p));
                    return true;
                } else {
                    return false;
                }
            }, false);
        return done;
    }, r.object);
}

// Moves object `id` to position `to` among its kind (clamped to the last),
// keeping the others' order; returns where it was (a move back undoes it), or
// nothing if it is not there.
template <class S, std::size_t N>
std::optional<std::size_t> move_object_in(S& s, const PlotKind (&kinds)[N], ObjectId id,
                                          std::size_t to) {
    const auto at = find_object_in(s, kinds, id);
    if (!at) return std::nullopt;
    with_kind(s, at->kind, [&at, to](auto& v) {
        objects_detail::move_to(v, at->index, to);
        return true;
    }, false);
    return at->index;
}

// The order the plotting calls made a holder's plot objects in, texts left out:
// by ObjectId, which next_object_id() hands out at the call, so a later call
// draws over an earlier one whatever their kinds. What drawing, export, the
// legend, the colorbars and the hover hint all follow. Equal ids (objects built
// by hand with id 0, in tests) keep the listed kind order, then the index.
// Hidden objects (object_shown()) are left out, as all of those skip them.

// Whether an object is drawn at all: its options' `visible`. Ink, export, legend
// keys, colorbars, hover, pick and auto limits ask it; read-back, edits and the
// Data panel do not. A plane's own `visible` is separate (plane_drawn()).
template <class P> bool object_shown(const P& p) { return p.opts.visible; }
inline bool object_shown(const TextPlot& t) { return t.opts.text.visible; }

// The paint-order key for data objects. Text is a separate overlay.
template <class P> int object_zorder(const P& p) {
    if constexpr (requires { p.opts.zorder; }) return p.opts.zorder;
    else return 0;
}

// On Axes3D a text also has a zorder, nested like its visibility.
template <class O> auto& zorder_field(O& o) {
    if constexpr (requires { o.text.zorder; }) return o.text.zorder;
    else return o.zorder;
}

// The `visible` field of an object's options (a text's is in its TextOptions).
template <class O> bool& visible_flag(O& o) {
    if constexpr (requires { o.text.visible; }) return o.text.visible;
    else return o.visible;
}
template <class V> bool any_shown(const V& v) {
    for (const auto& p : v)
        if (object_shown(p)) return true;
    return false;
}

namespace objects_detail {
struct OrderKey {
    int       z;
    ObjectId  id;
    ObjectRef ref;
};

template <class V>
void add_order_keys(std::vector<OrderKey>& keys, PlotKind kind, const V& v) {
    for (std::size_t i = 0; i < v.size(); ++i)
        if (object_shown(v[i])) keys.push_back({ object_zorder(v[i]), v[i].id, { kind, i } });
}

// By zorder first when `by_z`, then by ObjectId; the sort is stable, so equal
// keys keep the order they were added in.
inline std::vector<ObjectRef> sorted_refs(std::vector<OrderKey>& keys, bool by_z = false) {
    std::stable_sort(keys.begin(), keys.end(), [by_z](const OrderKey& a, const OrderKey& b) {
        if (by_z && a.z != b.z) return a.z < b.z;
        return a.id < b.id;
    });
    std::vector<ObjectRef> out;
    out.reserve(keys.size());
    for (const OrderKey& k : keys) out.push_back(k.ref);
    return out;
}

template <class S>
std::vector<ObjectRef> ordered_2d(const S& s, bool by_z) {
    std::vector<OrderKey> keys;
    keys.reserve(s.heatmaps.size() + s.bars.size() + s.lines.size() + s.scatters.size()
                 + s.scatter_z.size());
    // The fixed per-kind order that preceded call order, for the ties.
    add_order_keys(keys, PlotKind::Heatmap, s.heatmaps);
    add_order_keys(keys, PlotKind::Bar, s.bars);
    add_order_keys(keys, PlotKind::Line, s.lines);
    add_order_keys(keys, PlotKind::Scatter, s.scatters);
    add_order_keys(keys, PlotKind::ScatterZ, s.scatter_z);
    if constexpr (requires { s.axlines; s.axspans; }) {
        add_order_keys(keys, PlotKind::AxLine, s.axlines);
        add_order_keys(keys, PlotKind::AxSpan, s.axspans);
    }
    if constexpr (requires { s.fills; }) add_order_keys(keys, PlotKind::Fill, s.fills);
    if constexpr (requires { s.quivers; }) add_order_keys(keys, PlotKind::Quiver, s.quivers);
    if constexpr (requires { s.polys; }) {
        add_order_keys(keys, PlotKind::Poly, s.polys);
        add_order_keys(keys, PlotKind::Circle, s.circles);
        add_order_keys(keys, PlotKind::Wedge, s.wedges);
    }
    if constexpr (requires { s.heatmap_tris; }) add_order_keys(keys, PlotKind::HeatmapTri, s.heatmap_tris);
    if constexpr (requires { s.contours; }) add_order_keys(keys, PlotKind::Contour, s.contours);
    if constexpr (requires { s.pies; }) add_order_keys(keys, PlotKind::Pie, s.pies);
    if constexpr (requires { s.stacks; }) add_order_keys(keys, PlotKind::Stack, s.stacks);
    if constexpr (requires { s.bar_stacks; }) add_order_keys(keys, PlotKind::BarStack, s.bar_stacks);
    return sorted_refs(keys, by_z);
}
} // namespace objects_detail

// 2D: a RenderSnapshot, Axes::Impl, a plane's sheet or the SVG writer's data.
// call_order(): by ObjectId only (what the legend and colorbars list).
template <class S>
    requires requires(const S& s) { s.lines; s.scatters; s.bars; s.heatmaps; s.scatter_z; }
std::vector<ObjectRef> call_order(const S& s) {
    return objects_detail::ordered_2d(s, false);
}

// draw_order(): by (opts.zorder, ObjectId), what painting, export and hover follow.
template <class S>
    requires requires(const S& s) { s.lines; s.scatters; s.bars; s.heatmaps; s.scatter_z; }
std::vector<ObjectRef> draw_order(const S& s) {
    return objects_detail::ordered_2d(s, true);
}

// One object of a twinned cell (Axes::twinx()): which layer's holder (its
// index in the list given) and where in it.
struct LayerRef {
    std::size_t layer = 0;
    ObjectRef   ref;
};

namespace objects_detail {
template <class S>
std::vector<LayerRef> ordered_layers(std::span<const S* const> layers, bool by_z) {
    struct Key { int z; ObjectId id; LayerRef ref; };
    std::vector<Key> keys;
    for (std::size_t k = 0; k < layers.size(); ++k) {
        const S& s = *layers[k];
        const auto add = [&](PlotKind kind, const auto& v) {
            for (std::size_t i = 0; i < v.size(); ++i)
                if (object_shown(v[i])) keys.push_back({ object_zorder(v[i]), v[i].id, { k, { kind, i } } });
        };
        add(PlotKind::Heatmap, s.heatmaps);
        add(PlotKind::Bar, s.bars);
        add(PlotKind::Line, s.lines);
        add(PlotKind::Scatter, s.scatters);
        add(PlotKind::ScatterZ, s.scatter_z);
        if constexpr (requires { s.axlines; s.axspans; }) {
            add(PlotKind::AxLine, s.axlines);
            add(PlotKind::AxSpan, s.axspans);
        }
        if constexpr (requires { s.fills; }) add(PlotKind::Fill, s.fills);
        if constexpr (requires { s.quivers; }) add(PlotKind::Quiver, s.quivers);
        if constexpr (requires { s.polys; }) {
            add(PlotKind::Poly, s.polys);
            add(PlotKind::Circle, s.circles);
            add(PlotKind::Wedge, s.wedges);
        }
        if constexpr (requires { s.heatmap_tris; }) add(PlotKind::HeatmapTri, s.heatmap_tris);
        if constexpr (requires { s.contours; }) add(PlotKind::Contour, s.contours);
        if constexpr (requires { s.pies; }) add(PlotKind::Pie, s.pies);
        if constexpr (requires { s.stacks; }) add(PlotKind::Stack, s.stacks);
        if constexpr (requires { s.bar_stacks; }) add(PlotKind::BarStack, s.bar_stacks);
    }
    std::stable_sort(keys.begin(), keys.end(), [by_z](const Key& a, const Key& b) {
        if (by_z && a.z != b.z) return a.z < b.z;
        return a.id < b.id;
    });
    std::vector<LayerRef> out;
    out.reserve(keys.size());
    for (const Key& k : keys) out.push_back(k.ref);
    return out;
}
} // namespace objects_detail

// call_order() across a cell's layers (host first, then its twins): one order by
// ObjectId, so objects draw in call order whichever axes took them. Equal ids
// keep the layer order, then call_order()'s.
template <class S>
std::vector<LayerRef> layered_call_order(std::span<const S* const> layers) {
    return objects_detail::ordered_layers(layers, false);
}

// draw_order() across a cell's layers: by (zorder, ObjectId) over all of them.
template <class S>
std::vector<LayerRef> layered_draw_order(std::span<const S* const> layers) {
    return objects_detail::ordered_layers(layers, true);
}

// 3D: the axes' own kinds (not its planes, which are objects of their own). Only
// the legend and colorbars follow it: the scene is depth-tested.
inline std::vector<ObjectRef> call_order(const RenderSnapshot3D& s) {
    std::vector<objects_detail::OrderKey> keys;
    keys.reserve(s.bars3d.size() + s.surfaces.size() + s.scatter3d.size() + s.lines3d.size()
                 + s.surface_tri.size() + s.quivers3d.size() + s.isosurfaces.size() + s.isosurface_tets.size()
                 + s.volumes.size());
    objects_detail::add_order_keys(keys, PlotKind::Bar3D, s.bars3d);
    objects_detail::add_order_keys(keys, PlotKind::Surface, s.surfaces);
    objects_detail::add_order_keys(keys, PlotKind::Scatter3D, s.scatter3d);
    objects_detail::add_order_keys(keys, PlotKind::Line3D, s.lines3d);
    objects_detail::add_order_keys(keys, PlotKind::SurfaceTri, s.surface_tri);
    objects_detail::add_order_keys(keys, PlotKind::Isosurface, s.isosurfaces);
    objects_detail::add_order_keys(keys, PlotKind::IsosurfaceTet, s.isosurface_tets);
    objects_detail::add_order_keys(keys, PlotKind::Volume, s.volumes);
    objects_detail::add_order_keys(keys, PlotKind::Quiver3D, s.quivers3d);
    return objects_detail::sorted_refs(keys);
}

inline constexpr int kLayerTwinX = 1;
inline constexpr int kLayerTwinY = 2;

struct CellStamps {
    unsigned long long rect = 0, zorder = 0;
};

// Grid geometry (1-based, row-major, index through last) and the identities
// captured with it. Positive edit keys are CellIds; twins receive fresh negative
// keys below -1, never derived from the cell or the reusable layer number.
struct AxesSlot {
    int rows = 1, cols = 1, index = 1;
    int last = 0;
    CellId cell_id = 1;
    int twin_x = 0, twin_y = 0;
    std::optional<AxesRect> rect = std::nullopt;
    int cell_zorder = 0;
    CellId parent = 0; // zero for grid and figure-relative cells
    CellStamps cell_stamps{};
    bool is_free() const { return rect.has_value(); }
    auto paint_key() const { return std::pair{cell_zorder, is_free()}; }

    int key(int layer) const {
        if (layer == 0) return cell_id;
        if (layer == kLayerTwinX) return twin_x;
        if (layer == kLayerTwinY) return twin_y;
        return 0;
    }

    int last_index() const { return last > 0 ? last : index; }
    // Zero-based bounds of the covered rectangle, both ends inclusive.
    int row0() const { return (index - 1) / cols; }
    int col0() const { return (index - 1) % cols; }
    int row1() const { return (last_index() - 1) / cols; }
    int col1() const { return (last_index() - 1) % cols; }
};

// Sort indices only: layout, cached measurements and SVG identifiers stay
// in snapshot order. Stable ties retain creation order within each kind.
template<class SlotAt>
std::vector<std::size_t> cell_paint_order(std::size_t count, SlotAt slot) {
    std::vector<std::size_t> order;
    order.reserve(count);
    for (std::size_t i = 0; i < count; ++i) order.push_back(i);
    std::ranges::stable_sort(order, {}, [&](std::size_t i) { return slot(i).paint_key(); });
    return order;
}

struct TwinSnapshot {
    int layer = kLayerTwinX;
    RenderSnapshot snap;
};

// One grid cell, holding a 2D or 3D axes snapshot. A variant (not a base class)
// so the compiler enumerates every consumer. The accessors are for code that
// already knows the kind; otherwise use std::visit.
struct FigureAxesSnapshot {
    AxesSlot slot;
    std::variant<RenderSnapshot, RenderSnapshot3D, RenderSnapshotPolar> snap;
    // 2D only: the axes' twins, twinx before twiny. Their own title, legend
    // and colorbar options are unused (the cell's are the host's).
    std::vector<TwinSnapshot> twins;

    // Layer `layer`'s snapshot (0 = the cell's own 2D axes); null if absent.
    const RenderSnapshot* layer2d(int layer) const {
        if (layer == 0) return snap2d();
        for (const TwinSnapshot& t : twins)
            if (t.layer == layer) return &t.snap;
        return nullptr;
    }
    RenderSnapshot* layer2d(int layer) {
        return const_cast<RenderSnapshot*>(std::as_const(*this).layer2d(layer));
    }

    bool is_3d() const { return std::holds_alternative<RenderSnapshot3D>(snap); }
    // The cell's 2D snapshot: a 2D axes', or a polar axes' objects (whose
    // limits and ticks are unused: code drawing a cartesian frame checks
    // snappolar() first).
    const RenderSnapshot* snap2d() const {
        if (const RenderSnapshotPolar* p = snappolar()) return &p->objects;
        return std::get_if<RenderSnapshot>(&snap);
    }
    const RenderSnapshot3D*    snap3d() const { return std::get_if<RenderSnapshot3D>(&snap); }
    const RenderSnapshotPolar* snappolar() const { return std::get_if<RenderSnapshotPolar>(&snap); }
    RenderSnapshot* snap2d() { return const_cast<RenderSnapshot*>(std::as_const(*this).snap2d()); }
    RenderSnapshot3D*    snap3d() { return std::get_if<RenderSnapshot3D>(&snap); }
    RenderSnapshotPolar* snappolar() { return std::get_if<RenderSnapshotPolar>(&snap); }
};

// `f` on the cell's 2D or 3D snapshot, a polar axes' objects standing for it
// (they hold its title, legend and look); for code that reads what both kinds
// have.
template <class F>
decltype(auto) visit_cell(const FigureAxesSnapshot& fa, F&& f) {
    if (const RenderSnapshot3D* s3 = fa.snap3d()) return f(*s3);
    return f(*fa.snap2d());
}

// Monotonic stamp for FigureSnapshot; the render caches' invalidation key
// (addresses could be recycled).
inline unsigned long long next_snapshot_generation() {
    static std::atomic<unsigned long long> counter{0};
    return counter.fetch_add(1, std::memory_order_relaxed) + 1;
}

// What SnapshotBox holds: every axes with its grid slot, captured together.
struct FigureSnapshot {
    std::vector<FigureAxesSnapshot> axes;
    // The grid may outlive its last cell. A clear retires even edits without a cell key.
    std::uint64_t grid_epoch = 1;
    int grid_rows = 0, grid_cols = 0;

    const FigureAxesSnapshot* find_cell(CellId id) const {
        if (id <= 0) return nullptr;
        for (const FigureAxesSnapshot& fa : axes)
            if (fa.slot.cell_id == id) return &fa;
        return nullptr;
    }

    // The 2D axes an edit key names, twins included; null if none.
    const RenderSnapshot* find2d(int key) const {
        if (key >= 0) {
            const auto* fa = find_cell(key);
            return fa ? fa->snap2d() : nullptr;
        }
        for (const FigureAxesSnapshot& fa : axes) {
            for (const TwinSnapshot& t : fa.twins)
                if (fa.slot.key(t.layer) == key) return &t.snap;
        }
        return nullptr;
    }
    RenderSnapshot* find2d(int key) {
        return const_cast<RenderSnapshot*>(std::as_const(*this).find2d(key));
    }
    // The 3D axes at slot `key` (3D axes have no layers).
    const RenderSnapshot3D* find3d(int key) const {
        const auto* fa = find_cell(key);
        return fa ? fa->snap3d() : nullptr;
    }
    RenderSnapshot3D* find3d(int key) {
        return const_cast<RenderSnapshot3D*>(std::as_const(*this).find3d(key));
    }
    // The polar axes at slot `key` (no layers either).
    const RenderSnapshotPolar* findpolar(int key) const {
        const auto* fa = find_cell(key);
        return fa ? fa->snappolar() : nullptr;
    }
    RenderSnapshotPolar* findpolar(int key) {
        return const_cast<RenderSnapshotPolar*>(std::as_const(*this).findpolar(key));
    }
    // `f(key, snapshot)` for every 2D axes, each cell's own before its twins.
    template <class F> void for_each2d(F&& f) const {
        for (const FigureAxesSnapshot& fa : axes)
            if (const RenderSnapshot* s = fa.snap2d()) {
                f(fa.slot.cell_id, *s);
                for (const TwinSnapshot& t : fa.twins) f(fa.slot.key(t.layer), t.snap);
            }
    }
    template <class F> void for_each2d(F&& f) {
        for (FigureAxesSnapshot& fa : axes)
            if (RenderSnapshot* s = fa.snap2d()) {
                f(fa.slot.cell_id, *s);
                for (TwinSnapshot& t : fa.twins) f(fa.slot.key(t.layer), t.snap);
            }
    }

    // 0 = never stamped (never matches a cache, so it rebuilds). `generation`
    // changes on any change; `data_generation` only when plot data changes, so
    // pan/zoom doesn't invalidate the render caches.
    unsigned long long generation      = 0;
    unsigned long long data_generation = 0;

    // Changes on every change except navigation (2D pan/zoom/reset, limits,
    // tick overrides, 3D camera); LayoutStore re-measures on it. Unrecognised
    // changes bump it.
    unsigned long long layout_generation = 0;

    // From FigureOptions::subplot_col_gap/row_gap; gaps between whole subplots.
    float col_gap = 20.0f;
    float row_gap = 20.0f;
    GridSpacing spacing;

    // See FigureMargins.
    FigureMargins margins;

    // See FigureOptions::background.
    Color background = {0.93f, 0.93f, 0.93f, 1.0f};

    // FigureOptions::pick_radius: what the hover hint and a Pick search with.
    float pick_radius = 12.0f;

    // FigureOptions::mathtext; layout, render and export open a MathTextScope with it,
    // and the math font (FigureOptions::math_fontset resolved; "" = the text font).
    bool mathtext = true;
    std::string math_font;

    // Grid weights; empty = equal. Read through grid_weights().
    std::vector<float> col_ratios, row_ratios;

    // Figure-level title.
    std::string suptitle;
    SuptitleOptions suptitle_opts;
    SharedTitles shared_titles;
    FigureLegend legend;
    std::vector<FigureTextPlot> texts;
    std::vector<FigureImagePlot> images;
    FigureStamps stamps;
};

// One plot object's colorbar: the scale it explains and its name. A stepped
// bar (a boundary norm in force) also carries its boundaries and each band's
// colormap position, and vmin/vmax are its first and last boundary.
struct ColorbarRequest {
    Colormap    cmap = Colormap::Viridis;
    float       vmin = 0.0f, vmax = 1.0f;
    std::string name;
    std::vector<double> bounds; // empty: the gradient bar
    std::vector<double> band_t; // bounds.size() - 1 positions
};

// A colormapped object's request, stepped under a boundary norm in force.
template <class O>
ColorbarRequest colorbar_request(const O& opts) {
    ColorbarRequest q{ opts.cmap, opts.vmin, opts.vmax, opts.name, {}, {} };
    if (norm_in_force(opts.norm, opts.vmin, opts.vmax) == ColorNorm::Kind::Boundaries) {
        q.bounds = opts.norm.bounds;
        q.band_t.resize(q.bounds.size() - 1);
        for (std::size_t i = 0; i < q.band_t.size(); ++i) q.band_t[i] = norm_band_t(i, q.band_t.size());
        q.vmin = static_cast<float>(q.bounds.front());
        q.vmax = static_cast<float>(q.bounds.back());
    }
    return q;
}

// A contour's (contour_plot.cpp): a contourf's stepped at its levels in its
// bands' colours; a contour's the gradient over its resolved limits (stepped
// under a boundary norm).
ColorbarRequest contour_colorbar_request(const ContourPlot& p);

// Every colorbar an axes draws: one per requesting object, in call order
// (outward from the frame). Shared by raster and SVG paths.
inline std::vector<ColorbarRequest> find_colorbar_requests(const RenderSnapshot& snap) {
    std::vector<ColorbarRequest> reqs;
    auto add = [&reqs](const auto& opts) {
        if (opts.colorbar) reqs.push_back(colorbar_request(opts));
    };
    for (const ObjectRef& r : call_order(snap)) {
        if (r.kind == PlotKind::Heatmap && snap.heatmaps[r.index].colormapped())
            add(snap.heatmaps[r.index].opts);
        else if (r.kind == PlotKind::ScatterZ) add(snap.scatter_z[r.index].opts);
        else if (r.kind == PlotKind::Quiver && snap.quivers[r.index].colormapped())
            add(snap.quivers[r.index].opts);
        else if (r.kind == PlotKind::HeatmapTri) add(snap.heatmap_tris[r.index].opts);
        else if (r.kind == PlotKind::Contour && snap.contours[r.index].opts.colorbar && snap.contours[r.index].geom)
            reqs.push_back(contour_colorbar_request(snap.contours[r.index]));
    }
    return reqs;
}

// 3D: colorbars are drawn beside the cell, not in the scene. The axes' own
// kinds come first, in call order, then each plane's. bar3d has no colormap.
// Each range is the resolved one.
inline std::vector<ColorbarRequest> find_colorbar_requests(const RenderSnapshot3D& snap) {
    std::vector<ColorbarRequest> reqs;
    // Stepped under a boundary norm in force.
    auto add = [&reqs](const auto& opts, double lo, double hi) {
        struct { Colormap cmap; float vmin, vmax; const std::string& name; const ColorNorm& norm; } o{
            opts.cmap, static_cast<float>(lo), static_cast<float>(hi), opts.name, opts.norm };
        reqs.push_back(colorbar_request(o));
    };
    for (const ObjectRef& r : call_order(snap)) {
        double lo = 0.0, hi = 1.0;
        switch (r.kind) {
            case PlotKind::Surface: {
                // Only with `colormap` on.
                const auto& sp = snap.surfaces[r.index];
                if (!sp.opts.colorbar || !sp.opts.colormap) break;
                surface_value_range(sp, lo, hi);
                add(sp.opts, lo, hi);
                break;
            }
            case PlotKind::Isosurface:
            case PlotKind::IsosurfaceTet: {
                const auto& s = snap.isosurface_at(r.kind, r.index);
                if (!s.opts.colorbar || !s.opts.colormap) break;
                const auto vc = isosurface_coloring(s);
                add(s.opts, vc.vmin, vc.vmax);
                break;
            }
            case PlotKind::Volume: {
                const auto& s = snap.volumes[r.index];
                if (!s.opts.colorbar) break;
                const auto vc = volume_coloring(s);
                add(s.opts, vc.vmin, vc.vmax);
                break;
            }
            case PlotKind::Scatter3D: {
                // Only with a `colors` vector.
                const auto& sc = snap.scatter3d[r.index];
                if (!sc.opts.colorbar || !sc.colormapped()) break;
                scatter3d_value_range(sc, lo, hi);
                add(sc.opts, lo, hi);
                break;
            }
            case PlotKind::Line3D: {
                // As scatter3d.
                const auto& lp = snap.lines3d[r.index];
                if (!lp.opts.colorbar || !lp.colormapped()) break;
                line3d_value_range(lp, lo, hi);
                add(lp.opts, lo, hi);
                break;
            }
            case PlotKind::SurfaceTri: {
                // As scatter3d.
                const auto& sm = snap.surface_tri[r.index];
                if (!sm.opts.colorbar || !sm.colormapped()) break;
                surface_tri_value_range(sm, lo, hi);
                add(sm.opts, lo, hi);
                break;
            }
            case PlotKind::Quiver3D: {
                // With `c`.
                const auto& qp = snap.quivers3d[r.index];
                if (!qp.opts.colorbar || !qp.colormapped()) break;
                quiver3d_value_range(qp, lo, hi);
                add(qp.opts, lo, hi);
                break;
            }
            default: break;
        }
    }
    for (const auto& pl : snap.planes) {
        auto one = find_colorbar_requests(pl.sheet);
        reqs.insert(reqs.end(), one.begin(), one.end());
    }
    return reqs;
}

} // namespace sextant
