#pragma once
#include <cmath>
#include "sextant/style.h"
#include "plot_objects.h"
#include "figure_image.h"
#include "tick.h"
#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace sextant {

// One scalar edited in the Data panel, addressed by (plane, kind, index,
// column, element). Column: 0 = x/centers, 1 = y/heights, then the kind's
// next columns in its table's order (z, size, a bar's bottom); unused for
// Heatmap, whose `element` is x*ny + y. `plane_index` -1 = the axes itself.
struct PlotCellEdit {
    PlotKind    kind;
    int         plot_index;
    int         column;
    std::size_t element;
    double      value;
    int         plane_index = -1;
    // The data_stamp of the plot as the panel showed it; the op is dropped if
    // the plot has been re-plotted or set_*_data()'d since. Every op has one.
    unsigned long long seen = ~0ull;
    // The object and its plane (see ObjectId), resolved before the index:
    // filled in by FigureEditBox from the drawn snapshot, 0 = by index alone.
    ObjectId id = 0;
    ObjectId plane_id = 0;
};

// Insert or remove one point, moving every parallel array of the plot (x/y/z,
// hint_labels, error bars) together. Not for heatmaps; see MatrixLineEdit.
struct PlotRowEdit {
    enum class Op { Insert, Remove };
    Op          op         = Op::Insert;
    PlotKind    kind       = PlotKind::Line;
    int         plot_index = 0;
    // Insert: index of the new point (old size to append); values copied from
    // row-1, or zero-filled at row 0. Remove: the index to erase.
    std::size_t row        = 0;
    int         plane_index = -1;   // see PlotCellEdit
    unsigned long long seen = ~0ull;   // see PlotCellEdit
    ObjectId id = 0, plane_id = 0;    // see PlotCellEdit

    // The removed point, on the Insert that undoes a Remove:
    // Insert writes these values instead of copying row-1, and puts a value
    // into an optional column only where the point had one.
    struct Restore {
        std::vector<double> cols;                   // the kind's required columns, in order
        std::optional<std::string> label;           // its hint label
        std::array<std::optional<double>, 8> err;   // see edits_detail::err_columns()
        std::optional<double> size;                 // its marker size or bar base (`sizes`, `bottom`)
        std::optional<double> width;
        std::optional<Color> color;
    };
    std::optional<Restore> restore;
};

// Only a program import acts as a setter. Window imports and undo/redo
// refresh scratch without rejecting pending edits. Ordinary forward edits
// carry neither stamp: scratch can already be one drag delta ahead.
struct AppearanceRevision {
    unsigned long long stamp = 0;
    bool refresh_only = false;
    bool rejected_order = false;
    unsigned long long inherited_order = 0;

    // Date an inverse when submitted, not when recorded. The snapshot and
    // journal use the same stamp.
    static AppearanceRevision inverse() { return {0, true}; }

    void stamp_refresh() {
        if (refresh_only && !stamp) stamp = next_snapshot_generation();
    }

    void apply(unsigned long long& setter, unsigned long long& refresh) const {
        if (refresh_only) {
            // An inverse applied directly, without an edit box, has no stamp.
            refresh = stamp ? std::max(refresh, stamp) : next_snapshot_generation();
        } else if (stamp) {
            setter = stamp;
        }
    }
};

// Appearance of one 2D plot object, from its Data-panel tab. Addressed like a
// PlotDataOp; the variant alternative is the kind. Carries the whole options
// struct (a text's TextOptions and ArrowOptions together).
struct PlotStyleEdit {
    int plot_index  = 0;
    int plane_index = -1;
    std::variant<LineOptions, ScatterOptions, BarOptions,
                 HeatmapOptions, ScatterZOptions, TextStyle,
                 AxLineOptions, AxSpanOptions, FillOptions, QuiverOptions,
                 PolyOptions, CircleOptions, WedgeOptions, HeatmapTriOptions, ContourOptions,
                 PieOptions, StackOptions, BarStackOptions> opts;
    ObjectId id = 0, plane_id = 0;   // see PlotCellEdit
    // The object's visible_stamp when the panel drew; filled in by
    // FigureEditBox. A set_<kind>_visible() since keeps its `visible`.
    unsigned long long visible_seen = ~0ull;
    // Likewise the object's zorder_stamp: a set_zorder() since keeps its `zorder`.
    unsigned long long zorder_seen = ~0ull;
    // And its opts_stamp: a set_<kind>_options() since drops the edit.
    unsigned long long opts_seen = ~0ull;
    AppearanceRevision revision{};
    // A ContourData replacement since the tab drew keeps its levels and filling.
    unsigned long long bands_seen = ~0ull;
    // A layer-count change since the tab drew keeps the stack's colors and names.
    unsigned long long layers_seen = ~0ull;
};

// Insert or remove a whole row/column of a heatmap (or a bar3d/surface grid,
// where a row is a u line and a column a v line), re-striding the buffer and
// hint_labels. Never below 1x1. New lines copy their predecessor, or are
// zero-filled at index 0; grid kinds also get a new coordinate.
struct MatrixLineEdit {
    enum class Op   { Insert, Remove };
    enum class Axis { Row, Col };
    Op          op         = Op::Insert;
    Axis        axis       = Axis::Row;
    int         plot_index = 0;
    // Insert: index of the new line (rows/cols to append). Remove: index to erase.
    std::size_t index      = 0;
    int         plane_index = -1;   // see PlotCellEdit
    // Defaults to Heatmap.
    PlotKind    kind       = PlotKind::Heatmap;
    unsigned long long seen = ~0ull;   // see PlotCellEdit
    ObjectId id = 0, plane_id = 0;    // see PlotCellEdit

    // The removed line, on the Insert that undoes a Remove (as PlotRowEdit's).
    struct Restore {
        std::vector<double> values;        // of the data matrix
        std::vector<double> alt;           // of bar3d's bottoms; empty = none
        std::vector<std::string> labels;   // of hint_labels; empty = none
        double coord = 0.0;                // grid kinds: the line's coordinate
    };
    std::optional<Restore> restore;
    // On the inverse of an op that padded (or cut) hint_labels to rows x cols:
    // the size they are put back to afterwards.
    std::optional<std::size_t> labels_size;
};

// A plot's bar width (a per-plot scalar), journaled like other data. For
// Bar3D, `column` selects u_width or v_width.
struct BarWidthEdit {
    int    plot_index  = 0;
    double width       = 1.0;
    int    plane_index = -1;   // see PlotCellEdit
    PlotKind kind      = PlotKind::Bar;
    int    column      = 0;    // Bar3D: 0 = along u, 1 = along v
    unsigned long long seen = ~0ull;   // see PlotCellEdit
    ObjectId id = 0, plane_id = 0;    // see PlotCellEdit
};

// A text's string and placement, replaced whole from its Data-panel tab and
// journaled like other data (a text is one row, not a table).
struct TextDataEdit {
    int         plot_index  = 0;
    TextContent content;
    int         plane_index = -1;   // see PlotCellEdit
    PlotKind    kind        = PlotKind::Text;
    unsigned long long seen = ~0ull;   // see PlotCellEdit
    ObjectId id = 0, plane_id = 0;    // see PlotCellEdit
};

// A circle's or wedge's numbers (centre, radius, and for a wedge the angles and
// hole), replaced whole from its Data-panel tab and journaled like other data (a
// shape is one row, not a table). A circle reads only cx, cy and r.
struct ShapeDataEdit {
    int         plot_index  = 0;
    WedgeData   data;
    int         plane_index = -1;   // see PlotCellEdit
    PlotKind    kind        = PlotKind::Circle;   // Circle or Wedge
    unsigned long long seen = ~0ull;   // see PlotCellEdit
    ObjectId id = 0, plane_id = 0;    // see PlotCellEdit
};

// A pie's values, labels and explode, replaced whole from its Data-panel tab
// (a row edit, add or remove is one of these) and journaled like other data.
struct PieDataEdit {
    int         plot_index  = 0;
    PieData     data;
    int         plane_index = -1;   // see PlotCellEdit
    PlotKind    kind        = PlotKind::Pie;
    unsigned long long seen = ~0ull;   // see PlotCellEdit
    ObjectId id = 0, plane_id = 0;    // see PlotCellEdit
};

// A reference line's numbers, replaced whole: its mode and the sloped line's
// points and slope (a value line is also a PlotCellEdit). An axes' own object,
// never a plane's.
struct AxLineDataEdit {
    int         plot_index  = 0;
    AxLineData  data;
    int         plane_index = -1;   // see PlotCellEdit
    PlotKind    kind        = PlotKind::AxLine;
    unsigned long long seen = ~0ull;   // see PlotCellEdit
    ObjectId id = 0, plane_id = 0;    // see PlotCellEdit
};

// Replace only the level selection. The field and extracted sheets stay shared.
struct IsosurfaceLevelsEdit {
    int plot_index = 0;
    CowVec<double> levels;
    int plane_index = -1;
    PlotKind kind = PlotKind::Isosurface;
    unsigned long long seen = ~0ull; // IsosurfacePlot::levels_revision()
    ObjectId id = 0, plane_id = 0;

    bool valid() const {
        if (levels.empty()) return false;
        for (std::size_t i = 0; i < levels.size(); ++i)
            if (!std::isfinite(levels[i]) || (i && levels[i] <= levels[i - 1])) return false;
        return true;
    }
};

// One op in a plot's edit stream. Order matters: indices refer to the arrays
// as they were when recorded, so ops must replay in sequence.
using PlotDataOp = std::variant<PlotCellEdit, PlotRowEdit, MatrixLineEdit, BarWidthEdit,
                                TextDataEdit, ShapeDataEdit, AxLineDataEdit, PieDataEdit,
                                IsosurfaceLevelsEdit>;

// The plane_index every op carries.
inline int plot_op_plane(const PlotDataOp& op) {
    return std::visit([](const auto& o) { return o.plane_index; }, op);
}

// And its plane's id (see PlotCellEdit::plane_id).
inline ObjectId plot_op_plane_id(const PlotDataOp& op) {
    return std::visit([](const auto& o) { return o.plane_id; }, op);
}

// Titles typed in the panel, each with the stamp it was typed over. The
// journal's per-slot record; AxesEdit/AxesEdit3D carry the same members.
struct TitleEdits {
    std::optional<std::string> title, xtitle, ytitle, ztitle;
    TitleStamps title_seen = TitleStamps::any();

    bool empty() const { return !title && !xtitle && !ytitle && !ztitle; }
};

// Latest value wins, per field, keeping each text with its own stamp.
template <typename E>
void merge_title_edits(TitleEdits& dst, const E& e) {
    auto one = [](std::optional<std::string>& text, unsigned long long& seen,
                  const std::optional<std::string>& v, unsigned long long v_seen) {
        if (v) { text = v; seen = v_seen; }
    };
    one(dst.title,  dst.title_seen.title,  e.title,  e.title_seen.title);
    one(dst.xtitle, dst.title_seen.xtitle, e.xtitle, e.title_seen.xtitle);
    one(dst.ytitle, dst.title_seen.ytitle, e.ytitle, e.title_seen.ytitle);
    if constexpr (requires { e.ztitle; })
        one(dst.ztitle, dst.title_seen.ztitle, e.ztitle, e.title_seen.ztitle);
}

// Applies each title `e` carries unless dst's was set after the snapshot it was
// typed over. For Axes::Impl, Axes3D::Impl and both snapshot kinds.
//
// Undo: every apply_* below takes an optional `inv`, the same
// type as the edit, and records in it the value each field it writes replaced;
// a field it skips (a newer setter, a gone object) leaves nothing there.
template <typename T, typename E>
void apply_title_edits(T& dst, const E& e, E* inv = nullptr) {
    auto one = [](std::string& text, unsigned long long have,
                  const std::optional<std::string>& v, unsigned long long seen,
                  std::optional<std::string>* old) {
        if (!v || have > seen) return;
        if (old) *old = text;
        text = *v;
    };
    one(dst.title,  dst.title_stamps.title,  e.title,  e.title_seen.title,
        inv ? &inv->title : nullptr);
    one(dst.xtitle, dst.title_stamps.xtitle, e.xtitle, e.title_seen.xtitle,
        inv ? &inv->xtitle : nullptr);
    one(dst.ytitle, dst.title_stamps.ytitle, e.ytitle, e.title_seen.ytitle,
        inv ? &inv->ytitle : nullptr);
    if constexpr (requires { dst.ztitle; e.ztitle; })
        one(dst.ztitle, dst.title_stamps.ztitle, e.ztitle, e.title_seen.ztitle,
            inv ? &inv->ztitle : nullptr);
}

// Limits from pan/zoom or the Limits fields, per axis with the stamp they were
// made over. The journal's per-slot record, like TitleEdits; AxesEdit/AxesEdit3D
// carry the same members.
struct LimitEdits {
    std::optional<bool>   xlim_auto, ylim_auto, zlim_auto;
    std::optional<double> xmin, xmax, ymin, ymax, zmin, zmax;
    LimitStamps lim_seen = LimitStamps::any();

    // A scale change that turned the axis' set limits to auto
    // (scale_limit_resets()), with the limit and ticks stamps it was made over.
    // Replayed before the fields above, unless either was set since.
    struct ScaleReset { unsigned long long lim = ~0ull, ticks = ~0ull; };
    std::optional<ScaleReset> xreset, yreset, zreset;

    bool empty() const {
        return !xlim_auto && !ylim_auto && !zlim_auto && !xmin && !xmax
               && !ymin && !ymax && !zmin && !zmax && !xreset && !yreset && !zreset;
    }
};

namespace edits_detail {

// One axis of a limit edit: its auto flag and bounds.
template <typename B, typename D>
struct LimitAxis { B& autoscale; D& lo; D& hi; };

// `e`'s scale reset for axis 0, 1 or 2 (x, y, z), where its type carries them.
template <typename E>
const std::optional<LimitEdits::ScaleReset>* scale_reset(const E& e, int axis) {
    if constexpr (requires { e.xreset; })
        return axis == 0 ? &e.xreset : axis == 1 ? &e.yreset : &e.zreset;
    else
        return nullptr;
}

} // namespace edits_detail

// Latest value wins, per field; an axis takes the stamp of its latest edit. A
// scale reset keeps its own stamps; it replaces an earlier explicit auto flag
// and a later explicit auto flag replaces it (the bounds stand either way).
template <typename E>
void merge_limit_edits(LimitEdits& dst, const E& e) {
    using edits_detail::LimitAxis;
    using OB = std::optional<bool>;
    using OD = std::optional<double>;
    using OR = std::optional<LimitEdits::ScaleReset>;
    auto one = [](LimitAxis<OB, OD> d, unsigned long long& seen, OR& d_reset,
                  LimitAxis<const OB, const OD> v, unsigned long long v_seen, const OR* v_reset) {
        if (v_reset && *v_reset) {
            d_reset = *v_reset;
            d.autoscale.reset();
        }
        if (!v.autoscale && !v.lo && !v.hi) return;
        if (v.autoscale) {
            d.autoscale = v.autoscale;
            d_reset.reset();
        }
        if (v.lo) d.lo = v.lo;
        if (v.hi) d.hi = v.hi;
        seen = v_seen;
    };
    using edits_detail::scale_reset;
    one({dst.xlim_auto, dst.xmin, dst.xmax}, dst.lim_seen.x, dst.xreset,
        {e.xlim_auto, e.xmin, e.xmax}, e.lim_seen.x, scale_reset(e, 0));
    one({dst.ylim_auto, dst.ymin, dst.ymax}, dst.lim_seen.y, dst.yreset,
        {e.ylim_auto, e.ymin, e.ymax}, e.lim_seen.y, scale_reset(e, 1));
    if constexpr (requires { e.zmin; })
        one({dst.zlim_auto, dst.zmin, dst.zmax}, dst.lim_seen.z, dst.zreset,
            {e.zlim_auto, e.zmin, e.zmax}, e.lim_seen.z, scale_reset(e, 2));
}

