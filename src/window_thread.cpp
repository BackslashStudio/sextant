#include "window_thread.h"
#include "window_export_test.h"
#include "figure_export.h"
#include "widgets/figure_window_shell.h"
#include "window_broker.h"
#include "platform/platform.h"
#include "font_discovery.h"
#include "text_metrics.h"
#include <chrono>
#include <condition_variable>
#include <deque>
#include <optional>
#include <stdexcept>
#include <utility>
#if !defined(_WIN32)
#include <unistd.h>
#endif

namespace sextant {
    namespace {
#if !defined(_WIN32)
        // GL drivers can retain process-wide locks and threads even after a
        // context is destroyed. Reject a forked child before touching the
        // inherited queue, including during static teardown.
        constinit std::atomic<pid_t> export_pid{0};
        static_assert(decltype(export_pid)::is_always_lock_free);
#endif

        // Acquire the context separately: an unavailable context permits SVG
        // fallback; a broken renderer (e.g. a shader error) does not.
        struct ExportSession {
            std::unique_ptr<GLContext> ctx;
            RenderDevice dev;
            DataRenderer data;

            explicit ExportSession(std::unique_ptr<GLContext> context) : ctx(std::move(context)) {}
        };

        // Don't initialize GLFW just to wait for a windowless CGL draw. If a
        // hidden window *is* needed, its create/destroy commands need the main
        // thread, even when they belong to an earlier request in the queue.
        void serve_while_waiting(std::future<RgbaImage>& result, ExportDiagnostics& diagnostics) {
            if constexpr (platform::windows_on_main_thread) {
                if (pump_runs_here()) {
                    while (result.wait_for(std::chrono::milliseconds(5)) != std::future_status::ready)
                        serve_export_requests();
                    serve_export_requests(); // collect the posted destroy if this caller owns windows
                } else {
                    // The broker times the actual window request, not queue
                    // or rendering time. Never run a handler on the worker.
                    while (result.wait_for(std::chrono::milliseconds(20)) != std::future_status::ready) {
                        if (diagnostics.no_pump.load()) {
                            warn_no_pump();
                            break;
                        }
                    }
                }
            }
        }

        class HeadlessExports {
            struct StopAtExit {
                HeadlessExports& queue;
                ~StopAtExit() {
#if !defined(_WIN32)
                    if (export_pid.load() != getpid()) return;
#endif
                    queue.stop();
                }
            };

            struct Job {
                WindowThread::ExportDraw draw;
                ExportDiagnostics* diagnostics;
                bool vector_fallback;
                bool require_local;
                std::promise<RgbaImage> result;
            };

            std::mutex mutex_;
            std::condition_variable ready_;
            std::deque<Job> jobs_;
            bool stopping_ = false;
            bool waiting_for_window_ = false;
            std::atomic<bool> exited_{false};
            std::thread thread_;

            // Without CGL a PNG can block on the macOS main thread. An SVG
            // caller that thread is joining must still get its vector fallback.
            void before_window_wait() {
                std::lock_guard lock(mutex_);
                waiting_for_window_ = true;
                std::erase_if(jobs_, [](Job& pending) {
                    if (!pending.require_local) return false;
                    pending.result.set_value(RgbaImage{});
                    return true;
                });
            }

            RgbaImage render(Job& job, std::optional<ExportSession>& session) {
                // Honor the platform test switch even after an earlier export.
                if (!platform::offscreen_gl_enabled()) session.reset();
                if (!session) {
                    std::unique_ptr<GLContext> ctx;
                    try {
                        ctx = std::make_unique<GLContext>(GLContextOptions{
                            .width = 16, .height = 16, .title = "", .visible = false,
                            .resizable = false, .headless = true, .require_local = job.require_local,
                            .before_window_wait = [this] { before_window_wait(); },
                            .export_diagnostics = job.diagnostics});
                    } catch (const std::runtime_error&) {
                        if (job.vector_fallback) return {}; // whole document retries as vector
                        throw;
                    }
#if defined(__linux__)
                    // EGL's dispatch table is itself a lazy static. Join before
                    // its destructor, even if the first job took the GLFW path.
                    if (ctx->is_headless()) {
                        static const StopAtExit before_gl_teardown{*this};
                    }
#endif
                    session.emplace(std::move(ctx));
                }
                // On failure execute() destroys the session before completing the job.
                session->data.set_export_warnings(&job.diagnostics->render_warnings);
                auto image = job.draw(session->dev, session->data);
                session->data.set_export_warnings(nullptr);
                if (session->ctx->is_headless()) {
                    session->data.release_export_data();
                    session->dev.release_export_data();
                } else session.reset(); // release GL objects before handing back the hidden window
                return image;
            }

