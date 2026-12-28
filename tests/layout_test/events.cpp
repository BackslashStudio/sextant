// Interactive events: the per-figure channel that carries them from
// the window thread to whoever drains it, the GL-free translation of a frame of
// pointer/key input into events, and delivery through a real figure.
// Part of sextant_layout_test; see layout_test.h.
#include "layout_test.h"
#include "event_channel.h"
#include "figure_impl.h"
#include "plot_events.h"
#include "key_names.h"
#include "window_link.h"
#include "platform/platform.h"
#include "widgets/figure_window_shell.h"
#include <GLFW/glfw3.h>
#include <future>
#include <limits>
#include <mutex>

namespace lt {
    using namespace sextant;

    namespace {
        Event ev(EventKind k, float x = 0.0f) {
            Event e;
            e.kind = k;
            e.x = x;
            return e;
        }

        // Every kind before Pick, as a mask: the pointer tests below press over data and
        // would otherwise grow a Pick they are not about (test_pick_events() has its own).
        constexpr std::uint32_t kAll = (1u << 8) - 1;

        // Hand-built snapshots carry id 0. Number each kind's objects 1, 2, ...
        // in order (and a 3D snapshot's planes, and their sheets' objects), so a
        // pick's `pick_object` / `pick_plane` can be told from the index.
        void number_objects(RenderSnapshot& s) {
            for (PlotKind k : kPlotKinds2D)
                with_kind(s, k, [](auto& v) {
                    ObjectId n = 0;
                    for (auto& p : v) p.id = ++n;
                    return 0;
                }, 0);
        }
        void number_objects(RenderSnapshot3D& s) {
            for (PlotKind k : kPlotKinds3D)
                with_kind(s, k, [](auto& v) {
                    ObjectId n = 0;
                    for (auto& p : v) p.id = ++n;
                    return 0;
                }, 0);
            ObjectId n = 0;
            for (PlaneSnapshot& pl : s.planes) {
                pl.id = ++n;
                number_objects(pl.sheet);
            }
        }
    } // namespace