// The set limits a scale in `e` turns to auto when `e` is applied to `over`
// (after `e`'s own limits), as apply_style_edits() drops them. Each reset keeps
// `over`'s limit stamp and the scale's ticks stamp, so a limit or scale setter
// called since still wins on replay.
template <typename E, typename S>
LimitEdits scale_limit_resets(const E& e, const S& over) {
    LimitEdits out;
    auto one = [](const std::optional<AxisScale>& scale, unsigned long long have_ticks,
                  unsigned long long seen_ticks, bool lim_auto, double lo, double hi,
                  unsigned long long lim_stamp, const std::optional<bool>& e_auto,
                  const std::optional<double>& e_lo, const std::optional<double>& e_hi, bool lim_applies,
                  std::optional<LimitEdits::ScaleReset>& reset) {
        if (!scale || have_ticks > seen_ticks) return;
        if (lim_applies) {
            if (e_auto) lim_auto = *e_auto;
            if (e_lo) lo = *e_lo;
            if (e_hi) hi = *e_hi;
        }
        if (lim_auto || limits_fit(*scale, lo, hi)) return;
        reset = LimitEdits::ScaleReset{lim_stamp, seen_ticks};
    };
    const StyleStamps& have = over.style_stamps;
    const LimitStamps& lim = over.limit_stamps;
    one(e.xscale, have.xticks, e.style_seen.xticks, over.xlim_auto, over.xmin, over.xmax, lim.x,
        e.xlim_auto, e.xmin, e.xmax, lim.x <= e.lim_seen.x, out.xreset);
    one(e.yscale, have.yticks, e.style_seen.yticks, over.ylim_auto, over.ymin, over.ymax, lim.y,
        e.ylim_auto, e.ymin, e.ymax, lim.y <= e.lim_seen.y, out.yreset);
    if constexpr (requires { e.zscale; })
        one(e.zscale, have.zticks, e.style_seen.zticks, over.zlim_auto, over.zmin, over.zmax, lim.z,
            e.zlim_auto, e.zmin, e.zmax, lim.z <= e.lim_seen.z, out.zreset);
    return out;
}

// Whether a scale applied by apply_style_edits() turns set limits it can't
// place to auto (Reset), or leaves them (Keep, the journal's replay).
enum class ScaleLimits { Reset, Keep };

// Which axes a replayed scale wrote (ScaleLimits::Keep); drop_unplaceable_limits().
struct ScaledAxes {
    bool x = false, y = false, z = false;
    bool any() const { return x || y || z; }
    // From the inverse apply_style_edits() recorded: a scale is in it iff written.
    template <typename E>
    static ScaledAxes written(const E& undo) {
        ScaledAxes s{undo.xscale.has_value(), undo.yscale.has_value()};
        if constexpr (requires { undo.zscale; }) s.z = undo.zscale.has_value();
        return s;
    }
};

// Set limits that `d`'s scale can't place turn auto, on the axes `which` names:
// the end of the journal's replay, for each axis whose scale it wrote with
// ScaleLimits::Keep. Other axes keep their limits, as the patch did.
template <typename T>
void drop_unplaceable_limits(T& d, ScaledAxes which) {
    if (which.x && !d.xlim_auto && !limits_fit(d.xscale, d.xmin, d.xmax)) d.xlim_auto = true;
    if (which.y && !d.ylim_auto && !limits_fit(d.yscale, d.ymin, d.ymax)) d.ylim_auto = true;
    if constexpr (requires { d.zscale; })
        if (which.z && !d.zlim_auto && !limits_fit(d.zscale, d.zmin, d.zmax)) d.zlim_auto = true;
}

// Applies each axis `e` carries unless dst's was set after the snapshot it was
// made over, as apply_title_edits().
template <typename T, typename E>
void apply_limit_edits(T& dst, const E& e, E* inv = nullptr) {
    using edits_detail::LimitAxis;
    using OB = const std::optional<bool>;
    using OD = const std::optional<double>;
    using RB = std::optional<bool>;
    using RD = std::optional<double>;
    using OR = std::optional<LimitEdits::ScaleReset>;
    // The inverse takes the whole axis, so an undo puts auto and both bounds back.
    auto one = [inv](LimitAxis<bool, double> d, unsigned long long have, unsigned long long have_ticks,
                     LimitAxis<OB, OD> v, unsigned long long seen, const OR* reset,
                     RB E::* old_auto, RD E::* old_lo, RD E::* old_hi) {
        const bool resets = reset && *reset && have <= (*reset)->lim && have_ticks <= (*reset)->ticks;
        const bool sets = have <= seen && (v.autoscale || v.lo || v.hi);
        if (!resets && !sets) return;
        if (inv) {
            inv->*old_auto = d.autoscale;
            inv->*old_lo   = d.lo;
            inv->*old_hi   = d.hi;
        }
        if (resets) d.autoscale = true;
        if (!sets) return;
        if (v.autoscale) d.autoscale = *v.autoscale;
        if (v.lo) d.lo = *v.lo;
        if (v.hi) d.hi = *v.hi;
    };
    using edits_detail::scale_reset;
    one({dst.xlim_auto, dst.xmin, dst.xmax}, dst.limit_stamps.x, dst.style_stamps.xticks,
        {e.xlim_auto, e.xmin, e.xmax}, e.lim_seen.x, scale_reset(e, 0), &E::xlim_auto, &E::xmin, &E::xmax);
    one({dst.ylim_auto, dst.ymin, dst.ymax}, dst.limit_stamps.y, dst.style_stamps.yticks,
        {e.ylim_auto, e.ymin, e.ymax}, e.lim_seen.y, scale_reset(e, 1), &E::ylim_auto, &E::ymin, &E::ymax);
    if constexpr (requires { dst.zmin; e.zmin; })
        one({dst.zlim_auto, dst.zmin, dst.zmax}, dst.limit_stamps.z, dst.style_stamps.zticks,
            {e.zlim_auto, e.zmin, e.zmax}, e.lim_seen.z, scale_reset(e, 2), &E::zlim_auto, &E::zmin, &E::zmax);
}

// Capture identity and setter stamps at the source, including for undo. A
// replacement on the same edge must never inherit an old handle's edits.
struct SecondaryEdit {
    explicit SecondaryEdit(const detail::SecondaryData& d) : id(d.id), x(d.x), seen(d.stamps) {}
    unsigned long long id;
    bool x;
    detail::SecondaryStamps seen;
    std::optional<std::string> title, format;
    std::optional<bool> visible;
    std::optional<int> count;
    std::optional<std::vector<Tick>> ticks;
    std::optional<SecondaryAxisStyle> style;

    bool empty() const { return !title && !format && !visible && !count && !ticks && !style; }
};

inline void merge_secondary(std::vector<SecondaryEdit>& edits, const SecondaryEdit& src, bool undo = false) {
    if (src.empty()) return;
    for (auto& dst : edits) {
        if (dst.id != src.id) continue;
        auto merge = [&](auto field, auto stamp) {
            if (!(src.*field)) return;
            if (dst.*field && (undo || dst.seen.*stamp > src.seen.*stamp)) return;
            dst.*field = src.*field;
            dst.seen.*stamp = src.seen.*stamp;
        };
        using S = detail::SecondaryStamps;
        merge(&SecondaryEdit::title, &S::title);
        merge(&SecondaryEdit::format, &S::format);
        merge(&SecondaryEdit::visible, &S::visible);
        merge(&SecondaryEdit::count, &S::count);
        merge(&SecondaryEdit::ticks, &S::ticks);
        merge(&SecondaryEdit::style, &S::style);
        return;
    }
    edits.push_back(src);
}

// One axes slot's pending panel edits; absent = untouched. For the tick
// overrides, an empty inner vector means "revert to auto ticks".
struct AxesEdit {
    std::optional<std::string> title, xtitle, ytitle;
    // The stamps of the snapshot the titles were typed over (see TitleStamps).
    TitleStamps title_seen = TitleStamps::any();
    std::optional<bool>   xlim_auto, ylim_auto, grid_enabled;
    std::optional<double> xmin, xmax, ymin, ymax;
    // The stamps of the snapshot pan/zoom or the Limits fields worked over.
    LimitStamps lim_seen = LimitStamps::any();
    // The style stamps of the snapshot the panel drew; filled in by FigureEditBox.
    StyleStamps style_seen = StyleStamps::any();
    std::optional<std::vector<Tick>> xticks_override, yticks_override;
    // An axis' scale and tick format, in its ticks group (StyleStamps::xticks).
    // A scale that can't place set limits drops them to automatic, as
    // Axes::set_xscale() does.
    std::optional<AxisScale>   xscale, yscale;
    std::optional<std::string> xtick_format, ytick_format;
    // Axes::set_aspect() (StyleStamps::aspect). Datalim with a ratio is skipped
    // on an axes whose two axes are both shared, as the setter refuses it.
    std::optional<AxesAspect> aspect;
    // Axes::set_axis_visible(), set_xaxis_visible(), set_yaxis_visible()
    // (StyleStamps::axis).
    std::optional<bool> axis_on, xaxis_on, yaxis_on;
    // A polar axes' view (rotating it, the panel's θ and r fields) and its
    // rings and spokes, each whole, against polar_seen. Skipped on an axes
    // that isn't polar.
    std::optional<PolarView>  polar_view;
    std::optional<PolarStyle> polar_style;
    PolarStamps polar_seen = PolarStamps::any();
    std::vector<SecondaryEdit> secondary;
    std::optional<AxesStyle> axes_style; // Whole style, including spines, for this layer.

    // Whole options structs; the panel republishes its local copy on change.
    std::optional<GridOptions>     grid_opts;
    std::optional<bool>            legend_enabled;
    std::optional<LegendOptions>   legend_opts;
    std::optional<ColorbarOptions> colorbar_opts;

    // Data panel ops, appended in order; empty = none since the last drain.
    std::vector<PlotDataOp> plot_ops;

    // Per-object appearance. Not journaled, unlike plot_ops.
    std::vector<PlotStyleEdit> plot_styles;
};

// The 3D counterpart of AxesEdit. plot_ops name their plane via plane_index.
struct AxesEdit3D {
    std::optional<std::string> title, xtitle, ytitle, ztitle;
    TitleStamps title_seen = TitleStamps::any();
    std::optional<bool>   xlim_auto, ylim_auto, zlim_auto, grid_enabled;
    std::optional<double> xmin, xmax, ymin, ymax, zmin, zmax;
    LimitStamps lim_seen = LimitStamps::any();
    std::optional<std::vector<Tick>> xticks_override, yticks_override, zticks_override;
    StyleStamps style_seen = StyleStamps::any();   // as in AxesEdit
    // As AxesEdit's, each in its axis' ticks group.
    std::optional<AxisScale> xscale, yscale, zscale;
    std::optional<std::string> xtick_format, ytick_format, ztick_format;

    std::optional<AxesStyle>   axes_style;
    std::optional<GridOptions> grid_opts;

    // Same meaning as in AxesEdit.
    std::optional<bool>            legend_enabled;
    std::optional<LegendOptions>   legend_opts;
    std::optional<ColorbarOptions> colorbar_opts;

    // Camera edits go through here (not FigureWindowState) so a dragged view survives
    // refresh().
    std::optional<Camera3D>   camera;
    // The camera_stamp of the snapshot it was navigated from (see TitleStamps).
    unsigned long long camera_seen = ~0ull;
    std::optional<Box3DStyle> box_style;
    // set_box_aspect() and set_aspect(), one group (StyleStamps::aspect).
    std::optional<BoxAspect>  aspect;
    std::optional<Aspect3D>   aspect_mode;
    // Axes3D::set_xaxis_visible()/... (StyleStamps::axis).
    std::optional<bool> xaxis_on, yaxis_on, zaxis_on;

    // Per-plane placement from the plane's Data-panel tab; entries naming a
    // plane that no longer exists are skipped.
    struct PlaneEdit {
        int plane_index = 0;
        std::optional<PlaneOrientation> orient;
        std::optional<double>           offset;
        // Whole options struct.
        std::optional<Plane2DOptions>   opts;
        // The plane's placement_stamp; filled in by FigureEditBox.
        unsigned long long seen = ~0ull;
        // The plane's id (see ObjectId); filled in by FigureEditBox.
        ObjectId id = 0;
        unsigned long long zorder_seen = ~0ull;
        AppearanceRevision revision{};
    };
    std::vector<PlaneEdit> planes;

    // Appearance of the axes' own 3D objects, addressed like PlotStyleEdit
    // (`id` and `visible_seen` filled in by FigureEditBox). apply_axes3d_edit()
    // preserves `hint_labels`, which are data edited elsewhere.
    template <class O> struct ObjectEdit {
        int plot_index = 0;
        std::optional<O> opts;
        ObjectId id = 0;
        unsigned long long visible_seen = ~0ull;   // see PlotStyleEdit
        unsigned long long opts_seen = ~0ull;      // see PlotStyleEdit
        unsigned long long zorder_seen = ~0ull;    // see PlotStyleEdit
        AppearanceRevision revision{};
    };
    using Bar3DEdit      = ObjectEdit<Bar3DOptions>;
    using SurfaceEdit    = ObjectEdit<SurfaceOptions>;
    using Scatter3DEdit  = ObjectEdit<Scatter3DOptions>;
    using Line3DEdit     = ObjectEdit<Line3DOptions>;
    using SurfaceTriEdit = ObjectEdit<SurfaceTriOptions>;
    using IsosurfaceEdit = ObjectEdit<IsosurfaceOptions>;
    using VolumeEdit     = ObjectEdit<VolumeOptions>;
    using Quiver3DEdit   = ObjectEdit<Quiver3DOptions>;
    // A text's look (its content is a TextDataEdit in plot_ops).
    using TextEdit       = ObjectEdit<TextStyle>;
    std::vector<Bar3DEdit>     bars3d;
    std::vector<SurfaceEdit>   surfaces;
    std::vector<Scatter3DEdit> scatter3d;
    std::vector<Line3DEdit>    lines3d;
    std::vector<SurfaceTriEdit> surface_tri;
    std::vector<IsosurfaceEdit> isosurfaces, isosurface_tets;
    std::vector<VolumeEdit>    volumes;
    std::vector<TextEdit>      texts;
    std::vector<Quiver3DEdit>  quivers3d;

    // Data panel ops, appended in order.
    std::vector<PlotDataOp> plot_ops;

    // Appearance of plot objects on planes (always plane-addressed).
    std::vector<PlotStyleEdit> plot_styles;
};

// A host owns placement, independent of its projection and selected twin.
struct CellEdit {
    std::optional<AxesRect> rect;
    std::optional<int> zorder;
    CellStamps seen{~0ull, ~0ull};
};

template<class T>
void apply_cell_edit(T& cell, const CellEdit& e, CellEdit* inv = nullptr) {
    if (e.rect && cell.rect && cell.cell_stamps.rect <= e.seen.rect) {
        if (inv) inv->rect = cell.rect;
        cell.rect = e.rect;
    }
    if (e.zorder && cell.cell_stamps.zorder <= e.seen.zorder) {
        if (inv) inv->zorder = cell.cell_zorder;
        cell.cell_zorder = *e.zorder;
    }
}

// Pending edits for a whole figure. Per-axes entries use AxesSlot::key().
struct FigureEdits {
    std::vector<std::pair<int, AxesEdit>>   per_axes;
    std::vector<std::pair<int, AxesEdit3D>> per_axes3d;

    std::vector<std::pair<CellId, CellEdit>> cells;

    CellEdit& cell_edit(CellId id) {
        for (auto& [key, edit] : cells) if (key == id) return edit;
        return cells.emplace_back(id, CellEdit{}).second;
    }

    const CellEdit* find_cell_edit(CellId id) const {
        for (const auto& [key, edit] : cells) if (key == id) return &edit;
        return nullptr;
    }

    // Figure-level: the suptitle spans the whole grid.
    std::optional<std::string>     suptitle;
    std::optional<SuptitleOptions> suptitle_opts;
    std::optional<std::string> supxtitle, supytitle;
    std::optional<SharedTitleOptions> supxtitle_opts, supytitle_opts;
    std::optional<FigureLegend> legend;
    std::vector<AxesEdit3D::ObjectEdit<TextOptions>> texts;
    std::vector<AxesEdit3D::ObjectEdit<FigureImageOptions>> images;

    // Figure-level layout.
    std::optional<FigureMargins> margins;
    std::optional<float>         col_gap, row_gap;
    GridSpacing                  spacing; // carried with each gap for undo
    std::optional<Color>         background;

    // Grid weights from dragging or the Layout fields; journaled, so a drag
    // survives refresh().
    std::optional<std::vector<float>> col_ratios, row_ratios;

    // The figure stamps of the snapshot the panel drew; filled in by FigureEditBox.
    FigureStamps fig_seen = FigureStamps::any();
    // Unlike field stamps this survives re-stamping an undo. Zero = unbound.
    std::uint64_t grid_epoch = 0;

    // Must list every field above: a missing one is silently dropped when it
    // arrives without a per-axes edit.
    bool empty() const {
        return per_axes.empty() && per_axes3d.empty() && cells.empty() && texts.empty() && images.empty() && !legend && !suptitle && !suptitle_opts
               && !supxtitle && !supytitle && !supxtitle_opts && !supytitle_opts
               && !margins && !col_gap && !row_gap && !background
               && !col_ratios && !row_ratios;
    }
};

