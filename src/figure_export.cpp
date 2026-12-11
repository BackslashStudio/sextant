#include "figure_export.h"
#include "pie_geometry.h"
#include "polar_geometry.h"
#include "render_frame.h"
#include "coord_transform.h"
#include "renderer/render_device.h"
#include "renderer/data_renderer.h"
#include "renderer/fbo_readback.h"
#include "renderer/figure_layout.h"
#include "renderer/box3d.h"
#include "renderer/surface.h"
#include "output/file_write.h"
#include "output/png_writer.h"
#include "output/svg_writer.h"
#include "messages.h"
#include "rich_text.h"
#include <algorithm>
#include <cmath>
#include <exception>
#include <stdexcept>
#include <string>

namespace sextant {

// Scoped peel-layer override; `data` may be the live window's renderer.
namespace {
struct PeelLayerScope {
    DataRenderer& d;
    int           saved;
    PeelLayerScope(DataRenderer& r, int want)
        : d(r), saved(r.peel_layers_override()) {
        if (want > 0) d.set_peel_layers_override(want);
    }
    ~PeelLayerScope() { d.set_peel_layers_override(saved); }
};

// A window's furniture over this snapshot's own measurements, or a fresh fit.
FigureLayout layout_for_export(const FigureSnapshot& fsnap, const FigureMeasure* on_screen,
                               int width, int height) {
    if (!on_screen) return compute_figure_layout(fsnap, width, height);
    return compute_figure_layout(fsnap, measure_figure(fsnap, on_screen), width, height);
}
} // namespace

RgbaImage render_figure_rgba(RenderDevice& dev, DataRenderer& data,
                             const FigureSnapshot& fsnap,
                             int width, int height, int supersample, int peel_layers,
                             const FigureMeasure* on_screen, float scale) {
    const PeelLayerScope peel(data, peel_layers);
    if (!(std::isfinite(scale) && scale > 0.0f)) scale = 1.0f;
    RgbaImage img;
    img.width  = std::max(1, static_cast<int>(std::lround(width * scale)));
    img.height = std::max(1, static_cast<int>(std::lround(height * scale)));
    FboReadback fbo(img.width, img.height, supersample);
    fbo.bind();
    // width/height stay logical; render_frame scales the viewport and
    // read_pixels() filters back down.
    const FigureLayout layout = layout_for_export(fsnap, on_screen, width, height);
    render_frame(dev, data, fsnap, width, height,
                 scale * static_cast<float>(fbo.supersample()), nullptr, &layout);
    img.pixels = fbo.read_pixels();
    fbo.unbind();
    return img;
}

void export_figure_png(RenderDevice& dev, DataRenderer& data,
                       const FigureSnapshot& fsnap, std::string_view path,
                       int width, int height, int supersample, int peel_layers,
                       const FigureMeasure* on_screen, float scale) {
    const RgbaImage img = render_figure_rgba(dev, data, fsnap, width, height,
                                             supersample, peel_layers, on_screen, scale);
    write_png(path, img.width, img.height, img.pixels);
}

void export_figure_svg(const FigureSnapshot& fsnap, std::string_view path,
                       int width, int height,
                       const SvgExportOptions& opts, SvgSaveReport* report,
                       const FigureMeasure* on_screen) {
    write_file(path, render_figure_svg(fsnap, width, height, opts, report, on_screen),
               "write_svg");
}

SaveResult perform_save(RenderDevice& dev, DataRenderer& data,
                        const FigureSnapshot& fsnap, const SaveRequest& req,
                        const FigureMeasure* on_screen, int supersample, float png_scale) {
    SaveResult res;
    try {
        if (req.width <= 0 || req.height <= 0)
            throw std::invalid_argument("the figure size must be positive");
        const std::string& path = req.path;
        const auto dot = path.rfind('.');
        const auto ext = (dot == std::string::npos) ? "" : path.substr(dot);
        if (ext == ".svg" || ext == ".SVG") {
            SvgSaveReport report;
            export_figure_svg(fsnap, path, req.width, req.height,
                              { .max_splits = static_cast<std::size_t>(std::max(0, req.max_splits)) },
                              &report, on_screen);
            // The file is written either way.
            if (!report.scene_order_exact) {
                res.exact   = false;
                res.warning = report.warning;
            }
        } else if (ext == ".png" || ext == ".PNG") {
            export_figure_png(dev, data, fsnap, path, req.width, req.height,
                              supersample, req.peel_layers, on_screen, png_scale);
        } else {
            throw std::invalid_argument("'" + path + "': the file name must end in "
                                        ".png or .svg");
        }
        res.written = true;
    } catch (const std::exception& ex) {
        res = SaveResult{ .written = false, .exact = true, .warning = ex.what() };
        emit_message(std::string("Save failed: ") + ex.what());
    } catch (...) {
        res = SaveResult{ .written = false, .exact = true, .warning = "unknown error" };
        emit_message("Save failed: unknown error");
    }
    return res;
}

std::string render_figure_svg(const FigureSnapshot& fsnap,
                              int width, int height,
                              const SvgExportOptions& opts, SvgSaveReport* report,
                              const FigureMeasure* on_screen) {
    // FigureOptions::mathtext for every label measured and written below.
    const MathTextScope math(fsnap.mathtext, fsnap.math_font);
    // Same layout call as render_frame().
    const FigureLayout layout = layout_for_export(fsnap, on_screen, width, height);

    SvgFigureData fd;
    fd.width  = width;
    fd.height = height;
    fd.background    = fsnap.background;
    fd.suptitle      = fsnap.suptitle;
    fd.suptitle_opts = fsnap.suptitle_opts;
    fd.axes.reserve(fsnap.axes.size());

    for (std::size_t i = 0; i < fsnap.axes.size(); ++i) {
        SvgAxesData sd;
        sd.width  = width;
        sd.height = height;
        sd.layout = layout.cells[i];

        if (const RenderSnapshot3D* s3 = fsnap.axes[i].snap3d()) {
            // Same plan_box3d() call as render_frame(), so both outputs agree.
            const Box3DLayout& b = *sd.layout.box3d;
            sd.box3d           = plan_box3d(b.proj, *s3, b.xticks, b.yticks, b.zticks, b.minors);
            sd.bars3d          = plan_bars3d(b.proj, s3->bars3d);
            sd.surfaces3d      = plan_surfaces3d(b.proj, s3->surfaces);
            sd.planes3d        = plan_planes3d(b.proj, s3->planes);
            sd.markers3d       = plan_scatter3d(b.proj, s3->scatter3d);
            sd.lines3d         = plan_lines3d(b.proj, s3->lines3d);
            sd.meshes3d        = plan_surface_tri3d(b.proj, s3->surface_tri);
            sd.errbars3d       = plan_errorbars3d(b.proj, s3->scatter3d, s3->lines3d);
            sd.quivers3d       = plan_quivers3d(b.proj, s3->quivers3d);
            // One order across all kinds by Newell's algorithm with splits;
            // done here because splits must be re-projected.
            PaintOrderStats paint_stats;
            sd.scene3d         = plan_scene3d(b.proj, sd.bars3d, sd.surfaces3d,
                                              sd.planes3d, sd.markers3d, sd.lines3d,
                                              sd.meshes3d, sd.errbars3d, sd.quivers3d,
                                              &paint_stats,
                                              opts.max_tests, opts.max_splits);
            // Bounds are per cell; report the worst cell's counts.
            if (report) {
                report->splits = std::max(report->splits, paint_stats.splits);
                report->tests  = std::max(report->tests,  paint_stats.tests);
            }
            if (paint_stats.bailed) {
                // Name the bound that was hit and the option that raises it.
                const bool split_bound = paint_stats.bailed_on_splits;
                sd.scene3d_warning =
                    "scene order: subplot " + std::to_string(i + 1) +
                    " gave up after " + std::to_string(paint_stats.tests) +
                    " tests and " + std::to_string(paint_stats.splits) +
                    " splits; the rest of this scene is in depth order and some of it "
                    "is on the wrong side of something. Raise SvgExportOptions::" +
                    (split_bound ? "max_splits" : "max_tests") + " above " +
                    std::to_string(split_bound ? paint_stats.splits : paint_stats.tests) +
                    " to let it finish";
                if (report) {
                    report->scene_order_exact = false;
                    if (report->warning.empty()) report->warning = sd.scene3d_warning;
                }
            }
            // No cache: an export traces once.
            sd.contours3d      = plan_plane_contours(b.proj, s3->planes,
                                                     s3->axes_style.font_path,
                                                     nullptr, 0, 0);
            sd.box3d_style     = s3->box_style;
            sd.box3d_grid_opts = s3->grid_opts;
            sd.axes_style      = s3->axes_style;
            sd.title           = s3->title;
            // Boxes come from compute_figure_layout(); only cosmetics here.
            sd.colorbar_opts   = s3->colorbar_opts;
            sd.legend_opts     = s3->legend_opts;
            sd.texts           = plan_texts3d(s3->texts, b.proj, sd.layout.frame);
            fd.axes.push_back(std::move(sd));
            continue;
        }

        // A 2D axes' content; a twin's layout is its cell's twins entry.
        const auto fill2d = [](SvgAxesData& dst, const RenderSnapshot& snap) {
            dst.lines     = snap.lines;
            dst.scatters  = snap.scatters;
            dst.bars      = snap.bars;
            dst.scatter_z = snap.scatter_z;
            dst.heatmaps  = snap.heatmaps;
            dst.axlines   = snap.axlines;
            dst.axspans   = snap.axspans;
            dst.fills     = snap.fills;
            dst.quivers   = snap.quivers;
            dst.polys     = snap.polys;
            dst.circles   = snap.circles;
            dst.wedges    = snap.wedges;
            dst.pies      = snap.pies;
            dst.heatmap_tris = snap.heatmap_tris;
            dst.contours     = snap.contours;
            dst.stacks       = snap.stacks;
            dst.bar_stacks   = snap.bar_stacks;

            dst.title           = snap.title;
            // Axes::set_axis_visible(false) drops the x/y titles with the axis.
            // set_xaxis_visible(false) its own.
            dst.xtitle          = snap.axis_on && snap.xaxis_on ? snap.xtitle : std::string{};
            dst.ytitle          = snap.axis_on && snap.yaxis_on ? snap.ytitle : std::string{};
            dst.grid_enabled    = snap.grid_enabled;
            dst.axis_on         = snap.axis_on;
            dst.grid_opts       = snap.grid_opts;
            // A hidden axis' marks and labels off (drawn_style()); the
            // host's frame edges are set below, once its twins are known.
            dst.axes_style      = drawn_style(snap.axes_style, dst.layout);
            dst.legend_opts     = snap.legend_opts;
            dst.colorbar_opts   = snap.colorbar_opts;
            dst.texts           = plan_texts(snap.texts, dst.layout.tr, dst.layout.frame);
            // Pies' labels and percents under the axes' own texts, as on screen.
            if (!snap.pies.empty()) {
                std::vector<TextDraw> pt = plan_texts(pie_texts(snap.pies, snap.axes_style.label_fontsize),
                                                      dst.layout.tr, dst.layout.frame);
                dst.texts.insert(dst.texts.begin(), std::make_move_iterator(pt.begin()),
                                std::make_move_iterator(pt.end()));
            }
        };
        fill2d(sd, *fsnap.axes[i].snap2d());
        if (layout.cells[i].polar) {
            // The objects in unit space, the lines one per run (SVG has no
            // break in a polyline), the bars as wedges, fills and polygons as
            // fills carrying their areas, texts at unit points; the legend and
            // colorbars come from the layout.
            const RenderSnapshot sheet = polar_sheet(*fsnap.axes[i].snap2d(), layout.cells[i].polar->map);
            sd.scatters  = sheet.scatters;
            sd.scatter_z = sheet.scatter_z;
            sd.bars      = sheet.bars;
            sd.wedges    = sheet.wedges;
            sd.fills     = sheet.fills;
            sd.polys     = sheet.polys;
            sd.texts     = plan_texts(sheet.texts, sd.layout.tr, sd.layout.frame);
            sd.lines.clear();
            for (const LinePlot& l : sheet.lines) {
                std::size_t a = 0;
                const std::size_t n = l.x.size();
                while (a < n) {
                    while (a < n && std::isnan(l.x[a])) ++a;
                    std::size_t b = a;
                    while (b < n && !std::isnan(l.x[b])) ++b;
                    if (b > a) {
                        LinePlot run = l;
                        run.x = CowVec<double>(std::vector<double>(l.x.data() + a, l.x.data() + b));
                        run.y = CowVec<double>(std::vector<double>(l.y.data() + a, l.y.data() + b));
                        sd.lines.push_back(std::move(run));
                    }
                    a = b;
                }
            }
        }
        const auto& twins = fsnap.axes[i].twins;
        for (std::size_t k = 0; k < twins.size(); ++k) {
            SvgAxesData td;
            td.width  = width;
            td.height = height;
            td.layout = layout.cells[i].twins[k];
            fill2d(td, twins[k].snap);
            sd.twins.push_back(std::move(td));
        }
        sd.edges = twin_edge_colors(fsnap.axes[i]);
        if (!layout.cells[i].polar && fsnap.axes[i].snap2d())
            sd.axes_style = drawn_frame_style(sd.axes_style, layout.cells[i]);

        fd.axes.push_back(std::move(sd));
    }

    return svg_document(fd);
}

} // namespace sextant
