#pragma once
#include "plot_rect.h"
#include "polar_layout.h"
#include "text_plan.h"
#include "../coord_transform.h"
#include "../coord_transform3d.h"
#include "../plot_objects.h"
#include "../tick.h"
#include "sextant/style.h"
#include <algorithm>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace sextant {
    // The figure's whole layout, computed per frame from the snapshot and target
    // size; shared by the raster (render_frame.cpp) and SVG (figure_export.cpp)
    // paths. Decoration space is measured from its text (text_metrics.h), so text
    // position and reserved space come from the same numbers. Margins are the gap
    // between the figure edge and the whole grid (FigureMargins).

    // ---------------------------------------------------------------------------
    // Which series get a legend key, in order (determines box size and contents).

    enum class LegendKind { Line, Marker, Bar, Arrow };

    struct LegendKey {
        Color color;
        std::string name;
        LegendKind kind = LegendKind::Line;
        LineStyle style = LineStyle::Solid; // Line entries only
        MarkerStyle marker = MarkerStyle::Circle; // Marker entries, and Line entries with line_marker
        // Marker, Bar and Arrow entries only; alpha 0 (default) = no edge.
        // scatter_z keys are white with a black edge. Edged Cross/Plus are
        // stroked in `edge`; a Bar entry's edge is a fill's outline.
        Color edge = {0.0f, 0.0f, 0.0f, 0.0f};

        // Line entries only: draw the swatch with `cmap` swept along it (the key
        // for a colormapped path) instead of a flat stroke in `color`.
        bool swept = false;
        Colormap cmap = Colormap::Viridis;

        // Line entries only: `marker` drawn at the swatch's middle over the stroke
        // (a line with LineOptions::marker).
        bool line_marker = false;
        float linewidth = 2.0f;
    };

    std::vector<LegendKey> collect_legend_entries(const RenderSnapshot& snap);

    // 3D: the axes' own keys, then each plane's, in plane order.
    std::vector<LegendKey> collect_legend_entries(const RenderSnapshot3D& snap);

    // A whole cell's: with twins (Axes::twinx()), every layer's series in one
    // call order (layered_call_order()), when the cell's own axes has its legend on.
    std::vector<LegendKey> collect_legend_entries(const FigureAxesSnapshot& fa);
    std::vector<LegendKey> collect_legend_entries(const FigureSnapshot& fs);

    // A whole cell's colorbars: its own axes' requests, then each twin's.
    std::vector<ColorbarRequest> cell_colorbar_requests(const FigureAxesSnapshot& fa);

    // Legend box metrics, shared by sizing and both renderers.
    inline constexpr float kLegendPad = 8.0f;
    inline constexpr float kLegendSwatchW = 20.0f;
    inline constexpr float kLegendGap = 6.0f;
    // Gap between entries on one row (Outside top/bottom anchors).
    inline constexpr float kLegendColGap = 12.0f;

    inline float legend_row_height(float fontsize) { return fontsize + 8.0f; }

    // ---------------------------------------------------------------------------
    // Spacing constants
    // ---------------------------------------------------------------------------
    // Gap between a tick mark and its label.
    inline constexpr float kTickLabelGap = 4.0f;
    // Gap between a title and what it titles (frame, or tick labels).
    inline constexpr float kTitleGap = 6.0f;
    // Gap between a colorbar and its numbers, and between the numbers and its name.
    inline constexpr float kColorbarLabelGap = 5.0f;
    // Minimum plot frame size, so the frame never collapses or inverts.
    inline constexpr float kMinFrameSize = 4.0f;

    // ---------------------------------------------------------------------------
    // Insets
    // ---------------------------------------------------------------------------
    // Space on each side of a rectangle.
    struct PlotInsets {
        float left = 0.0f, right = 0.0f, top = 0.0f, bottom = 0.0f;
    };

    // ---------------------------------------------------------------------------
    // Per-cell decorations, and the inverse layout
    // ---------------------------------------------------------------------------
    // A cell's legend and colorbar measurements, independent of figure size, so
    // forward and inverse layout use the same numbers.
    struct ColorbarSpec {
        Colormap cmap = Colormap::Viridis;
        float vmin = 0.0f, vmax = 1.0f;
        std::string name;
        // Total thickness: margin + width + number gap + numbers' extent, plus
        // gap + line height when named.
        float block = 0.0f;
        // A stepped bar's (ColorbarRequest's); empty for the gradient.
        std::vector<double> bounds, band_t;
    };

    struct LegendSlot {
        float x = 0.0f, cy = 0.0f;
    }; // swatch left, row centre

    struct CellDecorations {
        // One per request, in find_colorbar_requests() order (outward).
        std::vector<ColorbarSpec> colorbars;
        float colorbar_block = 0.0f; // the sum of their blocks

        std::vector<LegendKey> legend_entries;
        // Each entry's swatch + gap + text width, for row layout.
        std::vector<float> legend_entry_w;
        // Fixed columns (one by default). Automatic top/bottom rows reflow instead.
        std::vector<LegendSlot> legend_columns;

        float legend_title_w = 0.0f, legend_title_h = 0.0f;
        float legend_box_w = 0.0f, legend_box_h = 0.0f;
        // Every row's height: legend_row_height(), or more for a name with a
        // fraction or root (0 = no legend).
        float legend_row_h = 0.0f;
        // margin + legend_box_w: what a side-anchored legend reserves.
        float legend_block = 0.0f;
    };

    // A legend laid out in rows no wider than `max_w` (at least one entry per
    // row); swatch positions are relative to the box's top-left.
    struct LegendRows {
        float w = 0.0f, h = 0.0f;
        std::vector<LegendSlot> slots;
    };

    LegendRows layout_legend_rows(const CellDecorations& dec, float fontsize, float max_w);

    CellDecorations compute_cell_decorations(const RenderSnapshot& snap);

    // 3D: legend and colorbars are placed beside the cell's frame, as in 2D.
    CellDecorations compute_cell_decorations(const RenderSnapshot3D& snap);

    // A whole cell's, twins included (styled by the cell's own axes).
    CellDecorations compute_cell_decorations(const FigureAxesSnapshot& fa);

    // ---------------------------------------------------------------------------
    // Measurements: the stored half of the layout
    // ---------------------------------------------------------------------------
    // Everything measured that doesn't depend on the figure size. The window
    // re-measures only on events (see LayoutStore), so panning doesn't move the
    // frame. Limits, ticks and transforms are always resolved from the snapshot.
    enum class DecorSide { None, Left, Right, Top, Bottom };

    // How far one side's axis furniture (ticks and tick labels, every layer's)
    // reaches past the frame edge: `fixed`, or more when an interior axis'
    // labels poke out of a frame too short to hold them -- `e - f * len` for a
    // frame `len` long across that side, `f` the axis line's fraction of it.
    struct AxisReach {
        struct Poke {
            float e = 0.0f, f = 0.0f;
        };
        float fixed = 0.0f;
        std::vector<Poke> pokes;

        float at(float len) const {
            float r = fixed;
            for (const Poke& p: pokes) r = std::max(r, p.e - p.f * len);
            return r;
        }
    };

    // A 2D cell nests, outside in (each fitted to what it holds):
    //   cell   = the title band on top of cell_d;
    //   cell_d = outside legend and colorbars around cell_o, frame_margin apart;
    //   cell_o = the axis titles around cell_a (x below, y left; a twinx's y
    //            right, a twiny's x on top);
    //   cell_a = the frame united with every axis' AABB (`reach`).
    // A cell's frame is its own fit unless an axis aligns it with others; see
    // the reservation solve in figure_layout.cpp.
    struct CellMeasure {
        AxesSlot slot;
        bool is3d = false;
        // cell_a around the frame; nothing for 3D.
        AxisReach reach_l, reach_r, reach_t, reach_b;
        // Clear perpendicular end labels before placing a secondary label band.
        float secondary_top = 0.0f, secondary_right = 0.0f;
        std::pair<unsigned long long, unsigned long long> secondary_stamps;
        // cell_o around cell_a: each side's axis title (gap + line); zero for 3D.
        PlotInsets titles;
        float title = 0.0f; // band above everything else
        float frame_margin = 0.0f;
        CellDecorations dec;
        DecorSide legend = DecorSide::None; // None also for an Inside legend
        DecorSide bars = DecorSide::Right;
        bool wrap_legend = false;
        float legend_margin = 0.0f;
        float legend_fontsize = 10.0f;
    };

    struct FigureMeasure {
        std::vector<CellMeasure> cells; // index-parallel with FigureSnapshot::axes
        CellMeasure figure_legend;
        TextDraw supxtitle, supytitle; // box.h reserves the bottom / left band
        float suptitle_band = 0.0f;
    };

    // Measures `fsnap`. With `frozen`, 2D cells in matching slots keep `frozen`'s
    // axis furniture (so an export while a window is open matches the screen).
    FigureMeasure measure_figure(const FigureSnapshot& fsnap, const FigureMeasure* frozen = nullptr);

    // Whether `m` fits `fsnap`'s grid (same slots, kinds, legend entry and
    // colorbar counts). Layout measures afresh when it doesn't.
    bool measure_fits(const FigureMeasure& m, const FigureSnapshot& fsnap);

    // ---------------------------------------------------------------------------
    // Grid weights
    // ---------------------------------------------------------------------------
    // `ratios` if it has one finite positive entry per track, else equal weights.
    std::vector<float> grid_weights(const std::vector<float>& ratios, int n);

    // Column and row positions in figure pixels, after margins, suptitle band and
    // gaps, shared by weight. A span includes its inner gaps. Also used for the
    // boundary drag hit-test.
    struct GridTracks {
        std::vector<float> col_x, col_w;
        std::vector<float> row_y, row_h;
    };

    GridTracks grid_tracks(const FigureSnapshot& fsnap, float suptitle_band, int fig_w, int fig_h);

    struct LayoutSize {
        float width = 0.0f, height = 0.0f;
    };

    // Inverse of compute_figure_layout(): the figure size at which slot
    // `slot_index`'s frame is `frame_w` x `frame_h` (the width solved first, then
    // the height; each grows monotonically with the figure). Only integer
    // rounding keeps it from exact.
    LayoutSize figure_size_for_frame(const FigureSnapshot& fsnap, int slot_index,
                                     float frame_w, float frame_h);

    // The same, from stored measurements.
    LayoutSize figure_size_for_frame(const FigureSnapshot& fsnap, const FigureMeasure& measure,
                                     int slot_index, float frame_w, float frame_h);

    // ---------------------------------------------------------------------------
    // Per-cell and per-figure layout
    // ---------------------------------------------------------------------------
    // Text anchors are line centres (NVG_ALIGN_MIDDLE); SVG adds
    // middle_baseline_offset().
    //
    // A 3D cell's replacement for the CoordTransform and tick lists; other
    // CellLayout fields mean the same in both kinds.
    struct Box3DLayout {
        Projector3D proj;
        std::vector<Tick> xticks, yticks, zticks;
        MinorTicks3D minors;
    };

    // One colorbar's placement and scale; cosmetics are the cell's ColorbarOptions.
    struct ColorbarBox {
        PlotRect rect{};
        Colormap cmap = Colormap::Viridis;
        float vmin = 0.0f, vmax = 1.0f;

        // Top/Bottom bars: vmin at the left. Left/Right: vmin at the bottom.
        // Positions include the offset.
        bool horizontal = false;

        // Number anchors (line centres); `num_align` is Left beside a Right bar,
        // Right beside a Left one, Center for horizontal bars.
        float vmin_x = 0.0f, vmin_y = 0.0f;
        float vmax_x = 0.0f, vmax_y = 0.0f;
        HAlign num_align = HAlign::Left;

        // The bar's name and its line centre, in the unrotated frame for a
        // vertical bar (the rotation point). Empty: no text, nothing reserved.
        std::string name;
        float name_x = 0.0f, name_y = 0.0f;

        // A stepped bar (a boundary norm): one flat block per band, of equal
        // length, from vmin's end, in each band's colormap position; and its
        // boundary labels (every k-th when they would crowd, the first and
        // last always), anchored as the vmin/vmax numbers. Empty: a gradient
        // bar labelled at vmin and vmax.
        std::vector<double> band_t;
        struct Label {
            float x = 0.0f, y = 0.0f;
            std::string text;
        };
        std::vector<Label> labels;
        bool stepped() const { return !band_t.empty(); }
    };

    struct IndicatorPath {
        std::vector<float> x, y;
        InsetIndicatorOptions stroke;
    };

    struct CellLayout {
        AxesSlot slot;
        std::vector<IndicatorPath> indicator_paths;
        PlotRect cell; // the whole subplot: the grid's share, before insets
        PlotRect frame; // the data area, i.e. what the spine outlines
        CoordTransform tr;
        std::vector<Tick> xticks, yticks;
        // 2D: unlabelled minor tick positions (AxesStyle::minor_xticks); 3D's
        // are in `box3d`.
        std::vector<double> xminor, yminor;
        // 2D: whether each axis draws its tick labels, resolved
        // (AxesStyle::show_xtick_labels against the share groups).
        bool xlabels = true, ylabels = true;
        // Rotated or multiline tick labels replace the simple one-line anchors.
        std::optional<std::vector<TextDraw>> xblocks, yblocks;

        // Compare against the same endpoints as to_py(): (y + h) - h can
        // round just above the top edge when a rotated end label sets y.
        bool xtick_in_frame(float px) const { return px >= frame.x && px <= frame.x + frame.w; }
        bool ytick_in_frame(float py) const {
            const float bottom = frame.y + frame.h;
            return py >= bottom - frame.h && py <= bottom;
        }
        // 2D: whether each axis draws its grid lines (a twin's shared axis doesn't).
        bool xgrid = true, ygrid = true;

        // 2D, a twinned cell (Axes::twinx()): one layout per twin, over the same
        // frame, with its own transform, ticks, axis placement and title anchors
        // (its legend and colorbars are the cell's, here). `layer` is the twin's
        // (kLayerTwinX/Y); 0 here.
        int layer = 0;
        std::vector<CellLayout> twins;

        // Decorations only, never included in the layer list for data or input.
        std::vector<CellLayout> secondary;
        std::shared_ptr<const RenderSnapshot> decoration; // style and title on a secondary edge

        // 3D cells only (`tr`, tick lists and x/y title anchors are 2D only).
        std::optional<Box3DLayout> box3d;
        bool is_3d() const { return box3d.has_value(); }

        // Polar cells only (PolarAxes): the frame, its grid and labels. `tr`
        // maps the frame's box in unit space (polar_transform()); the tick lists
        // are empty.
        std::optional<PolarPlan> polar;

        // cell_o + frame_margin (see CellMeasure): what outside legends and
        // colorbars are placed against.
        PlotRect extended{};

        // Cell edge to frame: the cell's own title band, legend, colorbars,
        // frame_margin, axis titles and furniture, or an aligned group's
        // largest (the slack then lies at the cell edge).
        PlotInsets reserved{};

        // As drawn (offset included); w <= 0 = absent. `legend_slots` parallels
        // the entries: swatch left edge and row centre.
        PlotRect legend{};
        std::vector<LegendKey> legend_entries;
        std::vector<LegendSlot> legend_slots;
        float legend_title_x = 0.0f, legend_title_y = 0.0f;

        // One per request, outward from the extended frame; empty = none.
        std::vector<ColorbarBox> colorbars;

        // Title anchors. The axes title atop cell_d; x/y titles at the outer
        // edge of the cell's furniture (cell_a).
        float title_x = 0.0f, title_y = 0.0f;
        float xtitle_x = 0.0f, xtitle_y = 0.0f;
        float ytitle_x = 0.0f, ytitle_y = 0.0f; // centre of the rotated line

        // Axis line positions (`xaxis_y`, `yaxis_x`) and tick directions (+1 low
        // side, -1 high side). `*_interior`: the line isn't on a frame edge and
        // needs its own stroke (resolved after clamping).
        float xaxis_y = 0.0f, yaxis_x = 0.0f;
        float xtick_dir = 1.0f, ytick_dir = -1.0f;
        bool xaxis_interior = false, yaxis_interior = false;
        // 2D: Axes::set_xaxis_visible()/set_yaxis_visible() (with axis_on): a
        // hidden axis draws no spine, marks, labels, title or grid lines.
        // `axis_on`: Axes::set_axis_visible() alone, the layer's.
        bool xaxis_on = true, yaxis_on = true, axis_on = true;

        // x labels hang from xlabel_top (NVG_ALIGN_TOP); y labels are centred on
        // the tick at ylabel_x, aligned by ylabel_align (facing their axis).
        float xlabel_top = 0.0f;
        float ylabel_x = 0.0f;
        HAlign ylabel_align = HAlign::Right;

        bool has_legend() const { return legend.w > 0.0f; }
        bool has_colorbar() const { return !colorbars.empty(); }
    };

    // The look a 2D layer's ticks are drawn with: an axis hidden on its own
    // (CellLayout::xaxis_on) has no marks or labels, and no spine on the
    // frame edge it lies on.
    AxesStyle drawn_style(const AxesStyle& st, const CellLayout& c);

    // The host's frame edges as drawn (a twin's frame is its host's): its own
    // hidden axes' edges off, and each twin's hidden own axis' edge.
    ResolvedFrame drawn_frame_style(const FigureAxesSnapshot& axes, const CellLayout& c);

    struct FigureLayout {
        std::vector<CellLayout> cells; // index-parallel with FigureSnapshot::axes
        CellLayout figure_legend;
        std::vector<TextDraw> shared_titles;
        GridTracks tracks;
        float suptitle_band = 0.0f;
    };

    // A fresh measure, laid out at fig_w x fig_h; `out_measure` returns it too.
    FigureLayout compute_figure_layout(const FigureSnapshot& fsnap, int fig_w, int fig_h,
                                       FigureMeasure* out_measure = nullptr);

    // Stored measurements laid out at fig_w x fig_h (no text measured). A measure
    // that doesn't fit is ignored and a fresh one taken.
    FigureLayout compute_figure_layout(const FigureSnapshot& fsnap, const FigureMeasure& measure,
                                       int fig_w, int fig_h);

    // ---------------------------------------------------------------------------
    // The window's stored layout
    // ---------------------------------------------------------------------------
    // Owned by the render thread. Re-measures when layout_generation or the size
    // changes, or a refit was requested; otherwise lays out from what it holds.
    class LayoutStore {
    public:
        // Render thread: this frame's layout.
        FigureLayout fit(const FigureSnapshot& fsnap, int fig_w, int fig_h);

        // Render thread: the next fit() re-measures.
        void request_refit() { refit_ = true; }

        // Any thread: the measure in use (null before the first frame). Immutable.
        std::shared_ptr<const FigureMeasure> load() const;

    private:
        mutable std::mutex mutex_;
        std::shared_ptr<const FigureMeasure> measure_;
        unsigned long long generation_ = 0;
        int w_ = 0, h_ = 0;
        bool refit_ = false;
    };

    // ---------------------------------------------------------------------------
    // Baseline conversions
    // ---------------------------------------------------------------------------
    // Offsets from NanoVG's alignment point to SVG's baseline, from fontstash's
    // vertical metrics.
    float middle_baseline_offset(const std::string& font_path, float fontsize);

    float top_baseline_offset(const std::string& font_path, float fontsize);

    // The same for one string: a string with math (rich_text.h) is aligned by
    // its own extent, as NvgRenderer aligns it; plain text as above.
    float middle_baseline_offset(const std::string& font_path, float fontsize, std::string_view text);
    float top_baseline_offset(const std::string& font_path, float fontsize, std::string_view text);
} // namespace sextant