// True if a drain holds only navigation (2D limits/ticks, 3D camera), which
// leaves the stored layout alone. An allow-list: new fields count as changes.
inline bool is_navigation_only(const FigureEdits& f) {
    if (!f.texts.empty() || !f.images.empty() || f.legend || f.suptitle || f.suptitle_opts || f.margins || f.col_gap || f.row_gap || f.background
        || f.supxtitle || f.supytitle || f.supxtitle_opts || f.supytitle_opts
        || !f.cells.empty() || f.col_ratios || f.row_ratios)
        return false;
    for (const auto& [idx, e] : f.per_axes) {
        if (e.title || e.xtitle || e.ytitle || e.grid_enabled || e.axes_style || e.grid_opts
            || e.xscale || e.yscale || e.xtick_format || e.ytick_format || e.aspect || e.axis_on
            || e.xaxis_on || e.yaxis_on || !e.secondary.empty()
            || e.legend_enabled || e.legend_opts || e.colorbar_opts
            || !e.plot_ops.empty() || !e.plot_styles.empty())
            return false;
    }
    for (const auto& [idx, e] : f.per_axes3d) {
        if (e.title || e.xtitle || e.ytitle || e.ztitle
            || e.xlim_auto || e.ylim_auto || e.zlim_auto || e.grid_enabled
            || e.xmin || e.xmax || e.ymin || e.ymax || e.zmin || e.zmax
            || e.xticks_override || e.yticks_override || e.zticks_override
            || e.axes_style || e.grid_opts || e.legend_enabled || e.legend_opts
            || e.colorbar_opts || e.box_style || e.aspect || e.aspect_mode || !e.planes.empty()
            || e.xaxis_on || e.yaxis_on || e.zaxis_on
            || e.xscale || e.yscale || e.zscale || e.xtick_format || e.ytick_format || e.ztick_format
            || !e.bars3d.empty() || !e.surfaces.empty() || !e.scatter3d.empty()
            || !e.lines3d.empty() || !e.surface_tri.empty() || !e.isosurfaces.empty()
            || !e.isosurface_tets.empty() || !e.volumes.empty() || !e.texts.empty()
            || !e.quivers3d.empty() || !e.plot_ops.empty() || !e.plot_styles.empty())
            return false;
    }
    return true;
}

// Panel edits already applied to the published snapshot, for the caller thread
// to replay onto Axes::Impl and Figure::Impl: data ops in order, everything else
// as its latest value.
struct PlotDataJournal {
    std::vector<std::pair<int, std::vector<PlotDataOp>>> per_axes;

    // Titles as last typed, per slot (latest value only).
    std::vector<std::pair<int, TitleEdits>> titles;

    // Limits as last navigated or typed, per slot (latest value only), with
    // the set limits a scale change turned to auto (scale_limit_resets()).
    std::vector<std::pair<int, LimitEdits>> limits;

    // A 3D slot's camera as last navigated, with the stamp it was navigated from.
    struct CameraEdit { Camera3D camera; unsigned long long seen = ~0ull; };
    std::vector<std::pair<int, CameraEdit>> cameras;

    // Grid weights as last dragged (latest value only).
    std::optional<std::vector<float>> col_ratios, row_ratios;

    // Every other edit, latest value per field (merge_style_edits()): styles,
    // grid, legend, colorbar, ticks, plot appearance, and in 3D the box, aspect,
    // planes and objects. Titles, limits, camera and plot_ops stay empty here.
    // A slot has another entry wherever merging would change the replay
    // (merges_in_order()); entries replay in order, after the limits.
    std::vector<std::pair<int, AxesEdit>>   styles;
    std::vector<std::pair<int, AxesEdit3D>> styles3d;
    // Figure-level: suptitle, its style, margins and gaps (per_axes unused).
    FigureEdits figure;

    bool empty() const {
        return per_axes.empty() && titles.empty() && limits.empty() && cameras.empty()
               && !col_ratios && !row_ratios && styles.empty() && styles3d.empty()
               && figure.empty();
    }
};

// ---------------------------------------------------------------------------
// Applying data ops
//
// Templated over Axes::Impl (caller thread) and RenderSnapshot (render thread),
// which share member names, so a journaled op replays identically. Indices are
// re-validated and stale ops silently skipped (the panel indexed an older
// frame; the render thread cannot throw). Validate before mut() to avoid a
// needless clone.
//
// Each applier returns the op that undoes it, or nothing when it
// changed nothing. The inverse addresses the object where it is now (index,
// id, and its current data_stamp as `seen`, so a later set_*_data() makes the
// undo drop); a list's inverse runs in reverse order.
// ---------------------------------------------------------------------------

namespace edits_detail {

// Writable access for both CowVec and plain vectors (opts.hint_labels).
template <class T> std::vector<T>& mut_ref(CowVec<T>& v)      { return v.mut(); }
template <class T> std::vector<T>& mut_ref(std::vector<T>& v) { return v; }

// False for an op recorded over an older copy of the plot (PlotCellEdit::seen).
template <class P, class E>
bool op_current(const P& p, const E& e) { return p.data_stamp <= e.seen; }

// The object an edit addresses, or null when it is gone. With an id, the
// object at `index` if it is that one, else a search (removal and reorder move
// objects); without one (0), the index alone.
template <class Vec>
auto* find_object(Vec& v, int index, ObjectId id) {
    using P = std::remove_reference_t<decltype(v[0])>;
    P* at = index >= 0 && static_cast<std::size_t>(index) < v.size()
                ? &v[static_cast<std::size_t>(index)] : nullptr;
    if (id == 0 || (at && at->id == id)) return at;
    for (auto& p : v)
        if (p.id == id) return &p;
    return static_cast<P*>(nullptr);
}

// The same for a plane of a 3D axes (Axes3D::Impl or RenderSnapshot3D).
template <class T>
auto* find_plane(T& t, int index, ObjectId id) {
    using P = std::remove_reference_t<decltype(t.plane_at(std::size_t{0}))>;
    const std::size_t n = t.plane_count();
    P* at = index >= 0 && static_cast<std::size_t>(index) < n
                ? &t.plane_at(static_cast<std::size_t>(index)) : nullptr;
    if (id == 0 || (at && at->id == id)) return at;
    for (std::size_t i = 0; i < n; ++i)
        if (t.plane_at(i).id == id) return &t.plane_at(i);
    return static_cast<P*>(nullptr);
}

// Where plane `p` (found by find_plane()) is now.
template <class T, class P>
int plane_index_of(const T& t, const P* p) {
    for (std::size_t i = 0; i < t.plane_count(); ++i)
        if (&t.plane_at(i) == p) return static_cast<int>(i);
    return -1;
}

// A data op's object, if it is still there and its data is the one the op was
// made over.
template <class Vec, class E>
auto* op_target(Vec& v, const E& e) {
    auto* p = find_object(v, e.plot_index, e.id);
    return p && op_current(*p, e) ? p : nullptr;
}

// A copy of `e` addressed to object `p` of `v` as it is now: the start of
// every inverse.
template <class E, class Vec, class P>
E retarget(const E& e, const Vec& v, const P& p) {
    E inv = e;
    inv.plot_index = static_cast<int>(&p - v.data());
    inv.id = p.id;
    inv.seen = p.data_stamp;
    return inv;
}

// Writes one cell; returns the value it replaced, or nothing out of range.
inline std::optional<double> put_cell(CowVec<double>& v, std::size_t i, double value) {
    if (i >= v.size()) return std::nullopt;
    const double old = v[i];
    v.mut()[i] = value;
    return old;
}

// The same cell with the value it held: a PlotCellEdit's inverse.
template <class Vec, class P>
std::optional<PlotDataOp> cell_undo(const PlotCellEdit& e, const Vec& v, const P& p,
                                    std::optional<double> old) {
    if (!old) return std::nullopt;
    PlotCellEdit inv = retarget(e, v, p);
    inv.value = *old;
    return inv;
}

} // namespace edits_detail

template <class T>
std::optional<PlotDataOp> apply_plot_data_op(T& t, const PlotCellEdit& e) {
    using edits_detail::cell_undo;
    using edits_detail::op_target;
    using edits_detail::put_cell;
    switch (e.kind) {
        case PlotKind::Line:
            if (auto* lp = op_target(t.lines, e))
                return cell_undo(e, t.lines, *lp,
                                 put_cell(e.column == 0 ? lp->x : lp->y, e.element, e.value));
            return std::nullopt;
        case PlotKind::Scatter:
            if (auto* sp = op_target(t.scatters, e))
                return cell_undo(e, t.scatters, *sp,
                                 put_cell(e.column == 0 ? sp->x : e.column == 1 ? sp->y : sp->sizes,
                                          e.element, e.value));
            return std::nullopt;
        case PlotKind::Bar:
            if (auto* bp = op_target(t.bars, e)) {
                if (e.column == 3 && (e.value < 0 || std::isinf(e.value))) return std::nullopt;
                auto& col = e.column == 0 ? bp->centers : e.column == 1 ? bp->heights
                            : e.column == 3 ? bp->widths : bp->bottom;
                auto old = put_cell(col, e.element, e.value);
                if (old) bp->edit_stamp = next_snapshot_generation();
                return cell_undo(e, t.bars, *bp, old);
            }
            return std::nullopt;
        case PlotKind::ScatterZ: {
            auto* sp = op_target(t.scatter_z, e);
            if (!sp) return std::nullopt;
            return cell_undo(e, t.scatter_z, *sp,
                             put_cell(e.column == 0 ? sp->x
                                      : e.column == 1 ? sp->y
                                      : e.column == 2 ? sp->z : sp->sizes,
                                      e.element, e.value));
        }
        case PlotKind::Heatmap: {
            auto* hpp = op_target(t.heatmaps, e);
            if (!hpp) return std::nullopt;
            auto& hp = *hpp;
            // Re-check the shape; it may have changed since the panel saw it. An
            // image's cells are colours and take no value edit.
            if (hp.rows <= 0 || hp.cols <= 0 || !hp.colormapped()) return std::nullopt;
            const std::size_t n = static_cast<std::size_t>(hp.rows)
                                * static_cast<std::size_t>(hp.cols);
            if (e.element >= n || e.element >= hp.data.size()) return std::nullopt;
            const double old = hp.data[e.element];
            hp.data.mut()[e.element] = static_cast<float>(e.value);
            return cell_undo(e, t.heatmaps, hp, old);
        }
        case PlotKind::Bar3D:
        case PlotKind::Isosurface:
        case PlotKind::IsosurfaceTet:
        case PlotKind::Volume:
        case PlotKind::Surface:
        case PlotKind::Scatter3D:
        case PlotKind::Line3D:
        case PlotKind::SurfaceTri:
        case PlotKind::Quiver3D:
            // 3D-native; see apply_axes3d_data_op().
            return std::nullopt;
        case PlotKind::Text:
            // One row; see TextDataEdit.
            return std::nullopt;
        case PlotKind::AxLine: {
            // One row, one column: the value.
            auto* lp = op_target(t.axlines, e);
            if (!lp || lp->sloped() || e.column != 0 || e.element != 0) return std::nullopt;
            const double old = lp->value;
            lp->value = e.value;
            return cell_undo(e, t.axlines, *lp, old);
        }
        case PlotKind::AxSpan: {
            // One row: lo (column 0) and hi (1), taken as given (drawing orders them).
            auto* sp = op_target(t.axspans, e);
            if (!sp || e.column < 0 || e.column > 1 || e.element != 0) return std::nullopt;
            double& at = e.column == 0 ? sp->lo : sp->hi;
            const double old = at;
            at = e.value;
            return cell_undo(e, t.axspans, *sp, old);
        }
        case PlotKind::Fill:
            // x, y1, y2, then the exclude column when there is one.
            if (auto* fp = op_target(t.fills, e))
                return cell_undo(e, t.fills, *fp,
                                 put_cell(e.column == 0 ? fp->x
                                          : e.column == 1 ? fp->y1
                                          : e.column == 2 ? fp->y2 : fp->exclude,
                                          e.element, e.value));
            return std::nullopt;
        case PlotKind::Quiver:
            if (auto* qp = op_target(t.quivers, e))
                return cell_undo(e, t.quivers, *qp,
                                 put_cell(e.column == 0 ? qp->x
                                          : e.column == 1 ? qp->y
                                          : e.column == 2 ? qp->u
                                          : e.column == 3 ? qp->v : qp->c,
                                          e.element, e.value));
            return std::nullopt;
        case PlotKind::Poly:
            // x, then y.
            if (auto* pp = op_target(t.polys, e))
                return cell_undo(e, t.polys, *pp, put_cell(e.column == 0 ? pp->x : pp->y, e.element, e.value));
            return std::nullopt;
        case PlotKind::HeatmapTri:
            // x, y, then values; the triangles are not edited here.
            if (auto* hp = op_target(t.heatmap_tris, e))
                return cell_undo(e, t.heatmap_tris, *hp,
                                 put_cell(e.column == 0 ? hp->x : e.column == 1 ? hp->y : hp->values,
                                          e.element, e.value));
            return std::nullopt;
        case PlotKind::Contour:
            // z only (x and y through set_contour_data()); the drawing follows.
            if (auto* cp = op_target(t.contours, e)) {
                auto undo = cell_undo(e, t.contours, *cp, put_cell(cp->z, e.element, e.value));
                contour_rebuild(*cp);
                return undo;
            }
            return std::nullopt;
        case PlotKind::Stack:
            // x, then one column per layer; the stacked curves follow.
            if (auto* sp = op_target(t.stacks, e)) {
                if (e.column < 0 || static_cast<std::size_t>(e.column) > sp->ys.size()) return std::nullopt;
                CowVec<double>& col = e.column == 0 ? sp->x : sp->ys[static_cast<std::size_t>(e.column) - 1];
                auto undo = cell_undo(e, t.stacks, *sp, put_cell(col, e.element, e.value));
                stack_rebuild(*sp);
                return undo;
            }
            return std::nullopt;
        case PlotKind::BarStack:
            // x, one column per layer, then the bottom when there is one; the
            // stacked bars follow.
            if (auto* sp = op_target(t.bar_stacks, e)) {
                const std::size_t m = sp->heights.size();
                const std::size_t last = m + (sp->bottom.empty() ? 0 : 1);
                if (e.column < 0 || static_cast<std::size_t>(e.column) > last) return std::nullopt;
                const std::size_t c = static_cast<std::size_t>(e.column);
                CowVec<double>& col = c == 0 ? sp->x : c <= m ? sp->heights[c - 1] : sp->bottom;
                auto undo = cell_undo(e, t.bar_stacks, *sp, put_cell(col, e.element, e.value));
                bar_stack_rebuild(*sp);
                return undo;
            }
            return std::nullopt;
        case PlotKind::Circle:
        case PlotKind::Wedge:
            // One row; see ShapeDataEdit.
            return std::nullopt;
        case PlotKind::Pie:
            // Replaced whole; see PieDataEdit.
            return std::nullopt;
    }
    return std::nullopt;
}

namespace edits_detail {

// Swaps a text's content in, from a 2D or 3D holder's `texts`.
template <class Vec>
std::optional<PlotDataOp> text_op(Vec& v, const TextDataEdit& e) {
    if (e.kind != PlotKind::Text) return std::nullopt;
    auto* tp = op_target(v, e);
    if (!tp) return std::nullopt;
    TextDataEdit inv = retarget(e, v, *tp);
    inv.content = std::move(tp->content);
    tp->content = e.content;
    return inv;
}

} // namespace edits_detail

template <class T>
std::optional<PlotDataOp> apply_plot_data_op(T& t, const TextDataEdit& e) {
    return edits_detail::text_op(t.texts, e);
}

template <class T>
std::optional<PlotDataOp> apply_plot_data_op(T& t, const BarWidthEdit& e) {
    if (e.kind != PlotKind::Bar) return std::nullopt;
    auto* bp = edits_detail::op_target(t.bars, e);
    if (!bp || !bp->widths.empty()) return std::nullopt;
    BarWidthEdit inv = edits_detail::retarget(e, t.bars, *bp);
    inv.width = bp->bar_width;
    bp->bar_width = e.width;
    return inv;
}

namespace edits_detail {

// The checks the plotting calls make (read_back::check_round() and friends), for
// numbers a panel typed: an edit that fails them changes nothing.
inline bool shape_numbers_ok(const WedgeData& d, bool wedge) {
    if (!std::isfinite(d.cx.v) || !std::isfinite(d.cy.v) || !std::isfinite(d.r.v)) return false;
    if (!(d.r.v > 0.0)) return false;
    if (d.r.space == Coords::Data && (d.cx.space != Coords::Data || d.cy.space != Coords::Data)) return false;
    if (!wedge) return true;
    return std::isfinite(d.theta1) && std::isfinite(d.theta2) && std::isfinite(d.inner)
           && d.inner >= 0.0 && d.inner < d.r.v;
}

inline bool axline_numbers_ok(const AxLineData& d) {
    if (d.mode == AxLineMode::Value) return std::isfinite(d.value);
    if (!std::isfinite(d.x.v) || !std::isfinite(d.y.v) || !std::isfinite(d.slope)) return false;
    if (d.mode != AxLineMode::TwoPoints) return true;
    if (!std::isfinite(d.x2.v) || !std::isfinite(d.y2.v)) return false;
    return !(d.x.space == d.x2.space && d.y.space == d.y2.space && d.x.v == d.x2.v && d.y.v == d.y2.v);
}

} // namespace edits_detail

