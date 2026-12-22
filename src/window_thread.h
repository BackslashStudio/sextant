#pragma once
#include "sextant/figure.h"
#include "renderer/gl_context.h"
#include "renderer/render_device.h"
#include "renderer/data_renderer.h"
#include "plot_objects.h"
#include <thread>
#include <semaphore>
#include <atomic>
#include <functional>
#include <exception>
#include <future>
#include <mutex>
#include <string>
#include <vector>

namespace sextant {
struct FigureMeasure;
class FigureWindowShell;

// Render-loop timing, written by a window thread, read from any thread. Owned
// by the Figure rather than the WindowThread, so a read never races the
// thread's destruction in close().
struct FrameCounters {
    std::atomic<unsigned long long> frames{0};
    std::atomic<double>             total_ms{0.0};
    std::atomic<double>             last_ms{0.0};
    std::atomic<double>             max_ms{0.0};

    FrameStats load() const {
        FrameStats s;
        s.frames   = frames.load(std::memory_order_relaxed);
        s.total_ms = total_ms.load(std::memory_order_relaxed);
        s.last_ms  = last_ms.load(std::memory_order_relaxed);
        s.max_ms   = max_ms.load(std::memory_order_relaxed);
        return s;
    }

    // Only while no window thread writes (before start(), after stop()).
    void reset() {
        frames.store(0, std::memory_order_relaxed);
        total_ms.store(0.0, std::memory_order_relaxed);
        last_ms.store(0.0, std::memory_order_relaxed);
        max_ms.store(0.0, std::memory_order_relaxed);
    }
};

// Owns the GLFW window + GL context on a background thread.
// render_fn is called every frame; on_close is called once when the loop exits.
// Thread-safety: start() and stop() must be called from the same (caller) thread.
class WindowThread {
public:
    // `shell` is the window (its ImGui context and plot view), made on this
    // thread's context and owned by it.
    using RenderFn = std::function<void(GLContext&, RenderDevice&, FigureWindowShell&)>;
    using CloseFn  = std::function<void()>;

    // `counters` is borrowed and must outlive this object.
    WindowThread(FigureOptions opts, RenderFn render_fn, CloseFn on_close,
                 FrameCounters& counters);
    ~WindowThread();

    // Launch thread; blocks until window is visible. Throws what making the
    // window threw (no display, no GL 4.1), after joining the thread.
    void start();

    // Signal loop to exit and join thread. Safe to call multiple times.
    void stop();

    bool is_running() const { return running_.load(); }

    // `serviced == false`: the loop wasn't taking work (not started, stopping,
    // or submitted from this thread) -- fall back to a headless context.
    // `error` is set only when serviced; `image` only when serviced without one.
    struct ExportResult {
        bool               serviced = false;
        std::exception_ptr error;
        RgbaImage          image;
    };

    // Render a PNG or an SVG group on this thread's GL context after render_fn_
    // (outside FrameStats). The caller owns the inputs until the future is ready
    // and encodes the pixels itself.
    using ExportDraw = std::function<RgbaImage(RenderDevice&, DataRenderer&)>;
    std::future<ExportResult> submit_rgba_export(ExportDraw draw);

private:
    void thread_main();
    void run_loop();

    struct ExportJob {
        ExportDraw draw;
        std::promise<ExportResult> result;
    };

    // Window thread only. A frame takes the queued jobs before its GL lock and
    // serves them under it; retire_pending_exports() fulfils leftover jobs as
    // un-serviced when the loop exits.
    std::vector<ExportJob> take_exports();
    void drain_exports(std::vector<ExportJob>& jobs, RenderDevice& dev, DataRenderer& data);
    void retire_pending_exports();

    FigureOptions          opts_;
    RenderFn               render_fn_;
    CloseFn                on_close_;
    std::thread            thread_;
    std::binary_semaphore  ready_{0};
    // Set by the thread before the window was up, then ready_ released; start()
    // rethrows it. Written before the release, read after the acquire.
    std::exception_ptr     startup_error_;
    bool                   window_up_ = false; // thread-local use only
    // The window waits for a main thread that is not pumping: start() says so,
    // since the message handler must not run on this thread.
    std::atomic<bool>      no_pump_{false};
    std::atomic<bool>      running_{false};
    std::atomic<bool>      stop_requested_{false};
    // Set as thread_main() returns, after run_loop()'s GL objects are gone: what
    // a pumping stop() waits for before it joins.
    std::atomic<bool>      exited_{false};

    FrameCounters&         counters_;

    // Set before ready_.release() (the happens-before edge). Lets a submit from
    // the window thread be rejected instead of deadlocking.
    std::thread::id        loop_thread_id_{};

    // export_jobs_/accepting_exports_ are guarded by export_mutex_;
    // exports_pending_ lets the frame loop check for work without locking.
    std::mutex             export_mutex_;
    std::vector<ExportJob> export_jobs_;
    bool                   accepting_exports_ = false;
    std::atomic<bool>      exports_pending_{false};
};

// Test seam on the exporting caller only: stop the window after its first
// serviced draw and count how many times the caller switches to headless.
struct ExportTestProbe {
    int window_draws = 0;
    int headless_calls = 0;
};
extern thread_local ExportTestProbe* export_test_probe;

// Synchronous, like a serviced window export, but on the shared headless
// thread. An SVG group may return an empty image instead of waiting for a
// brokered window or failing for lack of GL. Draw errors still propagate.
RgbaImage render_headless(WindowThread::ExportDraw draw, bool vector_fallback = false);

} // namespace sextant
