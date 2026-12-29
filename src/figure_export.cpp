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
#include "renderer/volume.h"
#include "output/file_write.h"
#include "output/png_writer.h"
#include "output/svg_writer.h"
#include "rich_text.h"
#include <glad/glad.h>
#include <algorithm>
#include <deque>
#include <map>
#include <optional>
#include <set>
#include <cmath>
#include <exception>
#include <stdexcept>
#include <string>
#include <string_view>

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

void svg_warning(SvgSaveReport* report, const std::string& message) {
    if (!report) return;
    if (!report->warning.empty()) report->warning += "; ";
    report->warning += message;
}

// Overwriting at each scope preserves call order without letting a broader
// rule erase a narrower one. A vector override changes only the mode: its
// plane images still use the most specific matching resolution.
struct SvgModes {
    struct Mode {
        bool vector;
        float dpi;
    };
    struct Choice {
        std::optional<bool> vector;
        std::optional<float> dpi;

        void set(float value) {
            vector = value == 0;
            if (value > 0) dpi = value;
        }
        Mode apply(Mode parent) const {
            return {vector.value_or(parent.vector), dpi.value_or(parent.dpi)};
        }
    };
    Mode figure;
    struct Cell {
        Choice axes;
        std::map<int, Choice> groups;
    };
    std::map<std::size_t, Cell> cells;

    SvgModes(const SvgExportOptions& opts, const SvgRasterContext& raster, SvgSaveReport* report)
        : figure{false, 2 * raster.dpi} {
        for (const auto& rule : opts.rules) {
            if (!std::isfinite(rule.dpi) || rule.dpi < 0)
                throw std::invalid_argument("SVG: rule dpi must be zero (vector) or finite and positive");
            if (!rule.axes) {
                figure.vector = rule.dpi == 0;
                if (!figure.vector) figure.dpi = rule.dpi;
                continue;
            }
            const auto ax = rule.axes->lock();
            const auto it = std::find(raster.axes.begin(), raster.axes.end(), ax.get());
            if (!ax || it == raster.axes.end()) {
                svg_warning(report, "SVG: ignored a rule for an axes not in this figure");
                continue;
            }
            auto& cell = cells[static_cast<std::size_t>(it - raster.axes.begin())];
            if (rule.zorder) cell.groups[*rule.zorder].set(rule.dpi);
            else cell.axes.set(rule.dpi);
        }
    }

    Mode resolve(std::size_t i, int z) const {
        const auto it = cells.find(i);
        if (it == cells.end()) return figure;
        const auto& cell = it->second;
        const Mode axes = cell.axes.apply(figure);
        const auto group = cell.groups.find(z);
        return group == cell.groups.end() ? axes : group->second.apply(axes);
    }
};

// Only data is partitioned. The projection, contours, furniture and annotations
// all come from the unsliced snapshot, including when the outputs are mixed.
struct SvgGroup {
    float dpi = 0;
    RenderSnapshot3D data;
};

using SvgGroups = std::map<int, SvgGroup>;

std::string svg_cell_name(const AxesSlot& slot) {
    return slot.is_free() ? "free cell " + std::to_string(slot.cell_id)
                          : "subplot " + std::to_string(slot.index);
}

// Volumes have no vector representation. Resolve them before asking for GL,
// using the whole scene's limits even when other groups will be vector.
SvgGroups volume_groups(const FigureAxesSnapshot& cell, std::size_t i, const Transform3D& tf,
                        const SvgModes& modes) {
    SvgGroups groups;
    const auto& scene = *cell.snap3d();
    for (const auto& v : scene.volumes) {
        if (!object_shown(v) || visible_volume_extent(v, tf) <= 0.0) continue;
        const int z = v.opts.zorder;
        const auto mode = modes.resolve(i, z);
        if (mode.vector) {
            auto where = svg_cell_name(cell.slot);
            if (!scene.title.empty()) {
                where += " (" + scene.title + ")";
                std::ranges::replace(where, '\0', ' '); // what() is NUL-terminated
            }
            throw std::invalid_argument("SVG: " + where + ", zorder " + std::to_string(z) +
                " contains a volume, which cannot be vectorized. Turn off Vectorize 3D data or use "
                "opts.raster_res(ax, " + std::to_string(z) + ", dpi).");
        }
        auto& group = groups[z];
        group.dpi = mode.dpi;
        group.data.volumes.push_back(v);
    }
    return groups;
}