template <class T>
std::optional<PlotDataOp> apply_plot_data_op(T& t, const ShapeDataEdit& e) {
    if (!edits_detail::shape_numbers_ok(e.data, e.kind == PlotKind::Wedge)) return std::nullopt;
    using edits_detail::op_target;
    using edits_detail::retarget;
    if (e.kind == PlotKind::Circle) {
        auto* p = op_target(t.circles, e);
        if (!p) return std::nullopt;
        ShapeDataEdit inv = retarget(e, t.circles, *p);
        inv.data = WedgeData{p->cx, p->cy, p->r};
        p->cx = e.data.cx; p->cy = e.data.cy; p->r = e.data.r;
        return inv;
    }
    if (e.kind == PlotKind::Wedge) {
        auto* p = op_target(t.wedges, e);
        if (!p) return std::nullopt;
        ShapeDataEdit inv = retarget(e, t.wedges, *p);
        inv.data = WedgeData{p->cx, p->cy, p->r, p->theta1, p->theta2, p->inner};
        p->cx = e.data.cx; p->cy = e.data.cy; p->r = e.data.r;
        p->theta1 = e.data.theta1; p->theta2 = e.data.theta2; p->inner = e.data.inner;
        return inv;
    }
    return std::nullopt;
}

namespace edits_detail {

// read_back::check_pie()'s rules, for numbers a panel typed.
inline bool pie_numbers_ok(const PieData& d, bool normalize) {
    double sum = 0.0;
    for (const double v : d.values) {
        if (!std::isfinite(v) || v < 0.0) return false;
        sum += v;
    }
    if (!(sum > 0.0) || (!normalize && sum > 1.0 + 1e-9)) return false;
    if (!d.labels.empty() && d.labels.size() != d.values.size()) return false;
    if (!d.explode.empty() && d.explode.size() != d.values.size()) return false;
    for (const double x : d.explode)
        if (!std::isfinite(x) || x < 0.0) return false;
    return true;
}

} // namespace edits_detail

template <class T>
std::optional<PlotDataOp> apply_plot_data_op(T& t, const PieDataEdit& e) {
    if constexpr (requires { t.pies; }) {
        if (e.kind != PlotKind::Pie) return std::nullopt;
        auto* p = edits_detail::op_target(t.pies, e);
        if (!p || !edits_detail::pie_numbers_ok(e.data, p->opts.normalize)) return std::nullopt;
        PieDataEdit inv = edits_detail::retarget(e, t.pies, *p);
        inv.data = PieData{p->values.get(), p->labels, p->explode};
        p->values = e.data.values;
        p->labels = e.data.labels;
        p->explode = e.data.explode;
        return inv;
    } else {
        return std::nullopt;
    }
}

template <class T>
std::optional<PlotDataOp> apply_plot_data_op(T& t, const AxLineDataEdit& e) {
    if (e.kind != PlotKind::AxLine) return std::nullopt;
    if (!edits_detail::axline_numbers_ok(e.data)) return std::nullopt;
    auto* p = edits_detail::op_target(t.axlines, e);
    if (!p) return std::nullopt;
    AxLineDataEdit inv = edits_detail::retarget(e, t.axlines, *p);
    inv.data = AxLineData{p->value, p->mode, p->x, p->y, p->x2, p->y2, p->slope};
    p->value = e.data.value;
    p->mode = e.data.mode;
    p->x = e.data.x; p->y = e.data.y; p->x2 = e.data.x2; p->y2 = e.data.y2;
    p->slope = e.data.slope;
    return inv;
}

namespace edits_detail {

// Insert at `row` (seeded from row-1 if `copy_prev`, else value-initialized) or
// erase at `row`. No-op when the index doesn't fit.
template <class V>
void row_insert(V& v, std::size_t row, bool copy_prev) {
    if (row > v.size()) return;
    auto& vv = mut_ref(v);
    typename V::value_type seed{};
    if (copy_prev && row > 0 && row - 1 < vv.size()) seed = vv[row - 1];
    vv.insert(vv.begin() + static_cast<std::ptrdiff_t>(row), seed);
}

// Insert a given value at `row`; no-op when the index doesn't fit.
template <class V>
void row_insert_value(V& v, std::size_t row, typename V::value_type value) {
    if (row > v.size()) return;
    auto& vv = mut_ref(v);
    vv.insert(vv.begin() + static_cast<std::ptrdiff_t>(row), std::move(value));
}

template <class V>
void row_remove(V& v, std::size_t row) {
    if (row >= v.size()) return;
    auto& vv = mut_ref(v);
    vv.erase(vv.begin() + static_cast<std::ptrdiff_t>(row));
}

// The value at `row`, if there is one.
template <class V>
std::optional<typename V::value_type> value_at(const V& v, std::size_t row) {
    if (row >= v.size()) return std::nullopt;
    return v[row];
}

// ErrorBarStore's columns in PlotRowEdit::Restore::err's order.
inline std::array<CowVec<double>*, 8> err_columns(ErrorBarStore& e) {
    return { &e.x_cap_lo, &e.x_cap_hi, &e.x_box_lo, &e.x_box_hi,
             &e.y_cap_lo, &e.y_cap_hi, &e.y_box_lo, &e.y_box_hi };
}

// One point in or out of object `p` of `v`: its required columns `cols` (the
// first gives the point count) and the optional index-aligned ones
// (hint_labels, error bars, marker sizes, bar bases, widths and colors, a fill's
// mask, a quiver's c), which move only where they reach the row; empty ones
// are left alone. A new point copies its predecessor,
// except for a blank label, unless `e` restores a removed one.
template <class Vec, class P, class... Cols>
std::optional<PlotDataOp> row_op(const PlotRowEdit& e, const Vec& v, P& p, Cols&... cols) {
    const std::size_t n = std::get<0>(std::tie(cols...)).size();
    const bool insert = (e.op == PlotRowEdit::Op::Insert);
    if (insert ? e.row > n : e.row >= n) return std::nullopt;

    PlotRowEdit inv = retarget(e, v, p);
    inv.restore.reset();
    // A fill has neither labels nor error bars, a quiver no error bars: empty
    // stand-ins.
    std::vector<std::string> no_labels;
    ErrorBarStore no_err;
    std::vector<std::string>* label_col = &no_labels;
    ErrorBarStore* err_data = &no_err;
    if constexpr (requires { p.opts.hint_labels; }) label_col = &p.opts.hint_labels;
    if constexpr (requires { p.err; }) err_data = &p.err;
    auto& labels = *label_col;
    // Optional values from the neighbour (at row 0 the next one; a size of 0
    // would hide it).
    auto copy_neighbor = [&](auto& col) {
        if (!col.empty() && e.row <= col.size())
            row_insert_value(col, e.row, col[e.row > 0 ? e.row - 1 : 0]);
    };
    const auto err = err_columns(*err_data);
    // A scatter's per-point sizes, a bar's bases, a fill's mask or a quiver's c, or a
    // stand-in empty column for other kinds.
    CowVec<double> no_sizes;
    CowVec<double>* sizes = &no_sizes;
    if constexpr (requires { p.sizes; }) sizes = &p.sizes;
    else if constexpr (requires { p.bottom; }) sizes = &p.bottom;
    else if constexpr (requires { p.exclude; }) sizes = &p.exclude;
    else if constexpr (requires { p.c; }) sizes = &p.c;
    if (insert && e.restore) {
        const PlotRowEdit::Restore& r = *e.restore;
        std::size_t i = 0;
        ((row_insert_value(cols, e.row, i < r.cols.size() ? r.cols[i] : 0.0), ++i), ...);
        if (r.label) row_insert_value(labels, e.row, *r.label);
        for (std::size_t k = 0; k < err.size(); ++k)
            if (r.err[k]) row_insert_value(*err[k], e.row, *r.err[k]);
        if (r.size) row_insert_value(*sizes, e.row, *r.size);
        if constexpr (requires { p.widths; }) {
            // Rows may have changed since the removal: a column is empty or one
            // per bar, whatever the restored row had.
            auto restore = [&](auto& col, const auto& value) {
                if (value && (n == 0 || !col.empty())) row_insert_value(col, e.row, *value);
                else copy_neighbor(col);
            };
            restore(p.widths, r.width);
            restore(p.colors, r.color);
        }
    } else if (insert) {
        (row_insert(cols, e.row, true), ...);
        if (!labels.empty()) row_insert(labels, e.row, false);
        for (CowVec<double>* c : err)
            if (!c->empty()) row_insert(*c, e.row, true);
        copy_neighbor(*sizes);
        if constexpr (requires { p.widths; }) {
            copy_neighbor(p.widths);
            copy_neighbor(p.colors);
        }
    } else {
        PlotRowEdit::Restore r;
        (r.cols.push_back(cols[e.row]), ...);
        r.label = value_at(labels, e.row);
        for (std::size_t k = 0; k < err.size(); ++k) r.err[k] = value_at(*err[k], e.row);
        r.size = value_at(*sizes, e.row);
        if constexpr (requires { p.widths; }) {
            r.width = value_at(p.widths, e.row);
            r.color = value_at(p.colors, e.row);
            row_remove(p.widths, e.row);
            row_remove(p.colors, e.row);
        }
        inv.restore = std::move(r);
        (row_remove(cols, e.row), ...);
        row_remove(labels, e.row);
        for (CowVec<double>* c : err) row_remove(*c, e.row);
        row_remove(*sizes, e.row);
    }
    if constexpr (requires { p.widths; }) p.edit_stamp = next_snapshot_generation();
    inv.op = insert ? PlotRowEdit::Op::Remove : PlotRowEdit::Op::Insert;
    return inv;
}

// row_op() for a stack, whose layer count is its own: x and every layer move
// together, a new point copying its predecessor; the curves follow.
template <class Vec>
std::optional<PlotDataOp> stack_row_op(const PlotRowEdit& e, const Vec& v, StackPlot& p) {
    const std::size_t n = p.x.size();
    const bool insert = (e.op == PlotRowEdit::Op::Insert);
    if (insert ? e.row > n : e.row >= n) return std::nullopt;
    PlotRowEdit inv = retarget(e, v, p);
    inv.restore.reset();
    const auto each = [&](auto&& f) {
        f(p.x, 0);
        for (std::size_t k = 0; k < p.ys.size(); ++k) f(p.ys[k], k + 1);
    };
    if (insert && e.restore) {
        const auto& cols = e.restore->cols;
        each([&](CowVec<double>& c, std::size_t i) {
            row_insert_value(c, e.row, i < cols.size() ? cols[i] : 0.0);
        });
    } else if (insert) {
        each([&](CowVec<double>& c, std::size_t) { row_insert(c, e.row, true); });
    } else {
        PlotRowEdit::Restore r;
        each([&](CowVec<double>& c, std::size_t) {
            r.cols.push_back(c[e.row]);
            row_remove(c, e.row);
        });
        inv.restore = std::move(r);
    }
    stack_rebuild(p);
    inv.op = insert ? PlotRowEdit::Op::Remove : PlotRowEdit::Op::Insert;
    return inv;
}

// stack_row_op() for a bar stack, whose bottom and hint labels move with the
// row where they reach it, as a bar's do (see row_op()).
template <class Vec>
std::optional<PlotDataOp> bar_stack_row_op(const PlotRowEdit& e, const Vec& v, BarStackPlot& p) {
    const std::size_t n = p.x.size();
    const bool insert = (e.op == PlotRowEdit::Op::Insert);
    if (insert ? e.row > n : e.row >= n) return std::nullopt;
    PlotRowEdit inv = retarget(e, v, p);
    inv.restore.reset();
    std::vector<std::string>& labels = p.opts.hint_labels;
    const auto each = [&](auto&& f) {
        f(p.x, 0);
        for (std::size_t k = 0; k < p.heights.size(); ++k) f(p.heights[k], k + 1);
    };
    if (insert && e.restore) {
        const PlotRowEdit::Restore& r = *e.restore;
        each([&](CowVec<double>& c, std::size_t i) {
            row_insert_value(c, e.row, i < r.cols.size() ? r.cols[i] : 0.0);
        });
        if (r.label) row_insert_value(labels, e.row, *r.label);
        if (r.size) row_insert_value(p.bottom, e.row, *r.size);
    } else if (insert) {
        each([&](CowVec<double>& c, std::size_t) { row_insert(c, e.row, true); });
        if (!labels.empty()) row_insert(labels, e.row, false);
        if (!p.bottom.empty() && e.row <= p.bottom.size())
            row_insert_value(p.bottom, e.row, p.bottom[e.row > 0 ? e.row - 1 : 0]);
    } else {
        PlotRowEdit::Restore r;
        each([&](CowVec<double>& c, std::size_t) {
            r.cols.push_back(c[e.row]);
            row_remove(c, e.row);
        });
        r.label = value_at(labels, e.row);
        r.size = value_at(p.bottom, e.row);
        row_remove(labels, e.row);
        row_remove(p.bottom, e.row);
        inv.restore = std::move(r);
    }
    bar_stack_rebuild(p);
    inv.op = insert ? PlotRowEdit::Op::Remove : PlotRowEdit::Op::Insert;
    return inv;
}

} // namespace edits_detail

// Adds or removes one data point.
template <class T>
std::optional<PlotDataOp> apply_plot_data_op(T& t, const PlotRowEdit& e) {
    using edits_detail::op_target;
    using edits_detail::row_op;
    switch (e.kind) {
        case PlotKind::Line:
            if (auto* lp = op_target(t.lines, e)) return row_op(e, t.lines, *lp, lp->x, lp->y);
            return std::nullopt;
        case PlotKind::Scatter:
            if (auto* sp = op_target(t.scatters, e))
                return row_op(e, t.scatters, *sp, sp->x, sp->y);
            return std::nullopt;
        case PlotKind::Bar:
            if (auto* bp = op_target(t.bars, e))
                return row_op(e, t.bars, *bp, bp->centers, bp->heights);
            return std::nullopt;
        case PlotKind::ScatterZ:
            if (auto* sp = op_target(t.scatter_z, e))
                return row_op(e, t.scatter_z, *sp, sp->x, sp->y, sp->z);
            return std::nullopt;
        case PlotKind::Fill:
            if (auto* fp = op_target(t.fills, e))
                return row_op(e, t.fills, *fp, fp->x, fp->y1, fp->y2);
            return std::nullopt;
        case PlotKind::Quiver:
            if (auto* qp = op_target(t.quivers, e))
                return row_op(e, t.quivers, *qp, qp->x, qp->y, qp->u, qp->v);
            return std::nullopt;
        case PlotKind::Poly:
            if (auto* pp = op_target(t.polys, e))
                return row_op(e, t.polys, *pp, pp->x, pp->y);
            return std::nullopt;
        case PlotKind::HeatmapTri:
            // A vertex belongs to triangles: rows are fixed.
            return std::nullopt;
        case PlotKind::Contour:
            // Its grid is edited through set_contour_data() only.
            return std::nullopt;
        case PlotKind::Circle:
        case PlotKind::Wedge:
            // One row; see ShapeDataEdit.
            return std::nullopt;
        case PlotKind::Pie:
            // Replaced whole; see PieDataEdit.
            return std::nullopt;
        case PlotKind::Stack:
            if (auto* sp = op_target(t.stacks, e))
                return edits_detail::stack_row_op(e, t.stacks, *sp);
            return std::nullopt;
        case PlotKind::BarStack:
            if (auto* sp = op_target(t.bar_stacks, e))
                return edits_detail::bar_stack_row_op(e, t.bar_stacks, *sp);
            return std::nullopt;
        case PlotKind::Heatmap:
        case PlotKind::Bar3D:
            // Not point-addressable; MatrixLineEdit handles these.
            return std::nullopt;
        case PlotKind::Isosurface:
        case PlotKind::IsosurfaceTet:
        case PlotKind::Volume:
        case PlotKind::Surface:
        case PlotKind::Scatter3D:
        case PlotKind::Line3D:
        case PlotKind::SurfaceTri:
        case PlotKind::Quiver3D:
            // 3D-native; see apply_axes3d_data_op().
            return std::nullopt;
        case PlotKind::Text:
            // One row; see TextDataEdit.
            return std::nullopt;
        case PlotKind::AxLine:
        case PlotKind::AxSpan:
            // One fixed row; see the PlotCellEdit applier.
            return std::nullopt;
    }
    return std::nullopt;
}