    // -------------------------------------------------------------------------
    // The channel
    // -------------------------------------------------------------------------
    void test_event_channel() {
        std::printf("\n[events: the channel]\n");

        // ---- What is wanted decides what is queued at all.
        {
            auto ch = EventChannel::create();
            check(ch->wanted_mask() == 0 && !ch->wants(EventKind::Scroll),
                  "events: nothing is wanted before a callback is connected");
            ch->push(ev(EventKind::Scroll));
            check(!ch->has_pending(), "events: an event nobody wants is not queued");

            const int id = ch->connect(EventKind::Scroll, [](const Event&) {});
            check(ch->wants(EventKind::Scroll) && !ch->wants(EventKind::KeyDown),
                  "events: connect() wants exactly its kind");
            ch->push(ev(EventKind::Scroll));
            check(ch->has_pending(), "events: a wanted event is queued");
            ch->disconnect(id);
            check(!ch->wants(EventKind::Scroll), "events: disconnect() stops wanting it");
            check(ch->dispatch() == 1 && !ch->has_pending(),
                  "events: what was queued before the disconnect is still taken");
            ch->disconnect(9999); // unknown id: ignored
        }

        // ---- Delivery is in order, per kind in connection order, on this thread.
        {
            auto ch = EventChannel::create();
            std::vector<std::string> log;
            std::thread::id where{};
            ch->connect(EventKind::MouseDown, [&](const Event& e) {
                log.push_back("down" + std::to_string(static_cast<int>(e.x)));
                where = std::this_thread::get_id();
            });
            ch->connect(EventKind::MouseDown, [&](const Event& e) {
                log.push_back("also" + std::to_string(static_cast<int>(e.x)));
            });
            ch->connect(EventKind::KeyDown, [&](const Event& e) { log.push_back("key" + e.key); });

            Event k = ev(EventKind::KeyDown);
            k.key = "a";
            ch->push(ev(EventKind::MouseDown, 1));
            ch->push(k);
            ch->push(ev(EventKind::MouseDown, 2));
            check(ch->dispatch() == 3, "events: dispatch() returns how many events it took");
            const std::vector<std::string> want{"down1", "also1", "keya", "down2", "also2"};
            check(log == want, "events: delivered in queue order, handlers in connection order");
            check(where == std::this_thread::get_id(), "events: on the draining thread");
            check(ch->dispatch() == 0, "events: nothing is delivered twice");
        }

        // ---- Coalescing.
        {
            auto ch = EventChannel::create();
            std::vector<Event> got;
            for (EventKind k : {EventKind::MouseMove, EventKind::Scroll, EventKind::Resize,
                                EventKind::MouseDown})
                ch->connect(k, [&](const Event& e) { got.push_back(e); });

            ch->push(ev(EventKind::MouseMove, 1));
            ch->push(ev(EventKind::MouseMove, 2));
            ch->push(ev(EventKind::MouseMove, 3));
            check(ch->dispatch() == 1 && got.size() == 1 && got[0].x == 3.0f,
                  "events: back-to-back moves collapse to the latest");

            got.clear();
            Event s1 = ev(EventKind::Scroll, 1);
            s1.scroll_y = 1.0;
            Event s2 = ev(EventKind::Scroll, 2);
            s2.scroll_y = 2.5;
            s2.scroll_x = 0.5;
            ch->push(s1);
            ch->push(s2);
            ch->dispatch();
            check(got.size() == 1 && got[0].scroll_y == 3.5 && got[0].scroll_x == 0.5 && got[0].x == 2.0f,
                  "events: back-to-back scrolls add their offsets and keep the latest position");

            got.clear();
            ch->push(ev(EventKind::MouseMove, 1));
            ch->push(ev(EventKind::MouseDown, 5));
            ch->push(ev(EventKind::MouseMove, 2));
            ch->dispatch();
            check(got.size() == 3 && got[0].kind == EventKind::MouseMove &&
                  got[1].kind == EventKind::MouseDown && got[2].kind == EventKind::MouseMove,
                  "events: a move does not merge across a click, which would reorder them");

            got.clear();
            Event r1 = ev(EventKind::Resize);
            r1.width = 10;
            Event r2 = ev(EventKind::Resize);
            r2.width = 20;
            ch->push(r1);
            ch->push(r2);
            ch->dispatch();
            check(got.size() == 1 && got[0].width == 20, "events: resizes collapse to the latest");
        }

        // ---- disconnect() from a callback, and a drain from inside one.
        {
            auto ch = EventChannel::create();
            int a_calls = 0, b_calls = 0, nested = -1;
            int b_id = 0;
            ch->connect(EventKind::KeyDown, [&](const Event&) {
                ++a_calls;
                ch->disconnect(b_id);
                nested = ch->dispatch();
            });
            b_id = ch->connect(EventKind::KeyDown, [&](const Event&) { ++b_calls; });
            ch->push(ev(EventKind::KeyDown));
            ch->push(ev(EventKind::KeyDown));
            ch->dispatch();
            check(a_calls == 2 && b_calls == 0,
                  "events: a handler disconnected by an earlier one is not called, even in the same batch");
            check(nested == 0, "events: a drain from inside a callback returns 0");
        }

        // ---- A throwing callback is reported and does not stop delivery.
        {
            std::vector<std::string> messages;
            const MessageHandler old = Figure::set_message_handler(
                [&](std::string_view m) { messages.emplace_back(m); });
            auto ch = EventChannel::create();
            int after = 0;
            ch->connect(EventKind::KeyDown, [](const Event&) { throw std::runtime_error("boom"); });
            ch->connect(EventKind::KeyDown, [&](const Event&) { ++after; });
            ch->push(ev(EventKind::KeyDown));
            ch->push(ev(EventKind::KeyDown));
            ch->dispatch();
            Figure::set_message_handler(old);
            check(after == 2, "events: a throwing callback does not stop the ones after it");
            check(messages.size() == 2 && messages[0].find("boom") != std::string::npos,
                  "events: and its message goes to the message handler");
        }

        // ---- Bounds: coalescible events go first, clicks and keys are kept.
        {
            auto ch = EventChannel::create();
            ch->connect(EventKind::MouseMove, [](const Event&) {});
            ch->connect(EventKind::KeyDown, [](const Event&) {});
            // Alternating, so nothing merges.
            for (std::size_t i = 0; i < EventChannel::kSoftCapacity; ++i)
                ch->push(ev(i % 2 == 0 ? EventKind::MouseMove : EventKind::KeyDown));
            check(ch->dropped() == 0, "events: nothing is dropped up to the soft bound");
            ch->push(ev(EventKind::KeyDown));
            check(ch->dropped() == 1, "events: past it, a queued move is dropped to make room for a key");
            check(ch->dispatch() == static_cast<int>(EventChannel::kSoftCapacity),
                  "events: the queue held exactly the bound");

            // Now a queue of keys only: a move has nothing to displace and is dropped.
            auto ch2 = EventChannel::create();
            ch2->connect(EventKind::MouseMove, [](const Event&) {});
            ch2->connect(EventKind::KeyDown, [](const Event&) {});
            for (std::size_t i = 0; i < EventChannel::kSoftCapacity; ++i)
                ch2->push(ev(EventKind::KeyDown));
            ch2->push(ev(EventKind::MouseMove));
            check(ch2->dropped() == 1, "events: a move is dropped when the queue is full of keys");
            ch2->push(ev(EventKind::KeyDown));
            check(ch2->dropped() == 1, "events: a key is still kept past the soft bound");
        }

        // ---- One delivery at a time, in order, whoever asks for it.
        {
            auto ch = EventChannel::create();
            std::vector<std::string> log;
            int depth = 0, deepest = 0, nested = -1;
            ch->connect(EventKind::Close, [&](const Event&) { log.emplace_back("close"); });
            const MessageHandler old = Figure::set_message_handler([&](std::string_view m) {
                deepest = std::max(deepest, ++depth);
                log.emplace_back(m);
                if (m == "a" || m == "order") {
                    // What a window may do meanwhile.
                    ch->push_message("b");
                    ch->push(ev(EventKind::Close));
                }
                if (m == "a") {
                    // What close() and a drain do.
                    ch->deliver_messages();
                    nested = ch->dispatch();
                }
                --depth;
            });
            ch->push_message("order");
            check(ch->dispatch() == 1 && log == std::vector<std::string>{"order", "b", "close"},
                  "events: an event never overtakes a message queued before it");

            const std::vector<std::string> in_order{"a", "b", "close"};
            log.clear();
            ch->push_message("a");
            check(ch->dispatch() == 1 && log == in_order && deepest == 1 && nested == 0, "events: the message handler is not re-entered by a drain");

            log.clear();
            nested = -1;
            ch->push_message("a");
            ch->deliver_messages();
            check(log == std::vector<std::string>{"a", "b"} && nested == 0 && deepest == 1,
                  "events: nor while close() delivers, which leaves the events queued");
            check(ch->dispatch() == 1 && log == in_order, "events: for the next drain");
            Figure::set_message_handler(old);
        }

        // ---- A handler that blocks, under a caller's lock: the window's side
        // and a second delivery do not wait for it, and nothing is lost.
        {
            auto ch = EventChannel::create();
            std::mutex graph;
            std::vector<std::string> log;
            std::promise<void> entered, release;
            const MessageHandler old = Figure::set_message_handler([&](std::string_view m) {
                log.emplace_back(m);
                if (m != "first") return;
                entered.set_value();
                release.get_future().wait_for(std::chrono::seconds(20));
            });
            ch->push_message("first");
            std::thread drain([&] {
                std::lock_guard<std::mutex> lock(graph);
                ch->dispatch();
            });
            entered.get_future().wait();
            auto window_side = std::async(std::launch::async, [&] {
                ch->push_message("second");
                ch->deliver_messages();
            });
            const bool free = window_side.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
            const bool held = !graph.try_lock();
            if (!held) graph.unlock();
            release.set_value();
            drain.join();
            window_side.wait();
            check(free && held, "events: reporting does not wait for a blocked handler");
            check(log == std::vector<std::string>{"first", "second"},
                  "events: and the delivery under way hands it over, once");
            Figure::set_message_handler(old);
        }

        // ---- A channel destroyed with work queued takes it off the total.
        {
            const bool before = any_events_pending();
            {
                auto ch = EventChannel::create();
                ch->connect(EventKind::Close, [](const Event&) {});
                ch->push(ev(EventKind::Close));
                ch->push_message("never delivered");
            }
            check(!before && !any_events_pending(), "events: a destroyed channel leaves nothing pending");
        }

        // ---- Messages: queued whatever is connected, delivered before the events.
        {
            std::vector<std::string> log;
            const MessageHandler old = Figure::set_message_handler(
                [&](std::string_view m) { log.emplace_back(m); });
            auto ch = EventChannel::create();
            ch->push_message("one");
            check(log.empty() && ch->has_pending(), "events: a message waits for a drain, nothing connected");
            ch->connect(EventKind::KeyDown, [&](const Event&) {
                log.emplace_back("key");
                ch->push_message("from callback");
                check(ch->dispatch() == 0 && log.back() == "key", "events: a nested drain delivers no message");
            });
            ch->push(ev(EventKind::KeyDown));
            ch->push_message("two");
            check(ch->dispatch() == 1, "events: dispatch() counts events, not messages");
            check(log == std::vector<std::string>{"one", "two", "key", "from callback"},
                  "events: messages in order, before the events; one queued meanwhile follows");
            check(!ch->has_pending() && ch->dispatch() == 0 && log.size() == 4,
                  "events: each message is delivered once");
            Figure::set_message_handler(old);
        }

        // ---- Pushing from another thread while this one drains.
        {
            auto ch = EventChannel::create();
            std::vector<int> seen;
            ch->connect(EventKind::MouseDown, [&](const Event& e) { seen.push_back(static_cast<int>(e.x)); });
            constexpr int kN = 3000;
            std::thread producer([&] {
                for (int i = 0; i < kN; ++i) ch->push(ev(EventKind::MouseDown, static_cast<float>(i)));
            });
            const auto t0 = std::chrono::steady_clock::now();
            while (static_cast<int>(seen.size()) < kN &&
                   std::chrono::steady_clock::now() - t0 < std::chrono::seconds(10))
                ch->dispatch();
            producer.join();
            ch->dispatch();
            bool ordered = static_cast<int>(seen.size()) == kN;
            for (int i = 0; ordered && i < kN; ++i) ordered = seen[i] == i;
            check(ordered, "events: everything pushed from another thread arrives, in order");
        }
    }