            void execute(Job& job, std::optional<ExportSession>& session) {
                RgbaImage image;
                std::exception_ptr error;
                try {
                    image = render(job, session);
                } catch (...) {
                    // A failed draw can leave a frame or a GL query open.
                    session.reset();
                    error = std::current_exception();
                }
                if constexpr (platform::windows_on_main_thread) {
                    std::lock_guard guard(mutex_);
                    waiting_for_window_ = false;
                }
                if (error) job.result.set_exception(error);
                else job.result.set_value(std::move(image));
            }

            void run() {
                std::optional<ExportSession> session;
                for (;;) {
                    std::unique_lock lock(mutex_);
                    ready_.wait(lock, [&] { return stopping_ || !jobs_.empty(); });
                    if (jobs_.empty()) break; // drain accepted jobs first
                    auto job = std::move(jobs_.front());
                    jobs_.pop_front();
                    lock.unlock();
                    execute(job, session);
                }
                session.reset();
                exited_.store(true);
            }

#if defined(_WIN32)
            // A DLL cannot join at detach (loader lock). Serialize its exports
            // just like the queue, but join each worker inside the call. This
            // works with either CRT and leaves the module free to unload.
            const bool scoped_ = platform::in_dll();
            std::thread::id active_;

            RgbaImage submit_scoped(Job& job) {
                std::unique_lock lock(mutex_);
                if (active_ == std::this_thread::get_id())
                    throw std::logic_error("recursive headless export");
                ready_.wait(lock, [&] { return active_ == std::thread::id{}; });
                auto result = job.result.get_future();
                std::thread worker([&] {
                    std::optional<ExportSession> session;
                    execute(job, session);
                });
                active_ = worker.get_id();
                lock.unlock();
                worker.join();
                lock.lock();
                active_ = {};
                lock.unlock();
                ready_.notify_one();
                return result.get();
            }
#endif

        public:
            HeadlessExports() {
#if defined(_WIN32)
                if (scoped_) return;
#endif
                // These lazy registries must outlive any final draw.
                (void)fallback_fonts();
                (void)font_vmetrics({}, 12);
                (void)Colormap::names();
                static const StopAtExit stop_at_exit{*this};
            }

            RgbaImage submit(WindowThread::ExportDraw draw, bool vector_fallback) {
                // Deliver on this thread after get() (including a rethrow),
                // outside the queue lock and after any scoped worker has joined.
                ExportDiagnostics diagnostics;
                Job job{std::move(draw), &diagnostics, vector_fallback, vector_fallback && !pump_runs_here(), {}};
#if defined(_WIN32)
                if (scoped_) return submit_scoped(job);
#endif
                auto result = job.result.get_future();
                {
                    std::lock_guard lock(mutex_);
                    if (stopping_) throw std::runtime_error("headless exports have stopped");
                    if (job.require_local && waiting_for_window_) return {};
                    if (!thread_.joinable()) thread_ = std::thread([this] { run(); });
                    if (thread_.get_id() == std::this_thread::get_id())
                        throw std::logic_error("recursive headless export");
                    jobs_.push_back(std::move(job));
                }
                ready_.notify_one();
                serve_while_waiting(result, diagnostics);
                return result.get();
            }

            void stop() {
                {
                    std::lock_guard lock(mutex_);
                    if (stopping_) return;
                    stopping_ = true;
                    if (!thread_.joinable()) return;
                }
                ready_.notify_one();
                if (pump_runs_here()) {
                    while (!exited_.load()) {
                        serve_export_requests();
                        std::this_thread::sleep_for(std::chrono::milliseconds(5));
                    }
                }
                thread_.join();
            }
        };

        HeadlessExports& exports() {
            // Like the broker, the stopped queue remains addressable by late
            // static destructors. No GL objects or joinable thread remain in it.
            static auto* queue = new HeadlessExports;
            return *queue;
        }
    } // namespace

    thread_local ExportTestProbe* export_test_probe = nullptr;

    RgbaImage render_headless(WindowThread::ExportDraw draw, bool vector_fallback) {
        if (export_test_probe) ++export_test_probe->headless_calls;
#if defined(_WIN32)
        // GLFW's process-wide helper HWND must belong to the host, not
        // to the worker (which may exit as soon as this call returns).
        try {
            ensure_glfw_init();
        } catch (const std::runtime_error&) {
            if (vector_fallback) return {};
            throw;
        }
#else
        const pid_t pid = getpid();
        pid_t owner = 0;
        if (!export_pid.compare_exchange_strong(owner, pid) && owner != pid)
            throw std::runtime_error("GL exports are not available in a fork()ed child after the parent exported; "
                                     "use the 'spawn' or 'forkserver' multiprocessing start method or exec");
#endif
        return exports().submit(std::move(draw), vector_fallback);
    }

