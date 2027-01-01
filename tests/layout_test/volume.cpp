// Volumes against a CPU ray marcher that shares no marching, scale or norm code with src/:
// it takes only the pixel's ray (Projector3D) and the colormap table from there.
#include <glad/glad.h>
#include "layout_test.h"
#include "colormaps.h"
#include "figure_impl.h"
#include "hint.h"
#include "event_channel.h"
#include "render_frame.h"
#include "renderer/fbo_readback.h"
#include "renderer/nvg_renderer.h"
#include "renderer/volume.h"
#include "widgets/volume_curve.h"
#include "window_broker.h"

#include <array>
#include <cfloat>
#include <numeric>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <functional>
#include <thread>
#include <random>

namespace lt {
    namespace {
        using namespace sextant;
        using Triple = std::array<double, 3>;
        constexpr int W = 320, H = 280;
        const double kNaN = std::numeric_limits<double>::quiet_NaN();

        struct Axis {
            double lo = -1, hi = 1;
            Scale scale = Scale::Linear;
            ScaleOptions opts{};

            double fwd(double v) const {
                if (scale == Scale::Linear) return v;
                const double b = std::log(opts.base);
                if (scale == Scale::Log) return std::log(v) / b;
                const double adj = opts.linscale / (1 - 1 / opts.base), a = std::abs(v);
                if (a <= opts.linthresh) return v * adj;
                return std::copysign(opts.linthresh * (adj + std::log(a / opts.linthresh) / b), v);
            }
            double inv(double s) const {
                if (scale == Scale::Linear) return s;
                if (scale == Scale::Log) return std::pow(opts.base, s);
                const double adj = opts.linscale / (1 - 1 / opts.base), a = std::abs(s);
                if (a <= opts.linthresh * adj) return s / adj;
                return std::copysign(opts.linthresh * std::pow(opts.base, a / opts.linthresh - adj), s);
            }
            double data(double box, double side) const {
                return inv(fwd(lo) + (box / side + 0.5) * (fwd(hi) - fwd(lo)));
            }
            double drawn(const std::vector<double>& v, double side) const {
                std::vector<double> s;
                for (double a : v) if (scale != Scale::Log || a > 0) s.push_back(fwd(a));
                return std::abs((s.back() - s.front()) / (fwd(hi) - fwd(lo)) * side);
            }
        };

        struct Medium {
            VolumeData field;
            VolumeOptions opts;
        };

        struct Scene {
            VolumeData field;
            VolumeOptions opts;
            std::array<Axis, 3> axes{};
            Camera3D camera{};
            Triple side{1, 1, 1};
            float wall = 0; // red surface at x = 0
            float plane = 0; // black heatmap
            double plane_x = 0.4;
            int steps = 700;
            std::vector<Medium> extra{};
        };

        // The field at a data point; NaN outside it or in a cell touching a NaN.
        double sample(const VolumeData& f, const Triple& p) {
            const std::vector<double>* axes[3] = {&f.x, &f.y, &f.z};
            std::size_t c[3];
            double w[3];
            for (int a = 0; a < 3; ++a) {
                const auto& v = *axes[a];
                std::size_t i = 0;
                while (i + 1 < v.size() && (p[a] - v[i]) * (p[a] - v[i + 1]) > 0) ++i;
                if (i + 1 >= v.size()) return kNaN;
                c[a] = i;
                w[a] = (p[a] - v[i]) / (v[i + 1] - v[i]);
            }
            double sum = 0;
            for (std::size_t m = 0; m < 8; ++m) {
                const std::size_t b[3] = {m & 1, m >> 1 & 1, m >> 2 & 1};
                double k = 1;
                for (int a = 0; a < 3; ++a) k *= b[a] ? w[a] : 1 - w[a];
                sum += k * f.values[((c[0] + b[0]) * f.y.size() + c[1] + b[1]) * f.z.size() + c[2] + b[2]];
            }
            return sum;
        }

        struct Range { double lo = 0, hi = 0; };
        Range color_range(const auto& s) {
            if (s.opts.vmin != s.opts.vmax) return {s.opts.vmin, s.opts.vmax};
            Range r{1e300, -1e300};
            for (double v : s.field.values) {
                if (!std::isfinite(v) || (s.opts.norm.kind == ColorNorm::Kind::Log && v <= 0)) continue;
                r = {std::min(r.lo, v), std::max(r.hi, v)};
            }
            return r;
        }

        // Where v is along the colorbar, and its place on the colormap; NaN: no color.
        std::pair<double, double> on_bar(const ColorNorm& n, Range r, double v) {
            switch (n.kind) {
                case ColorNorm::Kind::Linear: break;
                case ColorNorm::Kind::Log: {
                    const double t = v > 0 ? std::log(v / r.lo) / std::log(r.hi / r.lo) : kNaN;
                    return {t, t};
                }
                case ColorNorm::Kind::TwoSlope: {
                    const double t = v < n.center ? 0.5 * (v - r.lo) / (n.center - r.lo)
                                                  : 1 - 0.5 * (r.hi - v) / (r.hi - n.center);
                    return {t, t};
                }
                case ColorNorm::Kind::Boundaries: {
                    const auto& b = n.bounds;
                    std::size_t i = 0;
                    while (i + 2 < b.size() && v >= b[i + 1]) ++i;
                    const double q = static_cast<double>(i) + (v - b[i]) / (b[i + 1] - b[i]);
                    const bool out = v < b.front() || v > b.back();
                    return {q, out ? kNaN : static_cast<double>(i) / static_cast<double>(b.size() - 2)};
                }
            }
            const double t = r.hi != r.lo ? (v - r.lo) / (r.hi - r.lo) : 0;
            return {t, t};
        }

        using Curve = std::vector<std::array<double, 2>>;

        double opacity(const Curve& c, double q) {
            if (c.empty()) return 0.3 * std::clamp(q, 0.0, 1.0);
            if (c.size() == 1 || q <= c.front()[0]) return c.front()[1];
            for (std::size_t i = 1; i < c.size(); ++i)
                if (q <= c[i][0])
                    return c[i - 1][1] + (c[i][1] - c[i - 1][1]) * (q - c[i - 1][0]) / (c[i][0] - c[i - 1][0]);
            return c.back()[1];
        }

        struct Field {
            const VolumeData& data;
            const VolumeOptions& opts;
            Range range;
            double depth;
            const std::uint8_t* map;
            Curve curve;
        };

        // Range, drawn extent and curve are shared by every ray in the picture.
        std::vector<Field> prepare_fields(const Scene& s) {
            std::vector<Field> fields;
            const auto add = [&](const auto& m) {
                const std::vector<double>* grid[3] = {&m.field.x, &m.field.y, &m.field.z};
                double longest = 0;
                for (std::size_t a = 0; a < 3; ++a) longest = std::max(longest, s.axes[a].drawn(*grid[a], s.side[a]));
                const Range r = color_range(m);
                Curve curve;
                for (const auto& p : m.opts.opacity) {
                    const double at = m.opts.opacity.size() == 1 ? 0 : on_bar(m.opts.norm, r, p.value).first;
                    if (!std::isnan(at)) curve.push_back({at, p.alpha});
                }
                std::ranges::sort(curve); // a reversed range runs the bar backwards
                fields.push_back({m.field, m.opts, r, longest * m.opts.opacity_depth,
                                  colormaps::get(m.opts.cmap), std::move(curve)});
            };
            add(s);
            for (const auto& m : s.extra) add(m);
            return fields;
        }

        Triple march(const Scene& s, const std::vector<Field>& fields, const Projector3D& proj,
                     const Triple& paper, double px, double py) {
            const auto ray = proj.ray_from_pixel(static_cast<float>(px), static_cast<float>(py));
            const Triple o{ray.origin.x, ray.origin.y, ray.origin.z}, d{ray.dir.x, ray.dir.y, ray.dir.z};
            double t0 = proj.has_eye_point() ? 1e-3 : -1e9, t1 = 1e9, unit = 0;
            for (std::size_t a = 0; a < 3; ++a) {
                unit += d[a] * d[a];
                const double u = (-s.side[a] / 2 - o[a]) / d[a], v = (s.side[a] / 2 - o[a]) / d[a];
                if (d[a] == 0) {
                    if (std::abs(o[a]) > s.side[a] / 2) return paper;
                    continue;
                }
                t0 = std::max(t0, std::min(u, v));
                t1 = std::min(t1, std::max(u, v));
            }
            if (!(t0 < t1)) return paper;
            Triple rgb{};
            double through = 1;
            // Uniform steps independent of the grids, stopping exactly at each sheet.
            const auto integrate = [&](double start, double stop, int group) {
                const double dt = (stop - start) / s.steps, ds = dt * std::sqrt(unit);
                for (int i = 0; i < s.steps && through > 1e-4; ++i) {
                    Triple p;
                    for (std::size_t a = 0; a < 3; ++a)
                        p[a] = s.axes[a].data(o[a] + (start + (i + 0.5) * dt) * d[a], s.side[a]);
                    double tau = 0;
                    Triple light{};
                    for (const auto& f : fields) {
                        if (f.opts.zorder != group) continue;
                        const double v = sample(f.data, p);
                        if (!std::isfinite(v)) continue;
                        const auto [q, t] = on_bar(f.opts.norm, f.range, v);
                        if (std::isnan(t)) continue;
                        const double alpha = opacity(f.curve, q) * f.opts.alpha;
                        const double weight = alpha >= 1 ? 1e50 : -std::log1p(-alpha) * ds / f.depth;
                        tau += weight;
                        const double at = std::clamp(t, 0.0, 1.0) * 255;
                        const int k = std::min(254, static_cast<int>(at));
                        for (int c = 0; c < 3; ++c)
                            light[static_cast<std::size_t>(c)] += weight *
                                std::lerp(f.map[4 * k + c] / 255.0, f.map[4 * k + 4 + c] / 255.0, at - k);
                    }
                    if (tau == 0) continue;
                    const double hide = -std::expm1(-tau);
                    for (std::size_t c = 0; c < 3; ++c) rgb[c] += through * hide * light[c] / tau;
                    through *= 1 - hide;
                }
            };
            // Fixtures use groups 1 over 0, and sheets in group 0 only.
            if (std::ranges::any_of(fields, [](const Field& f) { return f.opts.zorder == 1; })) integrate(t0, t1, 1);
            struct Hit { double t, alpha; Triple color; };
            std::vector<Hit> hits;
            if (d[0] != 0) {
                if (s.wall > 0) hits.push_back({-o[0] / d[0], s.wall, {Color::Red.r, Color::Red.g, Color::Red.b}});
                if (s.plane > 0) hits.push_back({(s.plane_x / 2 - o[0]) / d[0], s.plane, {0, 0, 0}});
            }
            std::ranges::sort(hits, {}, &Hit::t);
            for (const auto& hit : hits) {
                if (hit.t <= t0 || hit.t >= t1) continue;
                integrate(t0, hit.t, 0);
                for (std::size_t c = 0; c < 3; ++c) rgb[c] += through * hit.alpha * hit.color[c];
                through *= 1 - hit.alpha;
                t0 = hit.t;
            }
            integrate(t0, t1, 0);
            for (std::size_t c = 0; c < 3; ++c) rgb[c] += through * paper[c];
            return rgb;
        }

        std::shared_ptr<Figure> build(const Scene& s, bool draw = true) {
            auto fig = Figure::create({.width = W, .height = H});
            auto ax = fig->add_subplot3d(1, 1, 1);
            ax->set_axis_visible(false).grid(false).set_box_aspect({s.side[0], s.side[1], s.side[2]});
            ax->set_camera(s.camera);
            ax->set_xscale(s.axes[0].scale, s.axes[0].opts).set_yscale(s.axes[1].scale, s.axes[1].opts)
              .set_zscale(s.axes[2].scale, s.axes[2].opts);
            ax->set_xlim(s.axes[0].lo, s.axes[0].hi).set_ylim(s.axes[1].lo, s.axes[1].hi)
              .set_zlim(s.axes[2].lo, s.axes[2].hi);
            if (draw) ax->volume(s.field.x, s.field.y, s.field.z, s.field.values, s.opts);
            for (const auto& m : s.extra) ax->volume(m.field.x, m.field.y, m.field.z, m.field.values, m.opts);
            if (s.wall == 1) {
                const double x[]{0, 0, 0, 0}, y[]{-1, 1, 1, -1}, z[]{-1, -1, 1, 1};
                const std::uint32_t tri[]{0, 1, 2, 0, 2, 3};
                ax->surface_tri(x, y, z, tri, {.color = Color::Red, .shading = 0});
            } else if (s.wall > 0) {
                const double ends[]{-1, 1}, heights[]{0, 0, 0, 0};
                ax->surface(PlaneOrientation::YZ, ends, ends, heights, {.color = Color::Red, .alpha = s.wall, .shading = 0});
            }
            if (s.plane > 0)
                ax->plane(PlaneOrientation::YZ, s.plane_x, {.alpha = s.plane})->heatmap(
                    std::vector<double>(4), {-1, 1}, {-1, 1}, 2, 2, {.cmap = Colormap::Gray});
            return fig;
        }

        Triple pixel(const RgbaImage& img, int x, int y) {
            const std::size_t at = 4 * static_cast<std::size_t>(y * img.width + x);
            return {img.pixels[at] / 255.0, img.pixels[at + 1] / 255.0, img.pixels[at + 2] / 255.0};
        }

        class Bench {
        public:
            Bench() = default;
            explicit Bench(std::uint64_t bytes) : data(bytes) {}

            RgbaImage draw(Figure& fig) {
                return render_figure_rgba(dev_, data, detail::FigureAccess::impl(fig).build_figure_snapshot(), W, H);
            }

            RgbaImage live(Figure& fig, EventChannel& events) {
                FboReadback target(W, H);
                target.bind();
                render_frame(dev_, data, detail::FigureAccess::impl(fig).build_figure_snapshot(),
                             W, H, 1.0f, nullptr, nullptr, &events);
                return {W, H, target.read_pixels()};
            }

            // Worst channel error over a pixel lattice. A pixel may take any value
            // the oracle gives within half a pixel, for silhouettes and holes.
            double error(const RgbaImage& img, Figure& fig, const Scene& s, int& inked) {
                const auto layout = compute_figure_layout(detail::FigureAccess::impl(fig).build_figure_snapshot(), W, H);
                const auto& proj = layout.cells[0].box3d->proj;
                const Triple paper = pixel(img, 0, 0);
                const auto fields = prepare_fields(s);
                double worst = 0;
                inked = 0;
                for (int y = 5; y < H; y += 13)
                    for (int x = 5; x < W; x += 13) {
                        const PlotRect& f = proj.frame(); // the scene is clipped to it
                        if (x < f.x + 1 || y < f.y + 1 || x + 2 > f.x + f.w || y + 2 > f.y + f.h) continue;
                        const auto got = pixel(img, x, y);
                        Triple lo{9, 9, 9}, hi{-9, -9, -9};
                        double error = 0;
                        bool ink = false;
                        for (const auto& [dx, dy] : {std::pair{0.5, 0.5}, {0.0, 0.0}, {1.0, 0.0}, {0.0, 1.0}, {1.0, 1.0}}) {
                            const Triple c = march(s, fields, proj, paper, x + dx, y + dy);
                            error = 0;
                            for (std::size_t k = 0; k < 3; ++k) {
                                lo[k] = std::min(lo[k], c[k]);
                                hi[k] = std::max(hi[k], c[k]);
                                error = std::max({error, lo[k] - got[k], got[k] - hi[k]});
                            }
                            ink = lo[0] + lo[1] + lo[2] < paper[0] + paper[1] + paper[2] - 0.1;
                            // Further rays can only widen the interval. Once this pixel counts
                            // as ink and can't raise the worst error, both results are final.
                            if (ink && error <= worst) break;
                        }
                        inked += ink;
                        worst = std::max(worst, error);
                    }
                return worst;
            }