    // -------------------------------------------------------------------------
    // Key names
    // -------------------------------------------------------------------------
    void test_event_key_names() {
        std::printf("\n[events: key names]\n");
        check(key_event_name(GLFW_KEY_A, 0) == "a", "key names: a letter is lower case");
        check(key_event_name(GLFW_KEY_A, ModShift) == "A", "key names: upper case with shift");
        check(key_event_name(GLFW_KEY_A, ModCtrl) == "ctrl+a", "key names: ctrl+a");
        check(key_event_name(GLFW_KEY_A, ModCtrl | ModShift) == "ctrl+A", "key names: ctrl+A");
        check(key_event_name(GLFW_KEY_LEFT, ModShift | ModAlt) == "alt+shift+left",
              "key names: modifiers in a fixed order, shift on a non-letter is spelled out");
        check(key_event_name(GLFW_KEY_ESCAPE, 0) == "escape", "key names: escape");
        check(key_event_name(GLFW_KEY_F5, 0) == "f5", "key names: a function key");
        check(key_event_name(GLFW_KEY_5, 0) == "5" && key_event_name(GLFW_KEY_KP_5, 0) == "5",
              "key names: a digit, keypad or not");
        check(key_event_name(GLFW_KEY_SPACE, 0) == "space", "key names: space");
        check(key_event_name(GLFW_KEY_LEFT_CONTROL, ModCtrl) == "ctrl",
              "key names: a modifier key's own event is the bare name, not ctrl+ctrl");
        check(key_event_name(GLFW_KEY_UNKNOWN, 0).empty(), "key names: an unknown key has none");

        Event e;
        check(make_key_event(GLFW_KEY_B, ModCtrl, true, e) && e.kind == EventKind::KeyDown &&
              e.key == "ctrl+b" && e.mods == kModCtrl,
              "key names: a press becomes a KeyDown carrying the name and mods");
        check(make_key_event(GLFW_KEY_B, 0, false, e) && e.kind == EventKind::KeyUp,
              "key names: a release becomes a KeyUp");
        check(!make_key_event(GLFW_KEY_UNKNOWN, 0, true, e), "key names: an unnamed key makes no event");
        check(static_cast<int>(kModCtrl) == static_cast<int>(ModCtrl) &&
              static_cast<int>(kModShift) == static_cast<int>(ModShift) &&
              static_cast<int>(kModAlt) == static_cast<int>(ModAlt) &&
              static_cast<int>(kModSuper) == static_cast<int>(ModSuper),
              "key names: the public modifier bits are the window link's");
    }

    // -------------------------------------------------------------------------
    // Frames of input to events
    // -------------------------------------------------------------------------
    void test_plot_events() {
        std::printf("\n[events: pointer input over the plot]\n");

        // Slot 1 is 2D, slot 2 is 3D with two planes.
        FigureSnapshot fs = one_line_snapshot({0.0, 1.0, 2.0}, {0.0, 1.0, 4.0});
        fs.axes[0].slot = AxesSlot{1, 2, 1};
        fs.axes.push_back({AxesSlot{1, 2, 2, 0, 2}, two_plane_snapshot()});

        const int W = 800, H = 400;
        const FigureLayout fl = compute_figure_layout(fs, W, H);
        std::vector<AxesLayout> layout;
        for (const CellLayout& c: fl.cells)
            layout.push_back({c.slot, c.tr,
                              c.box3d ? std::optional<Projector3D>(c.box3d->proj) : std::nullopt,
                              c.cell});
        check(layout.size() == 2, "plot events: one layout per axes");

        const CoordTransform& tr = layout[0].tr;
        const float fx = tr.px + tr.pw * 0.5f, fy = tr.py + tr.ph * 0.5f;       // frame of slot 1
        const PlotRect& c1 = layout[0].cell;
        const float ox = c1.x + 1.0f, oy = c1.y + 1.0f;                          // cell 1, outside its frame

        PlotEventTracker t;
        std::vector<Event> out;
        auto frame = [&](float x, float y, bool hovered, auto&& set,
                         PlotEventInfo what = {}, std::uint32_t wanted = kAll) {
            PlotInputFrame in;
            in.x = x;
            in.y = y;
            in.hovered = hovered;
            in.width = W;
            in.height = H;
            set(in);
            out.clear();
            collect_plot_events(t, in, what, fs, layout, wanted, out);
        };
        auto idle = [](PlotInputFrame&) {};

        // ---- Hover: a move, with the subplot and its data.
        frame(fx, fy, true, idle);
        check(out.size() == 1 && out[0].kind == EventKind::MouseMove,
              "plot events: the first hovered frame reports a move");
        check(out[0].axes == 1 && out[0].has_data &&
              std::fabs(out[0].xdata - tr.to_data_x(fx)) < 1e-9 &&
              std::fabs(out[0].ydata - tr.to_data_y(fy)) < 1e-9 && std::isnan(out[0].zdata),
              "plot events: over a 2D frame: its index, and x/y data, z NaN");
        check(out[0].x == fx && out[0].y == fy, "plot events: at the figure pixel");
        frame(fx, fy, true, idle);
        check(out.empty(), "plot events: a still cursor reports nothing");
        frame(fx + 5, fy, false, idle);
        check(out.empty(), "plot events: motion with nothing under it reports nothing");

        frame(ox, oy, true, idle);
        check(out.size() == 1 && out[0].axes == -1 && !out[0].has_data,
              "plot events: in a cell's margin: no frame, no data");

        // ---- A press begins on the plot, and is followed off it.
        frame(fx, fy, true, [](PlotInputFrame& in) { in.down[0] = true; });
        check(out.size() == 2 && out[0].kind == EventKind::MouseDown && out[0].button == 0 &&
              !out[0].double_click && out[0].axes == 1 && out[1].kind == EventKind::MouseMove,
              "plot events: a press reports MouseDown (and the move that came with it)");
        frame(fx + 40, fy + 40, false, [](PlotInputFrame& in) { in.down[0] = true; });
        check(out.size() == 1 && out[0].kind == EventKind::MouseMove,
              "plot events: a drag that left the image is still followed");
        frame(fx + 60, fy + 60, false, [](PlotInputFrame& in) { in.down[0] = false; });
        check(out.size() == 1 && out[0].kind == EventKind::MouseUp && out[0].button == 0 &&
              out[0].x == fx + 60,
              "plot events: and its release is reported off the plot too");

        // ---- A press that began elsewhere is not ours, wherever it ends.
        frame(fx, fy, false, [](PlotInputFrame& in) { in.down[0] = true; });
        check(out.empty(), "plot events: a press with something on top reports nothing");
        frame(fx, fy, true, [](PlotInputFrame& in) { in.down[0] = true; });
        check(out.empty(), "plot events: dragging onto the image from a panel reports nothing");
        frame(fx, fy, true, idle);
        check(out.empty(), "plot events: nor does that press's release");

        // ---- Other buttons, double click, modifiers.
        frame(fx, fy, true, [](PlotInputFrame& in) {
            in.down[1] = true;
            in.mods = kModCtrl;
        });
        check(!out.empty() && out[0].kind == EventKind::MouseDown && out[0].button == 1 &&
              out[0].mods == kModCtrl, "plot events: the right button, with the modifiers held");
        frame(fx, fy, true, idle);
        check(out.size() == 1 && out[0].kind == EventKind::MouseUp && out[0].button == 1,
              "plot events: and its release");
        frame(fx, fy, true, [](PlotInputFrame& in) {
            in.down[0] = true;
            in.double_click[0] = true;
        });
        check(!out.empty() && out[0].double_click, "plot events: a double click says so on its MouseDown");
        frame(fx, fy, true, idle);

        // ---- Scroll.
        frame(fx, fy, true, [](PlotInputFrame& in) { in.wheel_y = -2.0f; in.wheel_x = 0.5f; });
        check(out.size() == 1 && out[0].kind == EventKind::Scroll && out[0].scroll_y == -2.0 &&
              out[0].scroll_x == 0.5 && out[0].axes == 1,
              "plot events: the wheel, with its offsets and the subplot under it");
        frame(fx, fy, false, [](PlotInputFrame& in) { in.wheel_y = 1.0f; });
        check(out.empty(), "plot events: the wheel over a panel is not ours");

        // ---- What sextant did with it.
        {
            PlotEventInfo nav;
            nav.nav_drag = true;
            frame(fx, fy, true, [](PlotInputFrame& in) { in.down[0] = true; }, nav);
            check(out[0].consumed == EventConsumed::Navigate,
                  "plot events: a press that starts a pan is Navigate");
            frame(fx + 3, fy, true, [](PlotInputFrame& in) { in.down[0] = true; }, nav);
            check(out[0].kind == EventKind::MouseMove && out[0].consumed == EventConsumed::Navigate,
                  "plot events: and so are the moves of that pan");
            frame(fx + 3, fy, true, idle, {});
            check(out[0].kind == EventKind::MouseUp && out[0].consumed == EventConsumed::Navigate,
                  "plot events: and its release");

            PlotEventInfo grid;
            grid.grid_owns = true;
            frame(fx, fy, true, [](PlotInputFrame& in) { in.down[0] = true; }, grid);
            check(out[0].consumed == EventConsumed::GridDrag,
                  "plot events: a press on a grid boundary is GridDrag");
            frame(fx, fy, true, idle, grid);
            check(out[0].kind == EventKind::MouseUp && out[0].consumed == EventConsumed::GridDrag,
                  "plot events: through the release");

            frame(fx, fy, true, [](PlotInputFrame& in) { in.down[0] = true; });
            check(out[0].consumed == EventConsumed::None,
                  "plot events: a press that did nothing is None");
            PlotEventInfo sel;
            sel.selected_now = true;
            frame(fx, fy, true, idle, sel);
            check(out[0].kind == EventKind::MouseUp && out[0].consumed == EventConsumed::Select,
                  "plot events: a release that selected the subplot is Select");

            PlotEventInfo zoom;
            zoom.nav_wheel = true;
            frame(fx, fy, true, [](PlotInputFrame& in) { in.wheel_y = 1.0f; }, zoom);
            check(out[0].kind == EventKind::Scroll && out[0].consumed == EventConsumed::Navigate,
                  "plot events: a wheel that zooms is Navigate");
        }

        // ---- Only what is wanted is built; the state moves on regardless.
        frame(fx, fy, true, [](PlotInputFrame& in) { in.down[0] = true; in.wheel_y = 1.0f; },
              {}, event_bit(EventKind::Scroll));
        check(out.size() == 1 && out[0].kind == EventKind::Scroll,
              "plot events: kinds nobody wants are not produced");
        frame(fx, fy, true, idle, {}, event_bit(EventKind::MouseUp));
        check(out.size() == 1 && out[0].kind == EventKind::MouseUp,
              "plot events: a press that was not reported still pairs with its release");

        // ---- Resize: not the first size, only a change.
        PlotEventTracker rt;
        auto sized = [&](int w, int h) {
            PlotInputFrame in;
            in.width = w;
            in.height = h;
            out.clear();
            collect_plot_events(rt, in, {}, fs, layout, kAll, out);
        };
        sized(800, 400);
        check(out.empty(), "plot events: the initial size is not a resize");
        sized(800, 400);
        check(out.empty(), "plot events: an unchanged size is not one either");
        sized(640, 400);
        check(out.size() == 1 && out[0].kind == EventKind::Resize && out[0].width == 640 &&
              out[0].height == 400, "plot events: a changed size is, with the new one");

        // ---- 3D: the subplot always, data where the ray meets a plane.
        {
            const AxesLayout& a3 = layout[1];
            check(a3.proj3d.has_value(), "plot events: slot 2 is 3D");
            const PlotRect f = a3.proj3d->frame();
            int hits = 0, misses = 0;
            bool on_plane = true, axes_ok = true;
            for (int j = 1; j < 12; ++j)
                for (int i = 1; i < 12; ++i) {
                    const float x = f.x + f.w * i / 12.0f, y = f.y + f.h * j / 12.0f;
                    const PointLocation p = locate_point(fs, layout, x, y);
                    axes_ok = axes_ok && p.axes == 2;
                    if (!p.has_data) { ++misses; continue; }
                    ++hits;
                    // two_plane_snapshot(): XY at z = 0.25, YZ at x = 0.5.
                    on_plane = on_plane && (std::fabs(p.z - 0.25) < 1e-6 || std::fabs(p.x - 0.5) < 1e-6);
                }
            check(axes_ok, "plot events: every point in the 3D frame names its subplot");
            check(hits > 0 && on_plane,
                  "plot events: a ray that meets a plane reports the point on it");
            (void) misses;

            PlotEventTracker t3;
            out.clear();
            PlotInputFrame in;
            in.x = f.x + f.w * 0.5f;
            in.y = f.y + f.h * 0.5f;
            in.hovered = true;
            collect_plot_events(t3, in, {}, fs, layout, kAll, out);
            check(!out.empty() && out[0].axes == 2, "plot events: a 3D hover names its subplot");
        }

        // ---- A snapshot with no plane: no data, but still the subplot.
        {
            FigureSnapshot bare = make_snapshot3d(1, 1, 1, Camera3D{});
            const FigureLayout bl = compute_figure_layout(bare, 400, 400);
            std::vector<AxesLayout> bl3;
            for (const CellLayout& c: bl.cells)
                bl3.push_back({c.slot, c.tr,
                               c.box3d ? std::optional<Projector3D>(c.box3d->proj) : std::nullopt,
                               c.cell});
            const PlotRect f = bl3[0].proj3d->frame();
            const PointLocation p = locate_point(bare, bl3, f.x + f.w * 0.5f, f.y + f.h * 0.5f);
            check(p.axes == 1 && !p.has_data, "plot events: a 3D axes with no plane has no data point");
        }
    }

