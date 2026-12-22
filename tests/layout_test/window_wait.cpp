// The wait/pump API: Figure::wait_closed(), Figure::run() and
// Figure::poll_events(), over the process-wide open-window registry. These
// checks open real windows on their own threads, as show() always has.
// Part of sextant_layout_test; see layout_test.h.
#include "layout_test.h"
#include "window_registry.h"
#include "window_broker.h"
#include "platform/platform.h"
#include <GLFW/glfw3.h>
#include <string>

namespace lt {
    using namespace sextant;

    namespace {
        using Clock = std::chrono::steady_clock;

        double ms_since(Clock::time_point t0) {
            return std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
        }

        // A small window with one line in it; the picture is beside the point.
        std::shared_ptr<Figure> window_figure(const char* title) {
            auto fig = Figure::create({.width = 320, .height = 240, .title = title});
            const std::vector<double> x{0.0, 1.0, 2.0, 3.0};
            const std::vector<double> y{0.0, 1.0, 0.5, 1.5};
            fig->axes()->line(x, y);
            return fig;
        }

        // Wakes every waiter without changing the count. The blocking checks below
        // arm it so a lost wakeup fails a timing check instead of hanging the suite.
        struct Watchdog {
            std::thread       t;
            std::atomic<bool> done{false};

            explicit Watchdog(double after_s) {
                t = std::thread([this, after_s] {
                    const auto deadline = Clock::now() +
                        std::chrono::milliseconds(static_cast<int>(after_s * 1000));
                    while (!done.load() && Clock::now() < deadline)
                        std::this_thread::sleep_for(std::chrono::milliseconds(20));
                    if (!done.load()) {          // nothing woke the waiter -- prod it
                        register_open_window();
                        unregister_open_window();
                    }
                });
            }

            ~Watchdog() { done.store(true); t.join(); }
        };
    } // namespace

    // -------------------------------------------------------------------------
    // wait_closed(): the timeout, the wait, and the figure that has no window
    // -------------------------------------------------------------------------
    void test_wait_closed() {
        std::printf("\n[window wait: wait_closed()]\n");

        check(open_window_count() == 0, "wait_closed: no window is open before the first show()");
        check(Figure::create()->wait_closed(), "wait_closed: a figure never shown is already closed");

        auto fig = window_figure("wait_closed");
        fig->show(false);
        check(fig->is_open() && open_window_count() == 1,
              "wait_closed: show() registers the window it opened");

        // The timeout: the window is still up, so the wait gives up and says so.
        auto t0 = Clock::now();
        const bool timed_out = !fig->wait_closed(0.2);
        const double waited_out = ms_since(t0);
        check(timed_out, "wait_closed: returns false while the window is still open");
        check(waited_out >= 150.0, "wait_closed: and only after the timeout it was given");
        check(fig->is_open(), "wait_closed: a timeout leaves the window open");

        // Closed from another thread: the wait returns once it happens, not before.
        {
            Watchdog wd(10.0);
            std::thread closer([&fig] {
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                fig->close();
            });
            t0 = Clock::now();
            const bool closed = fig->wait_closed(30.0);
            const double waited = ms_since(t0);
            closer.join();
            check(closed, "wait_closed: returns true once close() runs on another thread");
            check(waited >= 150.0 && waited < 5000.0,
                  "wait_closed: having blocked until then, and no longer");
        }
        check(!fig->is_open() && open_window_count() == 0,
              "wait_closed: the closed window leaves the registry");

        t0 = Clock::now();
        check(fig->wait_closed() && ms_since(t0) < 200.0,
              "wait_closed: an already-closed figure returns at once, with no timeout given");

        // The destructor closes too, so it must retire the registration as well.
        auto doomed = window_figure("wait_closed dtor");
        doomed->show(false);
        check(open_window_count() == 1, "wait_closed: a second figure registers in its turn");
        doomed.reset();
        check(open_window_count() == 0, "wait_closed: ~Figure() unregisters what show() registered");
    }

