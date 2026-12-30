#include "nvg_renderer.h"
#include "coord_transform.h"  // for Tick definition
#include "../colormaps.h"
#include "../font_discovery.h"
#include "../line_dash.h"
#include "../rich_text.h"
#include "../contour.h"
#include "../contour_plot.h"
#include "../quiver_geometry.h"
#include "marker_shape.h"
#include "nanovg.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace sextant {
    float nvg_dash_padding(float linewidth) {
        // NanoVG clamps strokeWidth in nvgStroke() before tessellation.
        return std::clamp(linewidth, 0.0f, 200.0f) + 2.0f;
    }

    class CellDecorationClip {
    public:
        CellDecorationClip(NVGcontext* vg, const CellLayout& cell) : vg_(cell.slot.is_free() ? vg : nullptr) {
            if (vg_) {
                nvgSave(vg_);
                nvgIntersectScissor(vg_, cell.cell.x, cell.cell.y, cell.cell.w, cell.cell.h);
            }
        }
        ~CellDecorationClip() { if (vg_) nvgRestore(vg_); }
    private:
        NVGcontext* vg_;
    };

    // Free cells can extend far outside the canvas. Clip before expanding a
    // dashed path, carrying its phase over the invisible parts and vertices.
    static void clipped_dash(NVGcontext* vg, float x0, float y0, float x1, float y1,
                             const PlotRect& clip, const DashPattern& d, double& phase, bool& pen) {
        const double dx = static_cast<double>(x1) - x0, dy = static_cast<double>(y1) - y0;
        const double len = std::hypot(dx, dy);
        if (!(len > 0) || !std::isfinite(len)) return;
        double lo = 0, hi = 1;
        const auto intersect = [&](double start, double delta, double low, double high) {
            if (!delta) return low <= start && start <= high;
            double a = (low - start) / delta, b = (high - start) / delta;
            if (a > b) std::swap(a, b);
            lo = std::max(lo, a);
            hi = std::min(hi, b);
            return lo < hi;
        };
        if (intersect(x0, dx, clip.x, clip.x + clip.w) && intersect(y0, dy, clip.y, clip.y + clip.h)) {
            if (lo > 0) pen = false;
            const double start = lo * len;
            double t = 0;
            const double end = (hi - lo) * len;
            const double x = x0 + dx * lo, y = y0 + dy * lo;
            double offset = std::fmod(phase + std::fmod(start, d.period), d.period);
            int arm = 0;
            while (offset >= d.seg[arm]) offset -= d.seg[arm++];
            double left = d.seg[arm] - offset;
            while (t < end) {
                const double next = std::min(end, t + left);
                if (next <= t) break;
                if (arm % 2 == 0) {
                    if (!pen) nvgMoveTo(vg, static_cast<float>(x + dx * (t / len)),
                                            static_cast<float>(y + dy * (t / len)));
                    nvgLineTo(vg, static_cast<float>(x + dx * (next / len)),
                                  static_cast<float>(y + dy * (next / len)));
                    pen = next == end && hi == 1 && next - t < left;
                } else {
                    pen = false;
                }
                t = next;
                arm = (arm + 1) % d.count;
                left = d.seg[arm];
            }
        } else {
            pen = false;
        }
        phase = std::fmod(phase + len, d.period);
    }

    static void begin_styled_segment(NVGcontext* vg, float x0, float y0,
                                     float x1, float y1, LineStyle ls, const PlotRect* clip = nullptr) {
        nvgBeginPath(vg);
        if (ls == LineStyle::None) return;

        const DashPattern d = dash_pattern(ls);
        const float len = std::hypot(x1 - x0, y1 - y0);
        if (!d.dashed() || len <= 0.0f) {
            nvgMoveTo(vg, x0, y0);
            nvgLineTo(vg, x1, y1);
            return;
        }

        if (clip) {
            double phase = 0;
            bool pen = false;
            clipped_dash(vg, x0, y0, x1, y1, *clip, d, phase, pen);
            return;
        }
        const float ux = (x1 - x0) / len, uy = (y1 - y0) / len;
        // `on` tracks arm parity; count is even, so wrapping keeps them in step.
        int i = 0;
        bool on = true;
        float t = 0.0f;
        while (t < len) {
            const float end = std::min(t + d.seg[i], len);
            if (end <= t) break;
            if (on) {
                nvgMoveTo(vg, x0 + ux * t, y0 + uy * t);
                nvgLineTo(vg, x0 + ux * end, y0 + uy * end);
            }
            t = end;
            i = (i + 1) % d.count;
            on = !on;
        }
    }

    // A polyline split into the "on" runs of its LineStyle, the dash phase
    // carried across vertices; the caller strokes.
    static void begin_styled_polyline(NVGcontext* vg, const std::vector<float>& x,
                                      const std::vector<float>& y, LineStyle ls, const PlotRect* clip) {
        nvgBeginPath(vg);
        if (ls == LineStyle::None || x.size() < 2) return;
        const DashPattern d = dash_pattern(ls);
        if (!d.dashed()) {
            nvgMoveTo(vg, x[0], y[0]);
            for (std::size_t i = 1; i < x.size(); ++i) nvgLineTo(vg, x[i], y[i]);
            return;
        }
        if (clip) {
            double phase = 0;
            bool pen = false;
            for (std::size_t i = 1; i < x.size(); ++i)
                clipped_dash(vg, x[i - 1], y[i - 1], x[i], y[i], *clip, d, phase, pen);
            return;
        }
        int seg = 0;
        bool on = true;
        float left = d.seg[0];   // of the current dash arm
        bool pen = false;
        for (std::size_t i = 0; i + 1 < x.size(); ++i) {
            const float dx = x[i + 1] - x[i], dy = y[i + 1] - y[i];
            const float len = std::hypot(dx, dy);
            if (len <= 0.0f) continue;
            float t = 0.0f;
            while (t < len) {
                const float end = std::min(t + left, len);
                if (end <= t) break;
                if (on) {
                    if (!pen) nvgMoveTo(vg, x[i] + dx * (t / len), y[i] + dy * (t / len));
                    nvgLineTo(vg, x[i] + dx * (end / len), y[i] + dy * (end / len));
                    pen = true;
                }
                left -= end - t;
                t = end;
                if (left <= 0.0f) {
                    seg = (seg + 1) % d.count;
                    on = !on;
                    left = d.seg[seg];
                    pen = false;
                }
            }
        }
    }

    static int load_default_font(NVGcontext* vg) {
        const FontEntry* pick = pick_default_font();
        if (!pick) return -1;
        return nvgCreateFont(vg, "default", pick->path.c_str());
    }

    NvgRenderer::NvgRenderer(NVGcontext* vg) : vg_(vg) {
        font_ = load_default_font(vg);
        for (const FontEntry* e: fallback_fonts()) {
            const int h = nvgCreateFontAtIndex(vg_, ("fallback:" + e->path + "#" + std::to_string(e->index)).c_str(),
                                               e->path.c_str(), e->index);
            // A collection's later face is never the face a string is drawn in.
            if (h != -1) fallbacks_.emplace_back(e->index == 0 ? e->path : e->path + "#" + std::to_string(e->index), h);
        }
        if (font_ != -1)
            if (const FontEntry* def = pick_default_font()) add_fallbacks(font_, def->path);
    }

    void NvgRenderer::add_fallbacks(int font, const std::string& path) {
        for (const auto& [fb_path, h]: fallbacks_)
            if (fb_path != path) nvgAddFallbackFontId(vg_, font, h);
    }

    void NvgRenderer::label(float x, float y, int align, const std::string& text,
                            const std::string& font_path, float size) {
        if (!is_rich(text)) {
            nvgTextAlign(vg_, align);
            nvgText(vg_, x, y, text.c_str(), nullptr);
            return;
        }
        // Aligned by the whole line's extent, as fontstash aligns plain text by
        // the font's.
        const RichLine l = layout_rich(font_path, size, text);
        float x0 = x;
        if (align & NVG_ALIGN_CENTER) x0 -= l.width * 0.5f;
        else if (align & NVG_ALIGN_RIGHT) x0 -= l.width;
        float base = y;
        if (align & NVG_ALIGN_TOP) base += l.vm.ascent;
        else if (align & NVG_ALIGN_MIDDLE) base += (l.vm.ascent + l.vm.descent) * 0.5f;
        else if (align & NVG_ALIGN_BOTTOM) base += l.vm.descent;
        nvgTextAlign(vg_, NVG_ALIGN_LEFT | NVG_ALIGN_BASELINE);
        for (const RichRun& r: l.runs) {
            nvgFontSize(vg_, r.size);
            // The run's font: the line's, or the math font (RichRun::font), in
            // its bold or italic face when it has one.
            const std::string& rf = r.font.empty() ? font_path : r.font;
            int face = r.font.empty() ? -1 : font_for_path(r.font);
            bool twice = false, slant = false;
            if (r.bold) {
                if (const int bf = bold_for_path(rf); bf != -1) face = bf;
                else twice = true;   // no bold face: the upright one twice, kFauxBoldEm apart
            } else if (r.italic) {
                if (const int it = italic_for_path(rf); it != -1) face = it;
                else slant = true;   // no italic face: the upright one, slanted about its baseline
            }
            if (face != -1) nvgFontFaceId(vg_, face);
            if (slant) {
                nvgSave(vg_);
                nvgTranslate(vg_, x0 + r.x, base + r.dy);
                nvgSkewX(vg_, -std::atan(kSyntheticSlant));
                nvgText(vg_, 0.0f, 0.0f, r.text.c_str(), nullptr);
                nvgRestore(vg_);
            } else {
                nvgText(vg_, x0 + r.x, base + r.dy, r.text.c_str(), nullptr);
                if (twice) nvgText(vg_, x0 + r.x + kFauxBoldEm * r.size, base + r.dy, r.text.c_str(), nullptr);
            }
            if (face != -1) nvgFontFaceId(vg_, font_for_path(font_path));
        }
        nvgFontSize(vg_, size);
        // Bars and radicals, in the text's fill color.
        if (!l.placed) return;
        nvgBeginPath(vg_);
        for (const RichRule& r: l.rules) nvgRect(vg_, x0 + r.x, base + r.y, r.w, r.h);
        for (const RichPath& p: l.paths) {
            if (p.pts.empty()) continue;
            nvgMoveTo(vg_, x0 + p.pts[0].x, base + p.pts[0].y);
            for (std::size_t k = 1; k < p.pts.size(); ++k) nvgLineTo(vg_, x0 + p.pts[k].x, base + p.pts[k].y);
            nvgClosePath(vg_);
        }
        nvgFill(vg_);
    }

    int NvgRenderer::italic_for_path(const std::string& path) {
        if (auto it = italic_cache_.find(path); it != italic_cache_.end()) return it->second;
        int h = -1;
        // Only a font text_metrics.cpp also reads italic, so widths agree.
        if (has_italic_face(path))
            if (const FontEntry* e = find_font_entry(path)) {
                h = nvgCreateFontAtIndex(vg_, ("italic:" + e->italic_path + "#" + std::to_string(e->italic_index)).c_str(),
                                         e->italic_path.c_str(), e->italic_index);
                if (h != -1) add_fallbacks(h, e->italic_path);
            }
        italic_cache_[path] = h;
        return h;
    }

    int NvgRenderer::bold_for_path(const std::string& path) {
        if (auto it = bold_cache_.find(path); it != bold_cache_.end()) return it->second;
        int h = -1;
        // Only a font text_metrics.cpp also reads bold, so widths agree.
        if (has_face(path, FontFace::Bold))
            if (const FontEntry* e = find_font_entry(path)) {
                h = nvgCreateFontAtIndex(vg_, ("bold:" + e->bold_path + "#" + std::to_string(e->bold_index)).c_str(),
                                         e->bold_path.c_str(), e->bold_index);
                if (h != -1) add_fallbacks(h, e->bold_path);
            }
        bold_cache_[path] = h;
        return h;
    }

    NvgRenderer::~NvgRenderer() {
        for (const auto& [name, image]: colorbar_images_)
            nvgDeleteImage(vg_, image);
    }

    int NvgRenderer::font_for_path(const std::string& path) {
        if (path.empty()) return font_;

        auto it = font_cache_.find(path);
        if (it != font_cache_.end()) return it->second;

        int h = nvgCreateFont(vg_, path.c_str(), path.c_str());
        if (h == -1) h = font_;
        else add_fallbacks(h, path);
        font_cache_[path] = h;
        return h;
    }

    void NvgRenderer::draw_axes_background(const PlotRect& r, const Color& c) {
        if (c.a <= 0.0f) return;
        nvgBeginPath(vg_);
        nvgRect(vg_, r.x, r.y, r.w, r.h);
        nvgFillColor(vg_, nvgRGBAf(c.r, c.g, c.b, c.a));
        nvgFill(vg_);
    }

    void NvgRenderer::draw_polar_background(const PolarPlan& plan, const Color& c) {
        if (c.a <= 0.0f) return;
        std::vector<float> x, y;
        plan.outline(x, y);
        if (x.size() < 3) return;
        nvgBeginPath(vg_);
        nvgMoveTo(vg_, x[0], y[0]);
        for (std::size_t i = 1; i < x.size(); ++i) nvgLineTo(vg_, x[i], y[i]);
        nvgClosePath(vg_);
        nvgFillColor(vg_, nvgRGBAf(c.r, c.g, c.b, c.a));
        nvgFill(vg_);
    }

    // Grid (rings then spokes), the outline in spine_color, then the θ labels
    // (spokes) and r labels (rings) centred where layout put them.
    void NvgRenderer::draw_polar_frame(const PolarPlan& plan, const AxesStyle& style,
                                       bool grid_enabled, const GridOptions& grid_opts, const PlotRect* viewport) {
        std::vector<float> x, y;
        if (grid_enabled) {
            const auto& gc = grid_opts.color;
            const auto stroke = [&] {
                nvgStrokeColor(vg_, nvgRGBAf(gc.r, gc.g, gc.b, gc.a));
                nvgStrokeWidth(vg_, grid_opts.linewidth);
                nvgStroke(vg_);
            };
            for (const PolarGridLine& g: plan.rings) {
                if (g.value >= plan.map.rmax) continue;   // the outline is drawn below
                plan.ring(g.value, x, y);
                begin_styled_polyline(vg_, x, y, grid_opts.linestyle, viewport);
                stroke();
            }
            for (const PolarGridLine& g: plan.spokes) {
                const double t = g.value * kPolarDeg;
                begin_styled_segment(vg_, plan.cx, plan.cy, plan.px(t, plan.map.rmax),
                                     plan.py(t, plan.map.rmax), grid_opts.linestyle, viewport);
                stroke();
            }
        }
        if (style.spine_linewidth > 0.0f && style.spine_color.a > 0.0f) {
            plan.outline(x, y);
            if (x.size() >= 2) {
                nvgBeginPath(vg_);
                nvgMoveTo(vg_, x[0], y[0]);
                for (std::size_t i = 1; i < x.size(); ++i) nvgLineTo(vg_, x[i], y[i]);
                nvgClosePath(vg_);
                const auto& c = style.spine_color;
                nvgStrokeColor(vg_, nvgRGBAf(c.r, c.g, c.b, c.a));
                nvgStrokeWidth(vg_, style.spine_linewidth);
                nvgStroke(vg_);
            }
        }
        if (font_ == -1) return;
        nvgFontFaceId(vg_, font_for_path(style.font_path));
        const auto draw = [&](const std::vector<PolarGridLine>& v, const TickLook& k) {
            nvgFontSize(vg_, k.label_fontsize);
            const auto& c = k.label_color;
            nvgFillColor(vg_, nvgRGBAf(c.r, c.g, c.b, c.a));
            for (const PolarGridLine& g: v)
                if (!g.label.empty())
                    label(g.lx, g.ly, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE, g.label, style.font_path,
                          k.label_fontsize);
        };
        if (plan.tlabels) draw(plan.spokes, tick_look(style, TickAxis::X));
        if (plan.rlabels) draw(plan.rings, tick_look(style, TickAxis::Y));
    }

    // Four segments (each edge has its own visibility flag): one stroke in
    // the frame color, then one per edge with a color override.
    void NvgRenderer::draw_axes_border(const PlotRect& r, const ResolvedFrame& frame) {
        struct Edge { const Spine& spine; float x0, y0, x1, y1; std::optional<float> width = {}; };
        const Edge all[4] = {
            {frame.edges.bottom, r.x, r.y + r.h, r.x + r.w, r.y + r.h},
            {frame.edges.top, r.x, r.y, r.x + r.w, r.y, frame.top_width},
            {frame.edges.left, r.x, r.y, r.x, r.y + r.h},
            {frame.edges.right, r.x + r.w, r.y, r.x + r.w, r.y + r.h, frame.right_width},
        };
        const auto stroke = [&](const Color& c, float width) {
            nvgStrokeColor(vg_, nvgRGBAf(c.r, c.g, c.b, c.a));
            nvgStrokeWidth(vg_, width);
            nvgStroke(vg_);
        };

        bool any = false;
        nvgBeginPath(vg_);
        for (const Edge& e : all)
            if (e.spine.on && !e.spine.color && !e.width) {
                nvgMoveTo(vg_, e.x0, e.y0);
                nvgLineTo(vg_, e.x1, e.y1);
                any = true;
            }
        if (any) stroke(frame.color, frame.linewidth);
        for (const Edge& e : all)
            if (e.spine.on && (e.spine.color || e.width)) {
                nvgBeginPath(vg_);
                nvgMoveTo(vg_, e.x0, e.y0);
                nvgLineTo(vg_, e.x1, e.y1);
                stroke(e.spine.color.value_or(frame.color), e.width.value_or(frame.linewidth));
            }
    }

    namespace {
        // A Box3DPlan::Poly as one subpath; `close` = pane, open = grid line.
        void path_poly(NVGcontext* vg, const Box3DPlan::Poly& p, bool close) {
            if (p.xy.size() < 4) return;
            nvgMoveTo(vg, p.xy[0], p.xy[1]);
            for (std::size_t i = 2; i + 1 < p.xy.size(); i += 2)
                nvgLineTo(vg, p.xy[i], p.xy[i + 1]);
            if (close) nvgClosePath(vg);
        }

        // A whole group as subpaths of one path (shared color and width).
        void stroke_group(NVGcontext* vg, const std::vector<Box3DPlan::Poly>& polys,
                          Color c, float width, bool close) {
            if (polys.empty() || width <= 0.0f) return;
            nvgBeginPath(vg);
            for (const auto& p: polys) path_poly(vg, p, close);
            nvgStrokeColor(vg, nvgRGBAf(c.r, c.g, c.b, c.a));
            nvgStrokeWidth(vg, width);
            nvgStroke(vg);
        }
    } // namespace

    void NvgRenderer::draw_box3d_panes(const Box3DPlan& plan, const RenderSnapshot3D& snap,
                                       const PlotRect& frame) {
        // Scissor to the frame so panes never spill into a neighbouring subplot.
        nvgSave(vg_);
        nvgScissor(vg_, frame.x, frame.y, frame.w, frame.h);

        if (!plan.panes.empty()) {
            const auto& pc = snap.box_style.pane_color;
            nvgBeginPath(vg_);
            for (const auto& p: plan.panes) path_poly(vg_, p, true);
            nvgFillColor(vg_, nvgRGBAf(pc.r, pc.g, pc.b, pc.a));
            nvgFill(vg_);
            stroke_group(vg_, plan.pane_edges, snap.box_style.pane_edge_color, 1.0f, true);
        }

        stroke_group(vg_, plan.minor_grid, snap.grid_opts.minor_color, snap.grid_opts.linewidth, false);
        stroke_group(vg_, plan.grid, snap.grid_opts.color, snap.grid_opts.linewidth, false);
        nvgRestore(vg_);
    }

    void NvgRenderer::draw_box3d_frame(const CellLayout& cell, const Box3DPlan& plan,
                                      const RenderSnapshot3D& snap) {
        const CellDecorationClip clip(vg_, cell);
        const auto& st = snap.axes_style;

        // Unscissored: labels and titles sit in the frame's margin.
        stroke_group(vg_, plan.axis_lines, st.spine_color, st.spine_linewidth, false);
        for (const bool minor: {true, false})
            for (const TickRun& run: tick_runs(plan, st, minor))
                stroke_group(vg_, run.marks, run.color, run.linewidth, false);

        if (font_ == -1) return;
        for (const auto* group: {&plan.tick_labels, &plan.axis_titles})
            for (const auto& l: *group) {
                if (l.text.empty()) continue;
                nvgFontFaceId(vg_, font_for_path(l.font_path));
                nvgFontSize(vg_, l.fontsize);
                nvgFillColor(vg_, nvgRGBAf(l.color.r, l.color.g, l.color.b, l.color.a));
                label(l.x, l.y, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE, l.text, l.font_path, l.fontsize);
            }
    }

    // The axes title only; the 3D axis titles come from the plan.
    void NvgRenderer::draw_title3d(const CellLayout& cell, const RenderSnapshot3D& snap) {
        if (font_ == -1 || snap.title.empty()) return;
        const CellDecorationClip clip(vg_, cell);
        const auto& style = snap.axes_style;
        const auto& c = style.title_color;
        nvgFontFaceId(vg_, font_for_path(style.font_path));
        nvgFillColor(vg_, nvgRGBAf(c.r, c.g, c.b, c.a));
        nvgFontSize(vg_, style.title_fontsize);
        label(cell.title_x, cell.title_y, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE, snap.title,
              style.font_path, style.title_fontsize);
    }

    void NvgRenderer::draw_indicators(const CellLayout& cell, const PlotRect& canvas) {
        if (cell.indicator_paths.empty()) return;
        nvgSave(vg_);
        for (const auto& path : cell.indicator_paths) {
            const auto& s = path.stroke;
            const float pad = nvg_dash_padding(s.linewidth);
            const PlotRect clip{-pad, -pad, canvas.w + 2 * pad, canvas.h + 2 * pad};
            nvgStrokeColor(vg_, nvgRGBAf(s.color.r, s.color.g, s.color.b, s.color.a));
            nvgStrokeWidth(vg_, s.linewidth);
            begin_styled_polyline(vg_, path.x, path.y, s.linestyle, &clip);
            nvgStroke(vg_);
        }
        nvgRestore(vg_);
    }

    // Heatmap contours with inline labels (in NanoVG because labels are text).
    // Called first in pass 3: above the data, below the furniture.
    void NvgRenderer::draw_contours(const CellLayout& cell, const RenderSnapshot& snap,
                                    ContourCache& cache,
                                    unsigned long long data_generation, int axes_index) {
        bool any = false;
        for (const auto& hp: snap.heatmaps)
            if (object_shown(hp) && !hp.opts.contours.empty()) {
                any = true;
                break;
            }
        if (!any) return;

        const PlotRect& r = cell.frame;
        nvgSave(vg_);
        nvgScissor(vg_, r.x, r.y, r.w, r.h);

        for (std::size_t i = 0; i < snap.heatmaps.size(); ++i) {
            const auto& hp = snap.heatmaps[i];
            if (!object_shown(hp) || hp.opts.contours.empty() || hp.rows <= 0 || hp.cols <= 0) continue;

            const ContourSet& set = cache.get(axes_index, -1, static_cast<int>(i),
                                              data_generation, hp);
            const ContourDraw d = plan_contours(set, cell.tr, hp.opts,
                                                snap.axes_style.font_path);
            stroke_contours(d, hp.opts.contour_color, hp.opts.contour_linewidth,
                            hp.opts.contour_fontsize, snap.axes_style.font_path);
        }

        nvgRestore(vg_);
    }

    // A contour()'s inline labels (its lines are data, drawn in pass 2), each
    // in its line's colour; in pass 3 with the heatmap contours, clipped to
    // the frame.
    void NvgRenderer::draw_contour_labels(const CellLayout& cell, const RenderSnapshot& snap) {
        bool any = false;
        for (const auto& cp: snap.contours) any = any || (object_shown(cp) && cp.opts.labels && !cp.opts.filled);
        if (!any || font_ == -1) return;
        const PlotRect& r = cell.frame;
        nvgSave(vg_);
        nvgScissor(vg_, r.x, r.y, r.w, r.h);
        nvgFontFaceId(vg_, font_for_path(snap.axes_style.font_path));
        nvgTextAlign(vg_, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        for (const ObjectRef& o: draw_order(snap)) {
            if (o.kind != PlotKind::Contour) continue;
            const ContourPlot& cp = snap.contours[o.index];
            if (!object_shown(cp) || !cp.opts.labels || cp.opts.filled || !cp.geom) continue;
            const ContourDraw d = plan_contours(cp.geom->lines, cell.tr, true, cp.opts.fontsize,
                                                snap.axes_style.font_path);
            nvgFontSize(vg_, cp.opts.fontsize);
            for (const auto& lb: d.labels) {
                const std::optional<Color> c = contour_line_color(cp, cp.geom->line_level[lb.line]);
                if (!c) continue;
                nvgFillColor(vg_, nvgRGBAf(c->r, c->g, c->b, c->a));
                nvgSave(vg_);
                nvgTranslate(vg_, lb.x, lb.y);
                nvgRotate(vg_, lb.angle);
                nvgText(vg_, 0.0f, 0.0f, lb.text.c_str(), nullptr);
                nvgRestore(vg_);
            }
        }
        nvgRestore(vg_);
    }

    // Stroke and label one planned contour set (2D and plane contours alike).
    void NvgRenderer::stroke_contours(const ContourDraw& d, const Color& cc,
                                      float linewidth, float fontsize,
                                      const std::string& font_path) {
        if (d.runs.empty()) return;

        // All runs as subpaths of one path: one stroke. MoveTo and LineTo
        // each append three floats, even for points later merged by NanoVG.
        std::size_t points = 0;
        nvgBeginPath(vg_);
        for (const auto& run: d.runs) {
            points += run.px.size();
            nvgMoveTo(vg_, run.px[0], run.py[0]);
            for (std::size_t k = 1; k < run.px.size(); ++k)
                nvgLineTo(vg_, run.px[k], run.py[k]);
        }
        contour_command_bytes_ = std::max(contour_command_bytes_, points * 3 * sizeof(float));
        nvgStrokeColor(vg_, nvgRGBAf(cc.r, cc.g, cc.b, cc.a));
        nvgStrokeWidth(vg_, linewidth);
        nvgStroke(vg_);

        if (d.labels.empty()) return;
        nvgFontFaceId(vg_, font_for_path(font_path));
        nvgFontSize(vg_, fontsize);
        nvgFillColor(vg_, nvgRGBAf(cc.r, cc.g, cc.b, cc.a));
        nvgTextAlign(vg_, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE);
        for (const auto& lb: d.labels) {
            nvgSave(vg_);
            nvgTranslate(vg_, lb.x, lb.y);
            nvgRotate(vg_, lb.angle);
            nvgText(vg_, 0.0f, 0.0f, lb.text.c_str(), nullptr);
            nvgRestore(vg_);
        }
    }

    // Plane contours, drawn in pass 3 as annotation (fixed size, not occluded),
    // clipped to the cell frame. Already in pixels.
    void NvgRenderer::draw_contours3d(const CellLayout& cell, const RenderSnapshot3D& snap,
                                      ContourCache& cache,
                                      unsigned long long data_generation, int axes_index) {
        if (!cell.box3d) return;
        const std::vector<PlaneContourDraw> plans =
                plan_plane_contours(cell.box3d->proj, snap.planes, snap.axes_style.font_path,
                                    &cache, data_generation, axes_index);
        if (plans.empty()) return;

        const PlotRect& r = cell.frame;
        nvgSave(vg_);
        nvgScissor(vg_, r.x, r.y, r.w, r.h);
        for (const auto& p: plans)
            stroke_contours(p.draw, p.color, p.linewidth, p.fontsize,
                            snap.axes_style.font_path);
        nvgRestore(vg_);
    }

    void NvgRenderer::draw_ticks(const CellLayout& cell, const AxesStyle& style,
                                 bool grid_enabled, const GridOptions& grid_opts, const PlotRect* viewport) {
        const PlotRect& r = cell.frame;
        const auto xgrid = [&](float px) {
            begin_styled_segment(vg_, px, r.y, px, r.y + r.h, grid_opts.linestyle, viewport);
        };
        const auto ygrid = [&](float py) {
            begin_styled_segment(vg_, r.x, py, r.x + r.w, py, grid_opts.linestyle, viewport);
        };
        const auto& xticks = cell.xticks;
        const auto& yticks = cell.yticks;

        // Each axis in its own look (tick_look()); the grid lines between
        // marks restore the stroke after themselves.
        const TickLook xk = tick_look(style, TickAxis::X);
        const TickLook yk = tick_look(style, TickAxis::Y);
        const auto mark_stroke = [&](const TickLook& k) {
            nvgStrokeColor(vg_, nvgRGBAf(k.color.r, k.color.g, k.color.b, k.color.a));
            nvgStrokeWidth(vg_, k.linewidth);
        };
        const auto label_fill = [&](const TickLook& k) {
            if (font_ == -1) return;
            nvgFontSize(vg_, k.label_fontsize);
            const auto& c = k.label_color;
            nvgFillColor(vg_, nvgRGBAf(c.r, c.g, c.b, c.a));
        };
        if (font_ != -1) nvgFontFaceId(vg_, font_for_path(style.font_path));

        // Minor ticks first, so their grid lines go under the major ones.
        if (!cell.xminor.empty() || !cell.yminor.empty()) {
            const auto& mc = grid_opts.minor_color;
            for (const double v: cell.xminor) {
                const float px = cell.tr.to_px(v);
                if (px < r.x || px > r.x + r.w) continue;
                if (grid_enabled && cell.xgrid && grid_opts.minor) {
                    xgrid(px);
                    nvgStrokeColor(vg_, nvgRGBAf(mc.r, mc.g, mc.b, mc.a));
                    nvgStrokeWidth(vg_, grid_opts.linewidth);
                    nvgStroke(vg_);
                }
                if (style.show_xticks) {
                    nvgBeginPath(vg_);
                    nvgMoveTo(vg_, px, cell.xaxis_y);
                    nvgLineTo(vg_, px, cell.xaxis_y + cell.xtick_dir * xk.minor_length);
                    mark_stroke(xk);
                    nvgStroke(vg_);
                }
            }
            for (const double v: cell.yminor) {
                const float py = cell.tr.to_py(v);
                if (py < r.y || py > r.y + r.h) continue;
                if (grid_enabled && cell.ygrid && grid_opts.minor) {
                    ygrid(py);
                    nvgStrokeColor(vg_, nvgRGBAf(mc.r, mc.g, mc.b, mc.a));
                    nvgStrokeWidth(vg_, grid_opts.linewidth);
                    nvgStroke(vg_);
                }
                if (style.show_yticks) {
                    nvgBeginPath(vg_);
                    nvgMoveTo(vg_, cell.yaxis_x + cell.ytick_dir * yk.minor_length, py);
                    nvgLineTo(vg_, cell.yaxis_x, py);
                    mark_stroke(yk);
                    nvgStroke(vg_);
                }
            }
        }

        // X ticks — along the axis line, wherever the layout put it
        const float xa = cell.xaxis_y;
        mark_stroke(xk);
        label_fill(xk);
        for (const auto& t: xticks) {
            const float px = cell.tr.to_px(t.value);
            if (px < r.x || px > r.x + r.w) continue;

            // Tick mark (a hidden axis keeps its grid line below)
            if (style.show_xticks) {
                nvgBeginPath(vg_);
                nvgMoveTo(vg_, px, xa);
                nvgLineTo(vg_, px, xa + cell.xtick_dir * xk.length);
                nvgStroke(vg_);
            }

            // Grid line, dashed via begin_styled_segment().
            if (grid_enabled && cell.xgrid) {
                xgrid(px);
                const auto& gc = grid_opts.color;
                nvgStrokeColor(vg_, nvgRGBAf(gc.r, gc.g, gc.b, gc.a));
                nvgStrokeWidth(vg_, grid_opts.linewidth);
                nvgStroke(vg_);
                mark_stroke(xk);
            }

            // Label
            if (font_ != -1 && style.show_xticks && cell.xlabels && !cell.xblocks) {
                label(px, cell.xlabel_top, NVG_ALIGN_CENTER | NVG_ALIGN_TOP, t.label,
                      style.font_path, xk.label_fontsize);
            }
        }

        // Y ticks — along the axis line, wherever the layout put it
        const float ya = cell.yaxis_x;
        mark_stroke(yk);
        label_fill(yk);
        for (const auto& t: yticks) {
            const float py = cell.tr.to_py(t.value);
            if (!cell.ytick_in_frame(py)) continue;

            // Tick mark
            if (style.show_yticks) {
                nvgBeginPath(vg_);
                nvgMoveTo(vg_, ya + cell.ytick_dir * yk.length, py);
                nvgLineTo(vg_, ya, py);
                nvgStroke(vg_);
            }

            // Grid line
            if (grid_enabled && cell.ygrid) {
                ygrid(py);
                const auto& gc = grid_opts.color;
                nvgStrokeColor(vg_, nvgRGBAf(gc.r, gc.g, gc.b, gc.a));
                nvgStrokeWidth(vg_, grid_opts.linewidth);
                nvgStroke(vg_);
                mark_stroke(yk);
            }

            // Label
            if (font_ != -1 && style.show_yticks && cell.ylabels && !cell.yblocks) {
                const int halign = cell.ylabel_align == HAlign::Left ? NVG_ALIGN_LEFT : NVG_ALIGN_RIGHT;
                label(cell.ylabel_x, py, halign | NVG_ALIGN_MIDDLE, t.label, style.font_path,
                      yk.label_fontsize);
            }
        }

        if (cell.xblocks) draw_texts(*cell.xblocks, r);
        if (cell.yblocks) draw_texts(*cell.yblocks, r);

        // An interior axis line gets its own stroke, over the grid lines.
        const bool xi = cell.xaxis_interior && cell.xaxis_on, yi = cell.yaxis_interior && cell.yaxis_on;
        if (xi || yi) {
            nvgBeginPath(vg_);
            if (xi) {
                nvgMoveTo(vg_, r.x, xa);
                nvgLineTo(vg_, r.x + r.w, xa);
            }
            if (yi) {
                nvgMoveTo(vg_, ya, r.y);
                nvgLineTo(vg_, ya, r.y + r.h);
            }
            const auto& sc = style.spine_color;
            nvgStrokeColor(vg_, nvgRGBAf(sc.r, sc.g, sc.b, sc.a));
            nvgStrokeWidth(vg_, style.spine_linewidth);
            nvgStroke(vg_);
        }
    }

    // Anchors come from the layout, sized from each title's font metrics.
    void NvgRenderer::draw_titles(const CellLayout& cell, const RenderSnapshot& snap) {
        const CellDecorationClip clip(vg_, cell);
        if (font_ == -1) return;

        nvgFontFaceId(vg_, font_for_path(snap.axes_style.font_path));
        constexpr int kCentred = NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE;

        const auto& style = snap.axes_style;
        const std::string& fp = style.font_path;

        if (!snap.title.empty()) {
            const auto& c = style.title_color;
            nvgFillColor(vg_, nvgRGBAf(c.r, c.g, c.b, c.a));
            nvgFontSize(vg_, style.title_fontsize);
            label(cell.title_x, cell.title_y, kCentred, snap.title, fp, style.title_fontsize);
        }

        if (snap.axis_on && snap.xaxis_on && !snap.xtitle.empty()) {
            const auto& c = style.xtitle_color;
            nvgFillColor(vg_, nvgRGBAf(c.r, c.g, c.b, c.a));
            nvgFontSize(vg_, style.xtitle_fontsize);
            label(cell.xtitle_x, cell.xtitle_y, kCentred, snap.xtitle, fp, style.xtitle_fontsize);
        }

        if (snap.axis_on && snap.yaxis_on && !snap.ytitle.empty()) {
            const auto& c = style.ytitle_color;
            nvgFillColor(vg_, nvgRGBAf(c.r, c.g, c.b, c.a));
            nvgFontSize(vg_, style.ytitle_fontsize);
            nvgSave(vg_);
            nvgTranslate(vg_, cell.ytitle_x, cell.ytitle_y);
            nvgRotate(vg_, -NVG_PI / 2.0f);
            label(0, 0, kCentred, snap.ytitle, fp, style.ytitle_fontsize);
            nvgRestore(vg_);
        }
    }

    void NvgRenderer::draw_texts(const std::vector<TextDraw>& texts, const PlotRect& frame,
                                 const PlotRect* viewport) {
        auto rgba = [](const Color& c) { return nvgRGBAf(c.r, c.g, c.b, c.a); };
        for (const TextDraw& t: texts) {
            nvgSave(vg_);
            if (t.clip) nvgScissor(vg_, frame.x, frame.y, frame.w, frame.h);

            // The arrow first, so the box covers its start.
            if (t.shaft.size() >= 4 && t.linewidth > 0.0f) {
                nvgStrokeColor(vg_, rgba(t.arrow_color));
                nvgStrokeWidth(vg_, t.linewidth);
                const float pad = nvg_dash_padding(t.linewidth);
                const PlotRect clip = viewport ? PlotRect{viewport->x - pad, viewport->y - pad,
                                                          viewport->w + 2 * pad, viewport->h + 2 * pad}
                                               : PlotRect{};
                for (std::size_t i = 0; i + 3 < t.shaft.size(); i += 2) {
                    begin_styled_segment(vg_, t.shaft[i], t.shaft[i + 1], t.shaft[i + 2], t.shaft[i + 3],
                                         t.linestyle, viewport ? &clip : nullptr);
                    nvgStroke(vg_);
                }
            }
            for (const TextDraw::Head& h: t.heads) {
                nvgBeginPath(vg_);
                nvgMoveTo(vg_, h.xy[0], h.xy[1]);
                nvgLineTo(vg_, h.xy[2], h.xy[3]);
                if (h.kind == ArrowHead::Bar) {
                    nvgStrokeColor(vg_, rgba(t.arrow_color));
                    nvgStrokeWidth(vg_, std::max(t.linewidth, 1.0f));
                    nvgStroke(vg_);
                    continue;
                }
                nvgLineTo(vg_, h.xy[4], h.xy[5]);
                if (h.kind == ArrowHead::Filled) {
                    nvgClosePath(vg_);
                    nvgFillColor(vg_, rgba(t.arrow_color));
                    nvgFill(vg_);
                } else {
                    nvgStrokeColor(vg_, rgba(t.arrow_color));
                    nvgStrokeWidth(vg_, std::max(t.linewidth, 1.0f));
                    nvgStroke(vg_);
                }
            }

            nvgTranslate(vg_, t.ax, t.ay);
            if (t.angle != 0.0f) nvgRotate(vg_, t.angle);
            if (t.has_box) {
                nvgBeginPath(vg_);
                nvgRect(vg_, t.box.x, t.box.y, t.box.w, t.box.h);
                if (t.fill.a > 0.0f) {
                    nvgFillColor(vg_, rgba(t.fill));
                    nvgFill(vg_);
                }
                if (t.edge_width > 0.0f) {
                    nvgStrokeColor(vg_, rgba(t.edge));
                    nvgStrokeWidth(vg_, t.edge_width);
                    nvgStroke(vg_);
                }
            }
            if (font_ != -1 && !t.lines.empty()) {
                const MathTextScope math(t.math, mathtext_font());
                nvgFontFaceId(vg_, font_for_path(t.font_path));
                nvgFontSize(vg_, t.fontsize);
                nvgFillColor(vg_, rgba(t.color));
                const int h = t.ha == HAlign::Left ? NVG_ALIGN_LEFT
                            : t.ha == HAlign::Right ? NVG_ALIGN_RIGHT : NVG_ALIGN_CENTER;
                for (const TextDraw::Line& l: t.lines)
                    if (!l.text.empty())
                        label(l.x, l.y, h | NVG_ALIGN_BASELINE, l.text, t.font_path, t.fontsize);
            }
            nvgRestore(vg_);
        }
    }

    // Entries, box size and constants come from figure_layout.h.
    void NvgRenderer::draw_legend(const CellLayout& cell, const LegendOptions& opts) {
        if (font_ == -1 || cell.legend_entries.empty()) return;
        const CellDecorationClip clip(vg_, cell);

        const PlotRect& box = cell.legend;
        const auto& entries = cell.legend_entries;
        const float fsz = opts.fontsize;

        if (opts.frameon) {
            const auto& fc = opts.frame_color;
            const auto& bc = opts.border_color;
            nvgBeginPath(vg_);
            nvgRoundedRect(vg_, box.x, box.y, box.w, box.h, 3.0f);
            nvgFillColor(vg_, nvgRGBAf(fc.r, fc.g, fc.b, fc.a));
            nvgFill(vg_);
            nvgStrokeColor(vg_, nvgRGBAf(bc.r, bc.g, bc.b, bc.a));
            nvgStrokeWidth(vg_, opts.border_linewidth);
            nvgStroke(vg_);
        }

        const int legend_font = font_for_path(opts.font_path);
        nvgFontFaceId(vg_, legend_font);
        if (!opts.title.empty()) {
            const auto color = opts.title_color.value_or(opts.text_color);
            const float size = opts.title_fontsize.value_or(fsz);
            nvgFillColor(vg_, nvgRGBAf(color.r, color.g, color.b, color.a));
            nvgFontSize(vg_, size);
            label(cell.legend_title_x, cell.legend_title_y, NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE,
                  opts.title, opts.font_path, size);
        }
        nvgFontSize(vg_, fsz);

        for (std::size_t i = 0; i < entries.size() && i < cell.legend_slots.size(); ++i) {
            const auto& e = entries[i];
            const float cy = cell.legend_slots[i].cy;
            const float sx0 = cell.legend_slots[i].x, sx1 = sx0 + kLegendSwatchW;

            nvgStrokeColor(vg_, nvgRGBAf(e.color.r, e.color.g, e.color.b, e.color.a));
            nvgFillColor(vg_, nvgRGBAf(e.color.r, e.color.g, e.color.b, e.color.a));

            switch (e.kind) {
                case LegendKind::Line:
                    if (e.swept) {
                        // Colormap along the swatch in 16 short steps (a NanoVG
                        // two-color gradient would leave the colormap).
                        constexpr int kSteps = 16;
                        const uint8_t* lut = colormaps::get(e.cmap);
                        for (int k = 0; k < kSteps; ++k) {
                            const float f0 = static_cast<float>(k) / kSteps;
                            const float f1 = static_cast<float>(k + 1) / kSteps;
                            const int idx = static_cast<int>(
                                ((f0 + f1) * 0.5f) * 255.0f);
                            const uint8_t* c = lut + idx * 4;
                            nvgBeginPath(vg_);
                            nvgMoveTo(vg_, sx0 + (sx1 - sx0) * f0, cy);
                            // Half a pixel of overlap, so steps leave no seam.
                            nvgLineTo(vg_, sx0 + (sx1 - sx0) * f1 + 0.5f, cy);
                            nvgStrokeColor(vg_, nvgRGBAf(c[0] / 255.0f, c[1] / 255.0f,
                                                         c[2] / 255.0f, e.color.a));
                            nvgStrokeWidth(vg_, e.linewidth);
                            nvgStroke(vg_);
                        }
                        break;
                    }
                    begin_styled_segment(vg_, sx0, cy, sx1, cy, e.style);
                    nvgStrokeWidth(vg_, e.linewidth);
                    nvgStroke(vg_);
                    if (!e.line_marker) break;
                    [[fallthrough]];   // the line's marker over its stroke
                case LegendKind::Marker: {
                    // The series' marker shape at a fixed swatch radius (not its
                    // `size`), as matplotlib does.
                    const MarkerShape ms =
                            marker_shape(e.marker, (sx0 + sx1) * 0.5f, cy, 4.5f);
                    // Alpha 0 means no edge (every kind but scatter_z).
                    const bool edged = e.edge.a > 0.0f;
                    auto outline = [&] {
                        if (!edged) return;
                        nvgStrokeColor(vg_, nvgRGBAf(e.edge.r, e.edge.g, e.edge.b, e.edge.a));
                        nvgStrokeWidth(vg_, 1.0f);
                        nvgStroke(vg_);
                    };
                    switch (ms.form) {
                        case MarkerShape::Form::Disc:
                            nvgBeginPath(vg_);
                            nvgCircle(vg_, ms.cx, ms.cy, ms.radius);
                            nvgFill(vg_);
                            outline();
                            break;
                        case MarkerShape::Form::Rect:
                            nvgBeginPath(vg_);
                            nvgRect(vg_, ms.cx - ms.radius, ms.cy - ms.radius,
                                    ms.radius * 2.0f, ms.radius * 2.0f);
                            nvgFill(vg_);
                            outline();
                            break;
                        case MarkerShape::Form::Polygon:
                            nvgBeginPath(vg_);
                            nvgMoveTo(vg_, ms.pts[0][0], ms.pts[0][1]);
                            for (int k = 1; k < ms.count; ++k)
                                nvgLineTo(vg_, ms.pts[k][0], ms.pts[k][1]);
                            nvgClosePath(vg_);
                            nvgFill(vg_);
                            outline();
                            break;
                        case MarkerShape::Form::None:
                        default: break;
                    }
                    break;
                }
                case LegendKind::Bar:
                    nvgBeginPath(vg_);
                    nvgRect(vg_, sx0, cy - 5.0f, kLegendSwatchW, 10.0f);
                    nvgFill(vg_);
                    // A fill's outline (alpha 0 = none), 1 px as a marker key's.
                    if (e.edge.a > 0.0f) {
                        nvgStrokeColor(vg_, nvgRGBAf(e.edge.r, e.edge.g, e.edge.b, e.edge.a));
                        nvgStrokeWidth(vg_, 1.0f);
                        nvgStroke(vg_);
                    }
                    break;
                case LegendKind::Arrow: {
                    // A quiver's key (legend_arrow_outline(), as the SVG's).
                    float pts[14];
                    const int n = legend_arrow_outline(sx0, sx1, cy, pts);
                    if (n == 0) break;
                    nvgBeginPath(vg_);
                    nvgMoveTo(vg_, pts[0], pts[1]);
                    for (int k = 1; k < n; ++k) nvgLineTo(vg_, pts[2 * k], pts[2 * k + 1]);
                    nvgClosePath(vg_);
                    nvgFill(vg_);
                    if (e.edge.a > 0.0f) {
                        nvgStrokeColor(vg_, nvgRGBAf(e.edge.r, e.edge.g, e.edge.b, e.edge.a));
                        nvgStrokeWidth(vg_, 1.0f);
                        nvgStroke(vg_);
                    }
                    break;
                }
            }

            const auto& tc = opts.text_color;
            nvgFillColor(vg_, nvgRGBAf(tc.r, tc.g, tc.b, tc.a));
            nvgFontFaceId(vg_, legend_font);
            nvgFontSize(vg_, fsz);
            label(sx1 + kLegendGap, cy, NVG_ALIGN_LEFT | NVG_ALIGN_MIDDLE, e.name, opts.font_path, fsz);
        }
    }

    void NvgRenderer::draw_colorbar(const CellLayout& cell, const ColorbarBox& box, const ColorbarOptions& opts) {
        const CellDecorationClip clip(vg_, cell);
        if (box.stepped()) {
            draw_stepped_colorbar(box, opts);
            return;
        }
        const PlotRect& r = box.rect;
        const Colormap cmap = box.cmap;
        const float vmin = box.vmin, vmax = box.vmax;

        // NanoVG executes draws at nvgEndFrame(), so a gradient image deleted after
        // nvgFill() would render black; cache it per colormap for the renderer's
        // lifetime. Keyed by orientation too (nvgImagePattern rotates about the
        // corner, not the centre).
        const auto key = std::make_pair(cmap, box.horizontal);
        auto it = colorbar_images_.find(key);
        int image;
        if (it != colorbar_images_.end()) {
            image = it->second;
        } else {
            const uint8_t* lut = colormaps::get(cmap); // 256 RGBA entries, index0=vmin..index255=vmax
            uint8_t img[256 * 4];
            if (box.horizontal) {
                // 256x1: column 0 (left) = vmin.
                std::memcpy(img, lut, sizeof img);
                image = nvgCreateImageRGBA(vg_, 256, 1, NVG_IMAGE_NEAREST, img);
            } else {
                // 1x256: row 0 (top) = vmax, row 255 (bottom) = vmin.
                for (int i = 0; i < 256; ++i)
                    std::memcpy(&img[static_cast<std::size_t>(i) * 4], &lut[(255 - i) * 4], 4);
                image = nvgCreateImageRGBA(vg_, 1, 256, NVG_IMAGE_NEAREST, img);
            }
            colorbar_images_.emplace(key, image);
        }

        NVGpaint paint = nvgImagePattern(vg_, r.x, r.y, r.w, r.h, 0.0f, image, 1.0f);

        nvgBeginPath(vg_);
        nvgRect(vg_, r.x, r.y, r.w, r.h);
        nvgFillPaint(vg_, paint);
        nvgFill(vg_);

        const auto& bc = opts.border_color;
        nvgBeginPath(vg_);
        nvgRect(vg_, r.x, r.y, r.w, r.h);
        nvgStrokeColor(vg_, nvgRGBAf(bc.r, bc.g, bc.b, bc.a));
        nvgStrokeWidth(vg_, opts.border_linewidth);
        nvgStroke(vg_);

        if (font_ != -1) {
            const auto& tc = opts.text_color;
            nvgFontFaceId(vg_, font_for_path(opts.font_path));
            nvgFontSize(vg_, opts.fontsize);
            nvgFillColor(vg_, nvgRGBAf(tc.r, tc.g, tc.b, tc.a));
            const int halign = box.num_align == HAlign::Left
                                   ? NVG_ALIGN_LEFT
                                   : box.num_align == HAlign::Right
                                         ? NVG_ALIGN_RIGHT
                                         : NVG_ALIGN_CENTER;
            nvgTextAlign(vg_, halign | NVG_ALIGN_MIDDLE);
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%.3g", static_cast<double>(vmax));
            nvgText(vg_, box.vmax_x, box.vmax_y, buf, nullptr);
            std::snprintf(buf, sizeof(buf), "%.3g", static_cast<double>(vmin));
            nvgText(vg_, box.vmin_x, box.vmin_y, buf, nullptr);

            // The bar's name: rotated beside a vertical bar (as the axis titles),
            // level beyond a horizontal one.
            if (!box.name.empty()) {
                constexpr int kCentred = NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE;
                if (box.horizontal) {
                    label(box.name_x, box.name_y, kCentred, box.name, opts.font_path, opts.fontsize);
                } else {
                    nvgSave(vg_);
                    nvgTranslate(vg_, box.name_x, box.name_y);
                    nvgRotate(vg_, -NVG_PI / 2.0f);
                    label(0, 0, kCentred, box.name, opts.font_path, opts.fontsize);
                    nvgRestore(vg_);
                }
            }
        }
    }

    // A boundary norm's bar: a flat block per band, its colour the entry the
    // data's cells take, then the border, the boundary labels and the name.
    void NvgRenderer::draw_stepped_colorbar(const ColorbarBox& box, const ColorbarOptions& opts) {
        const PlotRect& r = box.rect;
        const std::uint8_t* lut = colormaps::get(box.cmap);
        const std::size_t n = box.band_t.size();
        for (std::size_t i = 0; i < n; ++i) {
            const std::uint8_t* c = &lut[colormaps::index(box.band_t[i], box.cmap.is_cyclic()) * 4];
            const float f0 = static_cast<float>(i) / static_cast<float>(n);
            const float f1 = static_cast<float>(i + 1) / static_cast<float>(n);
            nvgBeginPath(vg_);
            if (box.horizontal) nvgRect(vg_, r.x + f0 * r.w, r.y, (f1 - f0) * r.w, r.h);
            else nvgRect(vg_, r.x, r.y + r.h - f1 * r.h, r.w, (f1 - f0) * r.h);
            nvgFillColor(vg_, nvgRGBA(c[0], c[1], c[2], 255));
            nvgFill(vg_);
        }

        const auto& bc = opts.border_color;
        nvgBeginPath(vg_);
        nvgRect(vg_, r.x, r.y, r.w, r.h);
        nvgStrokeColor(vg_, nvgRGBAf(bc.r, bc.g, bc.b, bc.a));
        nvgStrokeWidth(vg_, opts.border_linewidth);
        nvgStroke(vg_);

        if (font_ == -1) return;
        const auto& tc = opts.text_color;
        nvgFontFaceId(vg_, font_for_path(opts.font_path));
        nvgFontSize(vg_, opts.fontsize);
        nvgFillColor(vg_, nvgRGBAf(tc.r, tc.g, tc.b, tc.a));
        const int halign = box.num_align == HAlign::Left
                               ? NVG_ALIGN_LEFT
                               : box.num_align == HAlign::Right
                                     ? NVG_ALIGN_RIGHT
                                     : NVG_ALIGN_CENTER;
        nvgTextAlign(vg_, halign | NVG_ALIGN_MIDDLE);
        for (const ColorbarBox::Label& l: box.labels) nvgText(vg_, l.x, l.y, l.text.c_str(), nullptr);

        if (!box.name.empty()) {
            constexpr int kCentred = NVG_ALIGN_CENTER | NVG_ALIGN_MIDDLE;
            if (box.horizontal) {
                label(box.name_x, box.name_y, kCentred, box.name, opts.font_path, opts.fontsize);
            } else {
                nvgSave(vg_);
                nvgTranslate(vg_, box.name_x, box.name_y);
                nvgRotate(vg_, -NVG_PI / 2.0f);
                label(0, 0, kCentred, box.name, opts.font_path, opts.fontsize);
                nvgRestore(vg_);
            }
        }
    }

    void NvgRenderer::draw_suptitle(int fig_w, float top_offset,
                                    const std::string& text, const SuptitleOptions& opts) {
        if (text.empty() || font_ == -1) return;
        const auto& c = opts.color;
        nvgFontFaceId(vg_, font_for_path(opts.font_path));
        nvgFontSize(vg_, opts.fontsize);
        nvgFillColor(vg_, nvgRGBAf(c.r, c.g, c.b, c.a));

        int halign = NVG_ALIGN_CENTER;
        if (opts.align == HAlign::Left) halign = NVG_ALIGN_LEFT;
        else if (opts.align == HAlign::Right) halign = NVG_ALIGN_RIGHT;
        label(suptitle_anchor_x(static_cast<float>(fig_w), opts), suptitle_center_y(top_offset, opts),
              halign | NVG_ALIGN_MIDDLE, text, opts.font_path, opts.fontsize);
    }

    namespace {
        std::vector<std::string> split_lines(const std::string& text) {
            std::vector<std::string> lines;
            std::size_t start = 0;
            while (true) {
                const std::size_t nl = text.find('\n', start);
                if (nl == std::string::npos) {
                    lines.push_back(text.substr(start));
                    break;
                }
                lines.push_back(text.substr(start, nl - start));
                start = nl + 1;
            }
            return lines;
        }

        constexpr float kHintPad = 6.0f;
        constexpr float kHintFontSize = 12.0f;
        constexpr float kHintOffset = 12.0f; // offset from the anchor point
    } // namespace

    void NvgRenderer::draw_hint(int fig_w, int fig_h, float anchor_x, float anchor_y,
                                const std::string& text) {
        if (text.empty() || font_ == -1) return;

        const auto lines = split_lines(text);
        nvgFontFaceId(vg_, font_);
        nvgFontSize(vg_, kHintFontSize);

        float max_line_w = 0.0f;
        float line_h = kHintFontSize; {
            float asc, desc, lh;
            nvgTextMetrics(vg_, &asc, &desc, &lh);
            line_h = lh;
        }
        for (const auto& line: lines) {
            float bounds[4];
            nvgTextBounds(vg_, 0, 0, line.c_str(), nullptr, bounds);
            max_line_w = std::max(max_line_w, bounds[2] - bounds[0]);
        }

        BoxSize box{
            kHintPad * 2.0f + max_line_w,
            kHintPad * 2.0f + line_h * static_cast<float>(lines.size())
        };

        float bx = anchor_x + kHintOffset;
        float by = anchor_y + kHintOffset;
        bx = std::clamp(bx, 0.0f, std::max(0.0f, static_cast<float>(fig_w) - box.w));
        by = std::clamp(by, 0.0f, std::max(0.0f, static_cast<float>(fig_h) - box.h));

        nvgBeginPath(vg_);
        nvgRoundedRect(vg_, bx, by, box.w, box.h, 3.0f);
        nvgFillColor(vg_, nvgRGBAf(0.05f, 0.05f, 0.05f, 0.85f));
        nvgFill(vg_);
        nvgStrokeColor(vg_, nvgRGBAf(1.0f, 1.0f, 1.0f, 0.3f));
        nvgStrokeWidth(vg_, 1.0f);
        nvgStroke(vg_);

        nvgFontFaceId(vg_, font_);
        nvgFontSize(vg_, kHintFontSize);
        nvgFillColor(vg_, nvgRGBAf(1.0f, 1.0f, 1.0f, 0.95f));
        nvgTextAlign(vg_, NVG_ALIGN_LEFT | NVG_ALIGN_TOP);
        for (std::size_t i = 0; i < lines.size(); ++i) {
            nvgText(vg_, bx + kHintPad, by + kHintPad + line_h * static_cast<float>(i),
                    lines[i].c_str(), nullptr);
        }
    }
} // namespace sextant