    WindowThread::WindowThread(FigureOptions opts, RenderFn render_fn, CloseFn on_close,
                               FrameCounters& counters)
        : opts_(std::move(opts))
          , render_fn_(std::move(render_fn))
          , on_close_(std::move(on_close))
          , counters_(counters) {
    }

    WindowThread::~WindowThread() {
        stop();
    }

    void WindowThread::start() {
        running_.store(true);
        thread_ = std::thread([this] { thread_main(); });

        // The window is made by whichever thread may own one. Where that is this
        // one, waiting here without pumping would be waiting on ourselves: the
        // render thread has just asked us for the window.
        if (pump_runs_here()) {
            while (!ready_.try_acquire()) pump_windows(0.01);
        } else {
            // Blocks until the window is visible. Where another thread has to
            // make it, that can take until the program pumps: say so once.
            bool up = false;
            if constexpr (platform::windows_on_main_thread) {
                while (!no_pump_.load() && !up) up = ready_.try_acquire_for(std::chrono::milliseconds(20));
                if (!up) warn_no_pump();
            }
            if (!up) ready_.acquire();
        }

        if (startup_error_) {
            thread_.join(); // it has returned, or is about to
            std::rethrow_exception(startup_error_);
        }
    }

    void WindowThread::stop() {
        stop_requested_.store(true);
        if (!thread_.joinable()) return;

        // As in start(): where this thread owns the windows (the macOS main
        // thread), a bare join can wait on ourselves. The render thread may be
        // inside a GL call that needs the main thread's run loop -- seen on a GPU-
        // less macOS VM, a window's first glDrawArrays blocked in Apple's software
        // renderer while the main thread sat in join() at interpreter exit. So
        // pump until it has returned, then join.
        if (pump_runs_here()) {
            while (!exited_.load()) pump_windows(0.01);
        }
        thread_.join();
    }

    std::future<WindowThread::ExportResult>
    WindowThread::submit_rgba_export(ExportDraw draw) {
        ExportJob job;
        job.draw = std::move(draw);
        auto fut = job.result.get_future();

        // A submit from the loop thread would wait on itself; report un-serviced.
        if (std::this_thread::get_id() != loop_thread_id_) {
            std::lock_guard<std::mutex> lock(export_mutex_);
            if (accepting_exports_) {
                export_jobs_.push_back(std::move(job));
                exports_pending_.store(true, std::memory_order_release);
                return fut;
            }
        }

        job.result.set_value(ExportResult{}); // serviced = false
        return fut;
    }

#if defined(__APPLE__) && !defined(NDEBUG)
    std::atomic<void (*)()> before_window_export{nullptr};
#endif

    std::vector<WindowThread::ExportJob> WindowThread::take_exports() {
        std::vector<ExportJob> jobs;
        std::lock_guard<std::mutex> lock(export_mutex_);
        jobs.swap(export_jobs_);
        exports_pending_.store(false, std::memory_order_relaxed);
        return jobs;
    }

    void WindowThread::drain_exports(std::vector<ExportJob>& jobs, RenderDevice& dev, DataRenderer& data) {
        for (auto& job: jobs) {
            ExportResult r;
            r.serviced = true;
            try {
                r.image = job.draw(dev, data);
            } catch (...) {
                r.error = std::current_exception();
            }
            job.result.set_value(std::move(r));
        }
    }

    void WindowThread::retire_pending_exports() {
        std::vector<ExportJob> jobs; {
            std::lock_guard<std::mutex> lock(export_mutex_);
            accepting_exports_ = false;
            jobs.swap(export_jobs_);
            exports_pending_.store(false, std::memory_order_relaxed);
        }
        for (auto& job: jobs)
            job.result.set_value(ExportResult{}); // serviced = false — caller falls back
    }

    void WindowThread::thread_main() {
        try {
            run_loop();
        } catch (...) {
            // Once the window is up there is no caller left to report to: that
            // stays std::terminate, as before. Until then start() is waiting, so
            // the error is its to throw -- escaping here would end the process
            // (a Python interpreter included) for want of a display.
            if (window_up_) throw;
            startup_error_ = std::current_exception();
            running_.store(false);
            exited_.store(true);
            ready_.release();
            return;
        }
        exited_.store(true);
    }