namespace edits_detail {

// Insert or remove one line of a rows x cols row-major buffer. `row_axis`: a
// row is `cols` contiguous elements. Empty buffers are left alone. An inserted
// line takes `given` when it has the line's length, else copies its
// predecessor (zero-filled at index 0).
template <class V, class G = std::vector<typename V::value_type>>
void grid_reshape(V& v, std::size_t rows, std::size_t cols,
                  bool row_axis, bool insert, std::size_t index, const G* given = nullptr) {
    using Value = typename std::decay_t<decltype(v)>::value_type;
    if (v.empty()) return;
    if (given && given->size() != (row_axis ? cols : rows)) given = nullptr;
    auto& vv = mut_ref(v);
    if (row_axis) {
        const std::size_t at = index * cols;
        if (insert) {
            // Seed from the row above; zero-filled at row 0.
            std::vector<Value> seed(cols);
            if (given)
                for (std::size_t c = 0; c < cols; ++c) seed[c] = static_cast<Value>((*given)[c]);
            else if (index > 0)
                seed.assign(vv.begin() + static_cast<std::ptrdiff_t>(at - cols),
                            vv.begin() + static_cast<std::ptrdiff_t>(at));
            vv.insert(vv.begin() + static_cast<std::ptrdiff_t>(at),
                      seed.begin(), seed.end());
        } else {
            vv.erase(vv.begin() + static_cast<std::ptrdiff_t>(at),
                     vv.begin() + static_cast<std::ptrdiff_t>(at + cols));
        }
    } else {
        // Bottom-up, so offsets computed with the original stride stay valid.
        for (std::size_t r = rows; r-- > 0; ) {
            const std::size_t at = r * cols + index;
            if (insert) {
                Value seed = given ? static_cast<Value>((*given)[r])
                                   : (index > 0) ? vv[at - 1] : Value{};
                vv.insert(vv.begin() + static_cast<std::ptrdiff_t>(at), std::move(seed));
            } else {
                vv.erase(vv.begin() + static_cast<std::ptrdiff_t>(at));
            }
        }
    }
}

// Line `index` of a rows x cols row-major buffer; empty for an empty buffer.
template <class Out, class V>
std::vector<Out> line_of(const V& v, std::size_t rows, std::size_t cols,
                         bool row_axis, std::size_t index) {
    std::vector<Out> out;
    if (v.empty()) return out;
    const std::size_t n = row_axis ? cols : rows;
    out.reserve(n);
    for (std::size_t k = 0; k < n; ++k)
        out.push_back(static_cast<Out>(v[row_axis ? index * cols + k : k * cols + index]));
    return out;
}

// Whether a structural grid edit is allowed; never below 1x1.
inline bool grid_line_ok(std::size_t rows, std::size_t cols,
                         bool row_axis, bool insert, std::size_t index) {
    if (rows == 0 || cols == 0) return false;
    const std::size_t extent = row_axis ? rows : cols;
    if (insert ? (index > extent) : (index >= extent)) return false;
    return insert || extent > 1;
}

// Coordinate for a new grid line: midway between neighbours, or one spacing
// past the end.
inline double grid_coord_seed(const CowVec<double>& c, std::size_t at) {
    const std::size_t n = c.size();
    if (n == 0) return 0.0;
    if (at == 0) return c[0] - (n >= 2 ? c[1] - c[0] : 1.0);
    if (at >= n) return c[n - 1] + (n >= 2 ? c[n - 1] - c[n - 2] : 1.0);
    return 0.5 * (c[at - 1] + c[at]);
}

// The body of every MatrixLineEdit, checked by the caller: line e.index of
// `primary` and the buffers laid out like it (`alt`, null or empty = none;
// `labels`), plus the grid coordinate (`coord`, null for heatmaps), in or out.
// Fills the rest of `inv`. Non-empty hint_labels are padded to rows x cols
// first so they stay aligned; the inverse puts their size back.
template <class Prim, class Labels>
void matrix_line(const MatrixLineEdit& e, MatrixLineEdit& inv, std::size_t rows,
                 std::size_t cols, Prim& primary, CowVec<double>* alt, Labels& labels,
                 CowVec<double>* coord) {
    const bool insert = (e.op == MatrixLineEdit::Op::Insert);
    const bool row_ax = (e.axis == MatrixLineEdit::Axis::Row);
    const MatrixLineEdit::Restore* r = insert && e.restore ? &*e.restore : nullptr;

    inv.op = insert ? MatrixLineEdit::Op::Remove : MatrixLineEdit::Op::Insert;
    inv.restore.reset();
    inv.labels_size.reset();
    if (!labels.empty() && labels.size() != rows * cols) {
        inv.labels_size = labels.size();
        labels.resize(rows * cols);
    }
    if (!insert) {
        MatrixLineEdit::Restore made;
        made.values = line_of<double>(primary, rows, cols, row_ax, e.index);
        if (alt) made.alt = line_of<double>(*alt, rows, cols, row_ax, e.index);
        made.labels = line_of<std::string>(labels, rows, cols, row_ax, e.index);
        if (coord) made.coord = (*coord)[e.index];
        inv.restore = std::move(made);
    }

    // Coordinate first, while rows/cols still describe the buffers.
    if (coord) {
        if (insert) {
            const double at = r ? r->coord : grid_coord_seed(*coord, e.index);
            auto& cv = coord->mut();
            cv.insert(cv.begin() + static_cast<std::ptrdiff_t>(e.index), at);
        } else {
            row_remove(*coord, e.index);
        }
    }
    grid_reshape(primary, rows, cols, row_ax, insert, e.index, r ? &r->values : nullptr);
    if (alt) grid_reshape(*alt, rows, cols, row_ax, insert, e.index, r ? &r->alt : nullptr);
    grid_reshape(labels, rows, cols, row_ax, insert, e.index, r ? &r->labels : nullptr);
    if (e.labels_size) labels.resize(*e.labels_size);
}

} // namespace edits_detail

// Insert or remove a heatmap row/column, re-striding data and hint_labels.
template <class T>
std::optional<PlotDataOp> apply_plot_data_op(T& t, const MatrixLineEdit& e) {
    if (e.kind != PlotKind::Heatmap) return std::nullopt;
    auto* hpp = edits_detail::op_target(t.heatmaps, e);
    if (!hpp) return std::nullopt;
    auto& hp = *hpp;
    if (hp.rows <= 0 || hp.cols <= 0) return std::nullopt;
    // A heatmap_rec()'s shape is fixed by its edges.
    if (hp.mesh()) return std::nullopt;

    // The table has one row per x and one column per y.
    const std::size_t rows = static_cast<std::size_t>(hp.cols);
    const std::size_t cols = static_cast<std::size_t>(hp.rows);
    // A buffer not matching its shape is left alone.
    if (hp.data.size() != rows * cols) return std::nullopt;

    const bool insert = (e.op == MatrixLineEdit::Op::Insert);
    const bool row_ax = (e.axis == MatrixLineEdit::Axis::Row);
    if (!edits_detail::grid_line_ok(rows, cols, row_ax, insert, e.index)) return std::nullopt;

    MatrixLineEdit inv = edits_detail::retarget(e, t.heatmaps, hp);
    edits_detail::matrix_line(e, inv, rows, cols, hp.data, nullptr, hp.opts.hint_labels, nullptr);
    if (row_ax) hp.cols += insert ? 1 : -1;
    else        hp.rows += insert ? 1 : -1;
    return inv;
}

// ---------------------------------------------------------------------------
// Applying data ops to a 3D axes' own plot objects (plane index -1). The
// `kind` guard keeps these and the 2D bodies from both firing. Same
// re-validation and inverse rules as above.
// ---------------------------------------------------------------------------

template <class T>
std::optional<PlotDataOp> apply_plot_data_op(T&, const IsosurfaceLevelsEdit&) { return std::nullopt; }

template <class T>
std::optional<PlotDataOp> apply_axes3d_data_op(T& t, const IsosurfaceLevelsEdit& e) {
    auto apply = [&e](auto& plots) -> std::optional<PlotDataOp> {
        auto* p = edits_detail::find_object(plots, e.plot_index, e.id);
        if (!p || p->levels_revision() > e.seen || !e.valid()) return std::nullopt;
        auto inv = edits_detail::retarget(e, plots, *p);
        inv.seen = p->levels_revision();
        inv.levels = p->levels;
        p->levels = e.levels;
        return inv;
    };
    if (e.kind == PlotKind::IsosurfaceTet) return apply(t.isosurface_tets);
    if (e.kind == PlotKind::Isosurface) return apply(t.isosurfaces);
    return std::nullopt;
}

// Bar3D columns: 0 = u, 1 = v (`element` indexes the vector), 2 = heights,
// 3 = bottoms (`element` is i * |v| + j). Surfaces use columns 0-2.
template <class T>
std::optional<PlotDataOp> apply_axes3d_data_op(T& t, const PlotCellEdit& e) {
    using edits_detail::cell_undo;
    using edits_detail::op_target;
    using edits_detail::put_cell;
    // The column's vector of `p`, or null for a column it has not.
    auto cell = [&e](const auto& v, auto* p, auto pick) -> std::optional<PlotDataOp> {
        if (!p) return std::nullopt;
        CowVec<double>* col = pick(*p);
        if (!col) return std::nullopt;
        return cell_undo(e, v, *p, put_cell(*col, e.element, e.value));
    };
    if (e.kind == PlotKind::Bar3D)
        return cell(t.bars3d, op_target(t.bars3d, e), [&e](auto& b) -> CowVec<double>* {
            switch (e.column) {
                case 0: return &b.u;
                case 1: return &b.v;
                case 2: return &b.heights;
                case 3: return &b.bottoms;
                default: return nullptr;
            }
        });
    if (e.kind == PlotKind::Surface)
        return cell(t.surfaces, op_target(t.surfaces, e), [&e](auto& s) -> CowVec<double>* {
            switch (e.column) {
                case 0: return &s.u;
                case 1: return &s.v;
                case 2: return &s.heights;
                default: return nullptr;
            }
        });
    // Point tables: x, y, z, then values or colors (`element` is the
    // point or vertex index; colors is empty for a flat series). Editing a
    // vertex does not re-triangulate; topology is not editable.
    auto xyzc = [&e](auto& p) -> CowVec<double>* {
        switch (e.column) {
            case 0: return &p.x;
            case 1: return &p.y;
            case 2: return &p.z;
            case 3:
                if constexpr (requires { p.values; }) return &p.values;
                else return &p.colors;
            case 4:
                if constexpr (requires { p.sizes; }) return &p.sizes;   // a cloud's sizes
                else return nullptr;
            default: return nullptr;
        }
    };
    if (e.kind == PlotKind::Scatter3D) return cell(t.scatter3d, op_target(t.scatter3d, e), xyzc);
    if (e.kind == PlotKind::Line3D)    return cell(t.lines3d, op_target(t.lines3d, e), xyzc);
    if (e.kind == PlotKind::SurfaceTri)
        return cell(t.surface_tri, op_target(t.surface_tri, e), xyzc);
    if (e.kind == PlotKind::IsosurfaceTet) {
        if (e.column != 3 && !std::isfinite(e.value)) return std::nullopt;
        auto* p = op_target(t.isosurface_tets, e);
        auto undo = cell(t.isosurface_tets, p, xyzc);
        if (undo) p->meshes = std::make_shared<IsosurfaceMeshes>();
        return undo;
    }
    // Quiver3D: x, y, z, u, v, w, then c (empty for a flat field).
    if (e.kind == PlotKind::Quiver3D)
        return cell(t.quivers3d, op_target(t.quivers3d, e), [&e](auto& q) -> CowVec<double>* {
            switch (e.column) {
                case 0: return &q.x;
                case 1: return &q.y;
                case 2: return &q.z;
                case 3: return &q.u;
                case 4: return &q.v;
                case 5: return &q.w;
                case 6: return &q.c;
                default: return nullptr;
            }
        });
    return std::nullopt;
}

template <class T>
std::optional<PlotDataOp> apply_axes3d_data_op(T& t, const BarWidthEdit& e) {
    if (e.kind != PlotKind::Bar3D || (e.column != 0 && e.column != 1)) return std::nullopt;
    auto* b = edits_detail::op_target(t.bars3d, e);
    if (!b) return std::nullopt;
    double& w = e.column == 0 ? b->u_width : b->v_width;
    BarWidthEdit inv = edits_detail::retarget(e, t.bars3d, *b);
    inv.width = w;
    w = e.width;
    return inv;
}

namespace edits_detail {

// A grid kind's MatrixLineEdit: its coordinate vector and every matrix
// striding against it move together. `alt` is a second matrix (bar bottoms),
// null for none; an empty one stays empty.
template <class Vec, class P>
std::optional<PlotDataOp> grid_line_op(const MatrixLineEdit& e, const Vec& v, P& p,
                                       CowVec<double>& primary, CowVec<double>* alt) {
    const std::size_t rows = p.u.size(), cols = p.v.size();
    const bool insert = (e.op == MatrixLineEdit::Op::Insert);
    const bool row_ax = (e.axis == MatrixLineEdit::Axis::Row);
    if (!grid_line_ok(rows, cols, row_ax, insert, e.index)) return std::nullopt;
    // A mismatched buffer is left alone, as for heatmaps.
    if (primary.size() != rows * cols) return std::nullopt;
    if (alt && !alt->empty() && alt->size() != rows * cols) return std::nullopt;

    MatrixLineEdit inv = retarget(e, v, p);
    matrix_line(e, inv, rows, cols, primary, alt, p.opts.hint_labels, row_ax ? &p.u : &p.v);
    return inv;
}

} // namespace edits_detail

template <class T>
std::optional<PlotDataOp> apply_axes3d_data_op(T& t, const MatrixLineEdit& e) {
    using edits_detail::op_target;
    if (e.kind == PlotKind::Bar3D) {
        auto* bp = op_target(t.bars3d, e);
        if (!bp) return std::nullopt;
        return edits_detail::grid_line_op(e, t.bars3d, *bp, bp->heights, &bp->bottoms);
    }
    if (e.kind == PlotKind::Surface) {
        auto* sp = op_target(t.surfaces, e);
        if (!sp) return std::nullopt;
        return edits_detail::grid_line_op(e, t.surfaces, *sp, sp->heights, nullptr);
    }
    return std::nullopt;
}

template <class T>
std::optional<PlotDataOp> apply_axes3d_data_op(T&, const PlotRowEdit&) {
    // Not point-addressable for grids; MatrixLineEdit handles them.
    return std::nullopt;
}

template <class T>
std::optional<PlotDataOp> apply_axes3d_data_op(T& t, const TextDataEdit& e) {
    return edits_detail::text_op(t.texts, e);
}

// Shapes and reference lines are 2D kinds: on a plane, through the sheet.
template <class T>
std::optional<PlotDataOp> apply_axes3d_data_op(T&, const ShapeDataEdit&) { return std::nullopt; }

template <class T>
std::optional<PlotDataOp> apply_axes3d_data_op(T&, const AxLineDataEdit&) { return std::nullopt; }

template <class T>
std::optional<PlotDataOp> apply_axes3d_data_op(T&, const PieDataEdit&) { return std::nullopt; }

namespace edits_detail {

// Only adjacent whole selections can collapse. A setter, a different target
// or an invalid replacement (a no-op on replay) must not erase a prior edit.
inline bool replaces_levels(const PlotDataOp& old, const PlotDataOp& next) {
    const auto* b = std::get_if<IsosurfaceLevelsEdit>(&next);
    if (!b) return false;
    const auto* a = std::get_if<IsosurfaceLevelsEdit>(&old);
    return a && a->kind == b->kind && a->plane_index < 0 && b->plane_index < 0 &&
           a->seen == b->seen && a->id == b->id &&
           (a->id || a->plot_index == b->plot_index) && b->valid();
}

inline void append_plot_ops(std::vector<PlotDataOp>& dst, const std::vector<PlotDataOp>& src) {
    for (const auto& op : src) {
        if (!dst.empty() && replaces_levels(dst.back(), op)) dst.back() = op;
        else dst.push_back(op);
    }
}

} // namespace edits_detail

// Applies an ordered op stream, prepending each op's inverse to `inv` (so it
// runs last-first). The 2D overload skips plane-addressed ops; the 3D overload
// (targets with planes) routes plane -1 to the axes' own objects and others to
// the plane's sheet.
template <class T>
void apply_plot_data_ops(T& t, const std::vector<PlotDataOp>& ops,
                         std::vector<PlotDataOp>* inv = nullptr) {
    for (const auto& op : ops) {
        if (plot_op_plane(op) >= 0) continue;
        auto undo = std::visit([&t](const auto& o) { return apply_plot_data_op(t, o); }, op);
        if (inv && undo) inv->insert(inv->begin(), std::move(*undo));
    }
}

template <class T>
    requires requires(T& t) { t.plane_at(std::size_t{0}).sheet; }
