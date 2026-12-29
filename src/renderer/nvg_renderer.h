#pragma once
#include "figure_layout.h"
#include "plot_rect.h"
#include "../plot_objects.h"
#include "../contour.h"
#include "../tick_style.h"
#include "box3d.h"
#include "text_plan.h"
#include <vector>
#include <string>
#include <map>
#include <unordered_map>
#include <utility>

struct NVGcontext;

namespace sextant {
struct Tick;

// Maximum stroke extent plus the NanoVG antialiasing fringe at unit transform.
float nvg_dash_padding(float linewidth);

// Only draw_hint() sizes a box of its own; everything else is measured and
// positioned by figure_layout.h.
struct BoxSize { float w = 0.0f, h = 0.0f; };

class NvgRenderer {
public:
    explicit NvgRenderer(NVGcontext* vg);
    ~NvgRenderer();

    NvgRenderer(const NvgRenderer&) = delete;
    NvgRenderer& operator=(const NvgRenderer&) = delete;

    void draw_axes_background(const PlotRect& r, const Color& fill);  // call before data
    // Outline only, call after data; `frame` already resolves twins and hidden axes.
    void draw_axes_border(const PlotRect& r, const ResolvedFrame& frame);

    // A polar cell (PolarAxes): its disc or sector filled in pass 1; rings,
    // spokes, the outline and their labels in pass 3.
    void draw_polar_background(const PolarPlan& plan, const Color& fill);
    void draw_polar_frame(const PolarPlan& plan, const AxesStyle& style,
                          bool grid_enabled, const GridOptions& grid_opts, const PlotRect* viewport = nullptr);

    // A 3D box from plan_box3d(): panes in pass 1 (they are back walls, so no
    // depth test is needed), frame and annotation in pass 3.
    void draw_box3d_panes(const Box3DPlan& plan, const RenderSnapshot3D& snap,
                          const PlotRect& frame);
    void draw_box3d_frame(const CellLayout& cell, const Box3DPlan& plan, const RenderSnapshot3D& snap);
    void draw_title3d(const CellLayout& cell, const RenderSnapshot3D& snap);

    // Positions come from compute_figure_layout() via CellLayout.

    // Largest single NanoVG path before subpixel points are merged.
    std::size_t contour_command_bytes() const { return contour_command_bytes_; }

    // Heatmap contours with labels; call first in pass 3 (above data, below
    // furniture). `cache` is the view's (DataRenderer::contour_cache()),
    // keyed by data_generation/axes_index.
    void draw_contours(const CellLayout& cell, const RenderSnapshot& snap, ContourCache& cache,
                       unsigned long long data_generation, int axes_index);

    // The same for plane heatmaps, drawn in pass 3 as annotation.
    // contour()'s inline labels (its lines are drawn with the data).
    void draw_contour_labels(const CellLayout& cell, const RenderSnapshot& snap);

    void draw_contours3d(const CellLayout& cell, const RenderSnapshot3D& snap, ContourCache& cache,
                         unsigned long long data_generation, int axes_index);

    // Ticks, labels and (if grid_enabled) grid lines.
    void draw_ticks(const CellLayout& cell, const AxesStyle& style,
                    bool grid_enabled, const GridOptions& grid_opts, const PlotRect* viewport = nullptr);

    void draw_titles(const CellLayout& cell, const RenderSnapshot& snap);

    void draw_indicators(const CellLayout& cell, const PlotRect& canvas);

    // Texts from plan_texts()/plan_texts3d(): over the frame furniture, under
    // the legend and colorbar. `frame` is what clip_to_frame scissors to.
    void draw_texts(const std::vector<TextDraw>& texts, const PlotRect& frame,
                    const PlotRect* viewport = nullptr);

    // The legend in its reserved box; call only when cell.has_legend().
    void draw_legend(const CellLayout& cell, const LegendOptions& opts);

    // One colorbar from cell.colorbars; the caller loops.
    void draw_colorbar(const CellLayout& cell, const ColorbarBox& box, const ColorbarOptions& opts);

    // Whole-figure title centered above the entire subplot grid.
    void draw_suptitle(int fig_w, float top_offset,
                       const std::string& text, const SuptitleOptions& opts);

    // Hover tooltip near (anchor_x, anchor_y), sized to the text and clamped
    // inside the figure. Call within a NanoVG frame, outside render_frame().
    void draw_hint(int fig_w, int fig_h, float anchor_x, float anchor_y,
                   const std::string& text);

private:
    // draw_colorbar() for a stepped bar (a boundary norm).
    void draw_stepped_colorbar(const ColorbarBox& box, const ColorbarOptions& opts);

    // Stroke and label one planned contour set.
    void stroke_contours(const ContourDraw& d, const Color& color,
                         float linewidth, float fontsize,
                         const std::string& font_path);

    // font_path -> NanoVG font handle, registered on first use. "" and failed
    // loads return the default font (failures are cached).
    int font_for_path(const std::string& path);

    // The fallback fonts (font_discovery.h), registered on `font`, which was
    // loaded from `path`.
    void add_fallbacks(int font, const std::string& path);

    // The italic face of font_path's family (FontEntry::italic_path), loaded on
    // first use; -1 when it has none, and its math letters are slanted instead.
    int italic_for_path(const std::string& path);

    // The bold face likewise (FontEntry::bold_path), for \mathbf; -1 when it
    // has none, and the run is drawn twice instead.
    int bold_for_path(const std::string& path);

    // A user's string (title, tick label, legend name, text) at (x, y) under
    // NanoVG alignment `align`, in the current face and fill colour: plain text
    // through nvgText() as always, a string with math (rich_text.h) run by run.
    // Leaves the font size at `size`.
    void label(float x, float y, int align, const std::string& text,
               const std::string& font_path, float size);

    NVGcontext* vg_;
    std::size_t contour_command_bytes_ = 0;
    int         font_ = -1;
    std::unordered_map<std::string, int> font_cache_;
    std::unordered_map<std::string, int> italic_cache_;   // font_path -> handle or -1
    std::unordered_map<std::string, int> bold_cache_;     // likewise
    std::vector<std::pair<std::string, int>> fallbacks_;   // path, handle

    // Colorbar gradient images, cached by colormap and orientation (true =
    // horizontal) for the renderer's lifetime.
    std::map<std::pair<Colormap, bool>, int> colorbar_images_;
};

} // namespace sextant