    // -------------------------------------------------------------------------
    // Pick: which object a press landed on
    // -------------------------------------------------------------------------
    void test_pick_events() {
        std::printf("\n[events: pick]\n");
        constexpr auto last = std::numeric_limits<int>::max();
        check(event_pick_index(last) == last && event_pick_index(static_cast<std::size_t>(last) + 1) == -1,
              "pick: an element beyond the event's index range reports -1");

        auto layout_of = [](const FigureSnapshot& fs, int w, int h) {
            const FigureLayout fl = compute_figure_layout(fs, w, h);
            std::vector<AxesLayout> layout;
            for (const CellLayout& c: fl.cells)
                layout.push_back({c.slot, c.tr,
                                  c.box3d ? std::optional<Projector3D>(c.box3d->proj) : std::nullopt,
                                  c.cell});
            return layout;
        };
        // A fresh press of `button` at (x, y), what the window would report.
        auto press = [](const FigureSnapshot& fs, const std::vector<AxesLayout>& layout,
                        float x, float y, std::uint32_t wanted = (1u << 9) - 1, int button = 0) {
            PlotEventTracker t;
            PlotInputFrame in;
            in.x = x;
            in.y = y;
            in.hovered = true;
            in.down[button] = true;
            std::vector<Event> out;
            HintIndexCache index;
            collect_plot_events(t, in, {}, fs, layout, wanted, out, &index);
            return out;
        };
        auto pick_of = [](const std::vector<Event>& evs) -> std::optional<Event> {
            for (const Event& e : evs)
                if (e.kind == EventKind::Pick) return e;
            return std::nullopt;
        };
        auto only_2d = [](auto&& fill) {
            RenderSnapshot rs;
            fill(rs);
            number_objects(rs);
            FigureSnapshot fs;
            fs.axes.push_back({AxesSlot{1, 1, 1}, std::move(rs)});
            fs.generation = fs.data_generation = 1;
            return fs;
        };

        // ---- Lines: the nearer of two, and a miss.
        {
            FigureSnapshot fs = only_2d([](RenderSnapshot& rs) {
                LinePlot a, b;
                a.x = std::vector<double>{0.0, 1.0, 2.0, 3.0};
                a.y = std::vector<double>{0.0, 1.0, 2.0, 3.0};
                b.x = std::vector<double>{0.0, 1.0, 2.0, 3.0};
                b.y = std::vector<double>{3.0, 2.0, 1.0, 0.0};
                rs.lines.push_back(std::move(a));
                rs.lines.push_back(std::move(b));
            });
            const auto layout = layout_of(fs, 600, 400);
            const CoordTransform& tr = layout[0].tr;
            const float x = tr.to_px(2.0), y = tr.to_py(1.0);

            const auto evs = press(fs, layout, x, y);
            auto p = pick_of(evs);
            check(evs.size() >= 2 && evs[0].kind == EventKind::MouseDown,
                  "pick: a press reports its MouseDown first");
            check(p && p->pick_kind == PickKind::Line && p->pick_object == 2 && p->pick_index == 2 &&
                  p->pick_plane == 0 && p->pick_row == -1,
                  "pick: on the second line's third point: Line, id 2 (object 1), index 2");
            check(p && p->pick_rows == 0 && p->pick_cols == 0, "pick: a line has no grid size");
            check(p && p->x == x && p->y == y && p->axes == 1 && p->button == 0 && p->has_data,
                  "pick: with the press's own pixel, subplot and data");
            check(evs.size() >= 2 && evs[1].kind == EventKind::Pick,
                  "pick: right after the MouseDown");

            check(!pick_of(press(fs, layout, x, y + 60.0f)).has_value(),
                  "pick: a press 60 px from any point picks nothing");
            const auto miss = press(fs, layout, x, y + 60.0f);
            check(!miss.empty() && miss[0].kind == EventKind::MouseDown,
                  "pick: and is still a MouseDown");

            const auto r = pick_of(press(fs, layout, x, y, (1u << 9) - 1, 1));
            check(r && r->button == 1 && r->pick_object == 2,
                  "pick: the right button picks too, and says which");

            // What is wanted decides what is produced.
            const auto only_pick = press(fs, layout, x, y, event_bit(EventKind::Pick));
            check(only_pick.size() == 1 && only_pick[0].kind == EventKind::Pick,
                  "pick: with only Pick wanted, only the Pick comes");
            const auto only_down = press(fs, layout, x, y, event_bit(EventKind::MouseDown));
            check(only_down.size() == 1 && only_down[0].kind == EventKind::MouseDown,
                  "pick: with Pick not wanted, none is found");

            // The hint says what the pick found.
            const auto hit = find_pick(*fs.axes[0].snap2d(), layout[0].tr, x, y);
            const auto hint = find_hint(*fs.axes[0].snap2d(), layout[0].tr, x, y);
            check(hit && hint && format_pick(*fs.axes[0].snap2d(), *hit) == hint->text &&
                  hit->anchor_x == hint->anchor_x && hit->anchor_y == hint->anchor_y,
                  "pick: the hover hint is exactly the pick's text");
        }

        // ---- Scatter, scatter_z, bars.
        {
            FigureSnapshot fs = only_2d([](RenderSnapshot& rs) {
                ScatterPlot s;
                s.x = std::vector<double>{0.0, 1.0, 2.0};
                s.y = std::vector<double>{0.0, 2.0, 1.0};
                rs.scatters.push_back(std::move(s));
            });
            auto layout = layout_of(fs, 600, 400);
            auto p = pick_of(press(fs, layout, layout[0].tr.to_px(1.0), layout[0].tr.to_py(2.0)));
            check(p && p->pick_kind == PickKind::Scatter && p->pick_object == 1 && p->pick_index == 1,
                  "pick: a scatter point");

            fs = only_2d([](RenderSnapshot& rs) {
                ScatterZPlot s;
                s.x = std::vector<double>{0.0, 1.0, 2.0};
                s.y = std::vector<double>{0.0, 2.0, 1.0};
                s.z = std::vector<double>{5.0, 6.0, 7.0};
                rs.scatter_z.push_back(std::move(s));
            });
            layout = layout_of(fs, 600, 400);
            p = pick_of(press(fs, layout, layout[0].tr.to_px(2.0), layout[0].tr.to_py(1.0)));
            check(p && p->pick_kind == PickKind::ScatterZ && p->pick_index == 2,
                  "pick: a scatter_z point");

            fs = only_2d([](RenderSnapshot& rs) {
                BarPlot b;
                b.centers = std::vector<double>{1.0, 2.0, 3.0};
                b.heights = std::vector<double>{2.0, 4.0, 3.0};
                b.bar_width = 0.5;
                rs.bars.push_back(std::move(b));
            });
            layout = layout_of(fs, 600, 400);
            p = pick_of(press(fs, layout, layout[0].tr.to_px(2.0), layout[0].tr.to_py(4.0)));
            check(p && p->pick_kind == PickKind::Bar && p->pick_object == 1 && p->pick_index == 1,
                  "pick: a bar, by the top of it");
        }

        // ---- Ids of a real figure, and a pick whose object is gone.
        {
            auto fig = Figure::create({.width = 600, .height = 400});
            auto ax  = fig->add_subplot(1, 1, 1);
            const std::vector<double> x{0.0, 1.0, 2.0}, up{0.0, 1.0, 2.0}, down{2.0, 1.0, 0.0};
            ax->line(x, up);
            const ObjectId a = ax->last_object();
            ax->line(x, down);
            const ObjectId b = ax->last_object();
            auto snap_of = [&] { return detail::FigureAccess::impl(*fig).build_figure_snapshot(); };

            FigureSnapshot fs = snap_of();
            auto layout = layout_of(fs, 600, 400);
            const float px = layout[0].tr.to_px(0.0), py = layout[0].tr.to_py(0.0);
            const auto p = pick_of(press(fs, layout, px, py));
            check(p && p->pick_object == a && p->pick_plane == 0 && ax->find_object(a)->index == 0
                  && ax->find_object(b)->index == 1,
                  "pick: a real figure's pick names the line's ObjectId; find_object() gives its index");

            ax->remove(a);
            fs = snap_of();
            layout = layout_of(fs, 600, 400);
            check(!pick_of(press(fs, layout, px, py)).has_value() && p && !ax->find_object(p->pick_object),
                  "pick: after remove() the point is gone, and the old event's id finds nothing");
            const auto q = pick_of(press(fs, layout, layout[0].tr.to_px(0.0), layout[0].tr.to_py(2.0)));
            check(q && q->pick_object == b && ax->find_object(b)->index == 0,
                  "pick: the survivor keeps its id while its index closed up to 0");
        }

        // ---- A heatmap cell, for both origins.
        for (const char* origin : {"lower", "upper"}) {
            FigureSnapshot fs = only_2d([origin](RenderSnapshot& rs) {
                HeatmapPlot hp;
                hp.rows = 2;
                hp.cols = 3;
                hp.data = std::vector<float>{0, 1, 2, 3, 4, 5};
                hp.xrange = {0.0, 3.0};
                hp.yrange = {0.0, 2.0};
                hp.opts.origin = origin;
                hp.opts.hint_labels = {"a", "b", "c", "d", "e", "f"};
                rs.heatmaps.push_back(std::move(hp));
            });
            const auto layout = layout_of(fs, 600, 400);
            const CoordTransform& tr = layout[0].tr;
            // The cell in column 2, second from the bottom (data y in [1, 2]).
            auto p = pick_of(press(fs, layout, tr.to_px(2.5), tr.to_py(1.5)));
            const int j = std::string(origin) == "lower" ? 1 : 0;
            check(p && p->pick_kind == PickKind::Heatmap && p->pick_row == 2 && p->pick_col == j &&
                  p->pick_index == 4 + j,
                  std::string("pick: a heatmap cell: x, y and flat index (origin ") + origin + ")");
            check(p && p->pick_rows == 3 && p->pick_cols == 2,
                  std::string("pick: heatmap size is nx by ny (origin ") + origin + ")");
            const auto h = find_hint(std::get<RenderSnapshot>(fs.axes[0].snap), tr, tr.to_px(2.2), tr.to_py(1.8));
            check(h && h->text == (j ? "x=2.5, y=1.5, value=5\nf" : "x=2.5, y=1.5, value=4\ne"),
                  "heatmap: centre in data units, value and label at x * ny + y");
        }

        // ---- 3D, through the projector.
        {
            Transform3D tf;
            tf.xmin = tf.ymin = tf.zmin = 0.0;
            tf.xmax = tf.ymax = tf.zmax = 10.0;
            const PlotRect frame{20.0f, 15.0f, 400.0f, 320.0f};
            Camera3D cam;
            cam.azimuth = -55.0;
            cam.elevation = 24.0;
            cam.projection = Projection::Orthographic;
            const Projector3D proj(tf, cam, frame, 0.1f);

            auto figure3d = [](RenderSnapshot3D rs) {
                number_objects(rs);
                FigureSnapshot fs;
                fs.axes.push_back({AxesSlot{1, 1, 1}, std::move(rs)});
                fs.generation = fs.data_generation = 1;
                return fs;
            };
            std::vector<AxesLayout> layout3(1);
            layout3[0].slot = AxesSlot{1, 1, 1};
            layout3[0].proj3d = proj;
            layout3[0].cell = frame;

            // The pick at a pixel, by the search and through the events; they agree.
            auto pick3 = [&](RenderSnapshot3D rs, const Px3& q, PickKind kind, int object,
                             int element, int plane, const char* what) {
                const FigureSnapshot fs = figure3d(std::move(rs));
                const RenderSnapshot3D& s = *fs.axes[0].snap3d();
                const auto hit = find_pick3d(s, proj, q.x, q.y);
                check(hit && hit->kind == kind && static_cast<int>(hit->object) == object &&
                      static_cast<int>(hit->element) == element && hit->plane == plane,
                      std::string("pick 3D: ") + what + " (search)");
                const auto hint = find_hint3d(s, proj, q.x, q.y);
                check(hit && hint && format_pick3d(s, *hit) == hint->text,
                      std::string("pick 3D: ") + what + " -- the hint is the pick's text");
                auto p = pick_of(press(fs, layout3, q.x, q.y));
                check(p && p->pick_kind == kind && p->pick_object == static_cast<ObjectId>(object + 1) &&
                      p->pick_index == element && p->pick_plane == static_cast<ObjectId>(plane + 1) && p->axes == 1,
                      std::string("pick 3D: ") + what + " (event)");
                return p ? *p : Event{};
            };

            {
                RenderSnapshot3D rs;
                Bar3DPlot grid = bar3d_grid();
                grid.v = std::vector<double>{2.0, 5.0};
                grid.heights = std::vector<double>{1, 2, 4, 5, 7, 8};
                rs.bars3d.push_back(grid);
                const std::size_t k = grid.index_of(2, 0);
                const Px3 top = proj.project(grid.u[2], grid.v[0], grid.h_hi(k));
                const Event e = pick3(std::move(rs), top, PickKind::Bar3D, 0, static_cast<int>(k), -1,
                                      "a bar's top face");
                check(e.pick_row == 2 && e.pick_col == 0, "pick 3D: a bar reports its grid position");
                check(e.pick_rows == 3 && e.pick_cols == 2, "pick 3D: bar grid size is nu by nv");
            }
            {
                RenderSnapshot3D rs;
                SurfacePlot sp;
                sp.u = std::vector<double>{0, 2, 4, 6};
                sp.v = std::vector<double>{1, 3, 5};
                sp.heights = std::vector<double>{1, 2, 3, 4, 5, 6, 7, 8, 9, 8, 7, 6};
                rs.surfaces.push_back(sp);
                const Px3 q = proj.project(sp.u[1], sp.v[1], sp.heights[4]);
                const Event e = pick3(std::move(rs), q, PickKind::Surface, 0, 4, -1,
                                      "a surface sample");
                check(e.pick_row == 1 && e.pick_col == 1, "pick 3D: a surface sample reports its grid position");
                check(e.pick_rows == 4 && e.pick_cols == 3, "pick 3D: surface size counts samples, not cells");
            }
            {
                RenderSnapshot3D rs;
                Scatter3DPlot c;
                c.x = std::vector<double>{2.0, 5.0, 8.0};
                c.y = std::vector<double>{2.0, 6.0, 3.0};
                c.z = std::vector<double>{3.0, 5.0, 7.0};
                rs.scatter3d.push_back(c);
                pick3(std::move(rs), proj.project(5.0, 6.0, 5.0), PickKind::Scatter3D, 0, 1, -1,
                      "a cloud marker");
            }
            {
                RenderSnapshot3D rs;
                Line3DPlot path;
                path.x = std::vector<double>{2.0, 5.0, 8.0};
                path.y = std::vector<double>{2.0, 6.0, 3.0};
                path.z = std::vector<double>{3.0, 5.0, 7.0};
                path.opts.linewidth = 10.0f;
                rs.lines3d.push_back(path);
                pick3(std::move(rs), proj.project(8.0, 3.0, 7.0), PickKind::Line3D, 0, 2, -1,
                      "a path vertex");
            }
            {
                // A line on the second plane; the first has nothing to draw, so it is
                // skipped, and the plane's index is still 1.
                RenderSnapshot3D two = two_plane_snapshot();
                RenderSnapshot3D rs;
                rs.planes.push_back(PlaneSnapshot{});
                rs.planes.push_back(two.planes[0]);
                pick3(std::move(rs), proj.project(1.0, 1.0, 0.25), PickKind::Line, 0, 1, 1,
                      "a line on a plane");
            }
            {
                // A pixel over nothing.
                RenderSnapshot3D rs;
                const Bar3DPlot grid = bar3d_grid();
                rs.bars3d.push_back(grid);
                const FigureSnapshot fs = figure3d(std::move(rs));
                check(!pick_of(press(fs, layout3, frame.x + 1.0f, frame.y + 1.0f)).has_value(),
                      "pick 3D: a pixel over nothing picks nothing");
            }
        }

        // A sheet between the eye and the volume answers only at its point.
        {
            auto fig = Figure::create();
            auto ax = fig->add_subplot3d(1, 1, 1);
            ax->set_camera({.azimuth = 0, .elevation = 0});
            const std::vector<double> x{-1, 2}, y{0, 3, 7}, z{0, 5};
            ax->volume(x, y, z, std::vector<double>(12, 0), {.visible = false});
            ax->volume(x, y, z, std::vector<double>{0, 0, 0, 0, 0, 0, 1, 2, 3, 4, 5, 6}, {.opacity = {{0, 1}}});
            const auto id = ax->last_object();
            ax->plane(PlaneOrientation::YZ, 3)->scatter(std::vector<double>{6}, std::vector<double>{1});
            const auto fs = detail::FigureAccess::impl(*fig).build_figure_snapshot();
            const auto layout = layout_of(fs, 600, 400);
            const auto& proj = *layout[0].proj3d;
            const auto q = proj.project(2, 3.1, 4);
            const auto p = pick_of(press(fs, layout, q.x, q.y));
            check(p && p->pick_kind == PickKind::Volume && p->pick_object == id && p->pick_index == 9 &&
                  p->pick_row == -1 && p->pick_col == -1 && p->pick_rows == 0 && p->pick_cols == 0 && !p->pick_plane,
                  "pick 3D: through the empty part of a plane to the volume's flat sample and id");
            const auto hint = find_hint3d(*fs.axes[0].snap3d(), proj, q.x, q.y);
            const auto r = proj.project(3, 6, 1);
            const auto point = pick_of(press(fs, layout, r.x, r.y));
            check(hint && hint->text == "x=2, y=3, z=5, value=4" && point && point->pick_kind == PickKind::Scatter,
                  "pick 3D: volume hint uses the sample's own value; a point on the sheet takes precedence");
        }

        // ---- Axes3D::plane_count() / plane_at().
        {
            auto ax = Figure::create()->add_subplot3d(1, 1, 1);
            check(ax->plane_count() == 0, "planes: none to begin with");
            auto a = ax->plane(PlaneOrientation::XY, 0.0);
            auto b = ax->plane(PlaneOrientation::YZ, 1.0);
            check(ax->plane_count() == 2 && ax->plane_at(0) == a && ax->plane_at(1) == b,
                  "planes: plane_at() returns the planes in the order plane() made them");
            bool threw = false;
            try { ax->plane_at(2); } catch (const std::out_of_range&) { threw = true; }
            check(threw, "planes: plane_at() past the end throws std::out_of_range");
        }
    }