void apply_plot_data_ops(T& t, const std::vector<PlotDataOp>& ops,
                         std::vector<PlotDataOp>* inv = nullptr) {
    for (const auto& op : ops) {
        const int pi = plot_op_plane(op);
        std::optional<PlotDataOp> undo;
        if (pi < 0) {
            undo = std::visit([&t](const auto& o) { return apply_axes3d_data_op(t, o); }, op);
        } else {
            auto* plane = edits_detail::find_plane(t, pi, plot_op_plane_id(op));
            if (!plane) continue;
            auto& sheet = plane->sheet;
            undo = std::visit([&sheet](const auto& o) { return apply_plot_data_op(sheet, o); }, op);
            if (undo)
                std::visit([&](auto& u) {
                    u.plane_index = edits_detail::plane_index_of(t, plane);
                    u.plane_id = plane->id;
                }, *undo);
        }
        if (inv && undo && (inv->empty() || !edits_detail::replaces_levels(*undo, inv->front())))
            inv->insert(inv->begin(), std::move(*undo));
    }
}

// ---------------------------------------------------------------------------
// Plot-object appearance
// ---------------------------------------------------------------------------
// What assign_plot_opts() replaced: where the object is now, its id, and its
// old options (`hint_labels` left empty: the apply keeps them anyway).
template <class Opts>
struct ReplacedOpts {
    int      index = 0;
    ObjectId id    = 0;
    Opts     old;
};

// A stack can shrink and grow back to the same size before replay. Its new
// layers must not inherit the removed layers' colors or names.
template <class Stack, class Opts>
void keep_layer_styles(Stack& p, const Opts& old, unsigned long long layers_seen) {
    const bool changed = p.layers_stamp > layers_seen;
    if (changed || p.opts.colors.size() != p.layer_count()) p.opts.colors = old.colors;
    if (changed || (!p.opts.names.empty() && p.opts.names.size() != p.layer_count())) p.opts.names = old.names;
}

// Assign an object's options, keeping its current `hint_labels` (data owned by
// the Data panel, which the options copy may have stale), when the new
// options leave it unset its `color`, and its `visible` when
// set_<kind>_visible() ran after the snapshot the edit was made over
// (`visible_seen`, the object's visible_stamp then), and its `zorder` likewise
// for set_zorder() (`zorder_seen`). Edits name objects
// as data ops do (find_object()). Nothing when the object is gone.
template <class Vec, class Opts>
std::optional<ReplacedOpts<Opts>> assign_plot_opts(Vec& v, int idx, ObjectId id, const Opts& o,
                                                   unsigned long long visible_seen = ~0ull,
                                                   unsigned long long zorder_seen = ~0ull,
                                                   unsigned long long opts_seen = ~0ull,
                                                   AppearanceRevision revision = {},
                                                   unsigned long long bands_seen = ~0ull,
                                                   unsigned long long layers_seen = ~0ull) {
    auto* p = edits_detail::find_object(v, idx, id);
    if (!p) return std::nullopt;
    // The program replaced the options since the panel drew: its call wins.
    if (p->opts_stamp > opts_seen) return std::nullopt;
    revision.apply(p->opts_stamp, p->refresh_stamp);
    // The program's `visible`, if it set one since the panel drew.
    const std::optional<bool> kept = p->visible_stamp > visible_seen
                                         ? std::optional(visible_flag(p->opts)) : std::nullopt;
    // The program's `zorder`, likewise.
    std::optional<int> kept_z;
    if (p->zorder_stamp > zorder_seen) kept_z = zorder_field(p->opts);
    if constexpr (requires { p->order_import; }) {
        // A saved integer may equal the adapter rank it replaces, but no
        // longer denotes the same float. Mark even those imports.
        if (!kept_z && revision.inherited_order) p->order_import = revision.inherited_order;
        else if (!kept_z && !revision.rejected_order)
            p->order_import = revision.stamp ? revision.stamp : next_snapshot_generation();
    }
    if constexpr (!requires { p->opts.hint_labels; }) {
        // A text, a reference line or span, a fill: nothing in its style is
        // data (a fill's mask moved out at the call). An unset `color` keeps
        // the object's, as below.
        ReplacedOpts<Opts> r{ static_cast<int>(p - v.data()), p->id, std::move(p->opts) };
        p->opts = o;
        if constexpr (std::is_same_v<Opts, FigureImageOptions>)
            figure_image::reconcile(p->opts, *p->data, r.old);
        if constexpr (requires { p->opts.color.has_value(); })
            if (!p->opts.color) p->opts.color = r.old.color;
        if (kept) visible_flag(p->opts) = *kept;
        if (kept_z) zorder_field(p->opts) = *kept_z;
        // A contour's drawing data follows its options (levels, norm, filled);
        // a stack's too, after reconciling its layer styles.
        if constexpr (std::is_same_v<std::decay_t<decltype(*p)>, ContourPlot>) {
            if (p->bands_stamp > bands_seen) {
                p->opts.levels = r.old.levels;
                p->opts.filled = r.old.filled;
            }
            contour_rebuild(*p);
        }
        if constexpr (std::is_same_v<std::decay_t<decltype(*p)>, StackPlot>) {
            keep_layer_styles(*p, r.old, layers_seen);
            stack_rebuild(*p);
        }
        return r;
    } else {
        auto labels = std::move(p->opts.hint_labels);
        ReplacedOpts<Opts> r{ static_cast<int>(p - v.data()), p->id, std::move(p->opts) };
        r.old.hint_labels.clear();
        p->opts = o;
        p->opts.hint_labels = std::move(labels);
        // An unset `color` keeps the object's, which drawing reads as always set
        // (see plot_objects.h).
        if constexpr (requires { p->opts.color.has_value(); })
            if (!p->opts.color) p->opts.color = r.old.color;
        // Likewise a quiver's `scale`, set since the call.
        if constexpr (requires { p->opts.amp.has_value(); })
            if (!p->opts.amp) p->opts.amp = r.old.amp;
        // A heatmap_rec() stays "lower" (set_heatmap_options() refuses anything else).
        if constexpr (requires { p->mesh(); p->opts.origin; })
            if (p->mesh()) p->opts.origin = "lower";
        if (kept) visible_flag(p->opts) = *kept;
        if (kept_z) zorder_field(p->opts) = *kept_z;
        // A bar stack's bars follow its options, as a stack's (its bottom is
        // data, moved out at the call).
        if constexpr (std::is_same_v<std::decay_t<decltype(*p)>, BarStackPlot>) {
            p->opts.bottom.clear();
            keep_layer_styles(*p, r.old, layers_seen);
            bar_stack_rebuild(*p);
        }
        return r;
    }
}

namespace edits_detail {

// The vector of a 2D holder that options type `O` styles.
template <class O, class T>
auto& styled_vector(T& t) {
    if constexpr (std::is_same_v<O, LineOptions>)         return t.lines;
    else if constexpr (std::is_same_v<O, ScatterOptions>) return t.scatters;
    else if constexpr (std::is_same_v<O, BarOptions>)     return t.bars;
    else if constexpr (std::is_same_v<O, HeatmapOptions>) return t.heatmaps;
    else if constexpr (std::is_same_v<O, TextStyle>)      return t.texts;
    else if constexpr (std::is_same_v<O, AxLineOptions>)  return t.axlines;
    else if constexpr (std::is_same_v<O, AxSpanOptions>)  return t.axspans;
    else if constexpr (std::is_same_v<O, FillOptions>)    return t.fills;
    else if constexpr (std::is_same_v<O, QuiverOptions>)  return t.quivers;
    else if constexpr (std::is_same_v<O, PolyOptions>)    return t.polys;
    else if constexpr (std::is_same_v<O, CircleOptions>)  return t.circles;
    else if constexpr (std::is_same_v<O, WedgeOptions>)   return t.wedges;
    else if constexpr (std::is_same_v<O, HeatmapTriOptions>) return t.heatmap_tris;
    else if constexpr (std::is_same_v<O, ContourOptions>) return t.contours;
    else if constexpr (std::is_same_v<O, PieOptions>)     return t.pies;
    else if constexpr (std::is_same_v<O, StackOptions>)   return t.stacks;
    else if constexpr (std::is_same_v<O, BarStackOptions>) return t.bar_stacks;
    else                                                  return t.scatter_z;
}

// Prepends `v` to `*inv`, if there is one: an inverse list runs last-first.
template <class V>
void prepend(std::vector<V>* inv, V v) {
    if (inv) inv->insert(inv->begin(), std::move(v));
}

} // namespace edits_detail

// The variant alternative picks the vector. Returns the inverse, addressed to
// the object as it is now (the caller fills in the plane).
template <class T>
std::optional<PlotStyleEdit> apply_plot_style_edit(T& t, const PlotStyleEdit& e) {
    return std::visit([&](const auto& o) -> std::optional<PlotStyleEdit> {
        using O = std::decay_t<decltype(o)>;
        auto r = assign_plot_opts(edits_detail::styled_vector<O>(t), e.plot_index, e.id, o,
                                  e.visible_seen, e.zorder_seen, e.opts_seen, e.revision, e.bands_seen, e.layers_seen);
        if (!r) return std::nullopt;
        PlotStyleEdit inv = e;
        inv.revision = AppearanceRevision::inverse();
        inv.plot_index = r->index;
        inv.id = r->id;
        inv.opts = std::move(r->old);
        return inv;
    }, e.opts);
}

// As apply_plot_data_ops(): 2D targets take plane -1 only; 3D targets take
// plane-addressed edits only (their own objects use AxesEdit3D's lanes).
template <class T>
void apply_plot_style_edits(T& t, const std::vector<PlotStyleEdit>& es,
                            std::vector<PlotStyleEdit>* inv = nullptr) {
    for (const auto& e : es) {
        if (e.plane_index >= 0) continue;
        if (auto undo = apply_plot_style_edit(t, e)) edits_detail::prepend(inv, std::move(*undo));
    }
}

template <class T>
    requires requires(T& t) { t.plane_at(std::size_t{0}).sheet; }
void apply_plot_style_edits(T& t, const std::vector<PlotStyleEdit>& es,
                            std::vector<PlotStyleEdit>* inv = nullptr) {
    for (const auto& e : es) {
        if (e.plane_index < 0) continue;
        auto* plane = edits_detail::find_plane(t, e.plane_index, e.plane_id);
        if (!plane) continue;
        auto undo = apply_plot_style_edit(plane->sheet, e);
        // Snapshot only: the plane's cached raster must redraw.
        if constexpr (requires { plane->style_generation; })
            plane->style_generation = next_snapshot_generation();
        if (!undo) continue;
        undo->plane_index = edits_detail::plane_index_of(t, plane);
        undo->plane_id = plane->id;
        edits_detail::prepend(inv, std::move(*undo));
    }
}

// The setter-group edits shared by 2D and 3D axes (and in 3D the box and
// aspect), each group applied unless its setter ran after the snapshot the
// panel drew (StyleStamps). For Axes::Impl, Axes3D::Impl and both snapshots.
// With ScaleLimits::Keep a scale leaves set limits as they are: the journal's
// replay, whose limit lane already carries each reset (LimitEdits::ScaleReset)
// and which ends with drop_unplaceable_limits().
template <typename T, typename E>
void apply_style_edits(T& dst, const E& e, E* inv = nullptr, ScaleLimits sl = ScaleLimits::Reset) {
    const StyleStamps& have = dst.style_stamps;
    const StyleStamps& seen = e.style_seen;
    // The inverse's field for member `m`, or null.
    auto undo = [inv](auto E::* m) { return inv ? &(inv->*m) : nullptr; };
    auto put = [](auto& d, const auto& v, auto* old) {
        if (!v) return;
        if (old) *old = d;
        d = *v;
    };
    // Empty = back to auto; absent = unchanged.
    auto ticks = [](auto& d, const std::optional<std::vector<Tick>>& v,
                    std::optional<std::vector<Tick>>* old) {
        if (!v) return;
        if (old) *old = d ? *d : std::vector<Tick>{};
        d = v->empty() ? std::nullopt : std::optional(*v);
    };
    if (have.grid <= seen.grid) {
        put(dst.grid_enabled, e.grid_enabled, undo(&E::grid_enabled));
        put(dst.grid_opts,    e.grid_opts,    undo(&E::grid_opts));
    }
    if (have.style <= seen.style) put(dst.axes_style, e.axes_style, undo(&E::axes_style));
    if (have.legend <= seen.legend) {
        put(dst.legend_enabled, e.legend_enabled, undo(&E::legend_enabled));
        if (e.legend_opts) {
            // Cosmetic edits (including undo) must not retarget live keys.
            auto entries = std::move(dst.legend_opts.entries);
            put(dst.legend_opts, e.legend_opts, undo(&E::legend_opts));
            dst.legend_opts.entries = std::move(entries);
        }
    }
    if (have.colorbar <= seen.colorbar)
        put(dst.colorbar_opts, e.colorbar_opts, undo(&E::colorbar_opts));
    if (have.xticks <= seen.xticks)
        ticks(dst.xticks_override, e.xticks_override, undo(&E::xticks_override));
    if (have.yticks <= seen.yticks)
        ticks(dst.yticks_override, e.yticks_override, undo(&E::yticks_override));
    if constexpr (requires { dst.xscale; e.xscale; }) {
        // A scale drops set limits it can't place
        // (the inverse restores them, unless the limit lane already recorded older).
        auto scale = [&](AxisScale& d, const std::optional<AxisScale>& v, std::optional<AxisScale>* old,
                         bool& lim_auto, double lo, double hi, std::optional<bool>* old_auto,
                         std::optional<double>* old_lo, std::optional<double>* old_hi) {
            if (!v) return;
            if (old) *old = d;
            d = *v;
            if (sl == ScaleLimits::Keep || lim_auto || limits_fit(d, lo, hi)) return;
            if (old_auto && !*old_auto) {
                *old_auto = false;
                *old_lo = lo;
                *old_hi = hi;
            }
            lim_auto = true;
        };
        if (have.xticks <= seen.xticks)
            scale(dst.xscale, e.xscale, undo(&E::xscale), dst.xlim_auto, dst.xmin, dst.xmax,
                  undo(&E::xlim_auto), undo(&E::xmin), undo(&E::xmax));
        if (have.yticks <= seen.yticks)
            scale(dst.yscale, e.yscale, undo(&E::yscale), dst.ylim_auto, dst.ymin, dst.ymax,
                  undo(&E::ylim_auto), undo(&E::ymin), undo(&E::ymax));
        if constexpr (requires { dst.zscale; e.zscale; })
            if (have.zticks <= seen.zticks)
                scale(dst.zscale, e.zscale, undo(&E::zscale), dst.zlim_auto, dst.zmin, dst.zmax,
                      undo(&E::zlim_auto), undo(&E::zmin), undo(&E::zmax));
    }
    if constexpr (requires { dst.xtick_format; e.xtick_format; }) {
        if (have.xticks <= seen.xticks) put(dst.xtick_format, e.xtick_format, undo(&E::xtick_format));
        if (have.yticks <= seen.yticks) put(dst.ytick_format, e.ytick_format, undo(&E::ytick_format));
    }
    if constexpr (requires { dst.ztick_format; e.ztick_format; })
        if (have.zticks <= seen.zticks) put(dst.ztick_format, e.ztick_format, undo(&E::ztick_format));
    // 2D only.
    if constexpr (requires { dst.secondary_at(true); e.secondary; }) {
        for (const auto& s : e.secondary) {
            auto* d = dst.secondary_at(s.x);
            if (!d || d->id != s.id) continue;
            SecondaryEdit old(*d);
            const auto& h = d->stamps;
            if (h.title == s.seen.title) put(d->title, s.title, &old.title);
            if (h.visible == s.seen.visible) put(d->visible, s.visible, &old.visible);
            if (h.format == s.seen.format) put(d->format, s.format, &old.format);
            if (h.count == s.seen.count) put(d->count, s.count, &old.count);
            if (h.ticks == s.seen.ticks) ticks(d->ticks, s.ticks, &old.ticks);
            if (h.style == s.seen.style) put(d->style, s.style, &old.style);
            if (old.empty()) continue;
            d->layout_stamp = next_snapshot_generation();
            if (inv) inv->secondary.push_back(std::move(old));
        }
    }
    if constexpr (requires { dst.axis_on; e.axis_on; }) {
        // Both shared (a share id or group on each): no axis left to widen.
        if (e.aspect && have.aspect <= seen.aspect && !(e.aspect->datalim() && dst.xshare && dst.yshare))
            put(dst.aspect, e.aspect, undo(&E::aspect));
        if (have.axis <= seen.axis) put(dst.axis_on, e.axis_on, undo(&E::axis_on));
    }
    if constexpr (requires { dst.xaxis_on; e.xaxis_on; })
        if (have.axis <= seen.axis) {
            put(dst.xaxis_on, e.xaxis_on, undo(&E::xaxis_on));
            put(dst.yaxis_on, e.yaxis_on, undo(&E::yaxis_on));
        }
    if constexpr (requires { dst.zaxis_on; e.zaxis_on; })
        if (have.axis <= seen.axis) put(dst.zaxis_on, e.zaxis_on, undo(&E::zaxis_on));
    if constexpr (requires { dst.zticks_override; e.zticks_override; })
        if (have.zticks <= seen.zticks)
            ticks(dst.zticks_override, e.zticks_override, undo(&E::zticks_override));
    if constexpr (requires { dst.box_style; e.box_style; }) {
        if (have.box <= seen.box)       put(dst.box_style, e.box_style, undo(&E::box_style));
        if (have.aspect <= seen.aspect) {
            put(dst.aspect,      e.aspect,      undo(&E::aspect));
            put(dst.aspect_mode, e.aspect_mode, undo(&E::aspect_mode));
        }
    }
}