// Leave the original vector path (including its plot indices) untouched when
// all groups are vector or GL is unavailable. A mixed scene needs only its
// vector plots in the painter, never a polygon per cell of a raster mesh.
std::optional<RenderSnapshot3D> partition_groups(const RenderSnapshot3D& scene, std::size_t i,
                                               const SvgModes& modes, SvgGroups& groups) {
    const auto visit = [&](auto f) {
        f(&RenderSnapshot3D::bars3d);
        f(&RenderSnapshot3D::surfaces);
        f(&RenderSnapshot3D::surface_tri);
        f(&RenderSnapshot3D::isosurfaces);
        f(&RenderSnapshot3D::isosurface_tets);
        f(&RenderSnapshot3D::scatter3d);
        f(&RenderSnapshot3D::lines3d);
        f(&RenderSnapshot3D::quivers3d);
        f(&RenderSnapshot3D::planes);
    };
    visit([&](auto member) {
        for (const auto& plot : scene.*member) {
            if (!object_shown(plot)) continue;
            if constexpr (requires { plot.sheet; }) {
                if (!plane_drawn(plot)) continue;
            }
            const int z = plot.opts.zorder;
            const auto mode = modes.resolve(i, z);
            if (mode.vector) continue;
            auto& group = groups[z];
            group.dpi = mode.dpi;
            (group.data.*member).push_back(plot);
        }
    });
    if (groups.empty()) return std::nullopt;

    RenderSnapshot3D vectors;
    visit([&](auto member) {
        for (const auto& plot : scene.*member)
            if (!groups.contains(plot.opts.zorder)) (vectors.*member).push_back(plot);
    });
    return vectors;
}
} // namespace

static void straight_alpha(RgbaImage& img) {
    // Filter in premultiplied space first. PNG consumers apply alpha themselves.
    for (std::size_t k = 0; k < img.pixels.size(); k += 4) {
        const int a = img.pixels[k + 3];
        if (a == 0 || a == 255) continue;
        for (std::size_t c = 0; c < 3; ++c) {
            auto& value = img.pixels[k + c];
            value = static_cast<std::uint8_t>(std::min(255, (value * 255 + a / 2) / a));
        }
    }
}

RgbaImage render_svg_group(DataRenderer& data, const RenderSnapshot3D& group,
                           const Projector3D& proj, SvgRasterTarget target, float dpi, int supersample) {
    const auto& frame = proj.frame();
    const float scale = dpi / 96.0f;
    int limit = 0;
    glGetIntegerv(GL_MAX_RENDERBUFFER_SIZE, &limit);
    const auto pixels = [&](float extent) {
        const float n = extent * scale;
        if (!std::isfinite(n) || n > limit / std::clamp(supersample, 1, kMaxSupersample))
            throw std::invalid_argument("SVG: raster group exceeds the GL renderbuffer size limit");
        return std::max(1, static_cast<int>(std::lround(n)));
    };
    FboReadback fbo(pixels(target.w), pixels(target.h), supersample);
    fbo.bind();
    // The SVG maps the image onto the visible part of the logical frame. Both passes
    // must use these same rounded dimensions, not round again at sample scale.
    glViewport(0, 0, fbo.render_width(), fbo.render_height());
    glDisable(GL_SCISSOR_TEST);
    glDepthMask(GL_TRUE);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    data.set_pixel_ratio(scale * fbo.supersample(), fbo.render_width(), fbo.render_height(), true);
    // The group's plot indices are local, not keys into the window's caches.
    data.set_frame_key(next_snapshot_generation(), 0);
    if (!data.draw_scene3d(group, proj, frame, target.w, target.h, nullptr, target.plane_extent)) {
        fbo.unbind();
        return {};
    }
    RgbaImage img{fbo.width(), fbo.height(), fbo.read_pixels()};
    fbo.unbind();
    straight_alpha(img);
    return img;
}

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
                 scale * static_cast<float>(fbo.supersample()), nullptr, &layout, nullptr,
                 fbo.render_width(), fbo.render_height());
    img.pixels = fbo.read_pixels();
    fbo.unbind();
    if (fsnap.background.a < 1) straight_alpha(img);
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
                       const FigureMeasure* on_screen, const SvgRasterContext& raster) {
    write_file(path, render_figure_svg(fsnap, width, height, opts, report, on_screen, raster),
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
            SvgExportOptions opts{.max_splits = static_cast<std::size_t>(std::max(0, req.max_splits))};
            if (req.vectorize) opts.vectorize();
            SvgRasterContext raster;
            raster.dpi = png_scale * 96.0f;
            raster.draw = [&](const RenderSnapshot3D& group, const Projector3D& proj, SvgRasterTarget target, float dpi) {
                return render_svg_group(data, group, proj, target, dpi, supersample);
            };
            export_figure_svg(fsnap, path, req.width, req.height, opts, &report, on_screen, raster);
            // A vector fallback can have exact order and still merit a warning.
            res.exact = report.scene_order_exact;
            res.warning = std::move(report.warning);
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
    } catch (...) {
        res = SaveResult{ .written = false, .exact = true, .warning = "unknown error" };
    }
    return res;
}

