#pragma once
// Internal header — defines Axes::Impl.
#include "sextant/axes.h"
#include "sextant/style.h"
#include "color_cycle.h"
#include "plot_objects.h"
#include "tick.h"
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace sextant {

struct ResolvedLimits;
struct AxesEdit;
struct ScaledAxes;

struct Axes::Impl {
    std::vector<LinePlot>     lines;
    std::vector<ScatterPlot>  scatters;
    std::vector<BarPlot>      bars;
    std::vector<HeatmapPlot>  heatmaps;
    std::vector<ScatterZPlot> scatter_z;
    std::vector<TextPlot>     texts;
    std::vector<InsetIndicator> indicators;
    std::vector<AxLinePlot>   axlines;
    std::vector<AxSpanPlot>   axspans;
    std::vector<FillPlot>     fills;
    std::vector<QuiverPlot>   quivers;
    std::vector<PolyPlot>     polys;
    std::vector<CirclePlot>   circles;
    std::vector<WedgePlot>    wedges;
    std::vector<PiePlot>      pies;      // Axes only (a plane has none)
    std::vector<HeatmapTriPlot> heatmap_tris;
    std::vector<ContourPlot>    contours;
    std::vector<StackPlot>      stacks;
    std::vector<BarStackPlot>   bar_stacks;

    // The figure's FigureOptions::mathtext, set when the figure makes this
    // axes; only warn_math() reads it (drawing reads the snapshot's).
    bool mathtext = true;

    // What an unset `color` takes, at ingest. A plane's sheet shares its
    // Axes3D's (see Axes3D::plane()); cla() of the sheet keeps it.
    std::shared_ptr<ColorCycle> cycle = std::make_shared<ColorCycle>();

    // Font sizes for these live in axes_style, so the panel edits them via AxesEdit.
    std::string   title, xtitle, ytitle;
    TitleStamps   title_stamps;
    bool          grid_enabled    = false;
    GridOptions   grid_opts;
    bool          legend_enabled  = false;
    bool          legend_reverse  = false;
    LegendOptions   legend_opts;
    ColorbarOptions colorbar_opts;
    AxesStyle     axes_style;

    // Axis limits (auto = follow the data)
    double xmin = 0, xmax = 1;
    double ymin = 0, ymax = 1;
    bool   xlim_auto = true;
    bool   ylim_auto = true;
    double xmargin = kAutoScalePad, ymargin = kAutoScalePad;
    int xtick_count = kDefaultTickCount, ytick_count = kDefaultTickCount;
    LimitStamps limit_stamps;
    StyleStamps style_stamps;

    // set_xscale()/set_yscale(). A plane's sheet keeps Linear (Plane2D has no
    // scale), so ingest_heatmap() only refuses on an Axes.
    AxisScale xscale, yscale;

    // The figure that made this axes (its process-unique figure id, never
    // reused, unlike an address); sharex() refuses another figure's axes. 0 for
    // a plane's sheet or a detached axes.
    std::uint64_t owner = 0;
    std::weak_ptr<class Figure> figure;
    CellId cell_id = 0;
    std::optional<AxesRect> rect;
    int cell_zorder = 0;
    CellStamps cell_stamps;
    // Hosts share their figure's descending counter, even if retained after close.
    std::shared_ptr<int> next_twin_key;
    int twin_key = 0;

    // sharex()/sharey(). A group owns one axis' value domain:
    // its limits (lo, hi, auto), their stamp, its margin and scale. Every
    // member holds the same copy of those fields, so readers stay per-axes;
    // whatever writes them on one member copies them to the rest
    // (sync_shared_x/y()). Members leave in ~Axes(); cla() keeps membership.
    struct ShareGroup {
        unsigned long long id = 0;   // process-unique; RenderSnapshot::xshare/yshare
        std::vector<Impl*> members;
    };
    std::shared_ptr<ShareGroup> xshare, yshare;

    // Copy this axes' shared x (y) fields to the other members of its group.
    void sync_shared_x() const;
    void sync_shared_y() const;
    // Take the shared fields from another member, if there is one (cla()).
    void adopt_shared_x();
    void adopt_shared_y();
    void leave_groups();
    void detach();
    // A new ticks stamp for the x (y) axis, the same on every member of its
    // group: the scale is the group's, and each member replays its own copy of
    // a panel scale edit (FigureEditBox::journal_shared()), so one member's
    // setter must reject it on all.
    void stamp_ticks(bool x);
    // sharex() (x) / sharey() on `other`; see Axes::sharex().
    bool check_share(const Impl& other, bool x, const char* who) const;
    void share(Impl& other, bool x, const char* who);
    // The limits as layout resolves them: a shared axis over its whole group.
    ResolvedLimits resolve_live() const;
    // A panel edit replayed on the caller thread: applied (minus a scale the
    // group can't take), then the group follows. Defined in figure.cpp.
    void apply_shared_edit(const AxesEdit& e);
    // The same for a journal style entry: a scale keeps the set limits (the
    // limit lane carries its reset; ScaleLimits::Keep). Returns the axes whose
    // scale it wrote (drop_unplaceable_limits()).
    ScaledAxes replay_shared_edit(const AxesEdit& e);

    // twinx()/twiny(). The host owns its twins; a twin points
    // back at it (null once the host is gone, see ~Axes()) and is its layer
    // (kLayerTwinX/Y) of the cell. A twin shares the host's color cycle, and
    // its title, legend and colorbar setters write the host's (cell()).
    Impl* host = nullptr;
    int layer = 0;
    std::shared_ptr<Axes> twin_x, twin_y;
    std::shared_ptr<SecondaryAxis> secondary_x, secondary_y;
    detail::SecondaryData* secondary_at(bool x) const {
        const auto& edge = x ? secondary_x : secondary_y;
        return edge ? edge->data_.get() : nullptr;
    }
    std::shared_ptr<SecondaryAxis> make_secondary(bool x, AxisTransform transform);
    void clear_secondary();
    Impl& cell() { return host ? *host : *this; }
    const Impl& cell() const { return host ? *host : *this; }
    // twinx() (x = true) / twiny().
    std::shared_ptr<Axes> make_twin(bool x, const char* who);
    // What a twin starts with: its shared axis hidden.
    void twin_defaults();
    // Whose x (y) axis this axes' x (y) calls address: the
    // host's for a twin's shared axis (a twinx's x), else its own.
    bool shares_host_axis(bool x) const { return host && layer == (x ? kLayerTwinX : kLayerTwinY); }
    Impl& axis_owner(bool x) { return shares_host_axis(x) ? *host : *this; }
    const Impl& axis_owner(bool x) const { return shares_host_axis(x) ? *host : *this; }
    // set_axes_style() on a twin: see Axes::twinx().
    void set_twin_style(const AxesStyle& s);
    // set_xtick_format()/set_ytick_format(); empty = the scale's default.
    std::string xtick_format, ytick_format;
    // set_aspect().
    AxesAspect aspect;
    // set_axis_visible(); set_xaxis_visible()/set_yaxis_visible().
    bool axis_on = true;
    bool xaxis_on = true, yaxis_on = true;

    // Explicit tick override set via Axes::set_xticks/set_yticks (or the
    // widget panel's tick table). Absent = auto-generated ticks.
    std::optional<std::vector<Tick>> xticks_override, yticks_override;

    // Every plotting call takes its object's id here, so last_object() can
    // answer; a call that makes several objects leaves the last one's.
    ObjectId last_id = 0;
    ObjectId new_id() { return last_id = next_object_id(); }

    // Plot objects by identity (see ObjectId). Axes::remove() is the public
    // removal; reorder and restore stay internal. Each is a caller-thread change
    // like a plotting call, reaching a window at the next publish; panel edits
    // made over the old order follow their objects (or drop with them).
    // Reorder is within a kind; draw and legend order follow the ids
    // (call_order()), so a move changes neither.
    // Each returns what undoes it: the removed object for
    // restore_object(), the old index for a move back.
    std::optional<ObjectRef> find_object(ObjectId id) const {
        return find_object_in(*this, kPlotKinds2D, id);
    }
    std::optional<RemovedObject<PlotObject2D>> remove_object(ObjectId id) {
        return remove_object_in<PlotObject2D>(*this, kPlotKinds2D, id);
    }
    bool restore_object(RemovedObject<PlotObject2D> r) {
        return restore_object_in(*this, kPlotKinds2D, std::move(r));
    }
    std::optional<std::size_t> move_object(ObjectId id, std::size_t to) {
        return move_object_in(*this, kPlotKinds2D, id, to);
    }

    // Copy for the render thread. Plot vectors are CowVec, so this shares
    // buffers instead of copying the data.
    RenderSnapshot build_snapshot() const {
        RenderSnapshot s;
        s.lines = lines; s.scatters = scatters; s.bars = bars; s.heatmaps = heatmaps;
        s.scatter_z = scatter_z;
        s.texts = texts;
        s.indicators = indicators;
        if (secondary_x) s.secondary.push_back(*secondary_x->data_);
        if (secondary_y) s.secondary.push_back(*secondary_y->data_);
        s.axlines = axlines; s.axspans = axspans;
        s.fills = fills;
        s.quivers = quivers;
        s.polys = polys; s.circles = circles; s.wedges = wedges; s.pies = pies;
        s.heatmap_tris = heatmap_tris;
        s.contours = contours;
        s.stacks = stacks;
        s.bar_stacks = bar_stacks;
        s.title = title; s.xtitle = xtitle; s.ytitle = ytitle;
        s.title_stamps = title_stamps;
        s.grid_enabled   = grid_enabled;   s.grid_opts   = grid_opts;
        s.legend_enabled = legend_enabled; s.legend_opts = legend_opts;
        s.legend_reverse = legend_reverse;
        s.colorbar_opts = colorbar_opts;
        s.axes_style = axes_style;
        s.xmin = xmin; s.xmax = xmax; s.ymin = ymin; s.ymax = ymax;
        s.xlim_auto = xlim_auto; s.ylim_auto = ylim_auto;
        s.xmargin = xmargin; s.ymargin = ymargin;
        s.xtick_count = xtick_count; s.ytick_count = ytick_count;
        s.limit_stamps = limit_stamps;
        s.style_stamps = style_stamps;
        s.xscale = xscale; s.yscale = yscale;
        s.xshare = xshare ? xshare->id : 0;
        s.yshare = yshare ? yshare->id : 0;
        s.xtick_format = xtick_format; s.ytick_format = ytick_format;
        s.aspect = aspect;
        s.axis_on = axis_on;
        s.xaxis_on = xaxis_on; s.yaxis_on = yaxis_on;
        s.xticks_override = xticks_override;
        s.yticks_override = yticks_override;
        return s;
    }

    // Ingest shared by Axes and Plane2D, so both validate identically. `who`
    // names the caller in error messages.
    void ingest_line(std::span<const double> x, std::span<const double> y,
                     const ErrorBar& err, LineOptions opts, const char* who);
    void ingest_scatter(std::span<const double> x, std::span<const double> y,
                        const ErrorBar& err, ScatterOptions opts, const char* who);
    void ingest_scatter_z(std::span<const double> x, std::span<const double> y,
                          std::span<const double> z, const ErrorBar& err,
                          ScatterZOptions opts, const char* who);
    void ingest_bar(std::span<const double> x, std::span<const double> height,
                    const ErrorBar& err, BarOptions opts, const char* who);
    void push_bars(std::vector<double> centers, std::vector<double> heights, double width,
                   ErrorBarStore err, BarOptions opts, const char* who);
    void ingest_heatmap(std::span<const double> data, int nx, int ny,
                        Range xrange, Range yrange, HeatmapOptions opts,
                        const char* who);
    // imshow_rgb(): a heatmap with `channels` 3 or 4 colour values per cell.
    void ingest_image(std::span<const double> data, int rows, int cols, int channels,
                      ImageOptions opts, const char* who);
    static std::vector<double> image_bytes(std::span<const std::uint8_t> data);
    // heatmap_rec(): a heatmap with x_edges / y_edges.
    void ingest_heatmap_rec(std::span<const double> data,
                            std::span<const double> x_edges, std::span<const double> y_edges,
                            HeatmapRecOptions opts, const char* who);
    // heatmap_tri(): `tri` as given, or with `derive` the Delaunay triangulation of (x, y).
    void ingest_heatmap_tri(std::span<const double> x, std::span<const double> y,
                            std::span<const double> values, std::span<const std::uint32_t> tri,
                            bool derive, HeatmapTriOptions opts, const char* who);
    // contour(), lines or (opts.filled) bands.
    void ingest_contour(std::span<const double> x, std::span<const double> y, std::span<const double> z,
                        ContourOptions opts, const char* who);
    // Null `levels` / `filled` keep the options'.
    void set_contour_data(std::size_t i, std::span<const double> x, std::span<const double> y,
                          std::span<const double> z, const std::vector<double>* levels, const bool* filled,
                          const char* who);
    // `tri` null keeps the triangles (the vertex count must stay).
    void set_heatmap_tri_data(std::size_t i, std::span<const double> x, std::span<const double> y,
                              std::span<const double> values, const std::vector<std::uint32_t>* tri,
                              const char* who);

    // set_*_data() for Axes and Plane2D: replace object i's data, validated as
    // when it was plotted. `who` names the caller.
    // `err`: error bars set with the data (set_*_data(i, data, err)), or null to
    // keep the current ones while the point count is unchanged.
    void set_line_data(std::size_t i, std::span<const double> x, std::span<const double> y,
                       const char* who, const ErrorBar* err = nullptr);
    // `sizes`: the new per-point sizes (a *_Data overload), or null to keep the
    // current ones while the point count is unchanged (a span overload).
    void set_scatter_data(std::size_t i, std::span<const double> x, std::span<const double> y,
                          const std::vector<double>* sizes, const char* who,
                          const ErrorBar* err = nullptr);
    void set_scatter_z_data(std::size_t i, std::span<const double> x, std::span<const double> y,
                            std::span<const double> z, const std::vector<double>* sizes,
                            const char* who, const ErrorBar* err = nullptr);
    // set_<kind>_options(), shared by Axes and Plane2D: `o` checked as the
    // plotting call checks it, its data-like fields (sizes, bottom) taken as
    // the call takes them, then read_back::replace_opts().
    void set_line_options(std::size_t i, LineOptions o, const char* who);
    void set_scatter_options(std::size_t i, ScatterOptions o, const char* who);
    void set_scatter_z_options(std::size_t i, ScatterZOptions o, const char* who);
    void set_bar_options(std::size_t i, BarOptions o, const char* who);
    void set_heatmap_options(std::size_t i, HeatmapOptions o, const char* who);
    void set_heatmap_tri_options(std::size_t i, HeatmapTriOptions o, const char* who);
    void set_contour_options(std::size_t i, ContourOptions o, const char* who);
    // `data`: replace the optional bar columns, or null to keep them as `sizes` above.
    void set_bar_data(std::size_t i, std::span<const double> x, std::span<const double> height,
                      const BarData* data, const char* who,
                      const ErrorBar* err = nullptr);
    // `x_edges` / `y_edges`: HeatmapData's (a mesh takes them, the other
    // kinds want them empty), or null from a span overload (refused on a mesh).
    void set_heatmap_data(std::size_t i, std::span<const double> data, int nx, int ny,
                          Range xrange, Range yrange, std::optional<int> channels,
                          const std::vector<double>* x_edges, const std::vector<double>* y_edges,
                          const char* who);

    // fill() for Axes and Plane2D: x, y1 and y2 one value each per
    // point. set_fill_data(): `exclude` the new mask (FillData), or null to
    // keep it while the point count is unchanged.
    void ingest_fill(std::span<const double> x, std::span<const double> y1,
                     std::span<const double> y2, FillOptions opts, const char* who);
    // stack() for Axes and Plane2D: one object, its colors resolved from the
    // cycle (one per layer) when StackOptions::colors is empty.
    void ingest_stack(std::span<const double> x, std::span<const std::vector<double>> ys,
                      StackOptions opts, const char* who);
    void set_stack_data(std::size_t i, std::span<const double> x,
                        std::span<const std::vector<double>> ys, const char* who);
    // bar_stack() for Axes and Plane2D, as ingest_stack(); the bottom moves
    // out of the options into the object's data.
    void ingest_bar_stack(std::span<const double> x, std::span<const std::vector<double>> heights,
                          BarStackOptions opts, const char* who);
    // `bottom` null: kept while the bar count is unchanged (a span overload).
    void set_bar_stack_data(std::size_t i, std::span<const double> x,
                            std::span<const std::vector<double>> heights,
                            const std::vector<double>* bottom, const char* who);
    void set_fill_data(std::size_t i, std::span<const double> x, std::span<const double> y1,
                       std::span<const double> y2, const std::vector<bool>* exclude,
                       const char* who);

    // quiver() for Axes and Plane2D: x, y, u and v one value each per arrow, or
    // the grid form (read_back::quiver_anchors(), expanded here), `c` (null =
    // flat) one per arrow too; an unset amp is resolved here
    // (quiver_auto_amp()). set_quiver_data() keeps the amp; `c` the new values
    // (QuiverData, empty = flat), or null to keep them while the count holds.
    void ingest_quiver(std::span<const double> x, std::span<const double> y,
                       std::span<const double> u, std::span<const double> v,
                       const std::span<const double>* c, QuiverOptions opts, const char* who);
    void set_quiver_data(std::size_t i, std::span<const double> x, std::span<const double> y,
                         std::span<const double> u, std::span<const double> v,
                         const std::vector<double>* c, const char* who);

    // Text (Axes only; a plane has none). Throw on a non-finite number.
    void ingest_text(TextContent c, TextStyle style, const char* who);
    void set_text_data(std::size_t i, TextContent c, const char* who);

    // Shapes for Axes and Plane2D; the set_*_data() validate as the call.
    void ingest_poly(std::span<const double> x, std::span<const double> y, PolyOptions opts,
                     const char* who);
    void ingest_circle(Pos cx, Pos cy, Pos r, CircleOptions opts, const char* who);
    void ingest_wedge(Pos cx, Pos cy, Pos r, double theta1, double theta2, WedgeOptions opts,
                      const char* who);
    void set_poly_data(std::size_t i, std::span<const double> x, std::span<const double> y,
                       const char* who);
    void set_circle_data(std::size_t i, const CircleData& d, const char* who);
    void set_wedge_data(std::size_t i, const WedgeData& d, const char* who);

    // pie() (Axes only): checks, takes one cycle color per slice when
    // PieOptions::colors is empty, and keeps labels and explode as data.
    void ingest_pie(std::span<const double> values, PieOptions opts, const char* who);
    void set_pie_data(std::size_t i, const PieData& d, const char* who);

    // Reference lines and spans (Axes only). Throw on a non-finite number.
    void ingest_axline(double value, AxLineOptions opts, const char* who);
    void ingest_axline_sloped(AxLineData d, AxLineOptions opts, const char* who);
    void ingest_axspan(double lo, double hi, AxSpanOptions opts, const char* who);
};

} // namespace sextant