    // -------------------------------------------------------------------------
    // Through the panel: synthetic window input -> WindowLink -> ImGui backend ->
    // FigureWindowShell::frame() -> the channel. Everything a click takes except
    // GLFW's own callbacks, on a hidden window.
    // -------------------------------------------------------------------------
    void test_plot_events_in_panel() {
        std::printf("\n[events: through the widget panel]\n");

        FigureOptions opts;
        opts.width = 800;
        opts.height = 600;
        GLContext ctx({.width = 800, .height = 600, .title = "events_panel", .visible = false});
        RenderDevice dev;
        FigureWindowShell shell(ctx, opts);

        FigureSnapshot fs = one_line_snapshot({0.0, 1.0, 2.0}, {0.0, 1.0, 4.0});
        fs.axes[0].snap2d()->lines[0].id = 42;
        FigureEditBox edit_box;
        FigureWindowState st;
        auto ch = EventChannel::create();
        st.plot.events = ch.get();

        std::vector<Event> log;
        for (int k = 0; k <= static_cast<int>(EventKind::Pick); ++k)
            ch->connect(static_cast<EventKind>(k), [&log](const Event& e) { log.push_back(e); });

        auto frame = [&] {
            shell.begin_frame(ctx);
            ctx.link().sync_state();
            platform::GLContextLock gl_lock;
            shell.frame(ctx, dev, fs, edit_box, st);
            ctx.link().service_requests();
        };
        auto drain = [&] {
            log.clear();
            ch->dispatch();
        };
        // Runs a frame and returns what it produced.
        auto step = [&]() -> std::vector<Event>& {
            frame();
            drain();
            return log;
        };
        auto pos = [&](double x, double y) {
            WindowEvent e;
            e.kind = WindowEvent::Kind::MousePos;
            e.x = x;
            e.y = y;
            ctx.link().post_event(e);
        };
        auto button = [&](int b, bool down) {
            WindowEvent e;
            e.kind = WindowEvent::Kind::MouseButton;
            e.key = b;
            e.down = down;
            ctx.link().post_event(e);
        };
        auto key = [&](int k, bool down, int mods = 0) {
            WindowEvent e;
            e.kind = WindowEvent::Kind::Key;
            e.key = k;
            e.down = down;
            e.mods = mods;
            ctx.link().post_event(e);
        };

        // Let the dock layout settle, then find the plot image.
        for (int i = 0; i < 6; ++i) frame();
        drain();
        ImGuiWindow* plot = ImGui::FindWindowByName("Plot");
        check(plot != nullptr && st.plot.live_plot_w.load() > 0, "panel events: the Plot panel is drawn");
        if (!plot) return;
        const ImVec2 mid((plot->ContentRegionRect.Min.x + plot->ContentRegionRect.Max.x) * 0.5f,
                         (plot->ContentRegionRect.Min.y + plot->ContentRegionRect.Max.y) * 0.5f);

        // ---- Hover, click, wheel.
        pos(mid.x, mid.y);
        {
            auto& got = step();
            check(!got.empty() && got[0].kind == EventKind::MouseMove && got[0].axes == 1 &&
                  got[0].has_data,
                  "panel events: moving over the plot reports a move with its subplot and data");
        }
        button(0, true);
        {
            auto& got = step();
            check(!got.empty() && got[0].kind == EventKind::MouseDown && got[0].button == 0 &&
                  got[0].axes == 1,
                  "panel events: a press reports MouseDown");
        }
        button(0, false);
        {
            auto& got = step();
            check(!got.empty() && got[0].kind == EventKind::MouseUp && got[0].button == 0,
                  "panel events: and the release reports MouseUp");
        }
        button(1, true);
        {
            auto& got = step();
            check(!got.empty() && got[0].kind == EventKind::MouseDown && got[0].button == 1,
                  "panel events: the right button too");
        }
        button(1, false);
        step();

        // ---- Pick: a press on a data point, and one on empty plot.
        {
            const FigureLayout fl = compute_figure_layout(fs, st.plot.live_plot_w.load(),
                                                          st.plot.live_plot_h.load());
            const CoordTransform& tr = fl.cells[0].tr;
            const float to_plot = ImGui::GetIO().DisplayFramebufferScale.x / ctx.link().content_scale();
            auto at = [&](float px, float py) {
                return ImVec2(plot->ContentRegionRect.Min.x + px / to_plot,
                              plot->ContentRegionRect.Min.y + py / to_plot);
            };
            auto find_pick_event = [](const std::vector<Event>& evs) -> const Event* {
                for (const Event& e : evs)
                    if (e.kind == EventKind::Pick) return &e;
                return nullptr;
            };

            const ImVec2 on = at(tr.to_px(1.0), tr.to_py(1.0));
            pos(on.x, on.y);
            step();
            button(0, true);
            {
                auto& got = step();
                const Event* p = find_pick_event(got);
                check(got.size() >= 2 && got[0].kind == EventKind::MouseDown && p &&
                      p->pick_kind == PickKind::Line && p->pick_object == 42 && p->pick_index == 1,
                      "panel events: a press on a data point reports MouseDown, then Pick with the object");
            }
            button(0, false);
            step();

            const ImVec2 off = at(tr.px + 4.0f, tr.py + 4.0f);
            pos(off.x, off.y);
            step();
            button(0, true);
            {
                auto& got = step();
                check(!got.empty() && got[0].kind == EventKind::MouseDown && !find_pick_event(got),
                      "panel events: a press on empty plot is a MouseDown and no Pick");
            }
            button(0, false);
            step();
        }

        {
            WindowEvent w;
            w.kind = WindowEvent::Kind::Scroll;
            w.y = 1.0;
            ctx.link().post_event(w);
            auto& got = step();
            bool scrolled = false;
            for (const Event& e : got)
                scrolled = scrolled || (e.kind == EventKind::Scroll && e.scroll_y == 1.0);
            check(scrolled, "panel events: the wheel reports a Scroll");
        }

        // ---- Keys.
        key(GLFW_KEY_A, true, ModCtrl);
        {
            auto& got = step();
            check(!got.empty() && got[0].kind == EventKind::KeyDown && got[0].key == "ctrl+a",
                  "panel events: a key press reports KeyDown with its name and modifiers");
        }
        key(GLFW_KEY_A, false);
        {
            auto& got = step();
            check(!got.empty() && got[0].kind == EventKind::KeyUp, "panel events: and KeyUp");
        }

        // ---- What is not the plot's: the side panel.
        {
            const ImVec2 side(static_cast<float>(ctx.width()) - 12.0f, 300.0f);
            pos(side.x, side.y);
            step();
            button(0, true);
            auto& down = step();
            check(down.empty(), "panel events: a press over a side panel is not reported");
            pos(mid.x, mid.y);
            auto& drag = step();
            bool any_mouse = false;
            for (const Event& e : drag)
                any_mouse = any_mouse || e.kind == EventKind::MouseMove ||
                            e.kind == EventKind::MouseDown;
            check(!any_mouse, "panel events: dragging from a panel onto the plot is not either");
            button(0, false);
            auto& up = step();
            check(up.empty(), "panel events: nor is that release");
        }

        // ---- What sextant did with it.
        {
            st.plot.navigate_enabled = true;
            pos(mid.x, mid.y);
            step();
            button(0, true);
            auto& got = step();
            check(!got.empty() && got[0].kind == EventKind::MouseDown &&
                  got[0].consumed == EventConsumed::Navigate,
                  "panel events: with Navigate on, a press on the selected subplot says Navigate");
            button(0, false);
            step();
            st.plot.navigate_enabled = false;
        }

        // ---- Nothing is queued for a kind nobody wants.
        {
            auto quiet = EventChannel::create();
            st.plot.events = quiet.get();
            pos(mid.x + 3, mid.y);
            frame();
            button(0, true);
            frame();
            button(0, false);
            frame();
            check(!quiet->has_pending(), "panel events: no callback, nothing queued");
            st.plot.events = ch.get();
        }
    }