namespace {
// A failed raster invalidates all cells, including their painter stats.
std::optional<std::string> svg_attempt(const FigureSnapshot& fsnap, const FigureLayout& layout,
                                       int width, int height, const SvgExportOptions& opts,
                                       SvgSaveReport* report, const SvgRasterContext& raster,
                                       const SvgModes& modes, bool force_vector = false) {
    SvgFigureData fd;
    fd.width  = width;
    fd.height = height;
    fd.background    = fsnap.background;
    fd.suptitle      = fsnap.suptitle;
    fd.suptitle_opts = fsnap.suptitle_opts;
    fd.images = fsnap.images;
    fd.texts = plan_figure_texts(fsnap.texts, width, height);
    fd.texts.insert(fd.texts.end(), layout.shared_titles.begin(), layout.shared_titles.end());
    fd.figure_legend = layout.figure_legend;
    fd.legend_opts = fsnap.legend.opts;
    fd.axes.reserve(fsnap.axes.size());
    std::map<std::size_t, SvgGroups> pending;
    bool has_volume = false;
    // Mesh and line gradients borrow their norms until svg_document().
    // Keep mixed scenes at stable addresses, and their levels available
    // to other draws for the lifetime of this export.
    std::deque<RenderSnapshot3D> vector_scenes;
    std::vector<std::shared_ptr<const IsosurfaceMesh>> level_meshes;

    for (std::size_t i = 0; i < fsnap.axes.size(); ++i) {
        SvgAxesData sd;
        sd.width  = width;
        sd.height = height;
        sd.layout = layout.cells[i];

        if (const RenderSnapshot3D* s3 = fsnap.axes[i].snap3d()) {
            // Same plan_box3d() call as render_frame(), so both outputs agree.
            const Box3DLayout& b = *sd.layout.box3d;
            sd.raster3d_frame = figure_intersection(sd.layout.frame, static_cast<float>(width),
                                                    static_cast<float>(height));
            const bool visible = sd.raster3d_frame.w > 0 && sd.raster3d_frame.h > 0;
            auto groups = visible ? volume_groups(fsnap.axes[i], i, b.proj.transform(), modes) : SvgGroups{};
            has_volume |= !groups.empty();
            sd.box3d           = plan_box3d(b.proj, *s3, b.xticks, b.yticks, b.zticks, b.minors);
            auto vectors = !visible ? std::optional{RenderSnapshot3D{}}
                         : force_vector ? std::nullopt : partition_groups(*s3, i, modes, groups);
            if (!groups.empty()) pending.emplace(i, std::move(groups));
            const auto& v = vectors ? vector_scenes.emplace_back(std::move(*vectors)) : *s3;
            sd.bars3d          = plan_bars3d(b.proj, v.bars3d);
            sd.surfaces3d      = plan_surfaces3d(b.proj, v.surfaces);
            sd.planes3d        = plan_planes3d(b.proj, v.planes, {
                opts.plane_image == SvgExportOptions::PlaneImage::Affine,
                [&](int z) { return modes.resolve(i, z).dpi; },
                sd.layout.slot.is_free()
                    ? std::optional{PlotRect{0, 0, static_cast<float>(width), static_cast<float>(height)}}
                    : std::nullopt
            });
            std::set<std::string_view> warnings;
            for (const auto& item : sd.planes3d) {
                if (item.warning.empty() || !warnings.insert(item.warning).second) continue;
                svg_warning(report, "SVG: " + svg_cell_name(fsnap.axes[i].slot) + ": " + item.warning);
            }
            sd.markers3d       = plan_scatter3d(b.proj, v.scatter3d);
            sd.lines3d         = plan_lines3d(b.proj, v.lines3d);
            sd.meshes3d        = plan_surface_tri3d(b.proj, v.surface_tri, v.isosurfaces, v.isosurface_tets,
                                                    &level_meshes);
            sd.errbars3d       = plan_errorbars3d(b.proj, v.scatter3d, v.lines3d);
            sd.quivers3d       = plan_quivers3d(b.proj, v.quivers3d);
            // One order across all kinds by Newell's algorithm with splits;
            // done here because splits must be re-projected.
            PaintOrderStats paint_stats;
            sd.scene3d         = plan_scene3d(b.proj, sd.bars3d, sd.surfaces3d,
                                              sd.planes3d, sd.markers3d, sd.lines3d,
                                              sd.meshes3d, sd.errbars3d, sd.quivers3d,
                                              &paint_stats,
                                              opts.max_tests, opts.max_splits, &v);
            // Bounds are per cell; report the worst cell's counts.
            if (report) {
                report->splits = std::max(report->splits, paint_stats.splits);
                report->tests  = std::max(report->tests,  paint_stats.tests);
            }
            if (paint_stats.bailed) {
                // Name the bound that was hit and the option that raises it.
                const bool split_bound = paint_stats.bailed_on_splits;
                sd.scene3d_warning =
                    "scene order: " + svg_cell_name(fsnap.axes[i].slot) +
                    " gave up after " + std::to_string(paint_stats.tests) +
                    " tests and " + std::to_string(paint_stats.splits) +
                    " splits; the rest of this scene is in depth order and some of it "
                    "is on the wrong side of something. Raise SvgExportOptions::" +
                    (split_bound ? "max_splits" : "max_tests") + " above " +
                    std::to_string(split_bound ? paint_stats.splits : paint_stats.tests) +
                    " to let it finish";
                if (report) {
                    if (report->scene_order_exact) svg_warning(report, sd.scene3d_warning);
                    report->scene_order_exact = false;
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
        if (!layout.cells[i].polar && fsnap.axes[i].snap2d())
            sd.frame_style = drawn_frame_style(fsnap.axes[i], layout.cells[i]);

        fd.axes.push_back(std::move(sd));
    }

    if (!pending.empty()) {
        // Keep only encoded images, not a document's worth of RGBA buffers.
        // Consume each group only after encoding it, so another provider can
        // resume at the first unserved group if the window closes.
        const auto draw_all = [&](const SvgRasterContext::BatchDraw& draw) {
            while (!pending.empty()) {
                auto& [i, groups] = *pending.begin();
                auto& sd = fd.axes[i];
                const auto& scene = *fsnap.axes[i].snap3d();
                const auto& frame = sd.layout.frame;
                const auto& crop = sd.raster3d_frame;
                const SvgRasterTarget target{crop.w, crop.h, static_cast<float>(std::max(width, height))};
                // Translate to the cropped output's origin, without refitting the camera.
                const PlotRect local{frame.x - crop.x, frame.y - crop.y, frame.w, frame.h};
                const Projector3D proj(sd.layout.box3d->proj.transform(), scene.camera, local, scene.box_style.margin);
                while (!groups.empty()) {
                    const auto& [z, group] = *groups.begin();
                    const bool last = pending.size() == 1 && groups.size() == 1;
                    const auto img = draw(group.data, proj, target, group.dpi, last);
                    if (img.pixels.empty()) return;
                    sd.raster3d.emplace_back(z, write_png_to_memory(img.width, img.height, img.pixels));
                    groups.erase(groups.begin());
                }
                pending.erase(pending.begin());
            }
        };
        if (raster.batch) raster.batch(draw_all);
        else if (raster.draw) draw_all([&](const auto& group, const auto& proj, SvgRasterTarget target, float dpi, bool) {
            return raster.draw(group, proj, target, dpi);
        });
        if (!pending.empty()) {
            // A retry replaces the entire document, even groups already drawn.
            if (has_volume)
                throw std::runtime_error("SVG: GL rasterization failed or is unavailable; "
                                         "a volume cannot be exported as vector data.");
            return std::nullopt;
        }
    }
    return svg_document(fd);
}
} // namespace

std::string render_figure_svg(const FigureSnapshot& fsnap,
                              int width, int height,
                              const SvgExportOptions& opts, SvgSaveReport* report,
                              const FigureMeasure* on_screen, const SvgRasterContext& raster) {
    const MathTextScope math(fsnap.mathtext, fsnap.math_font);
    SvgSaveReport resolved;
    const SvgModes modes(opts, raster, &resolved);
    const FigureLayout layout = layout_for_export(fsnap, on_screen, width, height);
    if (report) *report = resolved;
    if (auto svg = svg_attempt(fsnap, layout, width, height, opts, report, raster, modes))
        return std::move(*svg);

    if (report) {
        *report = std::move(resolved); // retain only rule diagnostics
        report->raster_fallback = true;
        svg_warning(report, "SVG: GL rasterization unavailable; used vector output for raster groups");
    }
    return svg_attempt(fsnap, layout, width, height, opts, report, raster, modes, true).value();
}

} // namespace sextant