    // -------------------------------------------------------------------------
    // A show() that cannot make its window, while another thread waits for it.
    // Leaving the registry is what wakes the wait, so by then the figure has to
    // read closed: a waiter that still saw it open would sleep for good.
    // -------------------------------------------------------------------------
    void test_wait_failed_show() {
        std::printf("\n[window wait: a show() that fails]\n");

        // -1 is no client API, so glfwCreateWindow() refuses it on every platform
        // (0 is GLFW_NO_API, a window without a context). The hint is sticky. No
        // window is open here, so no other thread is in GLFW.
        const auto client_api = [](int api) { glfwWindowHint(GLFW_CLIENT_API, api); };
        ensure_glfw_init();
        auto fig = window_figure("failed show");
        fig->show(false);   // the first one also starts what later ones reuse
        fig->close();

        constexpr int kTries = 20;
        int threw = 0, seen = 0, open_after = 0, returned = 0;
        client_api(-1);
        for (int i = 0; i < kTries; ++i) {
            std::atomic<bool> done{false};
            bool woke = false;
            std::thread waiter([&] {
                while (!fig->is_open() && !done.load()) std::this_thread::yield();
                woke = fig->wait_closed(10.0);
            });
            // Looks at the figure the moment it has left the registry.
            std::thread observer([&] {
                while (open_window_count() == 0) if (done.load()) return;
                while (open_window_count() != 0) {}
                ++seen;
                if (fig->is_open()) ++open_after;
            });
            try { fig->show(false); } catch (const std::runtime_error& e) {
                if (std::string(e.what()).find("glfwCreateWindow failed") != std::string::npos) ++threw;
            }
            done.store(true);
            waiter.join();
            observer.join();
            if (woke) ++returned;
        }
        client_api(GLFW_OPENGL_API);

        check(threw == kTries && !fig->is_open() && open_window_count() == 0,
              "failed show: it throws, and leaves the figure closed");
        check(seen > 0 && open_after == 0, "failed show: the figure reads closed before the waits are woken");
        check(returned == kTries, "failed show: a wait on another thread returns");

        fig->show(false);
        check(fig->is_open(), "failed show: and the figure can be shown again");
        fig->close();
    }

    // -------------------------------------------------------------------------
    // run(), poll_events(), and the registry's arithmetic across two windows
    // -------------------------------------------------------------------------
    void test_run_until_closed() {
        std::printf("\n[window wait: run() and poll_events()]\n");

        auto t0 = Clock::now();
        Figure::run();
        check(ms_since(t0) < 200.0, "run: returns at once when no figure is open");

        // From a thread that is not the main one: nothing at all where every
        // window pumps itself, and a refusal where the pump belongs to the main
        // thread -- calling it elsewhere there would pump nobody's window.
        bool polled = false, refused = false;
        std::thread poller([&polled, &refused] {
            try {
                Figure::poll_events();
                polled = true;
            } catch (const std::logic_error&) {
                refused = true;
            }
        });
        poller.join();
        check(platform::windows_on_main_thread ? refused : polled,
              "poll_events: off the main thread, a no-op here and a refusal where "
              "the pump lives on it");

        auto a = window_figure("run A");
        auto b = window_figure("run B");
        a->show(false);
        b->show(false);
        check(open_window_count() == 2, "run: two windows, two registrations");

        // show() again on the open figure replaces its window rather than
        // counting a second one, and leaves the figure open.
        a->show(false);
        check(a->is_open() && open_window_count() == 2,
              "run: a second show() on the same figure replaces its window");

        {
            Watchdog wd(10.0);
            std::thread closer([&a, &b] {
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
                a->close();
                std::this_thread::sleep_for(std::chrono::milliseconds(150));
                b->close();
            });
            t0 = Clock::now();
            Figure::run();
            const double waited = ms_since(t0);
            closer.join();
            check(waited >= 250.0 && waited < 5000.0,
                  "run: returns when the last figure closes, not the first");
        }
        check(!a->is_open() && !b->is_open() && open_window_count() == 0,
              "run: both figures are closed and the registry is empty");
    }

    // -------------------------------------------------------------------------
    // frame_stats() from any thread, while show() and close() run on another
    // (the counters are the Figure's, not the WindowThread's)
    // -------------------------------------------------------------------------
    void test_frame_stats_any_thread() {
        std::printf("\n[window wait: frame_stats() from any thread]\n");

        auto fig = window_figure("frame_stats");
        check(fig->frame_stats().frames == 0, "frame_stats: zero before show()");

        // Where this thread is the pump, the window only draws while it pumps.
        auto wait_until = [](const std::function<bool()>& done) {
            if (pump_runs_here()) return pump_until(done, 10.0);
            const auto end = Clock::now() + std::chrono::seconds(10);
            while (!done() && Clock::now() < end)
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            return done();
        };

        std::atomic<bool> stop{false};
        std::atomic<unsigned long long> reads{0}, most{0};
        std::thread reader([&] {
            while (!stop.load()) {
                const FrameStats s = fig->frame_stats();
                if (s.frames > most.load()) most.store(s.frames);
                reads.fetch_add(1);
            }
        });

        bool drew = true, zeroed = true;
        for (int round = 0; round < 3; ++round) {
            fig->show(false);
            drew = wait_until([&fig] { return fig->frame_stats().frames > 0; }) && drew;
            fig->close();
            zeroed = fig->frame_stats().frames == 0 && fig->frame_stats().total_ms == 0.0 && zeroed;
        }
        stop.store(true);
        reader.join();

        check(drew, "frame_stats: counts frames while the window is open, each time it is");
        check(zeroed, "frame_stats: and reads zero again after every close()");
        check(reads.load() > 0 && most.load() > 0,
              "frame_stats: read throughout from another thread ("
                  + std::to_string(reads.load()) + " reads, up to "
                  + std::to_string(most.load()) + " frames)");
    }
} // namespace lt