            void compare(const std::string& name, const Scene& s, double tolerance = 0.012) {
                auto fig = build(s);
                int inked = 0;
                const double worst = error(draw(*fig), *fig, s, inked);
                check(inked > 40 && worst <= tolerance, "volume: " + name + " matches the CPU march (worst "
                      + std::to_string(worst) + ", " + std::to_string(inked) + " pixels)");
            }

            DataRenderer data;

        private:
            RenderDevice dev_;
        };

        std::vector<double> steps(double lo, double hi, int n) {
            std::vector<double> v;
            for (int i = 0; i < n; ++i) v.push_back(lo + (hi - lo) * i / (n - 1));
            return v;
        }

        VolumeData grid(std::vector<double> x, std::vector<double> y, std::vector<double> z,
                        const std::function<double(double, double, double)>& f) {
            VolumeData d{std::move(x), std::move(y), std::move(z), {}};
            for (double a : d.x) for (double b : d.y) for (double c : d.z) d.values.push_back(f(a, b, c));
            return d;
        }

        double blob(double x, double y, double z) {
            return std::exp(-3 * ((x - 0.2) * (x - 0.2) + y * y + (z + 0.1) * (z + 0.1)));
        }

        Scene crowded() {
            // The farthest field is inserted in the middle. The eight nearest
            // overlap one another and must still be integrated together.
            const auto slab = [](double right, double value) {
                return grid({-1, right}, {-1, 1}, {-1, 1}, [=](double, double, double) { return value; });
            };
            const VolumeOptions o{.cmap = Colormap::Gray, .vmax = 1, .opacity = {{0, 0.025f}}};
            Scene s{.field = slab(1, 0), .opts = o, .steps = 120};
            for (int i = 1; i < 8; ++i) s.extra.push_back({slab(1, i % 2), o});
            s.extra.insert(s.extra.begin() + 2, Medium{slab(0.5, 0), {.vmax = 1, .opacity = {{0, 0.5f}}}});
            return s;
        }

        // Refuse only the two-colour peel FBO, not the scene's own target.
        PFNGLCHECKFRAMEBUFFERSTATUSPROC original_status = nullptr;
        bool refused = false;
        GLenum APIENTRY no_peel(GLenum target) {
            GLint z = 0;
            glGetFramebufferAttachmentParameteriv(target, GL_COLOR_ATTACHMENT1, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &z);
            if (z == GL_NONE) return original_status(target);
            refused = true;
            return GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT;
        }

        void sorted_fallback(bool peeling) {
            Bench bench;
            struct Restore {
                ~Restore() { glad_glCheckFramebufferStatus = original_status; }
            } restore;
            original_status = glad_glCheckFramebufferStatus;
            glad_glCheckFramebufferStatus = no_peel;
            refused = false;
            Scene s{.field = grid({-1, -0.1}, {-1, 1}, {-1, 1}, [](double, double, double) { return 0.5; }),
                    .opts = {.vmax = 1}, .camera = {.azimuth = 0, .elevation = 0}, .wall = 1, .steps = 200};
            bench.compare("opaque blocker without peel targets", s);
            check(!peeling || refused, "volume: exercised the peel allocation failure");
            s.wall = 0.6f;
            bench.compare("separate surface in front without peeling", s);
            s.field.x = {0.1, 1};
            bench.compare("separate surface behind without peeling", s);
        }

        PFNGLDRAWARRAYSPROC original_draw = nullptr;
        int marches = 0;
        bool omit_march = false;
        using Rect = std::array<int, 4>;
        std::vector<Rect> scissors;
        int cell_height = 0;
        bool watch_strip = false, early_strip = false, deny_table = false;
        PFNGLTEXIMAGE2DPROC real_table = nullptr;
        void APIENTRY table_upload(GLenum target, GLint level, GLint format, GLsizei w, GLsizei h, GLint border,
                                   GLenum layout, GLenum type, const void* pixels) {
            if (format == GL_RGBA32F && pixels && watch_strip && glIsEnabled(GL_SCISSOR_TEST)) {
                Rect r{};
                glGetIntegerv(GL_SCISSOR_BOX, r.data());
                early_strip |= r[3] < cell_height;
            }
            if (deny_table && format == GL_RGBA8 && w == 256 && h == 1 && pixels) {
                refused = true;
                return;
            }
            real_table(target, level, format, w, h, border, layout, type, pixels);
        }
        void APIENTRY count_marches(GLenum mode, GLint first, GLsizei count) {
            if (mode == GL_TRIANGLES && count == 6) {
                GLint program = 0;
                glGetIntegerv(GL_CURRENT_PROGRAM, &program);
                if (program && glGetUniformLocation(static_cast<GLuint>(program), "uSegment") >= 0) {
                    const int loc = glGetUniformLocation(static_cast<GLuint>(program), "uGrid");
                    GLint grid[3]{};
                    if (loc >= 0) glGetUniformiv(static_cast<GLuint>(program), loc, grid);
                    if (!grid[2]) ++marches;
                    if (watch_strip) {
                        Rect r{}, viewport{};
                        if (glIsEnabled(GL_SCISSOR_TEST)) glGetIntegerv(GL_SCISSOR_BOX, r.data());
                        glGetIntegerv(GL_VIEWPORT, viewport.data());
                        r[0] -= viewport[0];
                        r[1] -= viewport[1];
                        scissors.push_back(r);
                    }
                    if (omit_march) return;
                }
            }
            original_draw(mode, first, count);
        }

        struct LiveCell {
            RenderDevice dev;
            DataRenderer data;
            std::shared_ptr<EventChannel> events = EventChannel::create();
            int w = W / 2, h = H / 2;
            float scale = 1;
            bool hint = false;

            RgbaImage frame(const FigureSnapshot& snap, bool live = true, const FigureLayout* layout = nullptr) {
                const int rw = static_cast<int>(std::lround(static_cast<float>(w) * scale));
                const int rh = static_cast<int>(std::lround(static_cast<float>(h) * scale));
                FboReadback target(rw, rh);
                target.bind();
                render_frame(dev, data, snap, w, h, scale, nullptr, layout, live ? events.get() : nullptr);
                if (hint) {
                    dev.begin_nvg_frame(w, h, scale);
                    dev.renderer().draw_hint(w, h, W / 4, H / 4, "x=1, y=2, z=3, value=4");
                    dev.end_nvg_frame();
                }
                return {rw, rh, target.read_pixels()};
            }
        };

        // Control the GPU clock, not the peel queries. Unavailable results must never be read.
        PFNGLGETQUERYOBJECTUIVPROC real_result = nullptr;
        PFNGLBEGINQUERYPROC real_begin = nullptr;
        PFNGLENDQUERYPROC real_end = nullptr;
        PFNGLGETQUERYIVPROC real_query = nullptr;
        bool timer_ready = false, blocked = false, clock_supported = true;
        void APIENTRY query(GLenum target, GLenum param, GLint* out) {
            if (target == GL_TIME_ELAPSED) *out = param == GL_QUERY_COUNTER_BITS && clock_supported ? 64 : 0;
            else real_query(target, param, out);
        }
        void APIENTRY start_query(GLenum target, GLuint id) {
            if (target != GL_TIME_ELAPSED) real_begin(target, id);
        }
        void APIENTRY end_query(GLenum target) {
            if (target != GL_TIME_ELAPSED) real_end(target);
        }
        GLenum APIENTRY no_picture(GLenum target) {
            if (target != GL_DRAW_FRAMEBUFFER) return original_status(target);
            GLint depth = 0;
            glGetFramebufferAttachmentParameteriv(target, GL_DEPTH_ATTACHMENT, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &depth);
            if (depth != GL_NONE) return original_status(target);
            refused = true;
            return GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT;
        }
        GLuint64 elapsed_ns = 0;
        int results = 0;
        bool strip_clock = false;
        void APIENTRY available(GLuint id, GLenum what, GLuint* value) {
            if (what == GL_QUERY_RESULT_AVAILABLE) *value = timer_ready;
            else real_result(id, what, value);
        }
        void APIENTRY elapsed(GLuint, GLenum, GLuint64* value) {
            if (!timer_ready) blocked = true;
            *value = strip_clock && results % 3 != 1 ? 0 : elapsed_ns;
            ++results;
        }

        void controller() {
            const auto choose = [](double ms, int previous, int ss, int cells, bool timer) {
                return DataRenderer::volume_stride_for(ms, previous, ss, cells, timer);
            };
            check(choose(0, 0, 2, 1, true) == 6 && choose(0, 0, 2, 1, false) == 4,
                  "volume: conservative cold start and moderate stride without a clock");
            check(choose(10, 1, 2, 1, true) == 1 && choose(10, 1, 2, 2, true) == 2,
                  "volume: two cells share the frame");
            check(choose(160, 1, 2, 1, true) == 4 && choose(320, 1, 2, 1, true) == 4 &&
                  choose(600, 1, 2, 1, true) == 5 && choose(4000, 1, 2, 1, true) == 8,
                  "volume: target 60, then 30 beyond two screen pixels, then cap");
            int n = 6;
            for (int i = 0; i < 12; ++i) {
                const double fixed = 5, frame = fixed + 26.0 / (n * n);
                n = DataRenderer::volume_stride_for((frame - fixed) * n * n, n, 2, 1, true, fixed);
            }
            check(n == 2 && DataRenderer::volume_stride_for(10, n, 2, 1, true, 6) == 2,
                  "volume: fixed geometry cost is budgeted but never multiplied by stride squared");
            n = 1;
            int changes = 0;
            for (int i = 0; i < 60; ++i) {
                const int next = choose(i % 2 ? 13 : 15, n, 2, 1, true);
                changes += n != next;
                n = next;
            }
            check(changes == 1 && n == 2 && choose(8, n, 2, 1, true) == 1,
                  "volume: jitter around the budget settles, a cheaper view recovers");
        }

        // True geometric edges, independent of either rendered picture.
        bool near_edge(const Projector3D& proj, const Scene& s, float x, float y, float radius) {
            const auto& f = proj.frame();
            if (std::min({std::abs(x - f.x), std::abs(y - f.y), std::abs(x - f.x - f.w),
                          std::abs(y - f.y - f.h)}) <= radius) return true;
            const auto near = [&](Vec3 a, Vec3 b) {
                Px3 p{}, q{};
                if (!proj.project_segment(a, b, p, q)) return false;
                const float dx = q.x - p.x, dy = q.y - p.y;
                const float t = std::clamp(((x - p.x) * dx + (y - p.y) * dy) /
                                           std::max(1e-12f, dx * dx + dy * dy), 0.0f, 1.0f);
                return std::hypot(x - p.x - t * dx, y - p.y - t * dy) <= radius;
            };
            const auto sheet = [&](double a) {
                for (double b : {-0.5, 0.5})
                    if (near({a, b, -0.5}, {a, b, 0.5}) || near({a, -0.5, b}, {a, 0.5, b})) return true;
                return false;
            };
            for (double b : {-0.5, 0.5}) for (double c : {-0.5, 0.5})
                if (near({-0.5, b, c}, {0.5, b, c})) return true;
            return sheet(-0.5) || sheet(0.5) || (s.wall && sheet(0)) || (s.plane && sheet(s.plane_x / 2)) ||
                   (s.extra.size() == 8 && sheet(0.25));
        }