// Apply a 2D edit to Axes::Impl (caller thread) or RenderSnapshot (render
// thread), as apply_axes3d_edit() does for 3D. The lanes' inverses commute:
// a style edit keeps `hint_labels`, a data op never touches options, and both
// find their object by id.
template <typename T>
void apply_axes_edit(T& dst, const AxesEdit& e, AxesEdit* inv = nullptr, ScaleLimits sl = ScaleLimits::Reset) {
    apply_title_edits(dst, e, inv);
    apply_limit_edits(dst, e, inv);
    apply_style_edits(dst, e, inv, sl);
    apply_plot_data_ops(dst, e.plot_ops, inv ? &inv->plot_ops : nullptr);
    apply_plot_style_edits(dst, e.plot_styles, inv ? &inv->plot_styles : nullptr);
}

// A 2D edit's polar view and style, onto PolarAxes::Impl (caller thread) or
// RenderSnapshotPolar (render thread); the rest goes to their objects through
// apply_axes_edit().
template <typename P>
void apply_polar_edit(P& dst, const AxesEdit& e, AxesEdit* inv = nullptr) {
    if (e.polar_view && dst.stamps.view <= e.polar_seen.view) {
        if (inv) inv->polar_view = dst.view;
        dst.view = *e.polar_view;
    }
    if (e.polar_style && dst.stamps.style <= e.polar_seen.style) {
        if (inv) inv->polar_style = dst.style;
        dst.style = *e.polar_style;
    }
}

// True if a polar edit moves the frame's labels (its θ fields, or the r
// labels' angle or format), which re-measures; r limits and tick overrides
// are navigation, as in 2D.
inline bool polar_relayouts(const AxesEdit& e, const RenderSnapshotPolar& s) {
    if (const auto& v = e.polar_view)
        if (v->theta_offset != s.view.theta_offset || v->direction != s.view.direction
            || v->thetamin != s.view.thetamin || v->thetamax != s.view.thetamax)
            return true;
    if (const auto& p = e.polar_style)
        if (p->rlabel_position != s.style.rlabel_position || p->rtick_format != s.style.rtick_format)
            return true;
    return false;
}

// Appearance-only edits shared by scene and figure objects.
template <class Plots, class Edits>
void apply_object_styles(Plots& plots, const Edits& edits, Edits* undo) {
    for (const auto& oe : edits) {
        if (!oe.opts) continue;
        auto r = assign_plot_opts(plots, oe.plot_index, oe.id, *oe.opts, oe.visible_seen, oe.zorder_seen,
                                  oe.opts_seen, oe.revision);
        if (!r || !undo) continue;
        auto u = oe;
        u.revision = AppearanceRevision::inverse();
        u.plot_index = r->index;
        u.id = r->id;
        u.opts = std::move(r->old);
        edits_detail::prepend(undo, std::move(u));
    }
}

// Apply a 3D edit to Axes3D::Impl (caller thread) or RenderSnapshot3D (render
// thread); one template so both paths stay identical.
template <typename T>
void apply_axes3d_edit(T& dst, const AxesEdit3D& e, AxesEdit3D* inv = nullptr,
                       ScaleLimits sl = ScaleLimits::Reset) {
    apply_title_edits(dst, e, inv);
    apply_limit_edits(dst, e, inv);
    apply_style_edits(dst, e, inv, sl);
    if (e.camera && dst.camera_stamp <= e.camera_seen) {
        if (inv) inv->camera = dst.camera;
        dst.camera = *e.camera;
    }

    // Plane-addressed edits: each finds its plane and object by id (or index).
    apply_plot_style_edits(dst, e.plot_styles, inv ? &inv->plot_styles : nullptr);

    for (const auto& pe : e.planes) {
        if (pe.plane_index < 0) continue;
        auto* p = edits_detail::find_plane(dst, pe.plane_index, pe.id);
        if (!p) continue;
        // A setter since the panel drew wins.
        if (p->placement_stamp > pe.seen) continue;
        pe.revision.apply(p->placement_stamp, p->refresh_stamp);
        AxesEdit3D::PlaneEdit undo;
        if (inv) undo.revision = AppearanceRevision::inverse();
        undo.plane_index = edits_detail::plane_index_of(dst, p);
        undo.id = p->id;
        if (pe.orient) { undo.orient = p->orient; p->orient = *pe.orient; }
        if (pe.offset) { undo.offset = p->offset; p->offset = *pe.offset; }
        if (pe.opts) {
            undo.opts = p->opts;
            p->opts = *pe.opts;
            if (p->zorder_stamp > pe.zorder_seen) p->opts.zorder = undo.opts->zorder;
        }
        if (inv) edits_detail::prepend(&inv->planes, undo);
    }

    // The axes' own 3D objects; `hint_labels` is kept (it is data).
    auto objects = [](auto& plots, const auto& edits, auto* undo) {
        apply_object_styles(plots, edits, undo);
    };
    objects(dst.bars3d, e.bars3d, inv ? &inv->bars3d : nullptr);
    objects(dst.surfaces, e.surfaces, inv ? &inv->surfaces : nullptr);
    objects(dst.scatter3d, e.scatter3d, inv ? &inv->scatter3d : nullptr);
    objects(dst.lines3d, e.lines3d, inv ? &inv->lines3d : nullptr);
    objects(dst.surface_tri, e.surface_tri, inv ? &inv->surface_tri : nullptr);
    objects(dst.isosurfaces, e.isosurfaces, inv ? &inv->isosurfaces : nullptr);
    objects(dst.volumes, e.volumes, inv ? &inv->volumes : nullptr);
    objects(dst.isosurface_tets, e.isosurface_tets, inv ? &inv->isosurface_tets : nullptr);
    objects(dst.texts, e.texts, inv ? &inv->texts : nullptr);
    objects(dst.quivers3d, e.quivers3d, inv ? &inv->quivers3d : nullptr);
    apply_plot_data_ops(dst, e.plot_ops, inv ? &inv->plot_ops : nullptr);
}

// ---------------------------------------------------------------------------
// The journal's style lane: every edit without a lane of its own, as its
// latest value. Each setter group keeps the recorded stamp of the edit that
// last set it; entries addressed to a plane or object keep their own.
// ---------------------------------------------------------------------------

namespace edits_detail {

// Each row binds a setter stamp to all the pending fields it guards.
// Polar view/style each have one field and a separate stamp of their own.
template <class E, class F>
void visit_style_groups(F&& group) {
    group(&StyleStamps::style, &E::axes_style);
    group(&StyleStamps::grid, &E::grid_enabled, &E::grid_opts);
    group(&StyleStamps::legend, &E::legend_enabled, &E::legend_opts);
    group(&StyleStamps::colorbar, &E::colorbar_opts);
    group(&StyleStamps::xticks, &E::xticks_override, &E::xscale, &E::xtick_format);
    group(&StyleStamps::yticks, &E::yticks_override, &E::yscale, &E::ytick_format);
    if constexpr (std::is_same_v<E, AxesEdit3D>) {
        group(&StyleStamps::zticks, &E::zticks_override, &E::zscale, &E::ztick_format);
        group(&StyleStamps::axis, &E::xaxis_on, &E::yaxis_on, &E::zaxis_on);
        group(&StyleStamps::aspect, &E::aspect, &E::aspect_mode);
        group(&StyleStamps::box, &E::box_style);
    } else {
        group(&StyleStamps::axis, &E::axis_on, &E::xaxis_on, &E::yaxis_on);
        group(&StyleStamps::aspect, &E::aspect);
    }
}

template <class V>
void take_latest(std::optional<V>& d, const std::optional<V>& s,
                 unsigned long long& d_seen, unsigned long long s_seen) {
    if (s) { d = s; d_seen = s_seen; }
}

struct AlwaysReplaces {
    template <class T>
    bool operator()(const T&, const T&) const { return true; }
};

// Replace the last entry with the same key, else append. Also append when
// `replaces(old, new)` says `new` applied alone would not give the result of
// both in turn.
template <class Vec, class Key, class Replaces = AlwaysReplaces>
void upsert(Vec& dst, const typename Vec::value_type& v, Key key, Replaces replaces = {}) {
    for (auto it = dst.rbegin(); it != dst.rend(); ++it) {
        auto& d = *it;
        if (key(d) != key(v)) continue;
        // A panel frame drawn before a host undo can drain after it. Replay
        // may reject the whole edit or keep just visibility or draw order.
        if (v.opts_seen < d.opts_seen || v.visible_seen < d.visible_seen ||
            v.zorder_seen < d.zorder_seen || !replaces(d, v)) break;
        // AppearanceRevision::apply takes the highest refresh, even when
        // the last edit is an ordinary drag. Don't carry it across a setter.
        const auto prior = d.revision;
        const bool same_options = d.opts_seen == v.opts_seen;
        d = v;
        auto& rev = d.revision;
        if (same_options && prior.refresh_only && (!rev.stamp || (rev.refresh_only && prior.stamp > rev.stamp))) {
            // Figure text and images use the accepted import's stamp for
            // draw order too. Keep that identity when lifting the refresh.
            if (!rev.rejected_order && !rev.inherited_order) rev.inherited_order = rev.stamp;
            rev.refresh_only = true;
            rev.stamp = prior.stamp;
        }
        return;
    }
    dst.push_back(v);
}

// False when `v` applied alone would not give `old` then `v`, as it leans on
// what `old` set (assign_plot_opts()): an unset `color` or quiver `amp` keeps
// the object's; a stack style keeps its colors (names) when their count is not
// the layer count (keep_layer_styles()). Even equal counts can be stale,
// as can a contour's levels and filling.
inline bool style_replaces(const PlotStyleEdit& old, const PlotStyleEdit& v) {
    if (v.layers_seen < old.layers_seen || v.bands_seen < old.bands_seen) return false;
    return std::visit([](const auto& a, const auto& b) {
        using A = std::decay_t<decltype(a)>;
        if constexpr (!std::is_same_v<A, std::decay_t<decltype(b)>>) {
            return true;
        } else {
            if constexpr (requires { a.color.has_value(); })
                if (a.color && !b.color) return false;
            if constexpr (requires { a.amp.has_value(); })
                if (a.amp && !b.amp) return false;
            if constexpr (std::is_same_v<A, StackOptions> || std::is_same_v<A, BarStackOptions>)
                return a.colors.size() == b.colors.size() && a.names.size() == b.names.size();
            else
                return true;
        }
    }, old.opts, v.opts);
}

} // namespace edits_detail

// A Data-panel style into a pending edit's list: it replaces the last entry
// for the same object and kind, unless that entry must still run before it
// (style_replaces()); a pushed import can leave two.
inline void coalesce_plot_style(std::vector<PlotStyleEdit>& v, const PlotStyleEdit& e) {
    for (auto it = v.rbegin(); it != v.rend(); ++it) {
        auto& s = *it;
        if (s.plot_index != e.plot_index || s.plane_index != e.plane_index || s.opts.index() != e.opts.index())
            continue;
        if (!edits_detail::style_replaces(s, e)) break;
        s.opts = e.opts;
        return;
    }
    v.push_back(e);
}

namespace edits_detail {

// What two edits share when they address the same object: its id, or without
// one its position. Ids never collide, so across a reorder the edits of one
// object still merge.
inline std::tuple<int, int, ObjectId> object_key(int plane_index, int index, ObjectId id) {
    if (id != 0) return { 0, 0, id };
    return { plane_index, index, 0 };
}

} // namespace edits_detail

// Titles, limits, the camera and plot_ops have lanes of their own and are
// not copied.
template <class E>
void merge_style_edits(E& dst, const E& src) {
    using edits_detail::take_latest;
    using edits_detail::upsert;
    edits_detail::visit_style_groups<E>([&](auto stamp, auto... fields) {
        if (!(... || (src.*fields).has_value())) return;
        auto& d_seen = dst.style_seen.*stamp;
        const auto s_seen = src.style_seen.*stamp;
        // A newer setter would reject every old sibling on replay. Don't let
        // those fields inherit the new stamp. any() isn't a setter event.
        if (s_seen > d_seen && s_seen != StyleStamps::any().*stamp)
            ((dst.*fields).reset(), ...);
        auto copy = [&](auto field) { if (src.*field) dst.*field = src.*field; };
        (copy(fields), ...);
        d_seen = s_seen;
    });
    if constexpr (requires { src.polar_seen; }) {
        for (const auto& edge : src.secondary) merge_secondary(dst.secondary, edge);
        take_latest(dst.polar_view, src.polar_view, dst.polar_seen.view, src.polar_seen.view);
        take_latest(dst.polar_style, src.polar_style, dst.polar_seen.style, src.polar_seen.style);
    }
    for (const PlotStyleEdit& s : src.plot_styles)
        upsert(dst.plot_styles, s, [](const PlotStyleEdit& p) {
            return std::tuple(edits_detail::object_key(p.plane_index, p.plot_index, p.id),
                              p.opts.index());
        }, edits_detail::style_replaces);
    if constexpr (requires { src.box_style; }) {
        for (const auto& pe : src.planes) {
            // Only the last entry for this plane can absorb a partial edit.
            // Never carry older fields across a placement setter.
            auto it = std::find_if(dst.planes.rbegin(), dst.planes.rend(),
                                   [&](const auto& d) {
                                       return edits_detail::object_key(-1, d.plane_index, d.id)
                                              == edits_detail::object_key(-1, pe.plane_index, pe.id);
                                   });
            if (it == dst.planes.rend() || it->seen != pe.seen) {
                dst.planes.push_back(pe);
                continue;
            }
            if (pe.revision.stamp) it->revision = pe.revision;
            if (pe.orient) it->orient = pe.orient;
            if (pe.offset) it->offset = pe.offset;
            if (pe.opts) {
                it->opts = pe.opts;
                it->zorder_seen = pe.zorder_seen;
            }
            it->plane_index = pe.plane_index;   // the latest position of the same plane
        }
        auto by_object = [](const auto& o) { return edits_detail::object_key(-1, o.plot_index, o.id); };
        for (const auto& o : src.bars3d)      upsert(dst.bars3d, o, by_object);
        for (const auto& o : src.surfaces)    upsert(dst.surfaces, o, by_object);
        for (const auto& o : src.scatter3d)   upsert(dst.scatter3d, o, by_object);
        for (const auto& o : src.lines3d)     upsert(dst.lines3d, o, by_object);
        for (const auto& o : src.surface_tri) upsert(dst.surface_tri, o, by_object);
        // As in style_replaces(), an import can leave the current colour in place.
        const auto replaces_iso = [](const auto& old, const auto& next) {
            return !old.opts || (next.opts && (!old.opts->color || next.opts->color));
        };
        for (const auto& o : src.isosurfaces) upsert(dst.isosurfaces, o, by_object, replaces_iso);
        for (const auto& o : src.isosurface_tets) upsert(dst.isosurface_tets, o, by_object, replaces_iso);
        for (const auto& o : src.volumes)     upsert(dst.volumes, o, by_object);
        for (const auto& o : src.texts)       upsert(dst.texts, o, by_object);
        for (const auto& o : src.quivers3d)   upsert(dst.quivers3d, o, by_object);
    }
}

// False when merging `src` into `dst` would replay differently from applying
// the two in turn, as each field keeps one stamp: a group `src` sets that
// `dst` holds under a newer stamp (only after cla() resets stamps), or under a
// finite stamp while `src`'s is any() (the merged siblings would apply past a
// newer setter). A scale replacing another merges: the limits the earlier one
// dropped are journaled in the limit lane (scale_limit_resets()).
template <class E>
bool merges_in_order(const E& dst, const E& src) {
    bool ok = true;
    edits_detail::visit_style_groups<E>([&](auto stamp, auto... fields) {
        const bool src_sets = (... || (src.*fields).has_value());
        const bool dst_holds = (... || (dst.*fields).has_value());
        const auto s = src.style_seen.*stamp, d = dst.style_seen.*stamp;
        if (src_sets && dst_holds && (s < d || (s == StyleStamps::any().*stamp && d != s))) ok = false;
    });
    if constexpr (requires { src.polar_seen; }) {
        if (dst.polar_view && src.polar_view && src.polar_seen.view < dst.polar_seen.view) ok = false;
        if (dst.polar_style && src.polar_style && src.polar_seen.style < dst.polar_seen.style) ok = false;
    }
    return ok;
}

