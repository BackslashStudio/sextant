// Exports with no window open. The context is windowless on Linux and macOS,
// a hidden window on Windows. Neither path may disturb the caller's GL state.
//
// The gate is here: the same figure through both paths is the same picture.
// Part of sextant_layout_test; see layout_test.h.
#include "layout_test.h"
#include "figure_impl.h"
#include "nanovg.h"
#include "platform/platform.h"
#include "renderer/fbo_readback.h"
#include "window_broker.h"
#include "window_thread.h"

#include <glad/glad.h>
#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>
#include <cstdlib>
#include <future>
#if !defined(_WIN32)
#include <cerrno>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace lt {
    using namespace sextant;

    namespace {
        constexpr int W = 420, H = 320;

        void render_png(const FigureSnapshot& fs, bool headless, const std::string& path) {
            GLContext ctx({
                .width = W, .height = H, .title = "layout_test",
                .visible = false, .resizable = false, .headless = headless
            });
            RenderDevice dev;
            DataRenderer data;
            export_figure_png(dev, data, fs, path, W, H, 1);
        }

        // With windowless GL disabled, program creation counts full renderer
        // setups even when a driver reuses context handles.
        PFNGLCREATEPROGRAMPROC create_program;
        int programs = 0;
        GLuint APIENTRY count_program() {
            ++programs;
            return create_program();
        }

        struct CountPrograms {
            CountPrograms() { create_program = std::exchange(glad_glCreateProgram, count_program); }
            ~CountPrograms() { glad_glCreateProgram = create_program; }
        };

        // Compare the SVG markup exactly and the embedded PNGs by the same
        // renderer-specific pixel rule as a standalone export.
        bool same_svg_groups(const std::string& a, const std::string& b, int groups) {
            constexpr std::string_view prefix = "data:image/png;base64,";
            std::size_t i = 0, j = 0;
            for (int n = 0; n < groups; ++n) {
                const auto p = a.find(prefix, i), q = b.find(prefix, j);
                if (p == a.npos || q == b.npos || a.compare(i, p - i, b, j, q - j) != 0) return false;
                const auto expected = svg_image(a, p);
                if (expected.pixels.empty() || !same_render(expected, svg_image(b, q))) return false;
                i = a.find('"', p);
                j = b.find('"', q);
                if (i == a.npos || j == b.npos) return false;
            }
            return a.find(prefix, i) == a.npos && a.compare(i, a.npos, b, j, b.npos) == 0;
        }

        void test_svg_batch() {
            auto fig = Figure::create({.width = 480, .height = 260});
            const std::vector<double> x{0, 1};
            for (int i : {1, 2}) {
                auto ax = fig->add_subplot3d(1, 2, i);
                for (int z : {1, 2, 3}) ax->scatter3d(x, x, x, {.zorder = z});
            }
            const int base = live_window_count();
            platform::set_offscreen_gl_enabled(false);
            const CountPrograms count;
            programs = 0;
            (void)fig->render_svg(SvgExportOptions{}.vectorize());
            check(programs == 0, "headless: an all-vector SVG creates no renderer");
            auto one = Figure::create();
            one->add_subplot3d(1, 1, 1)->scatter3d(x, x, x);
            (void)one->render_svg();
            const int single = std::exchange(programs, 0);
            const auto result = fig->render_svg();
            platform::set_offscreen_gl_enabled(true);
            int images = 0;
            for (auto pos = result.svg.find("<image "); pos != std::string::npos;
                 pos = result.svg.find("<image ", pos + 1)) ++images;
            check(single > 0 && programs == single && images == 6 && !result.report.raster_fallback &&
                  live_window_count() == base, "headless: six groups in two cells use one hidden SVG session");
        }

#if !defined(_WIN32)
        void test_fork_export() {
            auto f = Figure::create({.width = 160, .height = 120});
            f->axes()->line(std::vector<double>{0, 1}, std::vector<double>{1, 0});
            (void)f->render_rgba();
            constexpr int threw = 2;
            alarm(30); // bound the parent export too
            const pid_t child = fork();
            if (child == 0) {
                alarm(10); // inherited worker or driver locks must not hang the suite
                try {
                    (void)f->render_png();
                    _exit(1);
                } catch (const std::runtime_error& e) {
                    const std::string_view message = e.what();
                    _exit(message.find("fork()") != std::string_view::npos &&
                          message.find("'spawn'") != std::string_view::npos &&
                          message.find("'forkserver'") != std::string_view::npos &&
                          message.find("exec") != std::string_view::npos ? threw : 3);
                } catch (...) {
                    _exit(4);
                }
            }
            int status = 0;
            pid_t waited = -1;
            if (child > 0) {
                do { waited = waitpid(child, &status, 0); } while (waited < 0 && errno == EINTR);
            }
            check(child > 0 && waited == child && WIFEXITED(status) && WEXITSTATUS(status) == threw,
                  "headless: fork child promptly rejects GL export with start-method guidance");
            check(!f->render_png().empty(), "headless: parent can still export after fork");
            alarm(0);
        }
#endif

        void test_cold_svg() {
            // On macOS this is a native CGL context, unknown to GLFW. Make
            // the first export need the broker even on a machine with CGL.
            GLContext host({.width = 64, .height = 64, .title = "host", .visible = false,
                            .headless = platform::has_offscreen_gl});
            glViewport(7, 9, 31, 23);
            const int base = live_window_count();
            platform::set_offscreen_gl_enabled(false);
            auto f = Figure::create();
            const std::vector<double> x{0, 1};
            f->add_subplot3d(1, 1, 1)->line3d(x, x, x);
            const auto svg = f->render_svg();
            int vp[4]{};
            glGetIntegerv(GL_VIEWPORT, vp);
            check(!svg.report.raster_fallback && svg.svg.find("<image ") != std::string::npos,
                  "headless: cold SVG can use a hidden window with an assisting caller");
            check(vp[0] == 7 && vp[1] == 9 && vp[2] == 31 && vp[3] == 23,
                  "headless: hidden window creation preserves the caller's native context");
            check(live_window_count() == base, "headless: SVG hands back the hidden window before returning");

            // load_gl keeps the host's table. Fail RenderDevice construction
            // *after* acquiring a context, not the draw itself.
            const int version = GLAD_GL_VERSION_4_1;
            GLAD_GL_VERSION_4_1 = 0;
            bool threw = false;
            try {
                (void)f->render_svg();
            } catch (const std::runtime_error& e) {
                threw = std::string_view(e.what()).find("RenderDevice") != std::string_view::npos;
            }
            GLAD_GL_VERSION_4_1 = version;
            platform::set_offscreen_gl_enabled(true);
            check(threw, "headless: SVG propagates renderer initialization errors");
            check(live_window_count() == base, "headless: failed initialization leaves no window");
        }

        void test_host_context() {
            GLContext host({.width = 64, .height = 64, .title = "host", .visible = false});
            // GLFW's thread-local pointer alone cannot see a native EGL/CGL switch.
            glViewport(7, 9, 31, 23);
            const auto current = [&] {
                if (glfwGetCurrentContext() != host.window()) return false;
                int vp[4]{};
                glGetIntegerv(GL_VIEWPORT, vp);
                return vp[0] == 7 && vp[1] == 9 && vp[2] == 31 && vp[3] == 23;
            };
            check(current(), "headless: the host starts with its own GL context and viewport");
            auto fig = Figure::create({.width = W, .height = H});
            const std::vector<double> x{0, 1, 2}, y{1, 0, 1};
            fig->add_subplot3d(1, 1, 1)->line3d(x, y, x);
            fig->savefig("headless_host.png");
            check(current(), "headless: PNG leaves the host's context current");
            host.make_current(); // exercise the SVG path independently even on failure
            fig->savefig("headless_host.svg");
            check(current(), "headless: raster SVG leaves the host's context current");
            std::ifstream in("headless_host.svg");
            const std::string svg{std::istreambuf_iterator<char>(in), {}};
            check(svg.find("<image ") != std::string::npos,
                  "headless: the SVG actually rendered a raster group");

            bool threw = false;
            try {
                (void)fig->render_svg(SvgExportOptions{}.raster_res(1e9f));
            } catch (const std::invalid_argument& e) {
                threw = std::string_view(e.what()).find("renderbuffer") != std::string_view::npos;
            }
            check(threw, "headless: a GL size error reaches the caller as invalid_argument");
            check(!fig->render_svg().report.raster_fallback,
                  "headless: a normal raster group still works after a failed draw");
        }

        void test_export_worker() {
            // Only a windowless context should retain the first job's viewport.
            const int base = live_window_count();
            std::thread::id first, second;
            render_headless([&](RenderDevice&, DataRenderer&) {
                first = std::this_thread::get_id();
                glViewport(2, 3, 19, 27);
                return RgbaImage{};
            });
            int vp[4]{};
            render_headless([&](RenderDevice&, DataRenderer&) {
                second = std::this_thread::get_id();
                glGetIntegerv(GL_VIEWPORT, vp);
                return RgbaImage{};
            });
            check(first != std::this_thread::get_id() && first == second,
                  "headless: successive jobs reuse the worker thread");
            const bool reused = vp[0] == 2 && vp[1] == 3 && vp[2] == 19 && vp[3] == 27;
            check(reused == platform::has_offscreen_gl && live_window_count() == base,
                  "headless: only windowless contexts survive a job");
        }

        // Observe actual peel storage, including on a retained windowless
        // renderer. GLAD is shared; no other draws run during this test.
        PFNGLTEXIMAGE2DPROC tex_image;
        PFNGLDELETETEXTURESPROC delete_textures;
        GLuint peel_texture = 0;
        bool deleted = false;

        void APIENTRY track_image(GLenum target, GLint level, GLint format, GLsizei w, GLsizei h,
                                  GLint border, GLenum layout, GLenum type, const void* pixels) {
            tex_image(target, level, format, w, h, border, layout, type, pixels);
            if (format == GL_RGBA16F && w > 500 && !peel_texture) {
                GLint name = 0;
                glGetIntegerv(GL_TEXTURE_BINDING_2D, &name);
                peel_texture = static_cast<GLuint>(name);
            }
        }

        void APIENTRY track_delete(GLsizei n, const GLuint* names) {
            for (GLsizei i = 0; i < n; ++i)
                if (peel_texture && names[i] == peel_texture) deleted = true;
            delete_textures(n, names);
        }

        struct TrackPeel {
            TrackPeel() {
                peel_texture = 0;
                deleted = false;
                tex_image = std::exchange(glad_glTexImage2D, track_image);
                delete_textures = std::exchange(glad_glDeleteTextures, track_delete);
            }
            ~TrackPeel() {
                glad_glTexImage2D = tex_image;
                glad_glDeleteTextures = delete_textures;
            }
        };

        void test_export_targets() {
            auto big = Figure::create({.width = 900, .height = 800, .supersample = 1});
            const std::vector<double> x{0, 1};
            big->add_subplot3d(1, 1, 1)->scatter3d(x, x, x, {.alpha = 0.5f});
            {
                const TrackPeel track;
                (void)big->render_rgba({.peel_layers = 4});
            }
            auto small = Figure::create({.width = 160, .height = 120, .supersample = 1});
            small->axes()->line(x, x);
            check(!small->render_rgba().pixels.empty() && peel_texture && deleted,
                  "headless: large peel textures are gone before a small 2D export");

            // Exercise the retained-renderer path even on Windows, where the
            // public API necessarily destroys the entire GL context instead.
            const auto scene = detail::FigureAccess::impl(*big).build_figure_snapshot();
            const auto line = detail::FigureAccess::impl(*small).build_figure_snapshot();
            bool released = false;
            const auto after = render_headless([&](RenderDevice& dev, DataRenderer& data) {
                const TrackPeel track;
                (void)render_figure_rgba(dev, data, scene, 900, 800, 1, 4);
                const bool allocated = peel_texture && !deleted;
                data.release_export_data();
                released = allocated && deleted && !glIsTexture(peel_texture);
                return render_figure_rgba(dev, data, line, 160, 120);
            });
            check(released && same_render(after, small->render_rgba()),
                  "headless: retained renderer releases peel storage and draws again");
        }

        void test_contour_recovery() {
            constexpr int n = 256;
            std::vector<double> cells(n * n);
            for (int x = 0; x < n; ++x)
                for (int y = 0; y < n; ++y) cells[x * n + y] = (x + y) % 2;
            auto big = Figure::create();
            big->axes()->heatmap(cells, {0, 1}, {0, 1}, n, n, {.contours = {0.5}, .contour_labels = false});
            auto small = Figure::create({.width = W, .height = H, .supersample = 1});
            small->axes()->set_title("After contours");
            const auto heavy = detail::FigureAccess::impl(*big).build_figure_snapshot();
            const auto light = detail::FigureAccess::impl(*small).build_figure_snapshot();
            bool recycled = false, kept = false;
            const auto after = render_headless([&](RenderDevice& dev, DataRenderer& data) {
                (void)render_figure_rgba(dev, data, heavy, W, H);
                recycled = dev.release_export_data();
                auto image = render_figure_rgba(dev, data, light, W, H);
                kept = !dev.release_export_data();
                return image;
            });
            check(recycled && kept && same_render(after, small->render_rgba()),
                  "headless: oversized contour storage recycled, ordinary NanoVG frame retained");
        }

        void test_compressed_contours() {
            // Many commands but very few distinct points after flattening.
            constexpr int nx = 384, ny = 2048;
            std::vector<double> cells(nx * ny);
            for (int x = 0; x < nx; ++x)
                for (int y = 0; y < ny; ++y) cells[x * ny + y] = x % 2;
            auto fig = Figure::create();
            fig->axes()->heatmap(cells, {0, 1}, {0, 1}, nx, ny,
                                 {.contours = {0.5}, .contour_labels = false}).set_ylim(-500, 500);
            const auto scene = detail::FigureAccess::impl(*fig).build_figure_snapshot();
            bool recycled = false;
            render_headless([&](RenderDevice& dev, DataRenderer& data) {
                auto image = render_figure_rgba(dev, data, scene, W, H);
                const auto bytes = dev.renderer().contour_command_bytes();
                recycled = dev.release_export_data() && bytes > 8 * 1024 * 1024;
                return image;
            });
            check(recycled, "headless: subpixel contour runs still count towards the command storage limit");
        }

        void test_export_atlas() {
            auto fig = Figure::create();
            fig->axes()->set_title("Previous glyphs: ABCDEFGHIJKLMNOPQRSTUVWXYZ");
            const auto scene = detail::FigureAccess::impl(*fig).build_figure_snapshot();
            auto labels = Figure::create({.width = W, .height = H, .supersample = 1});
            labels->axes()->heatmap(std::vector<double>{0, 0.9, 0.1, 1}, {0, 1}, {0, 1}, 2, 2,
                                    {.contours = {0.3}, .contour_labels = true});
            const auto rotated = detail::FigureAccess::impl(*labels).build_figure_snapshot();
            bool fresh = false;
            const auto after = render_headless([&](RenderDevice& dev, DataRenderer& data) {
                (void)render_figure_rgba(dev, data, scene, W, H);
                const auto* core = dev.nvg();
                const auto* backend = nvgInternalParams(dev.nvg())->userPtr;
                fresh = !dev.release_export_data() && dev.nvg() != core &&
                        nvgInternalParams(dev.nvg())->userPtr == backend;
                return render_figure_rgba(dev, data, rotated, W, H);
            });
            check(fresh && same_render(after, labels->render_rgba()),
                  "headless: independent glyph atlas without rebuilding ordinary GL programs");
        }

        void test_export_diagnostics() {
            const auto caller = std::this_thread::get_id();
            int received = 0;
            bool finished = false;
            auto old = Figure::set_message_handler([&](std::string_view message) {
                if (!message.starts_with("no windowless GL context (simulated failure)")) return;
                if (std::this_thread::get_id() != caller || !finished) return;
                if (!Figure::create()->render_png().empty()) ++received;
            });
            // Exercise the actual context fallback and its once-only warning,
            // including a reentrant export during exception propagation.
            platform::offscreen_gl_switch().store(platform::OffscreenMode::Fail);
            for (bool fail : {true, false}) {
                finished = false;
                bool threw = false;
                try {
                    render_headless([&](RenderDevice&, DataRenderer&) {
                        finished = true;
                        if (fail) throw std::runtime_error("export failed");
                        return RgbaImage{};
                    });
                } catch (const std::runtime_error& e) {
                    threw = std::string_view(e.what()) == "export failed";
                }
                check(threw == fail && received == 1,
                      fail ? "headless: caller can export from the context warning after a failed draw"
                           : "headless: a second fallback does not repeat the context warning");
            }
            platform::set_offscreen_gl_enabled(true);
            Figure::set_message_handler(std::move(old));
        }

        void test_async_window_return() {
            if (!pump_runs_here()) return;
            const int base = live_window_count();
            platform::set_offscreen_gl_enabled(false);
            std::promise<void> drawing, resume;
            auto started = drawing.get_future();
            auto release = resume.get_future();
            auto save = std::async(std::launch::async, [&] {
                render_headless([&](RenderDevice&, DataRenderer&) {
                    drawing.set_value();
                    release.wait();
                    return RgbaImage{};
                });
            });
            if (!pump_until([&] { return started.wait_for(std::chrono::seconds(0)) == std::future_status::ready; }, 30))
                std::_Exit(1);
            // Stop pumping as soon as the hidden window has been acquired.
            // Returning it must not need another turn of the main run loop.
            resume.set_value();
            const auto done = [&] { return save.wait_for(std::chrono::seconds(0)) == std::future_status::ready; };
            const bool released = save.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
            if (!released && !pump_until(done, 30)) std::_Exit(1);
            save.get();
            platform::set_offscreen_gl_enabled(true);
            check(released && live_window_count() == base,
                  "headless: returning the hidden window does not wait for the pump");
            serve_broker_requests();
        }

        void test_broker_fallback() {
            if (!pump_runs_here()) return;
            // A PNG waiting for a brokered window must not also make a
            // background SVG caller wait for the main thread to pump.
            platform::set_offscreen_gl_enabled(false);
            auto png = std::async(std::launch::async, [] {
                return Figure::create()->render_png();
            });
            auto svg = std::async(std::launch::async, [] {
                auto f = Figure::create();
                const std::vector<double> x{0, 1};
                f->add_subplot3d(1, 1, 1)->line3d(x, x, x);
                return f->render_svg();
            });
            const bool local = svg.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
            if (!pump_until([&] {
                    return png.wait_for(std::chrono::seconds(0)) == std::future_status::ready &&
                           svg.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
                }, 30)) {
                std::fprintf(stderr, "FAIL: hidden export window did not start\n");
                std::_Exit(1);
            }
            platform::set_offscreen_gl_enabled(true);
            check(local && svg.get().report.raster_fallback,
                  "headless: SVG can fall back while a PNG needs the broker");
            check(!png.get().empty(), "headless: pumping lets the hidden-window PNG finish");
        }

        void test_concurrent_exports() {
            // Identical cache slots and vertex counts, different geometry. Each
            // caller must get its own pixels, not another job's buffers or result.
            std::vector<std::shared_ptr<Figure>> figures;
            std::vector<RgbaImage> refs;
            for (int i = 1; i <= 4; ++i) {
                auto f = Figure::create({.width = W, .height = H});
                const std::vector<double> x{0, 1}, y(2, i);
                f->axes()->line(x, y, {.linewidth = 16}).set_ylim(0, 5);
                refs.push_back(f->render_rgba());
                figures.push_back(std::move(f));
            }
            check(render_differs(refs.front(), refs.back()), "headless: the concurrent fixtures differ");
            std::promise<void> start;
            const auto ready = start.get_future().share();
            std::vector<std::future<RgbaImage>> jobs;
            for (const auto& fig : figures) {
                jobs.push_back(std::async(std::launch::async, [fig, ready] {
                    ready.wait();
                    return fig->render_rgba();
                }));
            }
            start.set_value();
            for (std::size_t i = 0; i < jobs.size(); ++i) {
                if (jobs[i].wait_for(std::chrono::seconds(60)) != std::future_status::ready) {
                    std::fprintf(stderr, "FAIL: concurrent headless export timed out\n");
                    std::_Exit(1); // destroying a blocked async future would wait forever
                }
                check(same_render(refs[i], jobs[i].get()),
                      "headless: concurrent caller " + std::to_string(i) + " gets its own picture");
            }
        }

        // While one is alive, GL records the framebuffers, renderbuffers and textures
        // it makes and reports every framebuffer incomplete, after the first `complete` checks.
        struct IncompleteGl {
            static inline int complete_left = 0;
            static inline std::vector<GLuint> framebuffers, renderbuffers, textures;
            static inline PFNGLGENFRAMEBUFFERSPROC gen_fb = nullptr;
            static inline PFNGLGENRENDERBUFFERSPROC gen_rb = nullptr;
            static inline PFNGLGENTEXTURESPROC gen_tex = nullptr;
            static inline PFNGLCHECKFRAMEBUFFERSTATUSPROC check_status = nullptr;

            explicit IncompleteGl(int complete = 0) {
                complete_left = complete;
                framebuffers.clear();
                renderbuffers.clear();
                textures.clear();
                gen_fb = glGenFramebuffers;
                gen_rb = glGenRenderbuffers;
                gen_tex = glGenTextures;
                check_status = glCheckFramebufferStatus;
                glGenFramebuffers = [](GLsizei n, GLuint* ids) {
                    gen_fb(n, ids);
                    framebuffers.insert(framebuffers.end(), ids, ids + n);
                };
                glGenRenderbuffers = [](GLsizei n, GLuint* ids) {
                    gen_rb(n, ids);
                    renderbuffers.insert(renderbuffers.end(), ids, ids + n);
                };
                glGenTextures = [](GLsizei n, GLuint* ids) {
                    gen_tex(n, ids);
                    textures.insert(textures.end(), ids, ids + n);
                };
                glCheckFramebufferStatus = [](GLenum target) -> GLenum {
                    return complete_left-- > 0 ? check_status(target) : GL_FRAMEBUFFER_UNSUPPORTED;
                };
            }
            ~IncompleteGl() {
                glGenFramebuffers = gen_fb;
                glGenRenderbuffers = gen_rb;
                glGenTextures = gen_tex;
                glCheckFramebufferStatus = check_status;
            }
            IncompleteGl(const IncompleteGl&) = delete;
            IncompleteGl& operator=(const IncompleteGl&) = delete;
        };

        long long file_size(const std::string& p) {
            std::error_code ec;
            const auto n = std::filesystem::file_size(p, ec);
            return ec ? -1 : static_cast<long long>(n);
        }
    } // namespace

    // -------------------------------------------------------------------------
    // The context itself
    // -------------------------------------------------------------------------
    void test_headless_context() {
        std::printf("\n[headless export: the context]\n");

        // Two platforms, two answers; each check states both and asserts the one
        // its own owes, so neither column is merely assumed.
        const bool offscreen = platform::has_offscreen_gl;
        const int base = live_window_count();

        {
            GLContext ctx({
                .width = W, .height = H, .title = "layout_test",
                .visible = false, .resizable = false, .headless = true
            });
            check(ctx.is_headless() == offscreen,
                  "headless: no window where the platform gives a context without one, "
                  "a hidden window where it does not");
            check(live_window_count() == base + (offscreen ? 0 : 1),
                  "headless: so the broker is holding one window fewer there");
            check(RenderDevice().nvg() != nullptr,
                  "headless: and a RenderDevice (NanoVG) builds on it either way");
            check(offscreen
                      ? (ctx.width() == W && ctx.height() == H)
                      : (ctx.width() > 0 && ctx.height() > 0),
                  "headless: with the size it was asked for, which nothing can resize");
            check(ctx.should_close() == offscreen,
                  "headless: and nothing to keep open where there is no window, "
                  "a window to keep open where there is");

            // The export never draws to the default framebuffer, which is just
            // as well: a headless context has no drawable behind one.
            FboReadback fbo(32, 24, 1);
            fbo.bind();
            check(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
                  "headless: an FboReadback on it is a complete framebuffer");
            {
                const auto bound = [](GLenum which) {
                    GLint name = 0;
                    glGetIntegerv(which, &name);
                    return static_cast<GLuint>(name);
                };
                // Different draw and read targets, so each must be put back.
                const GLuint draw = bound(GL_DRAW_FRAMEBUFFER_BINDING);
                FboReadback other(16, 16, 1);
                other.bind();
                const GLuint read = bound(GL_READ_FRAMEBUFFER_BINDING);
                glBindFramebuffer(GL_DRAW_FRAMEBUFFER, draw);

                bool threw = false;
                {
                    const IncompleteGl gl;
                    try {
                        FboReadback failed(32, 24, 1);
                    } catch (const std::runtime_error&) {
                        threw = true;
                    }
                }
                const auto& fbs = IncompleteGl::framebuffers;
                const auto& rbs = IncompleteGl::renderbuffers;
                check(threw && fbs.size() == 1 && rbs.size() == 2
                      && std::ranges::none_of(fbs, [](GLuint id) { return glIsFramebuffer(id) == GL_TRUE; })
                      && std::ranges::none_of(rbs, [](GLuint id) { return glIsRenderbuffer(id) == GL_TRUE; }),
                      "headless: an FboReadback that throws as incomplete deletes what it made");
                check(draw != read && bound(GL_DRAW_FRAMEBUFFER_BINDING) == draw
                      && bound(GL_READ_FRAMEBUFFER_BINDING) == read,
                      "headless: and puts back the caller's draw and read framebuffers");

                // Every way to make a target, with a renderbuffer of the caller's bound.
                GLuint host = 0;
                glGenRenderbuffers(1, &host);
                const auto callers = [&] {
                    return bound(GL_RENDERBUFFER_BINDING) == host && bound(GL_DRAW_FRAMEBUFFER_BINDING) == draw
                           && bound(GL_READ_FRAMEBUFFER_BINDING) == read;
                };
                const auto kept = [&](const auto& make) {
                    glBindRenderbuffer(GL_RENDERBUFFER, host);
                    make();
                    return callers();
                };
                const auto incomplete = [&](const auto& make) {
                    const IncompleteGl gl;
                    bool failed = false;
                    const bool same = kept([&] {
                        try {
                            make();
                        } catch (const std::runtime_error&) {
                            failed = true;
                        }
                    });
                    return failed && same;
                };
                check(kept([] { FboReadback made(32, 24, 1); })
                      && incomplete([] { FboReadback made(32, 24, 1); }),
                      "headless: an FboReadback, complete or not, keeps the caller's renderbuffer bound");
                PlotFbo plot;
                check(kept([&] { plot.ensure_size(32, 24, 1); }) && kept([&] { plot.ensure_size(40, 24, 2); }),
                      "headless: so does a PlotFbo, made and resized");
                check(incomplete([] { PlotFbo made; made.ensure_size(32, 24, 1); }),
                      "headless: and one that throws as incomplete");
                check(kept([&] {
                          try {
                              const PlotFbo::Bound drawing(plot);
                              throw std::runtime_error("drawing failed");
                          } catch (const std::runtime_error&) {}
                      }),
                      "headless: and one whose drawing throws, while it is still alive");
                while (glGetError() != GL_NO_ERROR) {}
                check(incomplete([&] { plot.bind(); plot.ensure_size(48, 24, 1); })
                      && glGetError() == GL_NO_ERROR,
                      "headless: and one resized while bound, which then throws");

                // The render target fails, then the resolve target does.
                for (const int complete : {0, 1}) {
                    PlotFbo retried;
                    const auto fails = [&] {
                        glBindRenderbuffer(GL_RENDERBUFFER, host);
                        const IncompleteGl gl(complete);
                        try {
                            retried.ensure_size(32, 24, 2);
                        } catch (const std::runtime_error&) {
                            const std::size_t made = static_cast<std::size_t>(complete) + 1;
                            return callers() && IncompleteGl::framebuffers.size() == made
                                   && IncompleteGl::textures.size() == made
                                   && std::ranges::none_of(IncompleteGl::textures,
                                                           [](GLuint id) { return glIsTexture(id) == GL_TRUE; })
                                   && std::ranges::none_of(IncompleteGl::framebuffers,
                                                           [](GLuint id) { return glIsFramebuffer(id) == GL_TRUE; })
                                   && std::ranges::none_of(IncompleteGl::renderbuffers,
                                                           [](GLuint id) { return glIsRenderbuffer(id) == GL_TRUE; })
                                   && retried.color_texture() == 0;
                        }
                        return false;
                    };
                    const std::string which = complete ? "resolve" : "render";
                    const bool first = fails(), again = fails();
                    check(first && again, "headless: a PlotFbo whose " + which
                          + " target is incomplete keeps nothing and fails again at the same size");
                    retried.ensure_size(32, 24, 2);
                    retried.bind();
                    check(retried.width() == 32 && retried.color_texture() != 0
                          && glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE,
                          "headless: and is made at that size once the driver allows it (" + which + ")");
                    retried.unbind();
                }
                glDeleteRenderbuffers(1, &host);
            }
            fbo.unbind();
        }
        check(live_window_count() == base,
              "headless: and the context leaves nothing behind");

        // Which GL the windowless context got (EGL on Linux: llvmpipe on a
        // runner, the GPU's driver on a desktop).
        if (offscreen) {
            GLContext ctx({.width = 16, .height = 16, .title = "layout_test", .visible = false,
                           .headless = true});
            const auto* r = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
            const auto* v = reinterpret_cast<const char*>(glGetString(GL_VERSION));
            std::printf("  windowless context: %s / %s%s\n", r ? r : "?", v ? v : "?",
                        ctx.is_headless() ? "" : " (fell back to a hidden window)");
        }

        // The test switch sends a headless request to the hidden window, so
        // the two paths can be compared.
        platform::set_offscreen_gl_enabled(false);
        {
            GLContext ctx({.width = 32, .height = 24, .title = "layout_test", .visible = false,
                           .headless = true});
            check(!ctx.is_headless(),
                  "headless: with the offscreen switch off, a headless request gets a window");
        }
        platform::set_offscreen_gl_enabled(true);

        // A headless context asked for where there is none falls back rather
        // than failing, which is what keeps one export path for every platform.
        {
            GLContext ctx({.width = 64, .height = 48, .title = "layout_test", .visible = false});
            check(!ctx.is_headless(),
                  "headless: a context that did not ask for it still gets its window");
        }
    }

    // -------------------------------------------------------------------------
    // The gate: both paths, one picture
    // -------------------------------------------------------------------------
    void test_headless_export() {
        std::printf("\n[headless export: the picture]\n");

        test_cold_svg();
        test_svg_batch();
#if !defined(_WIN32)
        test_fork_export();
#endif
        test_host_context();
        test_export_worker();
        test_export_targets();
        test_contour_recovery();
        test_compressed_contours();
        test_export_atlas();
        test_export_diagnostics();
        test_async_window_return();
        test_broker_fallback();
        test_concurrent_exports();
        const FigureSnapshot fs = make_snapshot(1, 1, 1);
        render_png(fs, false, "headless_window.png");
        render_png(fs, true, "headless_offscreen.png");
        check(same_picture("headless_window.png", "headless_offscreen.png"),
              "headless: the export is the picture the windowed path draws, "
              "pixel for pixel");

        // The public route, on a figure that was never shown: what a program
        // that only wants a file does.
        auto fig = Figure::create({.width = W, .height = H, .title = "headless"});
        std::vector<double> x(40), y(40);
        for (std::size_t i = 0; i < x.size(); ++i) {
            x[i] = static_cast<double>(i) * 0.25;
            y[i] = std::sin(x[i]);
        }
        fig->axes()->line(x, y, {.color = Color::Blue, .linewidth = 2.0f});
        fig->axes()->set_title("headless");
        fig->savefig_png("headless_main.png", {}, W, H);
        check(file_size("headless_main.png") > 1000,
              "headless: savefig() with no window open writes a file");

        // The same call from a thread that may not own a window, with the main
        // thread doing nothing for it -- no pump, no poll. Where a window has to
        // come from the main thread, this can only work without one.
        std::atomic<bool> done{false};
        std::string err;
        std::thread saver([&fig, &done, &err] {
            try {
                fig->savefig_png("headless_worker.png", {}, W, H);
            } catch (const std::exception& e) {
                err = e.what();
            }
            done.store(true);
        });
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        while (!done.load() && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        const bool unassisted = done.load();
        check(unassisted,
              "headless: savefig() from a worker thread asks nothing of the main thread");
        // Whatever the answer, the thread has to end: if it is waiting on the
        // pump, pump, rather than hanging the suite on the join.
        if (!unassisted) pump_until([&done] { return done.load(); }, 60.0);
        saver.join();
        check(err.empty(), "headless: and without throwing (" + err + ")");
        check(same_picture("headless_main.png", "headless_worker.png"),
              "headless: for the same picture whichever thread asked for it");
    }

    void test_svg_window_close() {
        std::printf("\n[headless export: window closes during SVG]\n");
        auto fig = Figure::create({.width = W, .height = H});
        const std::vector<double> x{0, 1};
        for (int i : {1, 2}) {
            auto ax = fig->add_subplot3d(1, 2, i);
            ax->set_axis_visible(false);
            for (int z : {-1, 1})
                ax->scatter3d(x, x, x, {.color = z < 0 ? Color::Red : Color::Blue,
                                        .size = 12.0f * i, .zorder = z});
        }
        const auto expected = fig->render_svg();
        ExportTestProbe probe;
        auto run = std::async(std::launch::async, [&] {
            fig->show(false);
            export_test_probe = &probe;
            auto result = fig->render_svg();
            export_test_probe = nullptr;
            return result;
        });
        const bool done = pump_runs_here()
            ? pump_until([&] { return run.wait_for(std::chrono::seconds(0)) == std::future_status::ready; }, 60)
            : run.wait_for(std::chrono::seconds(60)) == std::future_status::ready;
        if (!done) {
            std::fprintf(stderr, "FAIL: SVG window close timed out\n");
            std::_Exit(1);
        }
        const auto result = run.get();
        check(probe.window_draws == 1 && !fig->is_open(), "SVG: the window closed after drawing the first group");
        fig->close();
        check(probe.headless_calls == 1, "SVG: remaining groups use one headless export, got " +
              std::to_string(probe.headless_calls));
        check(!expected.report.raster_fallback && !result.report.raster_fallback &&
              same_svg_groups(expected.svg, result.svg, 4),
              "SVG: resumed export matches all four groups and markup of the unshown figure");
    }

    // -------------------------------------------------------------------------
    // dpi: output pixels scale, the layout does not
    // -------------------------------------------------------------------------
    void test_png_dpi() {
        std::printf("\n[PNG dpi]\n");

        auto make = [](float dpi) {
            auto fig = Figure::create({.width = W, .height = H, .title = "dpi", .dpi = dpi});
            std::vector<double> x(40), y(40);
            for (std::size_t i = 0; i < x.size(); ++i) {
                x[i] = static_cast<double>(i) * 0.25;
                y[i] = std::sin(x[i]);
            }
            fig->axes()->line(x, y, {.color = Color::Blue, .linewidth = 2.0f});
            fig->axes()->set_title("dpi");
            fig->axes()->set_xtitle("x");
            return fig;
        };
        auto dims = [](const std::string& p) {
            int w = 0, h = 0, comp = 0;
            if (!stbi_info(p.c_str(), &w, &h, &comp)) w = h = -1;
            return std::pair{w, h};
        };

        auto fig = make(96.0f);
        fig->savefig_png("dpi_96.png");
        fig->savefig_png("dpi_192.png", {.dpi = 192.0f});
        fig->savefig_png("dpi_144.png", {.dpi = 144.0f});
        check(dims("dpi_96.png") == std::pair{W, H},
              "dpi: the default writes the figure's own size");
        check(dims("dpi_192.png") == std::pair{2 * W, 2 * H},
              "dpi: 192 writes twice the pixels");
        check(dims("dpi_144.png") == std::pair{W * 3 / 2, H * 3 / 2},
              "dpi: 144 writes one and a half times, a fractional scale");

        auto fig2 = make(192.0f);
        fig2->savefig_png("dpi_fig192.png");
        check(dims("dpi_fig192.png") == std::pair{2 * W, 2 * H},
              "dpi: FigureOptions::dpi is the default for every PNG of that figure");

        // Same layout, more pixels: the 2x file box-filtered to 1x is the 1x
        // file, up to how text and edges rasterize. A layout that moved with the
        // dpi -- text twice the size, a margin in output pixels -- misses by far
        // more than that.
        {
            int w1 = 0, h1 = 0, w2 = 0, h2 = 0, comp = 0;
            unsigned char* a = stbi_load("dpi_96.png", &w1, &h1, &comp, 4);
            unsigned char* b = stbi_load("dpi_192.png", &w2, &h2, &comp, 4);
            double sum = 0.0;
            bool ok = a && b && w2 == 2 * w1 && h2 == 2 * h1;
            if (ok) {
                for (int y = 0; y < h1; ++y)
                    for (int x = 0; x < w1; ++x)
                        for (int k = 0; k < 3; ++k) {
                            int s = 0;
                            for (int dy = 0; dy < 2; ++dy)
                                for (int dx = 0; dx < 2; ++dx)
                                    s += b[((2 * y + dy) * w2 + 2 * x + dx) * 4 + k];
                            sum += std::abs(s / 4.0 - a[(y * w1 + x) * 4 + k]);
                        }
                sum /= static_cast<double>(w1) * h1 * 3;
            }
            if (a) stbi_image_free(a);
            if (b) stbi_image_free(b);
            std::printf("  2x filtered to 1x vs 1x: mean |delta| %.2f levels\n", sum);
            check(ok && sum < 3.0, "dpi: the 2x file is the 1x layout at twice the resolution");
        }

        auto throws = [](auto&& f) {
            try { f(); } catch (const std::invalid_argument&) { return true; }
            return false;
        };
        check(throws([&] { fig->savefig_png("dpi_bad.png", {.dpi = -1.0f}); }),
              "dpi: a negative PngExportOptions::dpi throws");
        check(throws([&] { (void) Figure::create({.dpi = 0.0f}); }),
              "dpi: FigureOptions::dpi of 0 throws (it has no 'default' to fall back to)");
    }
} // namespace lt