        void reduced(const Scene& base) {
            // Keep enough pixels for the single-pixel sheet and the stride-eight error bound.
            LiveCell view;
            view.w = W;
            view.h = H;
            const auto compare = [&](const Scene& s, const std::string& name, int layers = 0) {
                view.data.set_peel_layers_override(layers);
                auto fig = build(s);
                auto& fi = detail::FigureAccess::impl(*fig);
                const auto full = view.frame(fi.build_figure_snapshot(), false);
                const auto layout = compute_figure_layout(fi.build_figure_snapshot(), W, H);
                for (int n : {1, 2, 4, 8}) {
                    view.data.set_volume_stride_override(n);
                    const auto snap = fi.build_figure_snapshot();
                    const auto moving = view.frame(snap);
                    const auto label = name + " n=" + std::to_string(n);
                    check(view.data.volume_stride() == n && view.data.volume_pending() == (n > 1),
                          "volume: only reduced motion needs refinement: " + label);
                    if (n == 1) {
                        check(same_render(full, moving), "volume: stride one is full: " + label);
                        continue;
                    }
                    int worst = 0, changed = 0;
                    for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) {
                        int error = 0;
                        for (int k = 0; k < 4; ++k) {
                            const auto i = static_cast<std::size_t>(4 * (y * W + x) + k);
                            error = std::max(error, std::abs(full.pixels[i] - moving.pixels[i]));
                        }
                        changed += error > 0;
                        if (error > 12 && !near_edge(layout.cells[0].box3d->proj, s, static_cast<float>(x) + 0.5f,
                                                     static_cast<float>(y) + 0.5f, static_cast<float>(n + 2)))
                            worst = std::max(worst, error);
                    }
                    check(!worst && changed > 40, "volume: motion within 12 levels outside n+2 px: " + label +
                          " worst violation " + std::to_string(worst) + " changed " + std::to_string(changed));
                    // Refinement replaces the entire moving image regardless of stride.
                    if (n != 8) continue;
                    check(same_render(full, view.frame(snap, false)), "volume: export during motion: " + label);
                    auto sharp = moving;
                    for (int i = 0; i < 128 && view.data.volume_pending(); ++i) sharp = view.frame(snap);
                    check(!view.data.volume_pending() && same_render(full, sharp), "volume: settled = fresh: " + label);
                }
            };
            auto s = base;
            s.camera = {.azimuth = 32, .elevation = 21};
            s.wall = 1;
            compare(s, "opaque");
            s.wall = 0.5f;
            compare(s, "translucent");
            compare(s, "whole objects", -1);
            s.camera.projection = Projection::Perspective;
            s.plane = 0.6f;
            compare(s, "perspective plane and surface");
            s.extra.push_back({s.field, {.cmap = Colormap::Hot}});
            compare(s, "overlap");
            compare(crowded(), "nine");
            s.extra.clear();
            s.wall = 0;
            s.plane_x = 1;
            s.opts.opacity = {{0, 1}};
            compare(s, "solid with flush plane");
            // An edge-on sheet can miss every reduced ray, but must not punch a hole.
            s.camera = {.azimuth = 89, .elevation = 0, .target = {0.025, 0, 0}};
            s.plane = 0;
            s.wall = 1;
            std::ranges::fill(s.field.values, 1.0);
            s.opts.cmap = Colormap::Gray;
            s.opts.vmax = 1;
            auto fig = build(s);
            const auto snap = detail::FigureAccess::impl(*fig).build_figure_snapshot();
            const auto full = view.frame(snap, false);
            view.data.set_volume_stride_override(8);
            const auto edge_on = view.frame(snap);
            const auto bare = view.frame(detail::FigureAccess::impl(*build(s, false)).build_figure_snapshot(), false);
            int covered = 0, holes = 0;
            for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) {
                if (pixel(bare, x, y)[0] - pixel(bare, x, y)[1] < 0.5 || pixel(full, x, y)[1] < 0.95) continue;
                ++covered;
                holes += pixel(edge_on, x, y)[1] < 0.95;
            }
            check(covered > 40 && holes == 0, "volume: solid hides an edge-on sheet: " + std::to_string(holes) +
                  " holes in " + std::to_string(covered));
            // Put all opacity behind the sheet, not uniformly along the ray.
            s.field = grid({-1, 1}, {-1, -0.4, -0.3, 1}, {-1, 1},
                           [](double, double y, double) { return y < -0.35 ? 1.0 : 0.0; });
            s.opts.opacity = {{0, 0}, {1, 1}};
            const auto back = detail::FigureAccess::impl(*build(s)).build_figure_snapshot();
            const auto rear = view.frame(back, false), estimate = view.frame(back);
            covered = holes = 0;
            for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) {
                if (pixel(bare, x, y)[0] - pixel(bare, x, y)[1] < 0.5 || pixel(rear, x, y)[1] > 0.4) continue;
                ++covered;
                holes += pixel(estimate, x, y)[1] > pixel(rear, x, y)[1] + 0.05;
            }
            check(covered > 40 && !holes, "volume: no rear opacity in front of a thin opaque sheet: " +
                  std::to_string(holes) + " in " + std::to_string(covered));
            s.wall = 0;
            s.camera = {.azimuth = 0, .elevation = 0};
            s.field = grid({-1, 0}, {-1, 1}, {-1, 1}, [](double, double, double) { return 0.0; });
            s.opts.opacity = {{0, 1}};
            auto line = build(s);
            const double front[]{0.6, 0.6}, mid[]{-0.45, 0.45}, ends[]{-0.8, 0.8};
            line->add_subplot3d(1, 1, 1)->line3d(front, mid, ends, {.color = Color::Red, .linewidth = 1, .alpha = 0.6f});
            const auto thin = detail::FigureAccess::impl(*line).build_figure_snapshot();
            const auto correct = view.frame(thin, false), coarse = view.frame(thin);
            covered = holes = 0;
            for (int y = 0; y < H; ++y) for (int x = 0; x < W; ++x) {
                const auto p = pixel(correct, x, y);
                if (p[0] - p[1] < 0.2 || p[1] > 0.4) continue;
                ++covered;
                holes += pixel(coarse, x, y)[1] > p[1] + 0.05;
            }
            check(covered > 40 && !holes, "volume: solid tail behind thin translucent line: " +
                  std::to_string(holes) + " holes in " + std::to_string(covered));
            s = base;
            s.camera = {.azimuth = 0, .elevation = 0, .target = {-0.45, 0, 0}, .zoom = 1,
                        .projection = Projection::Perspective, .fov = 120};
            compare(s, "inside");
        }

        void tiled(LiveCell& view, const Scene& s, int layers, const std::string& name) {
            auto fig = build(s);
            auto& fi = detail::FigureAccess::impl(*fig);
            view.data.set_peel_layers_override(layers);
            auto snap = fi.build_figure_snapshot();
            view.frame(snap);
            const auto reference = view.frame(snap, false);
            fig->add_subplot3d(1, 1, 1)->set_volume_data(0, s.field.values);
            snap = fi.build_figure_snapshot();
            // A deliberately different moving picture makes a partial swap visible.
            omit_march = true;
            const auto moving = view.frame(snap);
            omit_march = false;
            bool whole = render_differs(reference, moving);
            int tiles = 0;
            const auto frame = compute_figure_layout(snap, view.w, view.h).cells[0].frame;
            const float top = static_cast<float>(view.h) - frame.y;
            const int x0 = static_cast<int>(std::floor(frame.x * view.scale));
            const int x1 = static_cast<int>(std::ceil((frame.x + frame.w) * view.scale));
            const int y1 = static_cast<int>(std::ceil(top * view.scale));
            int y = static_cast<int>(std::floor((top - frame.h) * view.scale));
            cell_height = y1 - y;
            bool exact = true;
            while (view.data.volume_pending() && tiles < 129) {
                const auto before = marches;
                scissors.clear();
                watch_strip = true;
                const auto result = view.frame(snap);
                watch_strip = false;
                const int rows = scissors.empty() ? 0 : scissors.front()[3];
                exact &= rows > 0 && std::ranges::all_of(scissors, [&](const Rect& r) {
                    return r == Rect{x0, y, x1 - x0, rows};
                });
                // Return a cost proportional to the strip, not a full frame per strip.
                if (!scissors.empty() && cell_height > 0) elapsed_ns = 24000000ULL * rows / cell_height / scissors.size();
                y += rows;
                whole &= marches > before && same_render(view.data.volume_pending() ? moving : reference, result);
                ++tiles;
            }
            const auto before = marches;
            check(whole && tiles > 1 && tiles < 129 && same_render(reference, view.frame(snap)) && marches == before,
                  "volume: whole swap, tiled = untiled, then kept: " + name);
            check(exact && y == y1, "volume: all segments scissored to the same strip, cell covered once: " + name);
            elapsed_ns = 9000000;
        }

        void slow_picture(LiveCell& view, Scene s) {
            view.data.set_volume_stride_override(2);
            elapsed_ns = 9000000;
            timer_ready = true;
            auto fig = build(s);
            auto& fi = detail::FigureAccess::impl(*fig);
            view.frame(fi.build_figure_snapshot());
            const auto snap = fi.build_figure_snapshot();
            view.frame(snap);
            view.frame(snap);
            check(view.data.volume_pending(), "volume: a slow view is part way through its strips");
            fig->add_subplot3d(1, 1, 1)->set_view(120, 30);
            const auto moved = fi.build_figure_snapshot();
            LiveCell fresh;
            fresh.w = view.w;
            fresh.scale = view.scale;
            const auto ref = fresh.frame(moved, false);
            const auto next = view.frame(moved);
            bool clean = render_differs(ref, next);
            for (int i = 0; i < 129 && view.data.volume_pending(); ++i) {
                const auto picture = view.frame(moved);
                clean &= same_render(view.data.volume_pending() ? next : ref, picture);
            }
            check(clean && !view.data.volume_pending(), "volume: motion cancels the unfinished picture");
            auto pair = Figure::create({.subplot_col_gap = 8});
            auto& both = detail::FigureAccess::impl(*pair);
            const auto& d = s.field;
            for (int i : {1, 2}) pair->add_subplot3d(1, 2, i)->volume(d.x, d.y, d.z, d.values);
            view.frame(both.build_figure_snapshot());
            const auto changed = both.build_figure_snapshot();
            view.frame(changed);
            bool shared = view.data.kept_cells() == 2;
            int frames = 0;
            while (view.data.volume_pending() && frames < 257) {
                const int before = marches;
                view.frame(changed);
                shared &= marches == before + 1;
                ++frames;
            }
            check(shared && frames > 2 && frames < 257, "volume: two slow cells share a single strip budget");
        }

        void outline(const FigureSnapshot& snap, CellId left_id, CellId right_id) {
            auto* gui = ImGui::CreateContext();
            ImGui::SetCurrentContext(gui);
            auto& io = ImGui::GetIO();
            io.DisplaySize = ImVec2(640, 480);
            io.IniFilename = nullptr;
            io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
            io.Fonts->AddFontDefault();
            FigureWindowState st;
            FigureEditBox box;
            auto events = EventChannel::create();
            st.plot.events = events.get();
            auto ctx = panel_ctx(snap, box, st);
            PlotView view;
            RenderDevice dev;
            view.data_renderer().set_volume_stride_override(1);
            const auto selected = [&](int slot) {
                st.selection.select(slot);
                ImGui::NewFrame();
                ImGui::SetNextWindowPos(ImVec2(0, 0));
                ImGui::SetNextWindowSize(ImVec2(500, 400));
                ImGui::Begin("volume");
                const float middle = ImGui::GetCursorScreenPos().x + 200;
                auto& verts = ImGui::GetWindowDrawList()->VtxBuffer;
                const int first = verts.Size;
                st.plot_info = view.draw(ctx, dev, st.plot, {.size = ImVec2(400, 300), .supersample = 1});
                ImVec4 accent = ImGui::GetStyleColorVec4(ImGuiCol_CheckMark);
                accent.w *= 0.75f;
                int sides = 0;
                for (int i = first; i < verts.Size; ++i)
                    if (verts[i].col == ImGui::GetColorU32(accent)) sides |= verts[i].pos.x < middle ? 1 : 2;
                ImGui::End();
                ImGui::Render();
                return sides;
            };
            const int before = marches;
            const int right = selected(right_id), left = selected(left_id), again = selected(right_id);
            check(right == 2 && left == 1 && again == 2 && marches == before + 1,
                  "volume: the selection outline moves off and back onto a kept cell");
            ImGui::DestroyContext(gui);
            ImGui::SetCurrentContext(nullptr);
        }

        void neighbour(const Scene& s) {
            LiveCell view;
            view.w = 600;
            view.data.set_volume_stride_override(4);
            auto fig = Figure::create({.subplot_col_gap = 12});
            auto& fi = detail::FigureAccess::impl(*fig);
            auto line = fig->add_subplot(1, 2, 1);
            const double ends[]{-1, 1};
            line->line(ends, ends).set_xlim(-1, 1).set_ylim(-1, 1);
            auto ax = fig->add_subplot3d(1, 2, 2);
            const auto& d = s.field;
            ax->volume(d.x, d.y, d.z, d.values);
            ax->plane(PlaneOrientation::YZ, 0, {.alpha = 0.5f})->heatmap(
                std::vector<double>(4), {-1, 1}, {-1, 1}, 2, 2);
            const auto update = [&](int i) {
                const double values[]{std::sin(i), std::cos(i)};
                line->set_line_data(0, ends, values);
                fi.apply_edits_and_publish();
                return fi.host_frame();
            };
            view.frame(*update(0));
            int frames = 0;
            while (view.data.volume_pending() && frames < 129) view.frame(*update(++frames));
            check(frames > 1 && !view.data.volume_pending(), "volume: refines despite a streaming neighbour");
            const int before = marches;
            const auto first = view.frame(*update(130));
            const auto last = update(131);
            const auto kept = view.frame(*last);
            check(before == marches && render_differs(first, kept) && same_render(kept, view.frame(*last, false)),
                  "volume: stays sharp while only the neighbouring line changes");
            const auto uploads = view.data.volume_uploads();
            view.data.set_volume_redraw_on_publish(true);
            const auto control = update(131);
            view.frame(*control);
            check(view.data.volume_stride() == 4 && view.data.volume_pending() && view.data.volume_uploads() == uploads,
                  "volume: fixed-stride redraw control marches unchanged data without uploading");
            view.data.set_volume_redraw_on_publish(false);
            view.data.set_volume_stride_override(1);
            const double heights[]{0.1, 0.3, 0.2, 0.5}, levels[]{0.5};
            ax->bar3d(PlaneOrientation::XY, ends, ends, heights);
            ax->surface(PlaneOrientation::YZ, ends, ends, heights);
            ax->line3d(ends, ends, ends).scatter3d(ends, ends, ends);
            ax->isosurface(d.x, d.y, d.z, d.values, levels);
            view.frame(*update(132));
            const int mixed = marches;
            view.frame(*update(133));
            check(marches == mixed, "volume: other unchanged 3D plots allow reuse");
            ax->set_line3d_options(0, {.color = Color::Red, .linewidth = 5});
            view.frame(*update(134));
            check(marches > mixed, "volume: a changed 3D line invalidates the scene");
        }

        void live_failures(Scene s) {
            LiveCell view;
            view.data.set_volume_stride_override(4);
            s.wall = 0.6f;
            auto fig = build(s);
            auto& fi = detail::FigureAccess::impl(*fig);
            const auto snap = fi.build_figure_snapshot();
            refused = false;
            glad_glCheckFramebufferStatus = no_peel;
            view.frame(snap);
            const bool failed = refused;
            const auto retry = view.frame(fi.build_figure_snapshot());
            const auto stride = view.data.volume_stride();
            const auto sorted = view.frame(snap, false);
            glad_glCheckFramebufferStatus = original_status;
            if (failed) {
                check(stride == 1 && same_render(retry, sorted), "volume: live peel failure retries sharp");
                fig->add_subplot3d(1, 1, 1)->set_view(5, 15);
                view.frame(fi.build_figure_snapshot());
                check(view.data.volume_stride() == 4, "volume: changed scene can reduce again after peel failure");
            } else check(std::getenv("SEXTANT_PEEL_LAYERS") != nullptr, "volume: live peel refusal reached");
            LiveCell table;
            table.data.set_volume_stride_override(1);
            table.frame(snap);
            auto opts = s.opts;
            opts.cmap = Colormap::Hot;
            fig->add_subplot3d(1, 1, 1)->set_volume_options(0, opts);
            const auto changed = fi.build_figure_snapshot();
            refused = false;
            deny_table = true;
            table.frame(changed);
            deny_table = false;
            const int before = marches;
            const auto recovered = table.frame(changed);
            check(refused && marches > before && same_render(recovered, table.frame(changed, false)),
                  "volume: refused same-size colormap cannot keep the previous colours");
        }

        void timing(const Scene& s) {
            LiveCell view;
            view.w = 96;
            view.h = 96;
            auto fig = build(s);
            auto ax = fig->add_subplot3d(1, 1, 1);
            auto& fi = detail::FigureAccess::impl(*fig);
            const auto& d = s.field;
            for (int i = 1; i <= 65; ++i) ax->volume(d.x, d.y, d.z, d.values, {.zorder = i});
            const int before = marches;
            results = 0;
            elapsed_ns = 1000;
            view.frame(fi.build_figure_snapshot());
            ax->set_view(75, 20);
            view.frame(fi.build_figure_snapshot());
            check(marches >= before + 130 && results > 129 && view.data.volume_stride() == 1,
                  "volume: more than 64 marches still return a usable timer sample");
            LiveCell slow;
            slow.data.set_volume_stride_override(8);
            auto single = build(s);
            const auto snap = detail::FigureAccess::impl(*single).build_figure_snapshot();
            results = 0;
            strip_clock = true;
            elapsed_ns = 28000000;
            slow.frame(snap);
            int frames = 0, first = 0, largest = 0;
            while (slow.data.volume_pending() && frames < 129) {
                scissors.clear();
                watch_strip = true;
                slow.frame(snap);
                watch_strip = false;
                ++frames;
                const int rows = scissors.empty() ? 0 : scissors.front()[3];
                if (frames == 1) first = rows;
                largest = std::max(largest, rows);
                elapsed_ns = 2500000ULL * rows;
            }
            strip_clock = false;
            elapsed_ns = 9000000;
            check(first > 0 && largest > first && frames > 12 && frames < 90 && results > 12,
                  "volume: strips adapt to measured full-resolution time: " + std::to_string(frames) + " frames");
        }

        void scene_order(Bench& bench, Scene s, LiveCell& strips);

        void keep_picture(Bench& bench, const Scene& s) {
            struct Restore {
                PFNGLGETQUERYOBJECTUI64VPROC result64 = glad_glGetQueryObjectui64v;
                ~Restore() {
                    glad_glDrawArrays = original_draw;
                    glad_glTexImage2D = real_table;
                    glad_glGetQueryiv = real_query;
                    glad_glBeginQuery = real_begin;
                    glad_glEndQuery = real_end;
                    glad_glCheckFramebufferStatus = original_status;
                    glad_glGetQueryObjectuiv = real_result;
                    glad_glGetQueryObjectui64v = result64;
                }
            } restore;
            original_draw = glad_glDrawArrays;
            original_status = glad_glCheckFramebufferStatus;
            real_table = glad_glTexImage2D;
            glad_glTexImage2D = table_upload;
            real_query = glad_glGetQueryiv;
            real_begin = glad_glBeginQuery;
            real_end = glad_glEndQuery;
            glad_glGetQueryiv = query;
            glad_glBeginQuery = start_query;
            glad_glEndQuery = end_query;
            glad_glDrawArrays = count_marches;
            real_result = glad_glGetQueryObjectuiv;
            glad_glGetQueryObjectuiv = available;
            glad_glGetQueryObjectui64v = elapsed;
            timer_ready = true;
            elapsed_ns = 250000;
            reduced(s);
            live_failures(s);
            timing(s);
            neighbour(s);
            timer_ready = blocked = false;
            LiveCell view;
            view.data.set_volume_stride_override(1);
            auto fig = build(s);
            auto& fi = detail::FigureAccess::impl(*fig);
            auto snap = fi.host_frame();
            marches = 0;
            const auto first = view.frame(*snap);
            check(marches == 1, "volume: first live frame marches");
            const auto second = view.frame(*snap);
            check(marches == 1 && same_render(first, second), "volume: unchanged live cell restores without marching");
            marches = 0;
            const auto one = view.frame(*snap, false), two = view.frame(*snap, false);
            check(marches == 2 && same_render(first, one) && same_render(first, two), "volume: both exports march");
            view.hint = true;
            const auto tooltip = view.frame(*snap);
            view.hint = false;
            check(render_differs(tooltip, first) && same_render(first, view.frame(*snap)) && marches == 2,
                  "volume: a hint appears and vanishes over a kept picture");

            // The independent reference renderer never uses the live picture cache.
            LiveCell fresh;
            const auto changed = [&](const FigureSnapshot& now, const std::string& name, const FigureLayout* fl = nullptr) {
                fresh.w = view.w;
                fresh.h = view.h;
                fresh.scale = view.scale;
                fresh.data.set_peel_layers_override(view.data.peel_layers_override());
                const auto expected = fresh.frame(now, false, fl);
                const auto before = marches;
                const auto live = view.frame(now, true, fl);
                const auto after = marches;
                const auto kept = view.frame(now, true, fl);
                check(after > before && marches == after && same_render(live, expected) && same_render(kept, expected),
                      "volume: live miss then hit match fresh: " + name);
            };
            {
                LiveCell failed;
                glad_glCheckFramebufferStatus = no_picture;
                refused = false;
                const auto fallback = failed.frame(*snap);
                glad_glCheckFramebufferStatus = original_status;
                check(refused && !failed.data.kept_cells() && same_render(first, fallback),
                      "volume: refused picture target falls back to an ordinary draw");
                failed.data.set_volume_stride_override(1);
                failed.frame(*snap);
                refused = false;
                failed.data.set_volume_stride_override(4);
                glad_glCheckFramebufferStatus = no_picture;
                const auto small_failure = failed.frame(fi.build_figure_snapshot());
                glad_glCheckFramebufferStatus = original_status;
                check(refused && failed.data.volume_stride() == 1 && !failed.data.volume_pending() &&
                      same_render(first, small_failure), "volume: failed ray grid uses full resolution");
                clock_supported = false;
                LiveCell untimed;
                const auto warm = fi.build_figure_snapshot();
                untimed.frame(warm);
                const bool moderate = untimed.data.volume_stride() == 2;
                for (int i = 0; i < 129 && untimed.data.volume_pending(); ++i) untimed.frame(warm);
                const auto before = marches;
                check(moderate && !untimed.data.volume_pending() && same_render(first, untimed.frame(warm)) && marches == before,
                      "volume: a zero-bit timer still permits refinement and reuse");
                clock_supported = true;
            }
            {
                LiveCell streamed;
                auto movie = build(s);
                auto& model = detail::FigureAccess::impl(*movie);
                auto panel = movie->add_subplot3d(1, 1, 1);
                timer_ready = true;
                elapsed_ns = 250000;
                streamed.frame(model.build_figure_snapshot());
                const int cold = streamed.data.volume_stride();
                panel->set_volume_data(0, s.field.values);
                const auto still = model.build_figure_snapshot();
                streamed.frame(still);
                check(cold == 3 && streamed.data.volume_stride() == 1 && !streamed.data.volume_pending(),
                      "volume: continuous uploads still learn the ray cost");
                streamed.frame(still);
                streamed.data.discard_pictures();
                streamed.w += 10;
                streamed.frame(still);
                check(streamed.data.volume_stride() == 1, "volume: first resize after rest remembers cost per ray");
                timer_ready = false;
                elapsed_ns = 9000000;
            }
            auto ax = fig->add_subplot3d(1, 1, 1);
            fi.edit_box.update3d(snap->axes[0].slot.cell_id, [&](AxesEdit3D& e) {
                e.camera = Camera3D{.azimuth = 130, .elevation = 30};
                e.camera_seen = snap->axes[0].snap3d()->camera_stamp;
            });
            snap = fi.host_frame();
            changed(*snap, "panel orbit");
            auto opts = ax->volume_options(0);
            opts.cmap = Colormap::Hot;
            fi.edit_box.update3d(snap->axes[0].slot.cell_id, [&](AxesEdit3D& e) { e.volumes.push_back({0, opts}); });
            snap = fi.host_frame();
            changed(*snap, "pending panel appearance");
            check(view.data.volume_uploads() == 1, "volume: hits leave the field resident for the next camera");
            fi.apply_edits_and_publish();
            const auto update = [&](const std::string& name) { changed(fi.build_figure_snapshot(), name); };
            ax->set_view(32, 22);
            update("camera setter");
            ax->set_xlim(-0.8, 0.9);
            update("limits");
            ax->set_zscale(Scale::Symlog, {.linthresh = 0.1});
            update("scale");
            ax->set_axis_visible(true).grid(true);
            update("axis visibility");
            ax->set_box_style({.pane_color = Color::Red});
            update("pane style");
            fig->set_background(Color::Blue);
            update("background");
            fig->set_margins({.left = 41});
            update("position");
            auto values = s.field.values;
            std::ranges::reverse(values);
            ax->set_volume_data(0, values);
            update("data");
            opts.opacity = {{0, 0.08f}};
            ax->set_volume_options(0, opts);
            update("options");
            auto plane = ax->plane(PlaneOrientation::YZ, 0, {.alpha = 0.6f});
            plane->heatmap(std::vector<double>(4), {-1, 1}, {-1, 1}, 2, 2);
            update("add plane");
            plane->set_offset(-0.2);
            update("plane position");
            plane->set_heatmap_data(0, std::vector<double>{0, 1, 1, 0}, {-1, 1}, {-1, 1}, 2, 2);
            update("plane data");
            ax->set_zorder(plane->id(), 1);
            update("zorder");
            ax->remove_plane(plane->id());
            update("removed object");
            snap = fi.host_frame();
            changed(*snap, "earlier published view");
            view.w += 9;
            changed(*snap, "window size");
            view.scale = 1.5f;
            changed(*snap, "display scale");
            view.scale = 2;
            changed(*snap, "supersample");
            auto measure = measure_figure(*snap);
            measure.cells.front().title += 22;
            const auto layout = compute_figure_layout(*snap, measure, view.w, view.h);
            changed(*snap, "refit without publication", &layout);
            changed(*snap, "end refit");
            view.data.set_peel_layers_override(-1);
            if (!std::getenv("SEXTANT_PEEL_LAYERS")) changed(*snap, "peel setting");
            auto unstamped = *snap;
            unstamped.generation = 0;
            marches = 0;
            view.frame(unstamped);
            view.frame(unstamped);
            check(marches == 2 && !view.data.kept_cells(), "volume: no generation never hits");
            update("restored generation");
            ax->set_volume_visible(0, false);
            view.frame(fi.build_figure_snapshot());
            check(!view.data.kept_cells(), "volume: hiding releases the picture");
            ax->set_volume_visible(0, true);
            update("shown again");
            ax->cla();
            view.frame(fi.build_figure_snapshot());
            check(!view.data.kept_cells(), "volume: clearing releases the picture");
            const auto other = build(s);
            changed(detail::FigureAccess::impl(*other).build_figure_snapshot(), "another figure");
            auto mixed = Figure::create();
            const auto& d = s.field;
            auto right = mixed->add_subplot3d(1, 2, 2);
            right->volume(d.x, d.y, d.z, d.values);
            auto left = mixed->add_subplot3d(1, 2, 1);
            left->surface(PlaneOrientation::XY, d.x, d.y, std::vector<double>(d.x.size() * d.y.size()));
            changed(detail::FigureAccess::impl(*mixed).build_figure_snapshot(), "neighbour without a volume");
            check(view.data.kept_cells() == 1 && !blocked, "volume: only one cell kept, no wait on a busy GPU timer");
            outline(detail::FigureAccess::impl(*mixed).build_figure_snapshot(), left->cell_id(), right->cell_id());
            auto linked = Figure::create({.subplot_col_gap = 8, .theme = PanelTheme::Dark});
            auto a = linked->add_subplot(1, 3, 1);
            linked->add_subplot(1, 3, 2)->sharex(*a);
            linked->add_subplot3d(1, 3, 3)->volume(d.x, d.y, d.z, d.values);
            changed(detail::FigureAccess::impl(*linked).build_figure_snapshot(), "dark panels and linked neighbours");
            a->set_xlim(-500, 500);
            const auto limits = detail::FigureAccess::impl(*linked).build_figure_snapshot();
            const auto before_limits = marches;
            const auto live = view.frame(limits);
            const auto after_limits = marches;
            check(before_limits == after_limits && same_render(live, view.frame(limits, false)),
                  "volume: shared limits outside the cell do not invalidate it");
            {
                LiveCell spill;
                spill.w = W;
                spill.h = H;
                spill.data.set_volume_stride_override(1);
                auto pair = Figure::create();
                auto below = pair->add_axes({0, 0, 0.45, 1});
                below->set_axis_visible(false);
                pair->add_axes3d({0.5, 0, 0.5, 1})->set_axis_visible(false).volume(d.x, d.y, d.z, d.values);
                auto& impl = detail::FigureAccess::impl(*pair);
                const auto base = spill.frame(impl.build_figure_snapshot());
                below->text("HH", Pos::pixels(212), Pos::fraction(0.5), {.fontsize = 28, .color = {1, 0, 0, 1}});
                const auto over = impl.build_figure_snapshot();
                const auto expected = spill.frame(over, false);
                const auto shown = spill.frame(over);
                below->set_cell_zorder(1);
                const auto raised = impl.build_figure_snapshot();
                check(render_differs(base, expected) && same_render(shown, expected) &&
                      same_render(spill.frame(raised), spill.frame(raised, false)),
                      "volume: live pictures never hide or retain a neighbour's overhanging annotation");
            }
            view.data.set_peel_layers_override(0);
            view.scale = 1;
            slow_picture(view, s);
            view.w = 127;
            view.h = 111;
            view.scale = 1.25f;
            scene_order(bench, s, view);
            check(!early_strip, "volume: no strip scissor while staging lookup tables");
            check(glGetError() == GL_NO_ERROR, "volume: no GL errors after live reuse and strips");
        }

        void scene_order(Bench& bench, Scene s, LiveCell& strips) {
            const char* env = std::getenv("SEXTANT_PEEL_LAYERS");
            const bool peeling = !env || std::atoi(env) > 0;
            // Strip boundaries depend on the passes drawn, not the field values or camera.
            // Check one scene per path; use the independent marcher for the numerical sweeps.
            const auto compare = [&](const std::string& name, const Scene& scene, double tolerance = 0.012) {
                if (peeling) bench.compare(name, scene, tolerance);
            };
            tiled(strips, s, 0, "empty first peel");
            tiled(strips, crowded(), 0, "batches");
            sorted_fallback(peeling);
            s.wall = 0.6f;
            tiled(strips, s, -1, "whole objects");
            auto fig = build(s);
            int ink = 0;
            const double error = bench.error(bench.draw(*fig), *fig, s, ink);
            check(ink > 40 && (peeling ? error < 0.015 : error > 0.06),
                  "volume: translucent surface inside (whole-object control with peeling off), worst " + std::to_string(error));
            // Force the entire medium in front, even on a peeling renderer.
            Scene whole = s;
            whole.opts.zorder = 1;
            auto control = build(whole);
            check(bench.error(bench.draw(*control), *control, s, ink) > 0.06,
                  "volume: a whole-object draw fails the same surface oracle");
            bench.compare("higher zorder ignores the surface depth", whole);
            tiled(strips, whole, 0, "higher zorder");
            if (peeling) bench.data.set_peel_layers_override(1);
            compare("tail after the last allowed peel", s);
            tiled(strips, s, peeling ? 1 : -1, "tail");
            if (peeling) {
                bench.data.set_peel_layers_override(-1);
                check(bench.error(bench.draw(*fig), *fig, s, ink) > 0.06, "volume: force whole objects between two peels");
                bench.data.set_peel_layers_override(1);
            }
            compare("peeling resumes at the same size after whole objects", s);
            check(glGetError() == GL_NO_ERROR, "volume: depth copy still valid after whole objects");
            s.wall = 0;
            s.plane = 0.55f;
            s.camera = {.azimuth = 28, .elevation = 17, .projection = Projection::Perspective, .fov = 60};
            compare("plane through material in perspective", s, 0.016);
            if (peeling) bench.data.set_peel_layers_override(4);
            s.wall = 1;
            compare("peeled plane before an opaque blocker", s, 0.016);
            s.wall = 0.45f;
            compare("material between plane and surface", s, 0.016);
            s.extra.push_back({grid({-0.8, -0.61, 0.1, 1}, steps(1, -1, 6), {-1, 0, 1},
                                    [](double x, double y, double z) { return 1.1 + x * y + z * 0.15; }),
                               {.cmap = Colormap::Hot, .vmin = 0.2f, .vmax = 2, .norm = ColorNorm::log(),
                                .opacity = {{0.1, 0.04f}, {2, 0.23f}}, .opacity_depth = 0.17f}});
            compare("overlapping grids cut by two layers", s, 0.02);
            tiled(strips, s, peeling ? 4 : -1, "overlapping grids cut by two layers");
            s.wall = s.plane = 0;
            compare("overlapping grids without peels", s, 0.018);
            s.opts.opacity = {{0, 1}};
            compare("solid material dominates a mixture", s, 0.025);
            bench.data.set_peel_layers_override(0);

            const std::vector<double> ends{-1, 1};
            const auto uniform = [&](double c) { return grid(ends, ends, ends, [=](double, double, double) { return c; }); };
            Scene dense{.field = uniform(0), .opts = {.cmap = Colormap::Gray, .vmax = 1, .opacity = {{0, 1}}}, .steps = 32};
            dense.extra.push_back({uniform(1), dense.opts});
            compare("two solid fields share the color", dense);
            std::swap(dense.field, dense.extra.front().field);
            compare("solid tie in reverse order", dense);
            dense.opts.opacity = dense.extra.front().opts.opacity = {{0, 0.5f}};
            dense.opts.opacity_depth = 1e-35f;
            dense.extra.front().opts.opacity_depth = 1e-36f;
            compare("dense finite media keep their relative weights", dense);

            dense.opts.opacity_depth = 0.1f;
            dense.extra.front().opts.opacity_depth = std::numeric_limits<float>::max();
            std::swap(dense.field, dense.extra.front().field);
            dense.extra.front().field.x = {-2, 2}; // longest side times opacity depth exceeds float range
            compare("maximum opacity depth last", dense);
            std::swap(dense.field, dense.extra.front().field);
            std::swap(dense.opts, dense.extra.front().opts);
            compare("maximum opacity depth first", dense);

            Scene flush{.field = uniform(1), .opts = {.cmap = Colormap::Gray, .vmax = 1, .opacity = {{0, 1}}},
                        .camera = {.azimuth = 22, .elevation = 13, .fov = 60}, .plane = 0.55f, .steps = 64};
            for (const auto projection : {Projection::Orthographic, Projection::Perspective}) {
                flush.camera.projection = projection;
                const std::string view = projection == Projection::Perspective ? "perspective" : "ortho";
                for (double face : {-0.25, 0.4, 0.75}) {
                    flush.plane_x = flush.field.x.back() = face;
                    compare(view + " plane flush with solid face at " + std::to_string(face), flush);
                }
                Scene boundary = flush;
                boundary.plane_x = 0.4;
                boundary.field = grid({-1, boundary.plane_x, 1}, ends, ends,
                                      [](double x, double, double) { return x == 1 ? kNaN : 1.0; });
                compare(view + " plane between empty and solid cells", boundary);
                // Renderers round the sheet's depth differently at each slope.
                Scene turned = flush;
                turned.plane_x = turned.field.x.back() = 0.4;
                for (const double azimuth : {-40.0, -20.0, 5.0, 30.0, 45.0})
                    for (const double elevation : {-18.0, 8.0, 30.0}) {
                        turned.camera.azimuth = azimuth;
                        turned.camera.elevation = elevation;
                        compare(view + " flush plane seen from " + std::to_string(static_cast<int>(azimuth)) + ", " +
                                std::to_string(static_cast<int>(elevation)), turned);
                    }
            }

            if (!peeling) return;
            Scene nine = crowded();
            auto many = build(nine);
            nine.opts.zorder = 1;
            for (auto& m : nine.extra) if (m.field.x.back() == 1) m.opts.zorder = 1;
            const double batched = bench.error(bench.draw(*many), *many, nine, ink);
            check(ink > 40 && batched < 0.015, "volume: nearest eight together over the ninth, worst " + std::to_string(batched));
        }

        bool wait_frames(const Figure& fig, unsigned long long frames) {
            const auto drew = [&] { return fig.frame_stats().frames >= frames; };
            if (pump_runs_here()) pump_until(drew, 10.0);
            else {
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
                while (!drew() && std::chrono::steady_clock::now() < deadline)
                    std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            return drew();
        }

        // Intercept only the volume fragment sources. Keep the real driver
        // compile and error log, including when a window owns the context.
        PFNGLSHADERSOURCEPROC original_source = nullptr;
        std::atomic<int> single_builds{0}, multi_builds{0};
        std::atomic<bool> reject_volume{false};
        thread_local GLuint last_shader = 0, failed_vertex = 0, failed_fragment = 0;

        void APIENTRY volume_source(GLuint shader, GLsizei n, const GLchar* const* text, const GLint* lengths) {
            if (n == 1 && !lengths) {
                const std::string_view src(text[0]);
                if (src.find("#define CAPACITY ") != std::string_view::npos) {
                    if (src.find("#define CAPACITY 1") != std::string_view::npos) ++single_builds;
                    else ++multi_builds;
                    if (reject_volume) {
                        failed_vertex = last_shader;
                        failed_fragment = shader;
                        const char* bad = "#version 410 core\n#error volume_test\n";
                        original_source(shader, 1, &bad, nullptr);
                        return;
                    }
                }
            }
            last_shader = shader;
            original_source(shader, n, text, lengths);
        }

        void volume_programs() {
            struct Restore {
                ~Restore() { glad_glShaderSource = original_source; }
            } restore;
            original_source = glad_glShaderSource;
            glad_glShaderSource = volume_source;
            single_builds = multi_builds = 0;
            reject_volume = false;
            const Scene one{.field = grid({-1, 1}, {-1, 1}, {-1, 1}, blob), .wall = 0.5f};
            const char* env = std::getenv("SEXTANT_PEEL_LAYERS");
            const bool peel = !env || std::atoi(env) != 0;
            const auto compile_error = [](auto draw) {
                try { draw(); } catch (const std::runtime_error& e) {
                    const std::string_view text(e.what());
                    constexpr std::string_view prefix = "shader compile error: ";
                    return text.starts_with(prefix) && text.size() > prefix.size();
                }
                return false;
            };
            {
                GLContext ctx({.width = W, .height = H, .title = "layout_test", .visible = false});
                Bench bench;
                bench.draw(*build(one, false));
                check(single_builds == 0 && multi_builds == 0, "volume: a surface alone builds neither program");
                bench.draw(*build(one));
                bench.draw(*build(one));
                check(single_builds == 1 && multi_builds == 0, "volume: first use builds only the single program once");
                bench.draw(*build(crowded()));
                check(single_builds == 1 && multi_builds == (peel ? 1 : 0), "volume: only joint marches need the multi program");

                Bench fresh;
                reject_volume = true;
                glViewport(2, 3, 17, 29);
                check(compile_error([&] { fresh.draw(*build(one)); }), "volume: rejected fragment reports the driver error");
                int viewport[4]{};
                glGetIntegerv(GL_VIEWPORT, viewport);
                check(viewport[0] == 2 && viewport[1] == 3 && viewport[2] == 17 && viewport[3] == 29,
                      "volume: a failed export restores the caller's viewport");
                check(failed_vertex && failed_fragment && !glIsShader(failed_vertex) && !glIsShader(failed_fragment),
                      "volume: fragment failure releases both shaders");

                // The joint program needs to know if peel allocation worked.
                // Neither that probe nor a rejected shader may change bindings.
                Scene two = one;
                two.extra.push_back({one.field, one.opts});
                const auto scene = detail::FigureAccess::impl(*build(two)).build_figure_snapshot();
                const auto layout = compute_figure_layout(scene, W, H);
                const auto& cell = layout.cells.front();
                GLuint read = 0, texture = 0;
                glGenFramebuffers(1, &read);
                glBindFramebuffer(GL_READ_FRAMEBUFFER, read);
                glGenTextures(1, &texture);
                glBindTexture(GL_TEXTURE_2D, texture);
                check(compile_error([&] {
                    fresh.data.draw_scene3d(*scene.axes[0].snap3d(), cell.box3d->proj, cell.frame, W, H);
                }), "volume: joint scene propagates a failed compile");
                const auto& range = scene.axes[0].snap3d()->volumes.front().field->linear;
                const auto [lo, hi] = std::ranges::minmax(one.field.values);
                check(range.lo == lo && range.hi == hi,
                      "volume: the automatic range is ready even when the shader is refused");
                GLint target = 0, bound = 0;
                glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &target);
                glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
                check(static_cast<GLuint>(target) == read && static_cast<GLuint>(bound) == texture,
                      "volume: failed preflight restores the read target and texture binding");
                glDeleteTextures(1, &texture);
                glDeleteFramebuffers(1, &read);
            }

            auto fig = build(one);
            check(compile_error([&] { fig->render_rgba(); }), "volume: headless export rethrows the driver error");
            const auto caller = std::this_thread::get_id();
            std::atomic<int> messages{0}, off_thread{0};
            auto previous = Figure::set_message_handler([&](std::string_view message) {
                constexpr std::string_view prefix = "shader compile error: ";
                const auto at = message.find(prefix);
                if (at == std::string_view::npos || message.size() == at + prefix.size()) return;
                if (std::this_thread::get_id() != caller) ++off_thread;
                ++messages;
            });
            single_builds = multi_builds = 0;
            auto ax = fig->add_subplot3d(1, 1, 1);
            ax->volume(one.field.x, one.field.y, one.field.z, one.field.values);
            fig->show(false);
            check(wait_frames(*fig, 3) && messages == 0 && (peel ? multi_builds : single_builds) == 1,
                  "volume: live rejection queues a diagnostic and never retries on later frames");
            fig->dispatch_events();
            check(messages == 1 && off_thread == 0, "volume: live diagnostic delivered once on caller");
            check(compile_error([&] { fig->render_rgba(); }), "volume: open-window export rethrows the driver error");
            ax->set_volume_visible(0, false).set_volume_visible(1, false);
            fig->refresh();
            check(wait_frames(*fig, fig->frame_stats().frames + 2) && fig->is_open() && !fig->render_rgba().pixels.empty(),
                  "volume: window still refreshes and exports without volumes");
            fig->close();
            check(!fig->is_open() && messages == 1 && off_thread == 0 && single_builds + multi_builds == 2,
                  "volume: clean close after one live and one export failure");
            Figure::set_message_handler(std::move(previous));
        }

        void volume_bytes() {
            GLContext ctx({.width = W, .height = H, .title = "layout_test", .visible = false});
            // At 96 bytes a one-channel 8x3x2 texture just fits. A hole adds
            // a channel: only the longest axis needs to shrink, to four pairs.
            Scene s{.field = {steps(-1, 1, 8), {-1, 0, 1}, {-1, 1}, {}},
                    .camera = {.azimuth = 76, .elevation = 20}};
            for (int x : {7, 1, 3, 1, 10, 2, 4, 2}) for (int y : {1, 0, 3}) for (int z : {0, 2})
                s.field.values.push_back(x + y + z);
            auto fig = build(s);
            std::vector<std::string> warnings;
            Bench limited(96);
            limited.data.set_export_warnings(&warnings);
            check(same_render(Bench{}.draw(*fig), limited.draw(*fig)) && warnings.empty(),
                  "volume: exact byte limit with one channel needs no reduction");
            s.field.values[6] = kNaN; // second sample of the first pair, not the one at the endpoint
            auto ax = fig->add_subplot3d(1, 1, 1);
            ax->set_volume_data(0, s.field.values);
            Scene averaged = s;
            averaged.field = {{-1, -2.0 / 7, 2.0 / 7, 1}, s.field.y, s.field.z, {}};
            for (int x : {4, 2, 6, 3}) for (int y : {1, 0, 3}) for (int z : {0, 2})
                averaged.field.values.push_back(x + y + z);
            averaged.field.values[0] = kNaN;
            averaged.opts.vmin = 1;
            averaged.opts.vmax = 15;
            int ink = 0;
            const auto img = limited.draw(*fig);
            const double error = limited.error(img, *fig, averaged, ink);
            check(ink > 40 && error < 0.015, "volume: two-channel budget and a hole in a block, worst " + std::to_string(error));
            check(warnings.size() == 1 && warnings[0].find("8x3x2") != std::string::npos &&
                  warnings[0].find("4x3x2") != std::string::npos, "volume: byte warning gives both sizes");
            averaged.field.values[0] = 8;
            check(limited.error(img, *fig, averaged, ink) > 0.06, "volume: ignoring a non-finite sample fails the oracle");

            // A large finite neighbour of the hole disappears with its block.
            // Scaling half floats to it would round every surviving mean to zero.
            s.field.values[0] = 1e20;
            averaged.field.values[0] = kNaN;
            averaged.opts.norm = ColorNorm::log();
            ax->set_volume_data(0, s.field.values).set_volume_options(0, averaged.opts);
            const double log_error = limited.error(limited.draw(*fig), *fig, averaged, ink);
            check(ink > 40 && log_error < 0.015, "volume: log store scales to surviving averages, worst "
                  + std::to_string(log_error));
        }

        // Lower just the driver's 3D limit, including on the export and window threads.
        PFNGLGETINTEGERVPROC original_integer = nullptr;
        thread_local bool fail_preparation = false;
        void APIENTRY small_textures(GLenum name, GLint* value) {
            if (name == GL_MAX_3D_TEXTURE_SIZE && fail_preparation) throw std::bad_alloc();
            if (name == GL_MAX_3D_TEXTURE_SIZE) *value = 4;
            else original_integer(name, value);
        }

        void volume_means() {
            GLContext ctx({.width = W, .height = H, .title = "layout_test", .visible = false});
            Bench bench;
            const auto repeated = [](std::initializer_list<double> block) {
                VolumeData field{steps(-1, 1, 4 * static_cast<int>(block.size())), {-1, 1}, {-1, 1}, {}};
                for (int i = 0; i < 4; ++i)
                    for (double v : block) field.values.insert(field.values.end(), 4, v);
                return field;
            };
            const Scene zero{.field = repeated({1, 1, -2}),
                             .opts = {.vmin = 0.1f, .vmax = 1, .norm = ColorNorm::log(), .opacity = {{1, 1}}}};
            check(same_render(bench.draw(*build(zero)), bench.draw(*build(zero, false))),
                  "volume: a cancelling block is exactly zero and invisible on log");

            const Scene tiny{.field = repeated({-1e-50, 1e-50})};
            auto fig = build(tiny);
            int ink = 0;
            const Scene middle{.field = repeated({0.5}), .opts = {.vmax = 1, .opacity = {{0.5, 0.15f}}}};
            const auto error = bench.error(bench.draw(*fig), *fig, middle, ink);
            check(ink > 40 && error < 0.012, "volume: tiny full range puts constant means at ramp midpoint, worst "
                  + std::to_string(error));

            Scene huge{.field = repeated({1.6e308, 1.7e308})};
            fig = build(huge);
            const auto overflow = bench.error(bench.draw(*fig), *fig, middle, ink);
            check(ink > 40 && overflow < 0.012, "volume: a finite block mean survives sum overflow, worst "
                  + std::to_string(overflow));

            // Each axis intersects the view but has just one valid log sample.
            const Axis log{0.1, 1, Scale::Log};
            const Scene flat{.field = {{-1, 1}, {-1, 1}, {-1, 1}, std::vector<double>(8, 7)}, .axes = {log, log, log}};
            fig = build(flat);
            const auto snap = detail::FigureAccess::impl(*fig).build_figure_snapshot();
            const auto& range = snap.axes[0].snap3d()->volumes.front().field->linear;
            bench.draw(*fig);
            bench.draw(*fig);
            check(range.lo == 7 && range.hi == 7, "volume: automatic range is ready even with zero drawn extent");
        }

        PFNGLTEXIMAGE3DPROC original_image = nullptr;
        std::atomic<int> texture_attempts{0};
        std::atomic<bool> refuse_texture{false};
        void APIENTRY refuse_level(GLenum target, GLint level, GLint format, GLsizei w, GLsizei h, GLsizei d,
                                   GLint border, GLenum layout, GLenum type, const void* pixels) {
            if (d == 4) { // only the reduced field
                ++texture_attempts;
                if (refuse_texture) return;
            }
            original_image(target, level, format, w, h, d, border, layout, type, pixels);
        }

        void volume_upload_failure() {
            const VolumeOptions opts{.cmap = Colormap::Gray, .vmax = 1, .opacity = {{0, 0.12f}}};
            const Scene pair{.field = grid(steps(-1, 1, 8), {-1, 1}, {-1, 1},
                                           [](double, double y, double) { return 0.5 + y * 0.4; }), .opts = opts,
                             .extra = {{{{-1, 1}, {-1, 1}, {-1, 1}, std::vector<double>(8, 0.7)}, opts}}};
            constexpr std::string_view refusal = "Cannot draw volume 8x2x2: the graphics driver refused its texture.";
            const auto texture_error = [&](auto draw) {
                try { draw(); } catch (const std::runtime_error& e) { return refusal == e.what(); }
                return false;
            };
            struct Restore {
                ~Restore() { glad_glTexImage3D = original_image; }
            } restore;
            original_image = glad_glTexImage3D;
            glad_glTexImage3D = refuse_level;
            const auto caller = std::this_thread::get_id();
            std::atomic<int> messages{0}, off_thread{0};
            auto previous = Figure::set_message_handler([&](std::string_view message) {
                if (message != refusal) return;
                if (std::this_thread::get_id() != caller) ++off_thread;
                ++messages;
            });
            {
                GLContext ctx({.width = W, .height = H, .title = "layout_test", .visible = false});
                const auto survivor = Bench{}.draw(*build(pair, false));
                const auto both = Bench{}.draw(*build(pair));
                auto fig = build(pair);
                auto ax = fig->add_subplot3d(1, 1, 1);
                auto events = EventChannel::create();
                Bench bench;
                std::vector<std::string> warnings;
                bench.data.set_export_warnings(&warnings);
                texture_attempts = 0;
                refuse_texture = true;
                check(texture_error([&] { bench.draw(*fig); }) && warnings.empty() && !events->has_pending(),
                      "volume: a missing texture fails export without a reduction warning");
                const auto partial = bench.live(*fig, *events);
                bench.live(*fig, *events);
                bench.live(*fig, *events);
                check(!bench.data.kept_cells(), "volume: never keep a picture with a refused field");
                check(texture_attempts == 2 && messages == 0 && warnings.empty() && same_render(partial, survivor),
                      "volume: export refusal does not block live; only one live attempt, other field drawn");
                events->dispatch();
                check(messages == 1, "volume: repeated live refusals queue one driver message with the original size");

                ax->set_volume_options(0, {});
                bench.live(*fig, *events);
                const auto snapshot = detail::FigureAccess::impl(*fig).build_figure_snapshot();
                const auto& range = snapshot.axes[0].snap3d()->volumes.front().field->linear;
                check(range.lo == 0.5 - 0.4 && range.hi == 0.5 + 0.4,
                      "volume: switching to automatic seeds the range even for a refused field");
                ax->set_volume_visible(0, false);
                bench.live(*fig, *events);
                ax->set_volume_visible(0, true).set_volume_options(0, {.vmin = 0.1f, .vmax = 1, .norm = ColorNorm::log()});
                bench.live(*fig, *events);
                ax->set_volume_options(0, opts);
                bench.live(*fig, *events);
                events->dispatch();
                check(texture_attempts == 3 && messages == 2, "volume: refusal survives hiding and is per store kind");
                check(texture_error([&] { bench.draw(*fig); }) && texture_attempts == 4,
                      "volume: a live refusal does not suppress the next export attempt");
                refuse_texture = false;
                const auto retry = bench.draw(*fig);
                check(warnings.size() == 1 && texture_attempts == 5 && same_render(retry, both),
                      "volume: a failed export retries and reports reduction on success");

                ax->set_volume_data(0, pair.field);
                fail_preparation = true; // inject at the size query, before staging or creating a GL name
                bool escaped = false;
                try { bench.live(*fig, *events); } catch (const std::bad_alloc&) { escaped = true; }
                fail_preparation = false;
                bench.live(*fig, *events);
                check(!escaped && events->has_pending() && texture_attempts == 5,
                      "volume: live allocation failure queues a message instead of escaping or retrying");
                events->dispatch();
            }

            auto live = build(pair);
            messages = 0;
            texture_attempts = 0;
            refuse_texture = true;
            live->show(false);
            check(wait_frames(*live, 3) && texture_attempts == 1 && messages == 0,
                  "volume: a window does not retry a refused texture on subsequent frames");
            live->dispatch_events();
            check(messages == 1 && off_thread == 0 && texture_error([&] { live->render_rgba(); }),
                  "volume: a window export throws the same error delivered on the caller");
            refuse_texture = false;
            check(!live->render_rgba().pixels.empty() && texture_attempts == 3,
                  "volume: the next window export succeeds");
            live->add_subplot3d(1, 1, 1)->set_volume_data(0, pair.field);
            live->refresh();
            check(wait_frames(*live, live->frame_stats().frames + 2) && texture_attempts == 4,
                  "volume: replacing the live field enables one fresh upload");
            live->close();
            check(messages == 1 && off_thread == 0, "volume: refused exports do not add live messages");
            Figure::set_message_handler(std::move(previous));
        }

        void volume_limits() {
            // The x blocks have lengths 1,2,2,2 and the z blocks 1,2,1,2.
            // Their means differ from both decimation and interpolation at the new knots.
            Scene s{.field = {{100, 60, 40, 10, 4, 2, 1}, {-1, 0.3, 1}, {-10, -6, -2, 0, 1, 10}, {}},
                    .axes = {Axis{1, 100, Scale::Log}, Axis{}, Axis{-10, 10, Scale::Symlog}},
                    .camera = {.azimuth = 62, .elevation = 17}};
            for (int x : {2, 9, 1, 4, 6, 12, 2}) for (int y : {0, 2, 1}) for (int z : {1, 5, 3, 2, 9, 1})
                s.field.values.push_back(x + y + z);
            Scene averaged = s;
            averaged.field = {{100, 50, 7, 1}, s.field.y, {-10, -4, 0, 10}, {}};
            for (int x : {2, 5, 5, 7}) for (int y : {0, 2, 1}) for (int z : {1, 4, 2, 5})
                averaged.field.values.push_back(x + y + z);
            averaged.opts.vmin = 2;
            averaged.opts.vmax = 23;
            auto fig = build(s);
            auto ax = fig->add_subplot3d(1, 1, 1);
            const auto full = fig->render_rgba();
            auto fits = build(averaged);
            const auto unchanged = fits->render_rgba();
            const auto caller = std::this_thread::get_id();
            std::atomic<int> count{0}, off_thread{0};
            auto previous = Figure::set_message_handler([&](std::string_view message) {
                if (message.find("7x3x6") == std::string_view::npos || message.find("4x3x4") == std::string_view::npos) return;
                if (std::this_thread::get_id() != caller) ++off_thread;
                ++count;
            });
            struct Restore {
                ~Restore() { glad_glGetIntegerv = original_integer; }
            } restore;
            original_integer = glad_glGetIntegerv;
            glad_glGetIntegerv = small_textures;
            volume_means();
            volume_upload_failure();
            check(same_render(unchanged, fits->render_rgba()) && count == 0, "volume: exact axis limit keeps every sample");
            const auto reduced = fig->render_rgba();
            check(count == 1 && off_thread == 0, "volume: headless size warning names both shapes on caller");
            const auto read = ax->volume_data(0);
            check(read.x == s.field.x && read.y == s.field.y && read.z == s.field.z && read.values == s.field.values,
                  "volume: read-back keeps every coordinate and value after reduction");
            fig->render_rgba();
            ax->set_camera({.azimuth = -30, .elevation = 10}).set_volume_options(0, {.norm = ColorNorm::log()});
            fig->render_rgba();
            check(count == 1, "volume: repeat export, camera and store changes do not repeat the warning");
            ax->set_volume_data(0, s.field.values);
            fig->render_rgba();
            check(count == 2, "volume: replacing values re-arms the size warning");
            {
                GLContext ctx({.width = W, .height = H, .title = "layout_test", .visible = false});
                Bench bench;
                int ink = 0;
                auto original = build(s);
                const double error = bench.error(reduced, *original, averaged, ink);
                check(ink > 40 && error < 0.015, "volume: block means on descending log and uneven symlog axes, full range, worst "
                      + std::to_string(error));
                check(bench.error(full, *original, averaged, ink) > 0.06, "volume: unreduced field fails the block-mean oracle");
                bench.draw(*original);
                auto axes = original->add_subplot3d(1, 1, 1);
                axes->set_camera({.azimuth = 20, .elevation = 30}).set_volume_options(0, {.alpha = 0.6f});
                bench.draw(*original);
                check(bench.data.volume_uploads() == 1, "volume: orbit and alpha reuse the averaged texture");
            }
            count = 0;
            auto live = build(s);
            auto axes = live->add_subplot3d(1, 1, 1);
            live->show(false);
            check(wait_frames(*live, 3) && count == 0, "volume: live size warning waits for delivery");
            live->dispatch_events();
            check(count == 1 && off_thread == 0, "volume: repeated frames queue one size warning on the caller");
            axes->set_volume_data(0, s.field); // no refresh: only the window export sees this field
            live->render_rgba();
            check(count == 1, "volume: window export queues the new field's warning");
            live->close();
            check(count == 2 && off_thread == 0, "volume: close delivers the window export's size warning on caller");
            Figure::set_message_handler(std::move(previous));
        }

        void batch_warning() {
            const auto caller = std::this_thread::get_id();
            std::atomic<int> count{0}, off_thread{0};
            auto previous = Figure::set_message_handler([&](std::string_view message) {
                if (message.find("volumes") == std::string_view::npos) return;
                if (std::this_thread::get_id() != caller) ++off_thread;
                ++count;
            });
            const char* env = std::getenv("SEXTANT_PEEL_LAYERS");
            const int expected = env && std::atoi(env) == 0 ? 0 : 1;
            Scene clipped = crowded();
            clipped.extra.back().field.x = {1.1, 1.5};
            auto fig = build(clipped);
            auto ax = fig->add_subplot3d(1, 1, 1);
            ax->set_volume_visible(8, false);
            fig->render_rgba();
            check(count == 0, "volume: eight visible fields need no warning");
            ax->set_volume_visible(8, true);
            fig->render_rgba();
            check(count == 0, "volume: a ninth field outside the limits needs no warning");
            ax->set_xlim(-1, 2);
            fig->render_rgba();
            check(count == expected, "volume: widening the limits warns only if batching");
            fig->render_svg();
            check(count == expected && off_thread == 0, "volume: no duplicate warning across exports");

            count = 0;
            auto live = build(crowded());
            live->show(false);
            check(wait_frames(*live, 1) && count == 0, "volume: live draw queues without calling the handler");
            live->close();
            check(count == expected && off_thread == 0, "volume: live-only warning delivered on close");

            count = 0;
            auto window = build(crowded());
            auto axes = window->add_subplot3d(1, 1, 1);
            axes->set_volume_visible(0, false);
            window->show(false);
            axes->set_volume_visible(0, true); // no refresh: only the export sees nine
            window->render_rgba();
            check(count == 0, "volume: window export queues without calling the handler");
            window->close();
            check(count == expected && off_thread == 0, "volume: window export warning delivered on close");
            Figure::set_message_handler(std::move(previous));
        }

        void wide_pieces() {
            const double decades[]{1e-300, 1e300};
            const auto log_axis = volume_pieces(decades, decades[0], decades[1], 1, {Scale::Log});
            check(log_axis.size() == 1 && std::abs(log_axis[0].k - 600 * std::log(10.0)) < 1e-4,
                  "volume: log interpolation stays finite across 600 decades");
            const double clustered[]{-1e308, 0, 1, 1e308};
            const auto kept = volume_pieces(clustered, -1e308, 1e308, 1, {});
            check(kept.size() == 2 && kept[0].cell == 0 && kept[1].cell == 2 && kept[0].p1 == kept[1].p0,
                  "volume: collapsed knots leave no zero-width piece and retain original cell indices");
            // The cell width overflows even when clipping makes the view span finite.
            for (double end : {1.0, 1e308}) for (double half : {end, end / 2}) {
                for (bool descending : {false, true}) for (bool inverted : {false, true}) {
                    const double first = descending ? end : -end, lo = inverted ? half : -half;
                    const double axis[]{first, -first};
                    const auto pieces = volume_pieces(axis, lo, -lo, 2, {});
                    // Allow subdivision at zero, but require continuous coverage and
                    // the original cell's interpolation fractions, not the clipped cell's.
                    const double slope = (descending == inverted ? 0.5 : -0.5) * (half / end);
                    float next = -1;
                    bool ok = true;
                    for (const auto& p : pieces) {
                        ok &= p.cell == 0 && p.k == 0 && p.p0 == next && p.p1 > p.p0 &&
                              std::abs(p.f0 - (0.5 + slope * p.p0)) < 1e-6 &&
                              std::abs(p.f1 - (0.5 + slope * p.p1)) < 1e-6;
                        next = p.p1;
                    }
                    check(ok && next == 1, std::string("volume: linear pieces cover ") +
                          (end == 1 ? "unit" : "wide") + (half == end ? " full" : " clipped") +
                          (descending ? " descending" : " ascending") + (inverted ? " inverted" : " normal"));
                }
            }
        }

        void rendered() {
            GLContext ctx({.width = W, .height = H, .title = "layout_test", .visible = false});
            Bench bench;
            const auto even = steps(-1, 1, 12);
            const Scene base{.field = grid(even, even, even, blob)};

            {   // Uniform material seen square on: 1 - (1 - a)^(L / D) exactly.
                const std::vector<double> ends{-1, 1};
                Scene s{.field = grid(ends, ends, ends, [](double, double, double) { return 0.5; }),
                        .opts = {.vmin = 0, .vmax = 1, .opacity = {{0.5, 0.06f}}},
                        .camera = {.azimuth = 0, .elevation = 0}, .side = {0.5, 1, 1}};
                auto fig = build(s);
                const auto shot = bench.draw(*fig);
                const Triple img = pixel(shot, W / 2, H / 2), paper = pixel(shot, 0, 0);
                const double hide = 1 - std::pow(1 - 0.06, 5.0); // half the longest side, D a tenth of it
                const std::uint8_t* c = colormaps::get(Colormap::Viridis) + 4 * 127;
                bool ok = true;
                for (std::size_t k = 0; k < 3; ++k) ok &= std::abs(img[k] - (hide * c[k] / 255.0 + (1 - hide) * paper[k])) < 0.006;
                check(ok, "volume: a uniform block follows the opacity formula");

                s.opts.opacity = {{0.5, 1.0f}};
                fig = build(s);
                const Triple solid = pixel(bench.draw(*fig), W / 2, H / 2);
                ok = true;
                for (std::size_t k = 0; k < 3; ++k) ok &= std::abs(solid[k] - c[k] / 255.0) < 0.006;
                check(ok, "volume: alpha 1 is solid");
            }

            // Rescale only the coordinates. Clipping x makes its unclipped length
            // twice the other sides, so a lost extent changes the opacity too.
            for (double half : {1.0, 0.5}) {
                Scene unit{.field = grid({1, -1}, {-1, 1}, {-1, 1}, [](double x, double y, double z) {
                               return 0.5 + 0.25 * x + 0.125 * y - 0.0625 * z;
                           }), .opts = {.vmax = 1}};
                unit.axes[0] = {-half, half};
                Scene wide = unit;
                for (auto& axis : wide.axes) {
                    axis.lo *= 1e308;
                    axis.hi *= 1e308;
                }
                for (auto* axis : {&wide.field.x, &wide.field.y, &wide.field.z})
                    for (double& v : *axis) v *= 1e308;
                const auto reference = bench.draw(*build(unit));
                check(render_differs(reference, bench.draw(*build(unit, false))),
                      "volume: the reference gradient draws visible material");
                check(same_render(reference, bench.draw(*build(wide))), half == 1
                      ? "volume: [-1e308, 1e308] renders like [-1, 1]"
                      : "volume: clipped wide grid preserves interpolation and opacity depth");
            }

            bench.compare("orthographic", base);
            Scene s = base;
            s.camera = {.azimuth = 35, .elevation = 20, .projection = Projection::Perspective, .fov = 60};
            bench.compare("perspective", s);

            // From inside: aim behind the centre so the eye lands in the box.
            s.camera = {.azimuth = 0, .elevation = 0, .target = {-0.45, 0, 0}, .zoom = 1,
                        .projection = Projection::Perspective, .fov = 120};
            {
                auto fig = build(s);
                const auto layout = compute_figure_layout(detail::FigureAccess::impl(*fig).build_figure_snapshot(), W, H);
                const Vec3 eye = layout.cells[0].box3d->proj.eye_point();
                check(std::abs(eye.x) < 0.5 && std::abs(eye.y) < 0.5 && std::abs(eye.z) < 0.5,
                      "volume: the inside camera is inside (x " + std::to_string(eye.x) + ")");
            }
            bench.compare("camera inside the box", s);

            s = base;
            s.side = {1, 0.6, 0.4};
            s.opts.alpha = 0.7f;
            s.opts.opacity_depth = 0.04f;
            bench.compare("box aspect, alpha and opacity depth", s);

            s = base;
            s.field = grid({1, 0.7, 0.1, -0.2, -0.9, -1}, {-1, -0.95, 0, 0.3, 1}, steps(1, -1, 7), blob);
            bench.compare("uneven and descending axes", s);

            s = base;
            s.axes[0] = {0.5, -0.6};
            s.axes[2] = {1.4, -0.3};
            bench.compare("inverted limits that clip", s);

            s = base;
            s.field = grid({-1, 0.01, 0.1, 0.5, 2, 30, 100}, even, steps(1, 1000, 9),
                           [](double x, double y, double z) { return std::sin(x / 9) + y + std::log10(z); });
            s.axes[0] = {0.02, 100, Scale::Log};
            s.axes[2] = {1, 1000, Scale::Log, {.base = 2}};
            bench.compare("log axes", s);
            s.axes[0] = {100, 0.02, Scale::Log};
            bench.compare("inverted log axis", s);

            s = base;
            s.field = grid({-100, -20, -3, 0.5, 4, 60, 100}, even, even,
                           [](double x, double y, double z) { return std::tanh(x / 20) + y * z; });
            s.axes[0] = {-100, 100, Scale::Symlog, {.linthresh = 2}};
            bench.compare("symlog axis", s);

            s = base;
            s.field.values[(6 * 12 + 6) * 12 + 6] = kNaN;
            s.field.values[(2 * 12 + 9) * 12 + 4] = std::numeric_limits<double>::infinity();
            bench.compare("holes at samples that are not finite", s, 0.02);

            s = base;
            s.wall = 1;
            bench.compare("opaque sheet inside", s);
            controller();
            keep_picture(bench, base);

            // Norms, with a curve whose bends fall inside cells.
            s = base;
            s.opts.opacity = {{0.1, 0.0f}, {0.35, 0.6f}, {0.4, 0.05f}, {0.9, 0.3f}};
            bench.compare("opacity curve", s);
            s.opts.vmin = 0.8f;
            s.opts.vmax = 0.2f;
            bench.compare("reversed color range", s);
            s.opts.vmin = s.opts.vmax = 0;
            s.opts.norm = ColorNorm::two_slope(0.25f);
            bench.compare("two-slope norm", s);
            s.opts.norm = ColorNorm::boundaries({0.05, 0.2, 0.5, 0.6, 0.95});
            s.steps = 2500;
            bench.compare("boundary norm", s, 0.02);

            s = base;
            s.field = grid(even, even, even, [](double x, double y, double z) {
                return 1e5 * std::pow(10, 5 * (blob(x, y, z) - 1)) - (z > 0.8 ? 1e5 : 0);
            });
            s.opts.norm = ColorNorm::log();
            s.steps = 2500;
            bench.compare("log norm over five decades", s, 0.02);

            {   // One linear field at two resolutions is one picture.
                const auto ramp = [](double x, double y, double z) { return x + 0.5 * y - z; };
                Scene coarse{.field = grid(steps(-1, 1, 3), steps(-1, 1, 3), steps(-1, 1, 3), ramp)};
                Scene fine{.field = grid(steps(-1, 1, 41), steps(-1, 1, 41), steps(-1, 1, 41), ramp)};
                auto a = build(coarse), b = build(fine);
                const auto ia = bench.draw(*a), ib = bench.draw(*b);
                int worst = 0;
                for (std::size_t i = 0; i < ia.pixels.size(); ++i) worst = std::max(worst, std::abs(ia.pixels[i] - ib.pixels[i]));
                check(worst <= 2, "volume: resampling a field keeps the picture (worst " + std::to_string(worst) + "/255)");
            }

            // Appearance edits send no field; data does.
            auto fig = build(base);
            auto ax = fig->add_subplot3d(1, 1, 1); // the one build() made
            const auto before = bench.draw(*fig);
            const auto uploads = bench.data.volume_uploads();
            Scene other = base;
            other.opts.opacity_depth = 0.12f;
            int inked = 0;
            check(bench.error(before, *fig, other, inked) > 0.03, "volume: a wrong opacity depth is caught");
            auto o = ax->volume_options(0);
            o.vmin = 0.2f;
            o.vmax = 0.7f;
            o.opacity = {{0.2, 0.1f}, {0.6, 0.4f}};
            o.norm = ColorNorm::two_slope(0.3f);
            ax->set_volume_options(0, o);
            check(render_differs(before, bench.draw(*fig)) && bench.data.volume_uploads() == uploads,
                  "volume: range, norm and curve edits upload no field");
            auto& fi = detail::FigureAccess::impl(*fig);
            const auto snap = fi.host_frame();
            o.opacity = {{0.2, 0.8f}, {0.5, 0.05f}};
            fi.edit_box.update3d(snap->axes[0].slot.cell_id, [&](AxesEdit3D& e) { e.volumes.push_back({0, o}); });
            fi.host_frame();
            fi.apply_edits_and_publish();
            bench.draw(*fig);
            check(ax->volume_options(0).opacity == o.opacity && bench.data.volume_uploads() == uploads,
                  "volume: a replayed panel curve keeps the uploaded field");
            auto values = base.field.values;
            std::ranges::reverse(values);
            ax->set_volume_data(0, values);
            bench.draw(*fig);
            check(bench.data.volume_uploads() == uploads + 1, "volume: new values upload once");
            ax->set_volume_visible(0, false);
            check(same_render(bench.draw(*fig), bench.draw(*build(base, false))), "volume: hidden draws nothing");
        }

        void picking() {
            // Look down x from the positive end. The short hot interval beats
            // the much longer stretch of smoke, not the other way around.
            const std::vector<double> ends{-1, 1};
            const Camera3D camera{.azimuth = 0, .elevation = 0};
            const auto pick = [](const Scene& s, double y = 0.3, double z = -0.4) {
                const auto fig = build(s);
                const auto shot = detail::FigureAccess::impl(*fig).build_figure_snapshot();
                const auto layout = compute_figure_layout(shot, W, H);
                const auto& proj = layout.cells[0].box3d->proj;
                const auto q = proj.project(s.axes[0].lo, y, z);
                return find_pick3d(*shot.axes[0].snap3d(), proj, q.x, q.y);
            };
            const auto volume = [](const auto& hit, std::size_t object, std::size_t sample) {
                return hit && hit->kind == PickKind::Volume && hit->object == object && hit->element == sample;
            };
            const Scene core{.field = grid({1, 0.26, 0.24, 0.22, -1}, ends, ends,
                                           [](double x, double, double) { return x == 0.24 ? 1.0 : 0.0; }),
                             .opts = {.opacity = {{0, 0.012f}, {1, 0.85f}}}, .camera = camera};
            check(volume(pick(core), 0, 10) && !pick(core, 1.1), "volume pick: hot core in uneven smoke and a miss");
            auto s = core;
            s.axes[0] = {-1e308, 1e308};
            for (double& x : s.field.x) x *= 1e308;
            check(volume(pick(s), 0, 10), "volume pick: the same hot core wins across an overflowing span");
            s = core;
            s.wall = 0.8f;
            const auto above = pick(s);
            s.field.x = {-0.1, -0.26, -0.3, -0.4, -1};
            const auto behind = pick(s);
            check(volume(above, 0, 10) && behind && behind->kind == PickKind::Surface,
                  "volume pick: a surface behind the core loses, one in front wins");
            s.opts.zorder = 1;
            check(volume(pick(s), 0, 10), "volume pick: a higher group beats a nearer surface");

            // Half a box before the sheet, D = half a box: hide exactly
            // curve * alpha there. The back half alone must not tip the vote.
            s = core;
            s.wall = 0.8f;
            s.opts = {.opacity = {{0, 0.1f}}, .opacity_depth = 0.5f, .alpha = 0.49f};
            const auto faint = pick(s);
            s.opts.alpha = 0.51f;
            check(faint && faint->kind == PickKind::Surface && volume(pick(s), 0, 2),
                  "volume pick: the five percent cutoff is at the answering surface");
            s.opts.alpha = 0.25f;
            s.opts.zorder = 1;
            const auto lower = pick(s);
            s.opts.alpha = 0.26f;
            check(lower && lower->kind == PickKind::Surface && volume(pick(s), 0, 2),
                  "volume pick: under five percent through the whole group falls through to the next");

            s = core;
            s.opts.opacity = {{0, 0.03f}};
            s.opts.opacity_depth = 1;
            s.extra = {{s.field, {.opacity = {{0, 0.04f}}, .opacity_depth = 1}}};
            const auto together = pick(s);
            s.extra[0].opts.visible = false;
            check(volume(together, 1, 2) && !pick(s), "volume pick: two faint fields together answer, hidden one does not");
            s.extra[0].opts = {.opacity = {{0, 1}}};
            s.opts.opacity = {{0, 0.99f}};
            check(volume(pick(s), 1, 2), "volume pick: a solid beats even dense material at the same point");
            s = core;
            s.extra = {{s.field, {.opacity = {{0, 0.6f}}}}};
            check(volume(pick(s), 1, 2), "volume pick: the foreground attenuates a hotter point in another field");

            s = core;
            s.opts.opacity = {{0, 1}};
            s.axes[0] = {-0.5, 0.99}; // 1 nearer, but clipped
            const auto clipped = pick(s);
            s.axes[0] = {0.99, -0.5};
            check(volume(clipped, 0, 6) && volume(pick(s), 0, 14),
                  "volume pick: nearest visible sample at either end of inverted, clipped limits");
            s.axes[0] = {0.5, 0.9};
            const auto between = pick(s);
            s.axes[0] = {2, 3};
            check(volume(between, 0, 2) && !pick(s), "volume pick: no sample in view versus no field in view");
            s = core;
            s.field = grid(ends, {-1, 0, 1}, ends, [](double, double, double) { return 1.; });
            s.field.values[0] = kNaN;
            check(volume(pick(s, 0.8), 0, 10) && !pick(s, -0.8), "volume pick: a single NaN empties its entire cell");

            // Pick before drawing, then replace values without changing the grid.
            // A stale automatic range makes the second field transparent.
            {
                s = core;
                s.opts = {.opacity_depth = 0.02f};
                auto fig = build(s);
                auto ax = fig->add_subplot3d(1, 1, 1);
                const auto hit = [&] {
                    const auto shot = detail::FigureAccess::impl(*fig).build_figure_snapshot();
                    const auto layout = compute_figure_layout(shot, W, H);
                    const auto& proj = layout.cells[0].box3d->proj;
                    const auto q = proj.project(0, 0.3, -0.4);
                    return find_pick3d(*shot.axes[0].snap3d(), proj, q.x, q.y);
                };
                const auto first = hit();
                for (auto& value : s.field.values) value -= 20;
                ax->set_volume_data(0, s.field.values);
                check(volume(first, 0, 10) && volume(hit(), 0, 10), "volume pick: automatic range follows a fresh field");
            }

            // An edit on a snapshot bypasses the public setters. Each range
            // belongs to the data, not to whichever options were last checked.
            for (bool explicit_range : {true, false}) {
                s = core;
                s.field = grid({-2, 3, 8}, ends, ends, [](double x, double, double) { return x; });
                s.opts = explicit_range ? VolumeOptions{.vmin = 1, .vmax = 4} : VolumeOptions{};
                const auto shot = detail::FigureAccess::impl(*build(s)).build_figure_snapshot();
                auto v = shot.axes[0].snap3d()->volumes.front();
                const auto before = volume_coloring(v);
                v.opts = {};
                if (!explicit_range) v.opts.norm = ColorNorm::log();
                const auto after = volume_coloring(v);
                if (explicit_range)
                    check(before.vmin == 1 && before.vmax == 4 && after.vmin == -2 && after.vmax == 8,
                          "volume: snapshot switches from explicit to the field's automatic range");
                else
                    check(before.vmin == -2 && before.vmax == 8 && after.vmin == 3 && after.vmax == 8 &&
                          after.kind == ColorNorm::Kind::Log, "volume: snapshot switches to the positive range");
            }

            // The second band's width overflows double. Zero is halfway
            // across it, at 3/4 of the ramp. At depth 4 this hides 6.2%;
            // incorrectly putting zero at the band's start hides only 4%.
            s = core;
            s.field = grid(ends, ends, ends, [](double, double, double) { return 0.; });
            s.opts = {.norm = ColorNorm::boundaries({-1.2e308, -1e308, 1e308}), .opacity_depth = 4};
            const auto transfer = volume_transfer(s.opts, {0, 0, s.opts.norm}, {.scale = 1e308});
            check(transfer.curve.back()[0] == 2 && volume(pick(s), 0, 6),
                  "volume pick: a band wider than double has a finite ramp and a visible midpoint");

            // At 45 degrees the eye is 1.707 box units from the sheet,
            // near = 0.001 times that. Eight depth steps span about 0.00081
            // box units here, or 0.00163 in x, well above the distance guard.
            s.camera = {.azimuth = 0, .elevation = 0, .projection = Projection::Perspective, .fov = 45};
            s.wall = 1;
            s.opts = {.opacity = {{0, 1}}};
            s.field.x = {-1, 0.0014};
            const auto inside = pick(s, 0, 0);
            s.field.x.back() = 0.0019;
            const auto outside = pick(s, 0, 0);
            check(inside && inside->kind == PickKind::SurfaceTri && outside && outside->kind == PickKind::Volume,
                  "volume pick: only a solid beyond the perspective depth allowance beats the sheet");

            // A narrow peak in a single cell at x=20. Interpolation in
            // decades instead of data puts it near x=2.4. The nearest
            // sample in drawn space is 100, not 1 (and likewise for y).
            s = core;
            s.field = grid({1, 100}, {1, 100}, ends, [](double x, double, double) { return x; });
            s.axes[0] = s.axes[1] = {1, 100, Scale::Log};
            s.opts = {.opacity = {{16, 0}, {20, 0.9f}, {24, 0}}};
            const auto log = pick(s, 20);
            s.opts.norm = ColorNorm::boundaries({30, 80});
            check(volume(log, 0, 6) && !pick(s, 20), "volume pick: thin peak on log axes, masked outside the bands");
            s.axes[0] = {-100, 100, Scale::Symlog};
            s.field.x = {-100, 100};
            s.field.values = {-100, -100, -100, -100, 100, 100, 100, 100};
            s.opts = {.norm = ColorNorm::log(), .opacity = {{5, 0}, {20, 1}, {60, 0}}};
            check(volume(pick(s, 20), 0, 6), "volume pick: positive log-norm peak across a symlog threshold");

            s = core;
            s.field = grid({-1, 0, 0.3, 0.5, 0.7, 1}, ends, ends, [](double, double, double) { return 1.; });
            s.opts.opacity = {{0, 1}};
            s.camera = {.azimuth = 0, .elevation = 0, .target = {-0.45, 0, 0},
                        .projection = Projection::Perspective, .fov = 120};
            // Eye x = 2 * (0.5 + 0.5 / tan(60 degrees) - 0.45) in data units, about 0.68.
            check(volume(pick(s, 0.1, -0.1), 0, 18), "volume pick: the first solid sample in front of an inside eye");
        }

        void model() {
            const std::vector<double> x{0, 1}, y{5, 3, 2}, z{-1, 4}, v{0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, kNaN};
            auto fig = Figure::create({.width = W, .height = H});
            auto ax = fig->add_subplot3d(1, 1, 1);
            const auto throws = [](auto&& f) {
                try { f(); } catch (const std::invalid_argument&) { return true; }
                return false;
            };
            const auto rejects = [&](VolumeOptions o) { return throws([&] { ax->volume(x, y, z, v, o); }); };
            const double inf = std::numeric_limits<double>::infinity();
            check(throws([&] { ax->volume(std::vector{0.0}, y, z, v); }) &&
                  throws([&] { ax->volume(std::vector{0.0, 0.0}, y, z, v); }) &&
                  throws([&] { ax->volume(std::vector{0.0, inf}, y, z, v); }) &&
                  throws([&] { ax->volume(x, std::vector<double>{0, 2, 1}, z, v); }) &&
                  throws([&] { ax->volume(x, y, z, x); }), "volume: a bad grid throws");
            check(rejects({.opacity = {{1, 0.1f}, {1, 0.2f}}}) && rejects({.opacity = {{2, 0.1f}, {1, 0.2f}}}) &&
                  rejects({.opacity = {{kNaN, 0.1f}}}) && rejects({.opacity = {{inf, 0.1f}}}) &&
                  rejects({.opacity = {{1, 1.1f}}}) && rejects({.opacity = {{1, -0.1f}}}) &&
                  rejects({.opacity = {{1, std::numeric_limits<float>::quiet_NaN()}}}) &&
                  rejects({.opacity_depth = 0}) && rejects({.opacity_depth = -1}) &&
                  rejects({.opacity_depth = std::numeric_limits<float>::infinity()}), "volume: bad options throw");
            check(ax->volume_count() == 0, "volume: a throw adds nothing");

            ax->volume(x, y, z, v, {.opacity = {{1, 0.5f}}, .colorbar = true, .name = "rho", .zorder = 2});
            const auto d = ax->volume_data(0);
            check(ax->volume_count() == 1 && d.x == x && d.y == y && d.z == z && d.values.size() == v.size() &&
                  std::equal(v.begin(), v.end() - 1, d.values.begin()) && std::isnan(d.values.back()),
                  "volume: data reads back");
            const auto o = ax->volume_options(0);
            check(o.name == "rho" && o.zorder == 2 && o.opacity == std::vector<VolumeOpacity>{{1, 0.5f}} &&
                  ax->volume_visible(0), "volume: options read back");
            check(throws([&] { ax->set_volume_data(0, x); }) &&
                  throws([&] { ax->set_volume_data(0, VolumeData{x, y, x, x}); }) &&
                  throws([&] { ax->set_volume_options(0, {.opacity_depth = 0}); }) &&
                  ax->volume_data(0).x == x && ax->volume_options(0).name == "rho", "volume: a failed setter changes nothing");

            const auto shot = [&] { return detail::FigureAccess::impl(*fig).build_figure_snapshot(); };
            const auto layout = compute_figure_layout(shot(), W, H);
            const auto& tf = layout.cells[0].box3d->proj.transform();
            check(tf.xmin <= 0 && tf.xmax >= 1 && tf.ymin <= 2 && tf.ymax >= 5 && tf.zmin <= -1 && tf.zmax >= 4,
                  "volume: limits hold the whole grid");
            check(layout.cells[0].colorbars.size() == 1, "volume: colorbar shown");
            const auto first = shot();
            const std::vector<double> next(v.size(), 3.0);
            ax->set_volume_data(0, next);
            const auto second = shot();
            check(first.axes[0].snap3d()->volumes[0].data_stamp != second.axes[0].snap3d()->volumes[0].data_stamp &&
                  first.axes[0].snap3d()->volumes[0].id == second.axes[0].snap3d()->volumes[0].id &&
                  first.axes[0].snap3d()->volumes[0].values[1] == 1.0,
                  "volume: new values take a new stamp, keep the id and leave old snapshots alone");

            VolumeOptions long_curve;
            for (int i = 0; i < 16384; ++i) long_curve.opacity.push_back({static_cast<double>(i), 0.2f});
            ax->set_volume_options(0, long_curve);
            long_curve.opacity.push_back({16384, 0.3f});
            check(rejects(long_curve) && ax->volume_count() == 1, "volume: curve past the texture width adds nothing");
            check(throws([&] { ax->set_volume_options(0, long_curve); }) && ax->volume_options(0).opacity.size() == 16384,
                  "volume: a refused curve leaves a maximum-size curve intact");
        }
        void histogram_sampling() {
            using namespace volume_curve;
            constexpr std::size_t budget = 256 * 512, depth = 513;
            std::vector<std::size_t> indices, repeat;
            sample_indices(budget * depth, [&](std::size_t i) { indices.push_back(i); });
            sample_indices(budget * depth, [&](std::size_t i) { repeat.push_back(i); });
            std::array<bool, depth> slices{};
            bool stratified = indices.size() == budget;
            for (std::size_t j = 0; j < indices.size(); ++j) {
                stratified &= indices[j] / depth == j;
                slices[indices[j] % depth] = true;
            }
            check(stratified && indices == repeat && std::ranges::all_of(slices, [](bool b) { return b; }),
                  "volume histogram: deterministic samples cover every z slice of a 256 x 512 x 513 grid");
            indices.clear();
            sample_indices(budget + 17, [&](std::size_t i) { indices.push_back(i); });
            bool exact = indices.size() == budget;
            for (std::size_t j = 0; j < indices.size(); ++j)
                exact &= indices[j] >= j + j * 17 / budget && indices[j] < j + 1 + (j + 1) * 17 / budget;
            check(exact, "volume histogram: one sample in each stratum even when the count does not divide evenly");
        }

        void curve_editor() {
            using namespace volume_curve;
            const auto log = ColorNorm::log();
            const auto two = ColorNorm::two_slope(2);
            const auto bands = ColorNorm::boundaries({1, 2, 100});
            const ValueColoring vc(1, 100, log), split(0, 10, two), steps(0, 1, bands);
            check(std::abs(position(vc, 10) - 0.5) < 1e-12 && std::abs(value_at(vc, 0.5) - 10) < 1e-12 &&
                  !std::isfinite(position(vc, -1)), "volume curve: log coordinates and masking");
            check(position(split, 6) == 0.75 && value_at(split, 0.25) == 1 && position(steps, 51) == 0.75 &&
                  value_at(steps, 0.25) == 1.5, "volume curve: straight through two-slope and unequal bands");
            check(bar_color_index(steps, Colormap::Twilight, 0.75) == 0 &&
                  bar_color_index(steps, Colormap::Viridis, 0.75) == 255,
                  "volume histogram: the last boundary band wraps only on a cyclic map");
            const ValueColoring wide(-DBL_MAX, DBL_MAX);
            check(position(wide, 0) == 0.5 && value_at(wide, 0.5) == 0, "volume curve: finite extreme range");
            const Points outside{{-1, 0}, {3, 1}};
            const auto clipped = visible_curve(outside, {1, 0});
            check(clipped.size() == 2 && clipped.front() == VolumeOpacity{0, 0.5f} &&
                  clipped.back() == VolumeOpacity{1, 0.25f}, "volume curve: clip segments through reversed limits");
            const auto masked = visible_curve(Points{{-2, 0}, {-1, 1}}, vc);
            check(masked.front().alpha == 1 && masked.back().alpha == 1,
                  "volume curve: with no positive point log uses the last opacity");
            const auto flat = visible_curve(Points{{0, 0}, {10, 1}}, {5, 5});
            check(flat.front().alpha == 0.5f && flat.back().alpha == 0.5f,
                  "volume curve: evaluate the curve at the field's only value");
            auto points = ramp(vc);
            check(points == std::vector<VolumeOpacity>{{1, 0}, {100, 0.3f}} &&
                  ramp({3, 3}).size() == 1 && ramp({3, 1}).front().alpha == 0.3f,
                  "volume curve: default, constant and descending ranges");
            check(insert(points, {10, 0.5f}) && !insert(points, {10, 1}) && !insert(points, {NAN, 0}) &&
                  !insert(points, {20, 1.5f}), "volume curve: reject duplicate and invalid insertions");
            check(hit(points, vc, 0.51, 0.5, 0.02, 0.03) == 1 && hit(points, vc, 0.51, 0.6, 0.02, 0.03) == -1,
                  "volume curve: hit within a handle only");
            check(move_point(points, 1, {100, 2}) && points[1] == VolumeOpacity{std::nextafter(100., 1.), 1} &&
                  move_point(points, 1, {0, -1}) && points[1] == VolumeOpacity{std::nextafter(1., 100.), 0},
                  "volume curve: stop one double from neighbours and clamp alpha");
            check(!move_point(points, 1, {NAN, 1}) && !move_point(points, 1, {2, NAN}) &&
                  !volume_opacity_error(points).message, "volume curve: nonfinite input never damages the curve");
            check(insert(points, {-10, 0.1f}) && remove_point(points, 0) && points.front().value == 1,
                  "volume curve: an off-scale point can be removed");
            points = {{1, 0.5f}};
            check(remove_point(points, 0) && points.empty() && !remove_point(points, 0),
                  "volume curve: removing the last restores automatic");
            for (int i = 0; i < 16384; ++i) points.push_back({static_cast<double>(i), 1});
            check(!insert(points, {20000, 0}) && points.size() == 16384, "volume curve: texture width limit");

            auto fig = Figure::create();
            auto ax = fig->add_subplot3d(1, 1, 1);
            const double grid[]{0, 1}, data[]{-1, 0, 1, 10, 10, 100, NAN, INFINITY};
            ax->volume(grid, grid, grid, data, {.vmin = 1, .vmax = 5});
            auto& fi = detail::FigureAccess::impl(*fig);
            const auto start = fi.host_frame();
            const auto& p = start->axes[0].snap3d()->volumes[0];
            check(!p.field->histogram && p.field->linear.lo == -1 && p.field->positive.lo == 1 &&
                  p.field->positive.hi == 100, "volume: both ranges ready without building the panel histogram");
            const auto& hist = histogram(p);
            const auto linear = bars(p, {-1, 100}), decades = bars(p, vc);
            check(std::accumulate(linear.begin(), linear.end(), 0u) == 6 && linear.front() == 2 && linear.back() == 1 &&
                  decades.front() == 1 && decades[decades.size() / 2] == 2 && decades.back() == 1 &&
                  std::accumulate(decades.begin(), decades.end(), 0u) == 4,
                  "volume: histogram ignores nonfinite and counts positive values by decade");
            ax->set_volume_options(0, {.norm = log});
            fi.apply_edits_and_publish();
            check(&histogram(fi.host_frame()->axes[0].snap3d()->volumes[0]) == &hist,
                  "volume: histogram cached across norm and snapshot changes");
            ax->set_volume_data(0, std::vector<double>(8, 3));
            fi.apply_edits_and_publish();
            const auto next = fi.host_frame();
            const auto& changed = next->axes[0].snap3d()->volumes[0];
            check(!changed.field->histogram && bars(changed, {3, 3}).front() == 8,
                  "volume: a new field builds its own histogram on demand");
            ax->set_volume_data(0, std::vector<double>{0, 0.25, 0.5, 0.5, 0.5, 0.75, 1, 1e6});
            fi.apply_edits_and_publish();
            const auto zoom = bars(fi.host_frame()->axes[0].snap3d()->volumes[0], {0, 1});
            check(zoom.front() == 1 && zoom[zoom.size() / 2] == 3 && zoom.back() == 1 &&
                  std::accumulate(zoom.begin(), zoom.end(), 0u) == 7,
                  "volume: narrow limits still resolve the distribution next to an outlier");
        }
    } // namespace

    void test_volume() {
        histogram_sampling();
        curve_editor();
        model();
        picking();
        wide_pieces();
        rendered();
        volume_programs();
        batch_warning();
        volume_limits();
        volume_bytes();
    }
}