    // -------------------------------------------------------------------------
    // Through a real figure
    // -------------------------------------------------------------------------
    namespace {
        using Clock = std::chrono::steady_clock;

        std::shared_ptr<Figure> event_figure(const char* title) {
            auto fig = Figure::create({.width = 320, .height = 240, .title = title});
            const std::vector<double> x{0.0, 1.0, 2.0};
            const std::vector<double> y{0.0, 1.0, 0.5};
            fig->axes()->line(x, y);
            return fig;
        }
    } // namespace

    void test_event_delivery() {
        std::printf("\n[events: delivery through a figure]\n");

        // ---- Never shown: nothing to deliver, and connect() validates.
        {
            auto fig = Figure::create();
            bool threw = false;
            try { fig->connect(EventKind::Close, {}); } catch (const std::invalid_argument&) { threw = true; }
            check(threw, "delivery: an empty callback is refused");
            fig->connect(EventKind::Close, [](const Event&) {});
            check(fig->dispatch_events() == 0, "delivery: nothing is queued before show()");
        }

        // ---- close() on another thread: the Close event reaches wait_closed()'s caller.
        {
            auto fig = event_figure("events: close");
            std::atomic<int> closes{0};
            std::thread::id cb_thread{};
            fig->connect(EventKind::Close, [&](const Event& e) {
                closes.fetch_add(1);
                cb_thread = std::this_thread::get_id();
                (void) e;
            });
            fig->show(false);
            std::thread closer([&fig] {
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
                fig->close();
            });
            const bool closed = fig->wait_closed(30.0);
            closer.join();
            check(closed, "delivery: wait_closed() returns once the window is closed");
            check(closes.load() == 1, "delivery: and the Close callback ran before it returned");
            check(cb_thread == std::this_thread::get_id(),
                  "delivery: on the thread that was waiting, not the closer's or the window's");
            check(fig->dispatch_events() == 0 && closes.load() == 1,
                  "delivery: exactly once");
        }

        // ---- close() from inside a callback does not deadlock.
        {
            auto fig = event_figure("events: close in callback");
            std::atomic<int> closes{0};
            fig->connect(EventKind::Close, [&](const Event&) { closes.fetch_add(1); });
            fig->show(false);
            fig->close();                // queues Close; nothing has drained yet
            check(!fig->is_open(), "delivery: close() closes the window");
            check(closes.load() == 0, "delivery: close() itself runs no callback");
            check(fig->dispatch_events() == 1 && closes.load() == 1,
                  "delivery: the next drain delivers the Close it queued");

            // A callback that closes another figure, from the draining thread.
            auto a = event_figure("events: a"), b = event_figure("events: b");
            a->connect(EventKind::Close, [&](const Event&) { b->close(); });
            std::atomic<int> b_closes{0};
            b->connect(EventKind::Close, [&](const Event&) { b_closes.fetch_add(1); });
            a->show(false);
            b->show(false);
            a->close();
            Figure::poll_events();
            check(!b->is_open(), "delivery: a callback may close() a figure; no deadlock");
            Figure::poll_events();
            check(b_closes.load() == 1, "delivery: and that figure's own Close is delivered once");
        }

        // ---- A message from the window's side.
        {
            auto fig = event_figure("events: messages");
            EventChannel& ch = *detail::FigureAccess::impl(*fig).events;
            std::vector<std::string> got;
            std::thread::id on{};
            const MessageHandler old = Figure::set_message_handler([&](std::string_view m) {
                got.emplace_back(m);
                on = std::this_thread::get_id();
            });

            // The message has to wake the wait: the window closes only once the
            // handler has run, or after 5 s, which is the failure.
            for (const bool all : {false, true}) {
                got.clear();
                std::promise<void> ran;
                Figure::set_message_handler([&](std::string_view m) {
                    got.emplace_back(m);
                    on = std::this_thread::get_id();
                    ran.set_value();
                });
                fig->show(false);
                bool woken = false;
                std::thread window_side([&] {
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                    ch.push_message("while waiting");
                    woken = ran.get_future().wait_for(std::chrono::seconds(5)) == std::future_status::ready;
                    fig->close();
                });
                if (all) Figure::run();
                else fig->wait_closed(30.0);
                window_side.join();
                check(woken, all ? "delivery: a message wakes run()" : "delivery: a message wakes wait_closed()");
                check(got == std::vector<std::string>{"while waiting"} && on == std::this_thread::get_id(),
                      "delivery: which hands it over, once, on its own thread");
            }
            Figure::set_message_handler([&](std::string_view m) {
                got.emplace_back(m);
                on = std::this_thread::get_id();
            });
            fig->show(false);

            // No drain: close() delivers, on the closing thread, after the join.
            got.clear();
            std::thread([&] { ch.push_message("not drained"); }).join();
            check(got.empty(), "delivery: the reporting thread never runs the handler");
            fig->close();
            check(got == std::vector<std::string>{"not drained"} && on == std::this_thread::get_id(),
                  "delivery: close() hands over what no one drained");
            fig->dispatch_events();
            check(got.size() == 1, "delivery: once");

            // The handler may close the figure.
            fig->show(false);
            Figure::set_message_handler([&](std::string_view) { fig->close(); });
            ch.push_message("close me");
            fig->dispatch_events();
            check(!fig->is_open(), "delivery: the handler may close() the figure");
            Figure::set_message_handler(old);
        }

        // ---- run() drains figures as they close and returns after the last.
        {
            auto a = event_figure("events: run a"), b = event_figure("events: run b");
            std::atomic<int> closed{0};
            a->connect(EventKind::Close, [&](const Event&) { closed.fetch_add(1); });
            b->connect(EventKind::Close, [&](const Event&) { closed.fetch_add(1); });
            a->show(false);
            b->show(false);
            std::thread closer([&] {
                std::this_thread::sleep_for(std::chrono::milliseconds(150));
                a->close();
                std::this_thread::sleep_for(std::chrono::milliseconds(150));
                b->close();
            });
            Figure::run();
            closer.join();
            check(closed.load() == 2, "delivery: run() delivered both Close events before returning");
        }

        // ---- Events pushed by the window while the caller is busy wait for a drain.
        {
            auto fig = event_figure("events: waiting");
            std::atomic<int> closes{0};
            fig->connect(EventKind::Close, [&](const Event&) { closes.fetch_add(1); });
            fig->show(false);
            fig->close();
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            check(closes.load() == 0, "delivery: an event no one drains is not delivered");
            check(fig->wait_closed(0.0) && closes.load() == 1,
                  "delivery: a wait on a closed figure drains before it returns");
        }

        // ---- Every window that closes reports it, a replaced one included.
        {
            auto fig = event_figure("events: reshow");
            std::atomic<int> closes{0};
            fig->connect(EventKind::Close, [&](const Event&) { closes.fetch_add(1); });
            fig->show(false);
            fig->show(false);   // replaces the window: the first one closes
            check(fig->is_open(), "delivery: show() again leaves a window up");
            fig->close();
            fig->dispatch_events();
            check(closes.load() == 2, "delivery: one Close per window, the replaced one too");
        }
    }
} // namespace lt