// True if `e` carries nothing merge_style_edits() would copy.
template <class E>
bool style_edits_empty(const E& e) {
    bool empty = e.plot_styles.empty();
    edits_detail::visit_style_groups<E>([&](auto, auto... fields) {
        empty = empty && (... && !(e.*fields));
    });
    if constexpr (requires { e.polar_seen; })
        empty = empty && !e.polar_view && !e.polar_style && e.secondary.empty();
    if constexpr (requires { e.box_style; })
        empty = empty && e.planes.empty()
                && e.bars3d.empty() && e.surfaces.empty() && e.scatter3d.empty()
                && e.lines3d.empty() && e.surface_tri.empty() && e.isosurfaces.empty()
                && e.isosurface_tets.empty() && e.volumes.empty() && e.texts.empty()
                && e.quivers3d.empty();
    return empty;
}

// The figure-level fields the same way (grid ratios have their own lane).
inline void merge_figure_edits(FigureEdits& dst, const FigureEdits& src) {
    using edits_detail::take_latest;
    for (const auto& [id, e] : src.cells) {
        auto& d = dst.cell_edit(id);
        // An older panel frame can drain after a direct host undo. Don't
        // replace its journal value with a field the snapshot rejected.
        if (!d.rect || e.seen.rect >= d.seen.rect)
            take_latest(d.rect, e.rect, d.seen.rect, e.seen.rect);
        if (!d.zorder || e.seen.zorder >= d.seen.zorder)
            take_latest(d.zorder, e.zorder, d.seen.zorder, e.seen.zorder);
    }
    const auto merge_object = [](auto& plots, auto o) {
        if (!o.opts) return;
        // As for cells, a pending import may drain after a host undo.
        // Keep exactly the fields the snapshot would have kept.
        for (const auto& prior : plots) {
            if (prior.id != o.id || !prior.opts) continue;
            if (prior.opts_seen > o.opts_seen) {
                o.opts.reset();
                break;
            }
            if (prior.visible_seen > o.visible_seen) {
                o.visible_seen = prior.visible_seen;
                o.opts->visible = prior.opts->visible;
            }
            if (prior.zorder_seen > o.zorder_seen ||
                (o.revision.rejected_order && prior.zorder_seen == o.zorder_seen && prior.opts_seen == o.opts_seen)) {
                o.zorder_seen = prior.zorder_seen;
                o.opts->zorder = prior.opts->zorder;
                o.revision.rejected_order = prior.revision.rejected_order;
                o.revision.inherited_order = prior.revision.inherited_order ? prior.revision.inherited_order
                    : prior.revision.rejected_order ? 0 : prior.revision.stamp;
            }
        }
        if (o.opts) edits_detail::upsert(plots, o, [](const auto& t) { return t.id; });
    };
    for (const auto& o : src.texts) merge_object(dst.texts, o);
    for (const auto& o : src.images) merge_object(dst.images, o);
    FigureStamps& ds = dst.fig_seen;
    const FigureStamps& ss = src.fig_seen;
    if (!dst.legend || ss.legend >= ds.legend)
        take_latest(dst.legend, src.legend, ds.legend, ss.legend);
    if (!dst.supxtitle || ss.supxtitle >= ds.supxtitle)
        take_latest(dst.supxtitle, src.supxtitle, ds.supxtitle, ss.supxtitle);
    if (!dst.supytitle || ss.supytitle >= ds.supytitle)
        take_latest(dst.supytitle, src.supytitle, ds.supytitle, ss.supytitle);
    if (!dst.supxtitle_opts || ss.supxtitle_style >= ds.supxtitle_style)
        take_latest(dst.supxtitle_opts, src.supxtitle_opts, ds.supxtitle_style, ss.supxtitle_style);
    if (!dst.supytitle_opts || ss.supytitle_style >= ds.supytitle_style)
        take_latest(dst.supytitle_opts, src.supytitle_opts, ds.supytitle_style, ss.supytitle_style);
    take_latest(dst.suptitle, src.suptitle, ds.suptitle, ss.suptitle);
    take_latest(dst.suptitle_opts, src.suptitle_opts, ds.suptitle_style, ss.suptitle_style);
    take_latest(dst.margins, src.margins, ds.margins, ss.margins);
    take_latest(dst.background, src.background, ds.background, ss.background);
    if (src.col_gap && (!dst.col_gap || ss.col_gap >= ds.col_gap)) {
        dst.spacing.width = src.spacing.width;
        take_latest(dst.col_gap, src.col_gap, ds.col_gap, ss.col_gap);
    }
    if (src.row_gap && (!dst.row_gap || ss.row_gap >= ds.row_gap)) {
        dst.spacing.height = src.spacing.height;
        take_latest(dst.row_gap, src.row_gap, ds.row_gap, ss.row_gap);
    }
}

// Applies the figure-level fields to Figure::Impl's (or a FigureSnapshot's)
// members, each unless its setter ran after the snapshot the panel drew.
// `have` is the destination's FigureStamps. Grid ratios are applied by the
// caller (they need the grid shape).
template <class Suptitle, class Opts, class Margins, class Background, class Gap>
void apply_figure_edits(const FigureEdits& e, const FigureStamps& have,
                        Suptitle& suptitle, Opts& suptitle_opts, Margins& margins,
                        Background& background, Gap& col_gap, Gap& row_gap,
                        FigureEdits* inv = nullptr, GridSpacing* spacing = nullptr,
                        FigureLegend* legend = nullptr, std::vector<FigureTextPlot>* texts = nullptr,
                        SharedTitles* titles = nullptr, std::vector<FigureImagePlot>* images = nullptr) {
    if (images) apply_object_styles(*images, e.images, inv ? &inv->images : nullptr);
    if (texts) apply_object_styles(*texts, e.texts, inv ? &inv->texts : nullptr);
    const FigureStamps& seen = e.fig_seen;
    auto put = [](auto& d, const auto& v, auto* old) {
        if (old) *old = d;
        d = *v;
    };
    if (legend && e.legend && have.legend <= seen.legend) {
        const bool reverse = legend->reverse;
        auto entries = std::move(legend->opts.entries);
        put(*legend, e.legend, inv ? &inv->legend : nullptr);
        legend->opts.entries = std::move(entries);
        legend->reverse = reverse;
    }
    if (titles) {
        if (e.supxtitle && have.supxtitle <= seen.supxtitle)
            put(titles->x, e.supxtitle, inv ? &inv->supxtitle : nullptr);
        if (e.supytitle && have.supytitle <= seen.supytitle)
            put(titles->y, e.supytitle, inv ? &inv->supytitle : nullptr);
        if (e.supxtitle_opts && have.supxtitle_style <= seen.supxtitle_style)
            put(titles->x_opts, e.supxtitle_opts, inv ? &inv->supxtitle_opts : nullptr);
        if (e.supytitle_opts && have.supytitle_style <= seen.supytitle_style)
            put(titles->y_opts, e.supytitle_opts, inv ? &inv->supytitle_opts : nullptr);
    }
    if (e.suptitle && have.suptitle <= seen.suptitle)
        put(suptitle, e.suptitle, inv ? &inv->suptitle : nullptr);
    if (e.suptitle_opts && have.suptitle_style <= seen.suptitle_style)
        put(suptitle_opts, e.suptitle_opts, inv ? &inv->suptitle_opts : nullptr);
    if (e.margins && have.margins <= seen.margins)
        put(margins, e.margins, inv ? &inv->margins : nullptr);
    if (e.background && have.background <= seen.background)
        put(background, e.background, inv ? &inv->background : nullptr);
    if (e.col_gap && have.col_gap <= seen.col_gap) {
        put(col_gap, e.col_gap, inv ? &inv->col_gap : nullptr);
        if (spacing && inv) inv->spacing.width = spacing->width;
        if (spacing) spacing->width = e.spacing.width;
    }
    if (e.row_gap && have.row_gap <= seen.row_gap) {
        put(row_gap, e.row_gap, inv ? &inv->row_gap : nullptr);
        if (spacing && inv) inv->spacing.height = spacing->height;
        if (spacing) spacing->height = e.spacing.height;
    }
}

// True if a per-axes edit (or inverse) carries nothing at all.
template <class E>
bool axes_edit_empty(const E& e) {
    TitleEdits t;
    merge_title_edits(t, e);
    LimitEdits l;
    merge_limit_edits(l, e);
    bool empty = t.empty() && l.empty() && style_edits_empty(e) && e.plot_ops.empty();
    if constexpr (requires { e.camera; }) empty = empty && !e.camera;
    return empty;
}

// ---------------------------------------------------------------------------
// Composing inverses. A host coalescing a gesture that spans
// frames folds each frame's inverse into the gesture's: `older` undoes the
// earlier frames, `newer` the latest. The result undoes both: the older value
// of every field wins, and the newer data ops run first. When a gesture ends
// is the host's call.
// ---------------------------------------------------------------------------

namespace edits_detail {

template <class V>
void keep_older(std::optional<V>& older, const std::optional<V>& newer) {
    if (!older) older = newer;
}

// Undo runs newest first. Drop a newer inverse only if an older one
// overwrites it, including any layer colors and names that still fit.
template <class Vec, class Key, class Replaces = AlwaysReplaces>
void compose_entries(Vec& older, const Vec& newer, Key key, Replaces replaces = {}) {
    Vec made;
    for (const auto& n : newer) {
        const bool covered = std::any_of(older.begin(), older.end(),
                                         [&](const auto& o) { return key(o) == key(n) && replaces(n, o); });
        if (!covered) made.push_back(n);
    }
    older.insert(older.begin(), made.begin(), made.end());
}

} // namespace edits_detail

template <class E>
void compose_axes_inverse(E& older, const E& newer) {
    using edits_detail::keep_older;
    keep_older(older.title, newer.title);
    keep_older(older.xtitle, newer.xtitle);
    keep_older(older.ytitle, newer.ytitle);
    keep_older(older.xlim_auto, newer.xlim_auto);
    keep_older(older.ylim_auto, newer.ylim_auto);
    keep_older(older.xmin, newer.xmin);
    keep_older(older.xmax, newer.xmax);
    keep_older(older.ymin, newer.ymin);
    keep_older(older.ymax, newer.ymax);
    keep_older(older.grid_enabled, newer.grid_enabled);
    keep_older(older.grid_opts, newer.grid_opts);
    keep_older(older.axes_style, newer.axes_style);
    keep_older(older.legend_enabled, newer.legend_enabled);
    keep_older(older.legend_opts, newer.legend_opts);
    keep_older(older.colorbar_opts, newer.colorbar_opts);
    keep_older(older.xticks_override, newer.xticks_override);
    keep_older(older.yticks_override, newer.yticks_override);
    keep_older(older.aspect, newer.aspect);
    if constexpr (requires { older.xscale; }) {
        keep_older(older.xscale, newer.xscale);
        keep_older(older.yscale, newer.yscale);
    }
    if constexpr (requires { older.zscale; })
        keep_older(older.zscale, newer.zscale);
    if constexpr (requires { older.xtick_format; }) {
        keep_older(older.xtick_format, newer.xtick_format);
        keep_older(older.ytick_format, newer.ytick_format);
    }
    if constexpr (requires { older.ztick_format; })
        keep_older(older.ztick_format, newer.ztick_format);
    if constexpr (requires { older.axis_on; }) {
        keep_older(older.axis_on, newer.axis_on);
        keep_older(older.polar_view, newer.polar_view);
        keep_older(older.polar_style, newer.polar_style);
        for (const auto& edge : newer.secondary) merge_secondary(older.secondary, edge, true);
    }
    if constexpr (requires { older.xaxis_on; }) {
        keep_older(older.xaxis_on, newer.xaxis_on);
        keep_older(older.yaxis_on, newer.yaxis_on);
    }
    if constexpr (requires { older.zaxis_on; }) {
        keep_older(older.zaxis_on, newer.zaxis_on);
        keep_older(older.aspect_mode, newer.aspect_mode);
    }
    // Inverses replay newest first. At the join keep the original selection,
    // not the one at the beginning of the most recent frame.
    auto end = newer.plot_ops.end();
    if (!older.plot_ops.empty() && !newer.plot_ops.empty() &&
        edits_detail::replaces_levels(newer.plot_ops.back(), older.plot_ops.front())) --end;
    older.plot_ops.insert(older.plot_ops.begin(), newer.plot_ops.begin(), end);
    edits_detail::compose_entries(older.plot_styles, newer.plot_styles,
                                  [](const PlotStyleEdit& p) {
        return std::tuple(edits_detail::object_key(p.plane_index, p.plot_index, p.id),
                          p.opts.index());
    }, edits_detail::style_replaces);
    if constexpr (requires { older.box_style; }) {
        keep_older(older.ztitle, newer.ztitle);
        keep_older(older.zlim_auto, newer.zlim_auto);
        keep_older(older.zmin, newer.zmin);
        keep_older(older.zmax, newer.zmax);
        keep_older(older.zticks_override, newer.zticks_override);
        keep_older(older.box_style, newer.box_style);
        keep_older(older.camera, newer.camera);
        // A plane's fields one by one: the older entry may hold only some.
        for (const auto& pe : newer.planes) {
            auto it = std::find_if(older.planes.begin(), older.planes.end(), [&](const auto& o) {
                return edits_detail::object_key(-1, o.plane_index, o.id)
                       == edits_detail::object_key(-1, pe.plane_index, pe.id);
            });
            if (it == older.planes.end()) { older.planes.insert(older.planes.begin(), pe); continue; }
            keep_older(it->orient, pe.orient);
            keep_older(it->offset, pe.offset);
            keep_older(it->opts, pe.opts);
        }
        auto by_object = [](const auto& o) { return edits_detail::object_key(-1, o.plot_index, o.id); };
        edits_detail::compose_entries(older.bars3d, newer.bars3d, by_object);
        edits_detail::compose_entries(older.surfaces, newer.surfaces, by_object);
        edits_detail::compose_entries(older.scatter3d, newer.scatter3d, by_object);
        edits_detail::compose_entries(older.lines3d, newer.lines3d, by_object);
        edits_detail::compose_entries(older.surface_tri, newer.surface_tri, by_object);
        edits_detail::compose_entries(older.isosurfaces, newer.isosurfaces, by_object);
        edits_detail::compose_entries(older.volumes, newer.volumes, by_object);
        edits_detail::compose_entries(older.isosurface_tets, newer.isosurface_tets, by_object);
        edits_detail::compose_entries(older.texts, newer.texts, by_object);
        edits_detail::compose_entries(older.quivers3d, newer.quivers3d, by_object);
    }
}

inline void compose_inverse(FigureEdits& older, const FigureEdits& newer) {
    if (newer.grid_epoch && older.grid_epoch != newer.grid_epoch) {
        if (older.grid_epoch) older = {};
        older.grid_epoch = newer.grid_epoch;
    }
    using edits_detail::keep_older;
    auto lane = [](auto& o, const auto& n) {
        for (const auto& [idx, e] : n) {
            auto it = std::find_if(o.begin(), o.end(), [idx](const auto& p) { return p.first == idx; });
            if (it == o.end()) o.push_back({idx, e});
            else compose_axes_inverse(it->second, e);
        }
    };
    lane(older.per_axes, newer.per_axes);
    lane(older.per_axes3d, newer.per_axes3d);
    for (const auto& [id, e] : newer.cells) {
        auto& d = older.cell_edit(id);
        keep_older(d.rect, e.rect);
        keep_older(d.zorder, e.zorder);
    }
    edits_detail::compose_entries(older.texts, newer.texts, [](const auto& t) { return t.id; });
    edits_detail::compose_entries(older.images, newer.images, [](const auto& t) { return t.id; });
    keep_older(older.legend, newer.legend);
    keep_older(older.supxtitle, newer.supxtitle);
    keep_older(older.supytitle, newer.supytitle);
    keep_older(older.supxtitle_opts, newer.supxtitle_opts);
    keep_older(older.supytitle_opts, newer.supytitle_opts);
    keep_older(older.suptitle, newer.suptitle);
    keep_older(older.suptitle_opts, newer.suptitle_opts);
    keep_older(older.margins, newer.margins);
    keep_older(older.background, newer.background);
    if (!older.col_gap && newer.col_gap) older.spacing.width = newer.spacing.width;
    if (!older.row_gap && newer.row_gap) older.spacing.height = newer.spacing.height;
    keep_older(older.col_gap, newer.col_gap);
    keep_older(older.row_gap, newer.row_gap);
    keep_older(older.col_ratios, newer.col_ratios);
    keep_older(older.row_ratios, newer.row_ratios);
}

} // namespace sextant
