#pragma once
// Plot object <-> public data struct, shared by Axes, Plane2D and Axes3D: the
// read-back conversions here, the set_*_data() bodies in each source file.
#include "sextant/axes3d.h"
#include "object_remove.h"
#include "plot_objects.h"
#include "contour_plot.h"
#include "rich_text.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace sextant::read_back {
    // A set_*_data() span, owned by the plot object from here on.
    template <typename T>
    std::vector<T> own(std::span<const T> s) { return std::vector<T>(s.begin(), s.end()); }

    // Whether a stored axis still holds exactly these values.
    template <typename T>
    bool same(const std::vector<T>& a, std::span<const T> b) { return std::ranges::equal(a, b); }

    // The i-th object of a kind; `who` names the getter or setter in the error.
    template <typename V>
    auto at(V& v, std::size_t i, const char* who) -> decltype(v[i]) {
        if (i >= v.size())
            throw std::out_of_range(std::string(who) + ": index " + std::to_string(i)
                                    + " out of range, count is " + std::to_string(v.size()));
        return v[i];
    }

    // set_<kind>_visible(): the flag, with a fresh visible_stamp so a Data-panel
    // style edit made before it keeps it (assign_plot_opts()).
    template <typename V>
    void set_visible(V& v, std::size_t i, bool visible, const char* who) {
        auto& p = at(v, i, who);
        visible_flag(p.opts) = visible;
        p.visible_stamp = next_snapshot_generation();
    }

    template <typename V>
    bool visible(const V& v, std::size_t i, const char* who) { return object_shown(at(v, i, who)); }

    // The per-kind work of zorder()/set_zorder(), outside any lambda (Clang 18 crashes on
    // `if constexpr (requires ...)` inside a capturing generic lambda). A kind without a
    // zorder (a 2D text) gives nothing / false.
    template <class H, class V>
    std::optional<int> zorder_at(const V& v, std::size_t i) {
        if constexpr (requires { v[0].opts.zorder; } || requires(H& h) { h.bars3d; })
            return zorder_field(v[i].opts);
        else return std::nullopt;
    }

    template <class H, class V>
    bool store_zorder(V& v, std::size_t i, int z) {
        if constexpr (requires { v[0].opts.zorder; } || requires(H& h) { h.bars3d; }) {
            zorder_field(v[i].opts) = z;
            v[i].zorder_stamp = next_snapshot_generation();
            return true;
        } else {
            return false;
        }
    }

    // set_zorder(): the object by id, with a fresh
    // zorder_stamp so a Data-panel style edit made before it keeps it
    // (assign_plot_opts()). A 2D text, an unknown id or a stale one warns and gives false.
    template <class H>
    bool set_zorder(H& holder, ObjectId id, int z, const char* who) {
        const auto at = holder.find_object(id);
        const bool done = at && with_kind(holder, at->kind, [index = at->index, z](auto& v) {
            return store_zorder<H>(v, index, z);
        }, false);
        if (!done) object_remove::warn_missing(who, "object", id);
        return done;
    }

    template <class H>
    std::optional<int> zorder(const H& holder, ObjectId id, const char* who) {
        const auto at = holder.find_object(id);
        std::optional<int> z;
        if (at)
            z = with_kind(holder, at->kind, [index = at->index](const auto& v) {
                return zorder_at<H>(v, index);
            }, std::optional<int>{});
        if (!z) object_remove::warn_missing(who, "object", id);
        return z;
    }

    // For set_*_data(): error bars, hint_labels, marker sizes and bar columns stay while the
    // point count (a grid's shape) is unchanged and are dropped otherwise, as
    // they would no longer line up. Then takes a fresh data_stamp.
    template <typename P>
    void keep_aligned(P& p, bool same_shape) {
        if (!same_shape) {
            if constexpr (requires { p.err; }) p.err = {};
            p.opts.hint_labels.clear();
            if constexpr (requires { p.sizes; }) p.sizes = std::vector<double>{};
            if constexpr (requires { p.bottom; }) p.bottom = std::vector<double>{};
            if constexpr (requires { p.widths; }) {
                p.widths = std::vector<double>{};
                p.colors = std::vector<Color>{};
            }
        }
        p.data_stamp = next_snapshot_generation();
    }

    // Per-point marker sizes for `n` points (ScatterOptions::sizes): empty, or
    // exactly one per point. Values are not checked: NaN or <= 0 hides a point.
    inline void check_sizes(const std::vector<double>& sizes, std::size_t n, const char* who) {
        if (!sizes.empty() && sizes.size() != n)
            throw std::invalid_argument(std::string(who) + ": sizes must be empty or one per point (got "
                                        + std::to_string(sizes.size()) + " for "
                                        + std::to_string(n) + " points)");
    }

    template<class Bars>
    void check_bar_columns(const Bars& b, std::size_t n, const char* who) {
        if (!b.widths.empty() && b.widths.size() != n)
            throw std::invalid_argument(std::string(who) + ": widths must be empty or one per bar");
        if (!b.colors.empty() && b.colors.size() != n)
            throw std::invalid_argument(std::string(who) + ": colors must be empty or one per bar");
        for (double w : b.widths)
            if (w < 0 || std::isinf(w))
                throw std::invalid_argument(std::string(who) + ": widths must be finite and nonnegative or NaN");
    }

    // Bar bases for `n` bars (BarOptions::bottom): empty, one value for every
    // bar, or one per bar; returned one per bar (or empty).
    inline std::vector<double> take_bottom(std::vector<double> bottom, std::size_t n, const char* who) {
        if (bottom.size() == 1 && n != 1) return std::vector<double>(n, bottom[0]);
        if (!bottom.empty() && bottom.size() != n)
            throw std::invalid_argument(std::string(who) + ": bottom must be empty, one value or one per bar (got "
                                        + std::to_string(bottom.size()) + " for "
                                        + std::to_string(n) + " bars)");
        return bottom;
    }

    // The caller's ErrorBar / ErrorBar3D, copied for `n` points: each span empty
    // or one entry per point, else throws. Values are not checked (see ErrorBar).
    inline CowVec<double> take_err_span(std::span<const double> s, std::size_t n, const char* who,
                                        const char* field) {
        if (!s.empty() && s.size() != n)
            throw std::invalid_argument(std::string(who) + ": err." + field + " has "
                                        + std::to_string(s.size()) + " entries, need one per point ("
                                        + std::to_string(n) + ")");
        return CowVec<double>(std::vector<double>(s.begin(), s.end()));
    }

    inline ErrorBarStore take_error_bars(const ErrorBar& eb, std::size_t n, const char* who) {
        ErrorBarStore d;
        d.x_cap_lo = take_err_span(eb.x_cap_lo, n, who, "x_cap_lo");
        d.x_cap_hi = take_err_span(eb.x_cap_hi, n, who, "x_cap_hi");
        d.x_box_lo = take_err_span(eb.x_box_lo, n, who, "x_box_lo");
        d.x_box_hi = take_err_span(eb.x_box_hi, n, who, "x_box_hi");
        d.y_cap_lo = take_err_span(eb.y_cap_lo, n, who, "y_cap_lo");
        d.y_cap_hi = take_err_span(eb.y_cap_hi, n, who, "y_cap_hi");
        d.y_box_lo = take_err_span(eb.y_box_lo, n, who, "y_box_lo");
        d.y_box_hi = take_err_span(eb.y_box_hi, n, who, "y_box_hi");
        return d;
    }

    inline ErrorBar3DStore take_error_bars3d(const ErrorBar3D& eb, std::size_t n, const char* who) {
        ErrorBar3DStore d;
        d.cap_lo[0] = take_err_span(eb.x_cap_lo, n, who, "x_cap_lo");
        d.cap_hi[0] = take_err_span(eb.x_cap_hi, n, who, "x_cap_hi");
        d.box_lo[0] = take_err_span(eb.x_box_lo, n, who, "x_box_lo");
        d.box_hi[0] = take_err_span(eb.x_box_hi, n, who, "x_box_hi");
        d.cap_lo[1] = take_err_span(eb.y_cap_lo, n, who, "y_cap_lo");
        d.cap_hi[1] = take_err_span(eb.y_cap_hi, n, who, "y_cap_hi");
        d.box_lo[1] = take_err_span(eb.y_box_lo, n, who, "y_box_lo");
        d.box_hi[1] = take_err_span(eb.y_box_hi, n, who, "y_box_hi");
        d.cap_lo[2] = take_err_span(eb.z_cap_lo, n, who, "z_cap_lo");
        d.cap_hi[2] = take_err_span(eb.z_cap_hi, n, who, "z_cap_hi");
        d.box_lo[2] = take_err_span(eb.z_box_lo, n, who, "z_box_lo");
        d.box_hi[2] = take_err_span(eb.z_box_hi, n, who, "z_box_hi");
        return d;
    }

    inline ErrorBarData to_data(const ErrorBarStore& e) {
        return { e.x_cap_lo.get(), e.x_cap_hi.get(), e.x_box_lo.get(), e.x_box_hi.get(),
                 e.y_cap_lo.get(), e.y_cap_hi.get(), e.y_box_lo.get(), e.y_box_hi.get() };
    }

    inline ErrorBar3DData to_data(const ErrorBar3DStore& e) {
        return { e.cap_lo[0].get(), e.cap_hi[0].get(), e.box_lo[0].get(), e.box_hi[0].get(),
                 e.cap_lo[1].get(), e.cap_hi[1].get(), e.box_lo[1].get(), e.box_hi[1].get(),
                 e.cap_lo[2].get(), e.cap_hi[2].get(), e.box_lo[2].get(), e.box_hi[2].get() };
    }

    inline void check_box_line(const ErrorBarOptions& style, const char* who) {
        if (!(style.box_line >= 0.0f) || !std::isfinite(style.box_line))
            throw std::invalid_argument(std::string(who) + ": errorbar.box_line must be finite and >= 0");
    }

    // Validate identity and component against the caller's graph, not current
    // visibility, naming or style: those can all change after legend().
    struct LegendSource {
        bool supported = true;
        std::size_t components = 0;
    };
    using LegendSources = std::unordered_map<ObjectId, LegendSource>;

    inline LegendSource legend_source(const auto& sheet, PlotKind kind, std::size_t i) {
        switch (kind) {
            case PlotKind::Text: case PlotKind::Heatmap: case PlotKind::HeatmapTri:
            case PlotKind::Contour: case PlotKind::Volume:
                return {false, 0};
            default: break;
        }
        if constexpr (requires { sheet.stacks; }) {
            if (kind == PlotKind::Stack) return {true, sheet.stacks[i].layer_count()};
            if (kind == PlotKind::BarStack) return {true, sheet.bar_stacks[i].layer_count()};
            if (kind == PlotKind::Pie) return {true, sheet.pies[i].values.size()};
        }
        return {};
    }

    inline void add_legend_sources(LegendSources& sources, const auto& sheet) {
        std::span<const PlotKind> kinds = kPlotKinds2D;
        if constexpr (requires { sheet.bars3d; }) kinds = kPlotKinds3D;
        for (PlotKind kind : kinds)
            with_kind(sheet, kind, [&](const auto& v) {
                for (std::size_t i = 0; i < v.size(); ++i)
                    if (v[i].id != 0 && v[i].id != kNoObject)
                        sources.emplace(v[i].id, legend_source(sheet, kind, i));
                return true;
            }, false);
    }

    inline void check_legend(const LegendOptions& opts, bool mathtext, const auto& collect_sources,
                             const char* scope = "cell") {
        if (opts.ncols < 0) throw std::invalid_argument("legend: ncols must be non-negative");
        if (!std::isfinite(opts.fontsize) || (opts.title_fontsize &&
            (!std::isfinite(*opts.title_fontsize) || *opts.title_fontsize <= 0)))
            throw std::invalid_argument("legend: fontsize must be finite and title_fontsize finite and positive");
        if (!std::isfinite(opts.margin) || !std::isfinite(opts.offset_x) || !std::isfinite(opts.offset_y))
            throw std::invalid_argument("legend: margin and offsets must be finite");
        if ((opts.anchor_x && !std::isfinite(*opts.anchor_x)) || (opts.anchor_y && !std::isfinite(*opts.anchor_y)))
            throw std::invalid_argument("legend: anchor coordinates must be finite");
        if (opts.entries && !opts.entries->empty()) {
            LegendSources sources;
            collect_sources(sources);
            for (const auto& entry : *opts.entries) {
                const auto it = sources.find(entry.id);
                if (it == sources.end()) throw std::invalid_argument(std::string("legend: object not found in this ") + scope);
                if (!it->second.supported) throw std::invalid_argument("legend: object has no legend key");
                if (entry.component && *entry.component >= it->second.components)
                    throw std::invalid_argument("legend: invalid component for object");
            }
        }
        if (warn_math(mathtext, "legend", opts.title) || !opts.entries) return;
        for (const auto& entry : *opts.entries)
            if (entry.label && warn_math(mathtext, "legend", *entry.label)) break;
    }

    // LineOptions::markersize: finite and >= 0.
    inline void check_markersize(float size, const char* who) {
        if (!(size >= 0.0f) || !std::isfinite(size))
            throw std::invalid_argument(std::string(who) + ": markersize must be finite and >= 0");
    }

    // The same values bit for bit (NaN never equal): whether a setter without
    // `tri` may keep the triangles it holds.
    inline bool same_values(std::span<const double> a, std::span<const double> b) {
        return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin());
    }

    // set_*_errorbar(): object p's error bars replaced (an empty one removes them),
    // checked against its current point count; a fresh data_stamp, as a data edit.
    template <typename P>
    void set_errorbar(P& p, const ErrorBar& eb, std::size_t points, const char* who) {
        p.err = take_error_bars(eb, points, who);
        p.data_stamp = next_snapshot_generation();
    }

    template <typename P>
    void set_errorbar3d(P& p, const ErrorBar3D& eb, std::size_t points, const char* who) {
        p.err = take_error_bars3d(eb, points, who);
        p.data_stamp = next_snapshot_generation();
    }

    // set_<kind>_options(): object p's options replaced by `o` (already checked,
    // its data-like fields moved out), keeping p's hint_labels (data, edited
    // with the points) and, where `o` leaves it unset, p's color. A fresh
    // opts_stamp drops Style-panel edits made before the call; data_stamp,
    // ObjectId and index stay.
    template <typename P, typename O>
    void replace_opts(P& p, O o) {
        if constexpr (requires { o.hint_labels; }) o.hint_labels = std::move(p.opts.hint_labels);
        if constexpr (requires { o.color.has_value(); })
            if (!o.color) o.color = p.opts.color;
        p.opts = std::move(o);
        p.opts_stamp = next_snapshot_generation();
    }

    inline LineData     to_data(const LinePlot& p)     { return { p.x.get(), p.y.get() }; }
    inline ScatterData  to_data(const ScatterPlot& p)  {
        return { p.x.get(), p.y.get(), p.sizes.get() };
    }
    inline ScatterZData to_data(const ScatterZPlot& p) {
        return { p.x.get(), p.y.get(), p.z.get(), p.sizes.get() };
    }
    inline BarData      to_data(const BarPlot& p)      {
        return { p.centers.get(), p.heights.get(), p.bottom.get(), p.widths.get(), p.colors.get() };
    }

    inline HeatmapData to_data(const HeatmapPlot& p) {
        return { std::vector<double>(p.data.begin(), p.data.end()),
                 p.cols, p.rows, p.xrange, p.yrange, p.channels, p.x_edges.get(), p.y_edges.get() };
    }

    inline Bar3DData to_data(const Bar3DPlot& p) {
        return { p.orient, p.u.get(), p.v.get(), p.heights.get(), p.bottoms.get() };
    }

    inline SurfaceData to_data(const SurfacePlot& p) {
        return { p.orient, p.u.get(), p.v.get(), p.heights.get() };
    }

    inline IsosurfaceData to_data(const IsosurfacePlot& p) {
        return { p.x.get(), p.y.get(), p.z.get(), p.values.get(), p.levels.get() };
    }

    inline VolumeData to_data(const VolumePlot& p) {
        return { p.x.get(), p.y.get(), p.z.get(), p.values.get() };
    }

    inline IsosurfaceTetData to_data(const IsosurfaceTetPlot& p) {
        return { p.x.get(), p.y.get(), p.z.get(), p.values.get(), p.tets.get(), p.levels.get() };
    }

    inline SurfaceTriData to_data(const SurfaceTriPlot& p) {
        return { p.x.get(), p.y.get(), p.z.get(), p.tri.get(), p.colors.get() };
    }

    inline Scatter3DData to_data(const Scatter3DPlot& p) {
        return { p.x.get(), p.y.get(), p.z.get(), p.colors.get(), p.sizes.get() };
    }

    inline Line3DData to_data(const Line3DPlot& p) {
        return { p.x.get(), p.y.get(), p.z.get(), p.colors.get() };
    }

    // A fill's three columns, one value each per point.
    inline void check_fill(std::size_t nx, std::size_t n1, std::size_t n2, const char* who) {
        if (n1 != nx || n2 != nx)
            throw std::invalid_argument(std::string(who) + ": x, y1 and y2 must have the same length");
    }

    // FillOptions::exclude for `n` points, as the column the plot keeps (1 =
    // excluded): empty, or one per point.
    inline std::vector<double> take_exclude(const std::vector<bool>& exclude, std::size_t n,
                                            const char* who) {
        if (!exclude.empty() && exclude.size() != n)
            throw std::invalid_argument(std::string(who) + ": exclude must be empty or one per point (got "
                                        + std::to_string(exclude.size()) + " for "
                                        + std::to_string(n) + " points)");
        std::vector<double> out(exclude.size());
        for (std::size_t i = 0; i < out.size(); ++i) out[i] = exclude[i] ? 1.0 : 0.0;
        return out;
    }

    inline BarStackData to_data(const BarStackPlot& p) {
        BarStackData d{ p.x.get(), {}, p.bottom.get() };
        d.heights.reserve(p.heights.size());
        for (const CowVec<double>& h : p.heights) d.heights.push_back(h.get());
        return d;
    }

    inline StackData to_data(const StackPlot& p) {
        StackData d{ p.x.get(), {} };
        d.ys.reserve(p.ys.size());
        for (const CowVec<double>& y : p.ys) d.ys.push_back(y.get());
        return d;
    }

    inline FillData to_data(const FillPlot& p) {
        std::vector<bool> exclude(p.exclude.size());
        for (std::size_t i = 0; i < exclude.size(); ++i) exclude[i] = p.excluded(i);
        return { p.x.get(), p.y1.get(), p.y2.get(), std::move(exclude) };
    }

    // A quiver's anchors in one of two forms: x, y, u and v one value each per
    // arrow; or the grid, matplotlib's 1D X and Y against 2D U and V: x one value
    // per column, y one per row, u and v row-major, `u[i * cols + j]` at
    // `(x[j], y[i])`. The grid is expanded into one anchor per arrow (`x`, `y`);
    // the point form leaves them empty (`grid` false). The two forms agree only
    // on a 1x1 grid, which is the same arrow either way. Other lengths throw.
    struct QuiverAnchors {
        bool grid = false;
        std::vector<double> x, y;
    };

    inline QuiverAnchors quiver_anchors(std::span<const double> x, std::span<const double> y,
                                        std::size_t nu, std::size_t nv, const char* who) {
        QuiverAnchors a;
        if (y.size() == x.size() && nu == x.size() && nv == x.size()) return a;
        if (nv == nu && !x.empty() && !y.empty() && nu / x.size() == y.size() && nu % x.size() == 0) {
            a.grid = true;
            a.x.reserve(nu);
            a.y.reserve(nu);
            for (const double yi: y)
                for (const double xj: x) {
                    a.x.push_back(xj);
                    a.y.push_back(yi);
                }
            return a;
        }
        throw std::invalid_argument(std::string(who) + ": x, y, u and v must have the same length, or u and v "
                                    "one value per grid point (x.size() * y.size()) for x per column and y per "
                                    "row (got " + std::to_string(x.size()) + ", " + std::to_string(y.size()) + ", "
                                    + std::to_string(nu) + ", " + std::to_string(nv) + ")");
    }

    // A quiver's colour values: none, or one per arrow.
    inline void check_quiver_c(std::size_t nc, std::size_t n, const char* who) {
        if (nc != 0 && nc != n)
            throw std::invalid_argument(std::string(who) + ": c must be empty or one per arrow (got "
                                        + std::to_string(nc) + " for " + std::to_string(n) + " arrows)");
    }

    inline Quiver3DData to_data(const Quiver3DPlot& p) {
        return { p.x.get(), p.y.get(), p.z.get(), p.u.get(), p.v.get(), p.w.get(), p.c.get() };
    }

    inline QuiverData to_data(const QuiverPlot& p) {
        return { p.x.get(), p.y.get(), p.u.get(), p.v.get(), p.c.get() };
    }

    inline AxLineData to_data(const AxLinePlot& p) {
        return { p.value, p.mode, p.x, p.y, p.x2, p.y2, p.slope };
    }

    // A sloped line's numbers: finite, and for two points not the same point.
    inline void check_axline_sloped(const AxLineData& d, const char* who) {
        const bool two = d.mode == AxLineMode::TwoPoints;
        for (double v : {d.x.v, d.y.v, d.slope}) {
            if (!std::isfinite(v))
                throw std::invalid_argument(std::string(who) + ": the point and slope must be finite");
        }
        if (two) {
            if (!std::isfinite(d.x2.v) || !std::isfinite(d.y2.v))
                throw std::invalid_argument(std::string(who) + ": the points must be finite");
            if (d.x.space == d.x2.space && d.y.space == d.y2.space && d.x.v == d.x2.v && d.y.v == d.y2.v)
                throw std::invalid_argument(std::string(who) + ": the two points must differ");
        }
    }
    inline AxSpanData to_data(const AxSpanPlot& p) { return { p.lo, p.hi }; }

    // A polygon: one y per x, at least three vertices, all finite.
    inline void check_poly(std::span<const double> x, std::span<const double> y, const char* who) {
        if (x.size() != y.size())
            throw std::invalid_argument(std::string(who) + ": x and y must have the same length");
        if (x.size() < 3)
            throw std::invalid_argument(std::string(who) + ": a polygon needs at least 3 vertices");
        for (std::size_t i = 0; i < x.size(); ++i)
            if (!std::isfinite(x[i]) || !std::isfinite(y[i]))
                throw std::invalid_argument(std::string(who) + ": vertices must be finite");
    }

    // A heatmap_tri()'s vertices: x and y finite, values one per vertex (NaN
    // allowed: it leaves out the vertex's triangles), at least three.
    inline void check_tri_vertices(std::span<const double> x, std::span<const double> y,
                                   std::span<const double> values, const char* who) {
        const std::string w = who;
        if (y.size() != x.size() || values.size() != x.size())
            throw std::invalid_argument(w + ": x, y and values must be the same length");
        if (x.size() < 3)
            throw std::invalid_argument(w + ": a triangle mesh needs at least three vertices");
        for (std::size_t i = 0; i < x.size(); ++i)
            if (!std::isfinite(x[i]) || !std::isfinite(y[i]))
                throw std::invalid_argument(w + ": x and y must be finite");
    }

    // Explicit topology over `n` vertices, as Axes3D::surface_tri() checks it.
    inline void check_tri_indices(std::span<const std::uint32_t> tri, std::size_t n, const char* who) {
        const std::string w = who;
        if (tri.empty())
            throw std::invalid_argument(w + ": tri must name at least one triangle");
        if (tri.size() % 3 != 0)
            throw std::invalid_argument(w + ": tri must be a multiple of three -- three vertex "
                                            "indices per triangle, row-major");
        for (const std::uint32_t i : tri)
            if (static_cast<std::size_t>(i) >= n)
                throw std::invalid_argument(w + ": every index in tri must be less than the vertex count");
    }

    // A circle's or wedge's centre and radius: finite, r > 0, and a Data
    // radius (measured along the axes) needs a Data centre.
    inline void check_round(const Pos& cx, const Pos& cy, const Pos& r, const char* who) {
        if (!std::isfinite(cx.v) || !std::isfinite(cy.v) || !std::isfinite(r.v))
            throw std::invalid_argument(std::string(who) + ": centre and radius must be finite");
        if (!(r.v > 0.0))
            throw std::invalid_argument(std::string(who) + ": the radius must be positive");
        if (r.space == Coords::Data && (cx.space != Coords::Data || cy.space != Coords::Data))
            throw std::invalid_argument(std::string(who) + ": a radius in data units needs a centre in data units");
    }

    // A wedge: a round shape, finite angles, and a hole in [0, r) (in r's space).
    inline void check_wedge(const Pos& cx, const Pos& cy, const Pos& r, double theta1, double theta2,
                            double inner, const char* who) {
        check_round(cx, cy, r, who);
        if (!std::isfinite(theta1) || !std::isfinite(theta2) || !std::isfinite(inner))
            throw std::invalid_argument(std::string(who) + ": angles and the inner radius must be finite");
        if (inner < 0.0 || inner >= r.v)
            throw std::invalid_argument(std::string(who) + ": the inner radius must be in [0, r)");
    }

    // A pie's data: values finite and >= 0 with a positive sum (at most 1 when
    // not normalized), labels and explode empty or one per value, explode
    // finite and >= 0.
    inline void check_pie(std::span<const double> values, std::span<const std::string> labels,
                          std::span<const double> explode, bool normalize, const char* who) {
        const std::string w(who);
        double sum = 0.0;
        for (const double v : values) {
            if (!std::isfinite(v) || v < 0.0)
                throw std::invalid_argument(w + ": every value must be finite and >= 0");
            sum += v;
        }
        if (!(sum > 0.0)) throw std::invalid_argument(w + ": the values must sum to more than 0");
        if (!normalize && sum > 1.0 + 1e-9)
            throw std::invalid_argument(w + ": without normalize the values are fractions, summing to at most 1");
        if (!labels.empty() && labels.size() != values.size())
            throw std::invalid_argument(w + ": labels needs one per value, or none");
        if (!explode.empty() && explode.size() != values.size())
            throw std::invalid_argument(w + ": explode needs one per value, or none");
        for (const double e : explode)
            if (!std::isfinite(e) || e < 0.0)
                throw std::invalid_argument(w + ": every explode must be finite and >= 0");
    }

    inline PieData to_data(const PiePlot& p) { return { p.values.get(), p.labels, p.explode }; }

    inline PolyData   to_data(const PolyPlot& p)   { return { p.x.get(), p.y.get() }; }
    inline HeatmapTriData to_data(const HeatmapTriPlot& p) {
        return { p.x.get(), p.y.get(), p.values.get(), p.tri.get() };
    }
    inline ContourData to_data(const ContourPlot& p) {
        return { p.x.get(), p.y.get(), p.z.get(), p.geom ? p.geom->levels : std::vector<double>{}, p.opts.filled };
    }
    inline CircleData to_data(const CirclePlot& p) { return { p.cx, p.cy, p.r }; }
    inline WedgeData  to_data(const WedgePlot& p)  {
        return { p.cx, p.cy, p.r, p.theta1, p.theta2, p.inner };
    }

    // A reference line's or span's numbers (value or ends, `from`, `to`) must
    // be finite.
    inline void check_reference(std::initializer_list<double> vs, const char* who) {
        for (double v : vs)
            if (!std::isfinite(v))
                throw std::invalid_argument(std::string(who) + ": values, from and to must be finite");
    }

    // A text, as Axes and Axes3D read it.
    inline TextData to_data(const TextPlot& p) {
        const TextContent& c = p.content;
        return { c.text, c.x, c.y, c.arrow, c.px, c.py };
    }

    inline Text3DData to_data3d(const TextPlot& p) {
        const TextContent& c = p.content;
        return { c.text, c.x.v, c.y.v, c.z, c.x.space == Coords::Fraction, c.arrow, c.dx, c.dy };
    }

    inline TextContent content_of(const TextData& d) {
        TextContent c;
        c.text = d.text;
        c.x = d.x;
        c.y = d.y;
        c.arrow = d.arrow;
        c.px = d.px;
        c.py = d.py;
        return c;
    }

    // `who` names the setter in the error.
    inline TextContent content_of(const Text3DData& d, const char* who) {
        if (d.arrow && d.in_frame)
            throw std::invalid_argument(std::string(who) + ": a text with an arrow is placed in "
                                        "the scene, not in the frame (arrow and in_frame both set)");
        TextContent c;
        c.text = d.text;
        c.x = d.in_frame ? Pos::fraction(d.x) : Pos(d.x);
        c.y = d.in_frame ? Pos::fraction(d.y) : Pos(d.y);
        c.z = d.z;
        c.arrow = d.arrow;
        c.dx = d.dx;
        c.dy = d.dy;
        return c;
    }

    // Every number a text is placed by must be finite.
    inline void check_text(const TextContent& c, const char* who) {
        for (double v : { c.x.v, c.y.v, c.z, c.px, c.py, c.dx, c.dy })
            if (!std::isfinite(v))
                throw std::invalid_argument(std::string(who) + ": text coordinates must be finite");
    }
} // namespace sextant::read_back