    void WindowThread::run_loop() {
        GLContext ctx({
            .width = opts_.width, .height = opts_.height,
            .title = opts_.title, .visible = true,
            .resizable = opts_.resizable, .vsync = opts_.vsync,
            // Live window only: width/height become physical size
            // (DPI-scaled). savefig() contexts keep exact pixels.
            .scale_to_monitor = true,
            .no_pump = &no_pump_
        });
        // Drawing, on this thread's context (current since its construction);
        // destroyed before it, in reverse order.
        RenderDevice dev;

        // Exports get their own DataRenderer (built on first use), so a different
        // export size doesn't invalidate the window's caches.
        std::optional<DataRenderer> export_data;

        // The window: its ImGui context and plot view. Must be created after and
        // destroyed before GLContext.
        FigureWindowShell shell(ctx, opts_);

        loop_thread_id_ = std::this_thread::get_id(); {
            std::lock_guard<std::mutex> lock(export_mutex_);
            accepting_exports_ = true;
        }

        window_up_ = true;
        ready_.release(); // unblocks start() — window is now visible

        // macOS: one window at a time draws its first frame. On a GPU-less Mac
        // (a CI VM), Apple's software renderer compiles its draw code on a
        // context's first draws, through a cache shared by the process; with
        // several contexts doing that at once, tearing windows down could leave
        // one render thread blocked in that cache for good
        // (cvmRequestFunctionPointerArrayWrite). Teardown while only one window
        // is on its first frame never did. Released after the first swap, or on
        // the way out; a stop() that came while waiting skips the frame.
        std::unique_lock<std::mutex> first_frame;
        if constexpr (platform::windows_on_main_thread) {
            static std::mutex first_frame_mutex;
            first_frame = std::unique_lock<std::mutex>(first_frame_mutex);
        }

        // poll -> requests -> replay -> render -> swap. The poll and the requests
        // are GLContext::poll_events(); the replay is inside the frame, in
        // ImGui_ImplSextant_NewFrame(). It is the order macOS needs, where the
        // first half belongs to the main thread, and the one this loop already
        // had -- the poll moved from after the swap to before the frame it feeds.
        while (!stop_requested_.load()) {
            ctx.poll_events();
            if (ctx.should_close()) break;

            // This thread's ImGui context, never a sibling's, and the chrome
            // scale followed before the frame, so a monitor change applies to it.
            shell.begin_frame(ctx);

            // Taken before the GL lock (see the seam below), served under it.
            std::vector<ExportJob> jobs;
            if (exports_pending_.load(std::memory_order_acquire)) jobs = take_exports();

#if defined(__APPLE__) && !defined(NDEBUG)
            // window_test's seam, once per batch taken, before the CGL lock: a
            // main-queue round trip under it could meet a resize handler waiting
            // for the same lock.
            if (!jobs.empty())
                if (auto hook = before_window_export.load()) hook();
#endif

            // Held across render and swap: the same lock the window system takes
            // to resize this context's drawable from the pumping thread, so a
            // resize lands between frames instead of inside one. Nothing to take
            // where that cannot happen.
            platform::GLContextLock gl_lock;

            // Time render work only; swap_buffers() blocks on vsync.
            const auto t0 = std::chrono::steady_clock::now();
            render_fn_(ctx, dev, shell);
            const double ms = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - t0).count();

            FrameCounters& c = counters_;
            c.last_ms.store(ms, std::memory_order_relaxed);
            c.total_ms.store(c.total_ms.load(std::memory_order_relaxed) + ms,
                             std::memory_order_relaxed);
            if (ms > c.max_ms.load(std::memory_order_relaxed))
                c.max_ms.store(ms, std::memory_order_relaxed);
            c.frames.fetch_add(1, std::memory_order_relaxed);

            // Exports run outside the timed region, before the swap.
            if (!jobs.empty()) {
                if (!export_data) export_data.emplace();
                drain_exports(jobs, dev, *export_data);
            }

            ctx.swap_buffers();
            if (first_frame.owns_lock()) first_frame.unlock();
        }
        if (first_frame.owns_lock()) first_frame.unlock();

        // One last pump, so a request the final frame posted (a clipboard write
        // from a Ctrl+C, say) is not dropped on the way out.
        ctx.poll_events();

        // Fulfil queued exports before the GL objects go out of scope.
        retire_pending_exports();

        running_.store(false);
        if (on_close_) on_close_();
    }
} // namespace sextant
