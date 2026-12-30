#include "render_frame.h"
#include "figure_image.h"
#include "nanovg.h"
#include "coord_transform.h"
#include "renderer/render_device.h"
#include "renderer/nvg_renderer.h"
#include "renderer/data_renderer.h"
#include "renderer/figure_layout.h"
#include "renderer/box3d.h"
#include "renderer/text_plan.h"
#include "pie_geometry.h"
#include "rich_text.h"
#include <cmath>
#include <glad/glad.h>
#include <algorithm>
#include <numbers>
#include <vector>

namespace sextant {

std::vector<AxesLayout> axes_layouts(const FigureLayout& layout) {
    std::vector<AxesLayout> out;
    out.reserve(layout.cells.size());
    for (const auto& c : layout.cells) {
        out.push_back({ c.slot, c.tr,
                        c.box3d ? std::optional<Projector3D>(c.box3d->proj) : std::nullopt,
                        c.cell, {} });
        for (const CellLayout& t : c.twins) out.back().twins.push_back({ t.layer, t.tr });
    }
    return out;
}

// Draw the snapshot without reordering the layout or its cache keys.
void render_frame(RenderDevice& dev, DataRenderer& data,
                  const FigureSnapshot& fsnap, int target_w, int target_h,
                  float pixel_ratio, std::vector<AxesLayout>* out_layout,
                  const FigureLayout* given, EventChannel* live_events,
                  int framebuffer_w, int framebuffer_h)
{
    // FigureOptions::mathtext for every label measured and drawn below.
    const MathTextScope math(fsnap.mathtext, fsnap.math_font);
    NvgRenderer& nvg = dev.renderer();
    const int iw = std::max(1, target_w);
    const int ih = std::max(1, target_h);

    // Layout stays in logical pixels; only the viewport and device-pixel ratio
    // know about the display scale and supersampling.
    const float ratio = std::isfinite(pixel_ratio) && pixel_ratio > 0.0f ? pixel_ratio : 1.0f;
    const int vp_w = static_cast<int>(std::lround(iw * ratio));
    const int vp_h = static_cast<int>(std::lround(ih * ratio));
    glViewport(0, 0, vp_w, vp_h);
    const auto bg = fsnap.background;
    glClearColor(bg.r * bg.a, bg.g * bg.a, bg.b * bg.a, bg.a);
    // Always clear depth too (the targets already have a depth attachment).
    glClear(GL_COLOR_BUFFER_BIT | GL_STENCIL_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    // Pixel-sized GL state (scissor, line widths) is scaled by hand.
    data.set_pixel_ratio(ratio, framebuffer_w > 0 ? std::min(vp_w, framebuffer_w) : vp_w,
                         framebuffer_h > 0 ? std::min(vp_h, framebuffer_h) : vp_h);

    // Figure geometry, shared with the SVG path.
    const FigureLayout fresh  = given ? FigureLayout{} : compute_figure_layout(fsnap, iw, ih);
    const FigureLayout& layout = given ? *given : fresh;

    // The box in pixels, per 3D cell per frame, for both NanoVG passes.
    std::vector<Box3DPlan> box_plans(layout.cells.size());
    for (std::size_t i = 0; i < layout.cells.size(); ++i)
        if (const RenderSnapshot3D* s3 = fsnap.axes[i].snap3d())
            box_plans[i] = plan_box3d(layout.cells[i].box3d->proj, *s3,
                                      layout.cells[i].box3d->xticks,
                                      layout.cells[i].box3d->yticks,
                                      layout.cells[i].box3d->zticks,
                                      layout.cells[i].box3d->minors);

    const auto background = [&](std::size_t i) {
        const auto& c = layout.cells[i];
        if (const RenderSnapshot3D* s3 = fsnap.axes[i].snap3d())
            nvg.draw_box3d_panes(box_plans[i], *s3, c.frame);
        else if (const RenderSnapshot* s2 = fsnap.axes[i].snap2d(); s2 && s2->axis_on && c.polar)
            nvg.draw_polar_background(*c.polar, s2->axes_style.background);
        else if (s2 && s2->axis_on)
            nvg.draw_axes_background(c.frame, s2->axes_style.background);
    };

    if (out_layout) *out_layout = axes_layouts(layout);

    int volume_cells = 0;
    if (live_events) for (const auto& axes : fsnap.axes)
        if (const auto* s3 = axes.snap3d(); s3 && any_shown(s3->volumes)) ++volume_cells;

    std::vector<PixelRect> painted;
    bool used_depth = false;
    const auto plots = [&](std::size_t i) {
        const auto& c = layout.cells[i];
        if (c.slot.is_free()) {
            const auto visible = figure_intersection(c.frame, static_cast<float>(iw), static_cast<float>(ih));
            if (visible.w == 0 || visible.h == 0) return;
        }
        if (const RenderSnapshot3D* s3 = fsnap.axes[i].snap3d()) {
            data.set_frame_key(fsnap.data_generation, c.slot.cell_id);
            // A later scene inherits colour, never another cell's depth.
            if (used_depth) {
                glDepthMask(GL_TRUE);
                glClear(GL_DEPTH_BUFFER_BIT);
            }
            used_depth = true;
            const float fw = static_cast<float>(iw), fh = static_cast<float>(ih);
            // A cached colour copy must not bake in another cell's decorations.
            const auto& f = c.frame;
            const auto a = pixel_clip(f.x * ratio, f.y * ratio, (f.x + f.w) * ratio, (f.y + f.h) * ratio, vp_w, vp_h);
            const auto separate = [&](const PixelRect& b) {
                return !b.w || !b.h || a.x + a.w <= b.x || b.x + b.w <= a.x ||
                       a.y + a.h <= b.y || b.y + b.h <= a.y;
            };
            if (live_events && fsnap.generation && any_shown(s3->volumes) && std::ranges::all_of(painted, separate))
                data.draw_live_scene(*s3, c.box3d->proj, c.frame, iw, ih, *live_events, fsnap.generation, volume_cells,
                                     fsnap.background, box_plans[i]);
            else
                data.draw_scene3d(*s3, c.box3d->proj, c.frame, fw, fh, live_events);
            return;
        }
        const RenderSnapshot* s2 = fsnap.axes[i].snap2d();
        if (!s2) return;
        if (c.polar) {
            // (θ, r) buffers kept across frames; the view is uniforms
            // (polar_renderer.h). c.tr maps the unit disc.
            if (const RenderSnapshotPolar* sp = fsnap.axes[i].snappolar())
                data.polar().draw(*sp, c.polar->map, c.tr, c.frame);
            return;
        }
        const auto& twins = fsnap.axes[i].twins;
        if (!twins.empty()) {
            // A twinned cell: one call order across its layers.
            std::vector<const RenderSnapshot*> snaps{s2};
            std::vector<const CoordTransform*> trs{&c.tr};
            std::vector<int> keys{c.slot.cell_id};
            for (std::size_t k = 0; k < twins.size(); ++k) {
                snaps.push_back(&twins[k].snap);
                trs.push_back(&c.twins[k].tr);
                keys.push_back(c.slot.key(twins[k].layer));
            }
            data.draw_layers(snaps, trs, keys, fsnap.data_generation, c.frame);
            return;
        }
        // Cache key: the data generation, so pan/zoom keeps the buffers.
        data.set_frame_key(fsnap.data_generation, c.slot.cell_id);
        // In call order, as the SVG writer.
        data.draw_plots(*s2, c.tr, c.frame);
    };

    const PlotRect canvas{0, 0, static_cast<float>(iw), static_cast<float>(ih)};
    const auto decorations = [&](std::size_t i) {
        const auto& c = layout.cells[i];
        const auto* text_viewport = c.slot.is_free() ? &canvas : nullptr;
        if (const RenderSnapshot3D* s3 = fsnap.axes[i].snap3d()) {
            // Annotation is drawn in pixel space over the scene. Contours
            // first: over the scene, under the box furniture (as in SVG).
            nvg.draw_contours3d(c, *s3, data.contour_cache(), fsnap.data_generation, c.slot.cell_id);
            nvg.draw_box3d_frame(c, box_plans[i], *s3);
            nvg.draw_title3d(c, *s3);
            // Texts over the box furniture, under the legend.
            if (!s3->texts.empty())
                nvg.draw_texts(plan_texts3d(s3->texts, c.box3d->proj, c.frame), c.frame, text_viewport);
            // Legend then colorbar, beside the frame, as in 2D.
            if (c.has_legend())   nvg.draw_legend(c, s3->legend_opts);
            // The axes' colorbar styling applies to every bar.
            for (const auto& cb : c.colorbars) nvg.draw_colorbar(c, cb, s3->colorbar_opts);
            return;
        }
        const RenderSnapshot& snap = *fsnap.axes[i].snap2d();
        const auto dash_clip = [iw, ih](float width) {
            const float pad = nvg_dash_padding(width);
            return PlotRect{-pad, -pad, iw + 2 * pad, ih + 2 * pad};
        };
        const PlotRect clip = dash_clip(snap.grid_opts.linewidth);
        const auto* viewport = c.slot.is_free() ? &clip : nullptr;
        if (c.polar) {
            if (snap.axis_on) nvg.draw_polar_frame(*c.polar, snap.axes_style, snap.grid_enabled,
                                                  snap.grid_opts, viewport);
            // Texts at their unit points (c.tr maps the unit box, as in pass 2).
            if (!snap.texts.empty()) {
                const std::vector<TextPlot> ts = polar_texts(snap, c.polar->map);
                if (!ts.empty()) nvg.draw_texts(plan_texts(ts, c.tr, c.frame), c.frame, text_viewport);
            }
            nvg.draw_titles(c, snap);
            if (c.has_legend()) nvg.draw_legend(c, snap.legend_opts);
            for (const auto& cb : c.colorbars) nvg.draw_colorbar(c, cb, snap.colorbar_opts);
            return;
        }
        const auto& twins = fsnap.axes[i].twins;
        // Contours first: over the data, under border/grid/ticks. Cached on
        // the data generation.
        nvg.draw_contours(c, snap, data.contour_cache(), fsnap.data_generation, c.slot.cell_id);
        for (std::size_t k = 0; k < twins.size(); ++k)
            nvg.draw_contours(c.twins[k], twins[k].snap, data.contour_cache(), fsnap.data_generation,
                              c.slot.key(twins[k].layer));
        nvg.draw_contour_labels(c, snap);
        for (std::size_t k = 0; k < twins.size(); ++k) nvg.draw_contour_labels(c.twins[k], twins[k].snap);
        // Axes::set_axis_visible(false) skips a layer's border, ticks and grid.
        if (snap.axis_on) {
            nvg.draw_axes_border(c.frame, drawn_frame_style(fsnap.axes[i], c));
            nvg.draw_ticks(c, drawn_style(snap.axes_style, c), snap.grid_enabled, snap.grid_opts, viewport);
        }
        for (std::size_t k = 0; k < twins.size(); ++k) {
            const RenderSnapshot& t = twins[k].snap;
            const PlotRect twin_clip = dash_clip(t.grid_opts.linewidth);
            if (t.axis_on) nvg.draw_ticks(c.twins[k], drawn_style(t.axes_style, c.twins[k]), t.grid_enabled,
                                          t.grid_opts, c.slot.is_free() ? &twin_clip : nullptr);
        }
        for (const auto& edge : c.secondary)
            nvg.draw_ticks(edge, edge.decoration->axes_style, false, {}, viewport);
        nvg.draw_titles(c, snap);
        for (std::size_t k = 0; k < twins.size(); ++k) nvg.draw_titles(c.twins[k], twins[k].snap);
        for (const auto& edge : c.secondary) nvg.draw_titles(edge, *edge.decoration);
        // Texts over the frame furniture, under the legend and colorbar; a
        // layer's pie labels and percents under its own texts.
        const auto draw_texts_of = [&](const RenderSnapshot& s, const CoordTransform& tr) {
            if (!s.pies.empty())
                nvg.draw_texts(plan_texts(pie_texts(s.pies, s.axes_style.label_fontsize), tr, c.frame), c.frame);
            if (!s.texts.empty()) nvg.draw_texts(plan_texts(s.texts, tr, c.frame), c.frame, text_viewport);
        };
        nvg.draw_indicators(c, canvas);
        for (const auto& twin : c.twins) nvg.draw_indicators(twin, canvas);
        draw_texts_of(snap, c.tr);
        for (std::size_t k = 0; k < twins.size(); ++k) draw_texts_of(twins[k].snap, c.twins[k].tr);
        if (c.has_legend())   nvg.draw_legend(c, snap.legend_opts);
        for (const auto& cb : c.colorbars) nvg.draw_colorbar(c, cb, snap.colorbar_opts);
    };

    const auto order = cell_paint_order(layout.cells.size(), [&](std::size_t i) -> const AxesSlot& {
        return layout.cells[i].slot;
    });
    dev.begin_nvg_frame(iw, ih, ratio);
    // Keep image handles alive until NanoVG has flushed both layers.
    auto* vg = dev.nvg();
    std::vector<int> handles;
    const auto images = [&](FigureImageLayer layer) {
        figure_image::draw(fsnap.images, layer, iw, ih,
            [&](int x, int y, int w, int h, const auto& pixels) {
                const int image = nvgCreateImageRGBA(vg, w, h, NVG_IMAGE_NEAREST, pixels.data());
                if (!image) return;
                handles.push_back(image);
                const float left = static_cast<float>(x), top = static_cast<float>(y);
                const float width = static_cast<float>(w), height = static_cast<float>(h);
                // A cached volume colour copy must not bake in figure pixels either.
                if (volume_cells && layer == FigureImageLayer::Background)
                    painted.push_back(pixel_clip(left * ratio, top * ratio, (left + width) * ratio,
                                                 (top + height) * ratio, vp_w, vp_h));
                nvgSave(vg);
                nvgShapeAntiAlias(vg, 0);
                nvgBeginPath(vg);
                nvgRect(vg, left, top, width, height);
                nvgFillPaint(vg, nvgImagePattern(vg, left, top, width, height, 0, image, 1));
                nvgFill(vg);
                nvgRestore(vg);
            });
    };
    images(FigureImageLayer::Background);
    // Even grid decorations can extend into the next cell. Flush them
    // together with its background before issuing that cell's GL calls.
    for (auto i : order) {
        background(i);
        dev.end_nvg_frame();
        plots(i);
        dev.begin_nvg_frame(iw, ih, ratio);
        decorations(i);
        if (volume_cells && i != order.back())
            painted.push_back(dev.pending_bounds(layout.cells[i].frame, vp_w, vp_h, ratio));
    }
    images(FigureImageLayer::Foreground);
    nvg.draw_texts(plan_figure_texts(fsnap.texts, iw, ih), canvas, &canvas);
    nvg.draw_texts(layout.shared_titles, canvas, &canvas);
    nvg.draw_suptitle(iw, layout.suptitle_band, fsnap.suptitle, fsnap.suptitle_opts);
    if (layout.figure_legend.has_legend()) nvg.draw_legend(layout.figure_legend, fsnap.legend.opts);
    dev.end_nvg_frame();
    for (int image : handles) nvgDeleteImage(vg, image);
    data.end_frame(live_events != nullptr);
}

} // namespace sextant
