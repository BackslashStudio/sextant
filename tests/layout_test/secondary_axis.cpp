#include "layout_test.h"
#include "figure_impl.h"
#include "render_frame.h"
#include "style_file.h"
#include <limits>
#include <stdexcept>

namespace lt {
    using namespace sextant;

    namespace {
        template<class T>
        concept HasSecondary = requires(T& host, AxisTransform t) {
            host.secondary_xaxis(t);
            host.secondary_yaxis(t);
        };
        static_assert(HasSecondary<Axes> && !HasSecondary<PolarAxes> && !HasSecondary<Axes3D>
                      && !HasSecondary<Plane2D> && !HasSecondary<SecondaryAxis>);

        bool rejects(auto call) {
            try { call(); } catch (const std::invalid_argument&) { return true; }
            return false;
        }

        FigureSnapshot snapshot(Figure& fig) {
            return detail::FigureAccess::impl(fig).build_figure_snapshot();
        }

        CellLayout cell(Figure& fig) {
            return compute_figure_layout(snapshot(fig), 800, 500).cells.front();
        }

        void test_sampling_view() {
            auto f = Figure::create();
            auto host = f->add_subplot(1, 1, 1);
            host->set_xlim(0, 10);
            host->secondary_xaxis(AxisTransform::affine(1, 0));
            auto& impl = detail::FigureAccess::impl(*f);
            impl.apply_edits_and_publish();
            const auto pan = [&] {
                const auto snap = impl.snapshot_box.load();
                const auto& view = *snap->axes.front().snap2d();
                impl.edit_box.update(host->cell_id(), [&](AxesEdit& e) {
                    e.lim_seen = view.limit_stamps;
                    e.style_seen = view.style_stamps;
                    e.xmin = 20; e.xmax = 30; e.xlim_auto = false;
                    e.xscale = AxisScale{.kind = Scale::Log, .base = 2};
                });
                impl.host_frame();
            };
            pan();
            SecondaryEdit title(impl.snapshot_box.load()->axes.front().snap2d()->secondary.front());
            title.title = "next frame";
            impl.edit_box.update(host->cell_id(), [&](AxesEdit& e) { merge_secondary(e.secondary, title); });
            const auto [range, kind, options] = detail::CellAccess::sampling_view(*host, true, true);
            check(range.lo == 20 && range.hi == 30 && kind == Scale::Log && options.base == 2,
                  "secondary: frozen samples use the navigated limits and scale before refresh");
            FigureEdits inverse;
            const auto frame = impl.host_frame(&inverse);
            check(!inverse.empty() && frame->axes.front().snap2d()->secondary.front().title == "next frame",
                  "secondary: sampling leaves pending edits for panel undo capture");
            pan();
            host->set_xscale(Scale::Linear).set_xlim(-3, 5);
            const auto newer = detail::CellAccess::sampling_view(*host, true, true);
            check(std::get<0>(newer).lo == -3 && std::get<0>(newer).hi == 5 && std::get<1>(newer) == Scale::Linear,
                  "secondary: sampling preserves newer caller limits and scale");
        }

        void test_controls() {
            auto source = Figure::create();
            auto a = source->add_subplot(1, 1, 1);
            auto x = a->secondary_xaxis(AxisTransform::affine(123.4567, 10));
            x->set_title("converted").set_tick_count(11).set_tick_format("%.2f")
                .set_ticks(std::vector<double>{3, 7}, {"three"}).set_visible(false)
                .set_style({.spine_linewidth = 3.0f, .minor_ticks = false, .tick_rotation = 25, .title_fontsize = 30});
            a->secondary_yaxis(AxisTransform::reciprocal(10))->set_title("right");
            auto style = source->style_yaml();
            auto state = source->style_yaml(Figure::StyleDetail::State);
            auto f = Figure::create();
            auto host = f->add_subplot(1, 1, 1);
            check(f->apply_style_yaml(state).size() == 2 && snapshot(*f).axes.front().snap2d()->secondary.empty()
                      && state.find("123.4567") == std::string::npos,
                  "secondary: missing edges reported, no conversion persisted or created");
            auto top = host->secondary_xaxis(AxisTransform::table({1, 2}, {7, 3}));
            top->set_scale(Scale::Log).set_title("local").set_tick_format("%.1f");
            auto right = host->secondary_yaxis(AxisTransform::affine(5, 1));
            const auto read = [&] { return snapshot(*f).axes.front().snap2d()->secondary.front(); };
            check(f->apply_style_yaml(style).empty() && top->title() == "local" && !top->visible()
                      && top->style().tick_rotation == 25 && top->style().spine_linewidth == 3
                      && top->style().minor_ticks == false && read().format == "%.1f" && !read().ticks,
                  "secondary: Style applies appearance but not title or tick settings");
            check(f->apply_style_yaml(state).empty() && top->title() == "converted" && right->title() == "right"
                      && read().count == 11 && read().format == "%.2f" && read().ticks->at(0).label == "three"
                      && read().ticks->at(1).auto_label && read().scale.kind == Scale::Log
                      && top->transform().forward(1.5) == 5 && !top->transform().forward(0)
                      && right->transform().forward(2) == 11,
                  "secondary: State restores both edges without changing scales or conversions");
            auto moved = *read().ticks;
            moved[0].set_position(4);
            moved[1].set_position(8);
            check(moved[0].label == "three" && moved[1].label == "8" && moved[1].auto_label,
                  "secondary: moving a panel tick updates only automatic labels");
            auto issues = f->apply_style_yaml("sextant_style: 1\naxes:\n  - cell: 1\n    kind: axes\n"
                "    secondary_x: {tick_count: 0, tick_format: '%s', style: {title_fontsize: -1, tick_length: .nan}}\n");
            check(issues.size() == 4 && read().count == 11 && read().format == "%.2f"
                      && top->style().title_fontsize == 30 && top->style().tick_length == 5,
                  "secondary: unsafe YAML fields rejected independently");
            issues = f->apply_style_yaml("sextant_style: 1\naxes:\n  - cell: 1\n    kind: axes\n"
                "    secondary_x: {title: first, style: {spine: {on: false, color: [.nan, 0, 0]}}}\n"
                "  - cell: 1\n    kind: axes\n    secondary_x: {title: second}\n");
            check(issues.size() == 1 && issues[0].find("spine.color") != std::string::npos
                      && !top->style().spine.on && !top->style().spine.color && top->title() == "second",
                  "secondary: last title wins and invalid colour leaves the spine switch intact");

            auto& impl = detail::FigureAccess::impl(*f);
            top->set_visible(true).set_title("old").set_ticks({}).set_style({});
            impl.apply_edits_and_publish();
            const auto shown = [&] { return impl.snapshot_box.load()->axes.front().snap2d()->secondary.front(); };
            auto edit = snapshot_style_edits(state, *impl.snapshot_box.load()).edits;
            impl.edit_box.push(edit);
            FigureEdits undo;
            impl.host_frame(&undo);
            check(!shown().visible && shown().title == "converted" && shown().ticks && !is_navigation_only(undo),
                  "secondary: window import patches the snapshot and invalidates layout");
            auto redo = impl.apply_edits(undo);
            check(shown().visible && shown().title == "old" && !shown().ticks && shown().style.tick_rotation == 0,
                  "secondary: undo restores automatic ticks, title, visibility and look");
            impl.apply_edits(redo);
            top->set_title("program").set_tick_rotation(45);
            impl.apply_edits_and_publish();
            check(top->title() == "program" && top->style().tick_rotation == 45 && !top->visible() && read().ticks,
                  "secondary: newer setters win over replay independently");
            auto program = impl.apply_edits(undo);
            check(shown().title == "old" && shown().style.tick_rotation == 0 && !program.empty(),
                  "secondary: explicit undo restamps even after newer setters");
            impl.apply_edits(program);
            check(shown().title == "program" && shown().style.tick_rotation == 45,
                  "secondary: explicit redo restores intervening caller settings");
            impl.apply_edits(undo);
            top->remove();
            auto replacement = host->secondary_xaxis(AxisTransform::affine(3, 0));
            replacement->set_title("replacement").set_visible(false);
            check(impl.host_frame()->axes.front().snap2d()->secondary.front().title == "replacement",
                  "secondary: host detects edge replacement before undo or refresh");
            impl.apply_edits(redo);
            impl.apply_edits_and_publish();
            check(!top->attached() && top->title() == "program" && replacement->title() == "replacement"
                      && !replacement->visible() && !read().ticks && replacement->transform().forward(1) == 3,
                  "secondary: neither stale journal nor redo targets a replacement edge");

            right->remove();
            impl.host_frame();
            SecondaryEdit queued(shown());
            queued.title = "queued";
            impl.edit_box.update(host->cell_id(), [&](AxesEdit& e) { merge_secondary(e.secondary, queued); });
            host->secondary_yaxis(AxisTransform::affine(1, 0));
            FigureEdits pending_undo;
            impl.host_frame(&pending_undo);
            check(shown().title == "queued" && !pending_undo.empty(),
                  "secondary: attaching the opposite edge preserves pending inverse capture");
            impl.apply_edits(pending_undo);
            check(shown().title == "replacement", "secondary: undo survives edge insertion");
            FigureEdits gesture;
            for (const char* text : {"a", "ab"}) {
                SecondaryEdit change(shown());
                change.title = text;
                impl.edit_box.update(host->cell_id(), [&](AxesEdit& e) { merge_secondary(e.secondary, change); });
                FigureEdits frame;
                impl.host_frame(&frame);
                compose_inverse(gesture, frame);
            }
            check(shown().title == "ab" && !is_navigation_only(gesture),
                  "secondary: title-only edits update the snapshot and invalidate layout");
            impl.apply_edits(gesture);
            impl.apply_edits_and_publish();
            check(replacement->title() == "replacement", "secondary: gesture undo keeps the first title on replay");
            SecondaryEdit pending(shown());
            pending.title = "stale";
            pending.visible = true;
            impl.edit_box.update(host->cell_id(), [&](AxesEdit& e) { merge_secondary(e.secondary, pending); });
            impl.host_frame();
            f->apply_style_yaml("sextant_style: 1\naxes:\n  - cell: 1\n    kind: axes\n"
                                "    secondary_x: {title: imported}\n");
            impl.apply_edits_and_publish();
            check(replacement->title() == "imported" && replacement->visible(),
                  "secondary: caller import supersedes only the journal fields it writes");
        }

        void test_ticks() {
            auto f = Figure::create();
            auto h = f->add_subplot(1, 1, 1);
            h->set_xlim(0, 100).set_ylim(1, 4).set_xtick_count(2);
            const auto plain = cell(*f);
            auto top = h->secondary_xaxis(AxisTransform::affine(1.8, 32));
            auto right = h->secondary_yaxis(AxisTransform::reciprocal(120));
            top->set_tick_count(9).set_tick_format("%.0f F").set_title("Fahrenheit");
            right->set_ticks(std::vector<double>{30, 40, 60, 120}, {"low"}).set_tick_format("%.1f");
            const auto c = cell(*f);
            const auto frozen = measure_figure(snapshot(*f));
            const auto& x = c.secondary.at(0);
            const auto& y = c.secondary.at(1);
            check(x.xticks.size() == 9 && x.xticks[0].label == "40 F" && x.xticks[3].label == "100 F"
                      && std::abs(x.xticks[3].value - 340.0 / 9) < 1e-10,
                  "secondary: nice Fahrenheit multiples, not relabelled Celsius ticks");
            check(y.yticks.size() == 4 && y.yticks[0].value == 1 && y.yticks[1].value == 2
                      && y.yticks[2].value == 3 && y.yticks[3].value == 4
                      && y.yticks[1].label == "60.0" && y.yticks[3].label == "low",
                  "secondary: decreasing reciprocal positions keep explicit labels and format the rest");
            check(x.xaxis_y == c.frame.y && y.yaxis_x == c.frame.x + c.frame.w
                      && x.xtick_dir < 0 && y.ytick_dir > 0 && !x.xgrid && !y.ygrid
                      && c.twins.empty() && axes_layouts(compute_figure_layout(snapshot(*f), 800, 500))[0].twins.empty(),
                  "secondary: outward edges, no grid or input layers");
            check(c.reserved.top > plain.reserved.top && c.reserved.right > plain.reserved.right
                      && c.tr.xmin == plain.tr.xmin && c.tr.xmax == plain.tr.xmax
                      && c.tr.ymin == plain.tr.ymin && c.tr.ymax == plain.tr.ymax
                      && c.xticks.size() == plain.xticks.size() && h->xlim().hi == 100 && h->ylim().lo == 1,
                  "secondary: measured bands, identical host limits and independent tick count");
            AxesStyle high;
            high.xaxis_y = high.yaxis_x = AxisPosition::High;
            h->set_axes_style(high);
            top->set_style({.tick_length = 30});
            right->set_style({.tick_length = 30});
            const auto shared = cell(*f);
            check(shared.secondary[0].xaxis_y <= shared.xlabel_top
                      && shared.secondary[1].yaxis_x > shared.ylabel_x
                      && shared.secondary[0].xlabel_top < shared.secondary[0].xaxis_y - 30
                      && shared.secondary[1].ylabel_x > shared.secondary[1].yaxis_x + 30,
                  "secondary: marks clear primary labels on high edges");
            high.show_xtick_labels = high.show_ytick_labels = false;
            h->set_axes_style(high);
            const auto bare = cell(*f);
            check(bare.secondary[0].xaxis_y <= bare.xaxis_y - high.tick_length
                      && bare.secondary[1].yaxis_x >= bare.yaxis_x + high.tick_length,
                  "secondary: marks clear high primary ticks without labels");
            high.minor_xticks = high.minor_yticks = true;
            high.minor_tick_length = 30;
            h->set_axes_style(high);
            const auto longest = cell(*f);
            check(!longest.xminor.empty() && !longest.yminor.empty()
                      && longest.secondary[0].xaxis_y <= longest.xaxis_y - 30
                      && longest.secondary[1].yaxis_x >= longest.yaxis_x + 30,
                  "secondary: clear longer primary minor marks on shared edges");
            h->set_axes_style({});
            top->set_style({});
            right->set_style({});
            const auto bad = std::numeric_limits<float>::infinity();
            check(rejects([&] { top->set_scale(Scale::Log, {.base = 1}); })
                      && rejects([&] { top->set_scale(Scale::Symlog, {.linthresh = 0}); })
                      && rejects([&] { top->set_tick_count(0); }) && rejects([&] { top->set_tick_format("%n"); })
                      && rejects([&] { top->set_tick_rotation(bad); })
                      && rejects([&] { top->set_style({.tick_rotation = bad}); }) && top->style().tick_rotation == 0
                      && rejects([&] { top->set_style({.label_fontsize = std::numeric_limits<float>::quiet_NaN()}); })
                      && rejects([&] { top->set_style({.spine_linewidth = bad}); })
                      && rejects([&] { top->set_style({.spine_linewidth = -1.0f}); })
                      && rejects([&] { top->set_style({.tick_linewidth = -1}); })
                      && rejects([&] { top->set_style({.tick_length = -1}); })
                      && rejects([&] { top->set_style({.minor_tick_length = -1}); })
                      && rejects([&] { top->set_style({.label_fontsize = 0}); })
                      && rejects([&] { top->set_style({.title_fontsize = -1}); })
                      && rejects([&] { top->set_style({.tick_color = {bad, 0, 0, 1}}); })
                      && top->style().label_fontsize == 11 && !top->style().spine_linewidth,
                  "secondary: invalid options rejected at the setter");
            top->set_ticks(std::vector<double>{32, 122, 212}).set_tick_rotation(45);
            const auto rotated = cell(*f);
            const auto& blocks = rotated.secondary[0].xblocks;
            check(blocks && blocks->size() == 3 && std::abs((*blocks)[1].ax - rotated.frame.x - rotated.frame.w / 2) < .01
                      && rotated.reserved.top > c.reserved.top, "secondary: rotated 122 F centred over 50 C");
            top->set_visible(false);
            right->set_visible(false);
            const auto hidden = cell(*f);
            check(hidden.secondary.empty() && hidden.frame.w == plain.frame.w && hidden.frame.h == plain.frame.h,
                  "secondary: hidden edges give both bands back");
            const auto fs = snapshot(*f);
            const auto saved = compute_figure_layout(fs, measure_figure(fs, &frozen), 800, 500).cells[0];
            check(!measure_fits(frozen, fs) && saved.frame.h == plain.frame.h && saved.frame.w == plain.frame.w,
                  "secondary: export cannot reuse frozen furniture after visibility changes");
        }

        void test_domains() {
            auto f = Figure::create();
            auto h = f->add_subplot(1, 1, 1);
            h->set_xlim(0, .3);
            auto decimal = h->secondary_xaxis(AxisTransform::table({0, .3}, {0, .3}));
            decimal->set_tick_count(6);
            const auto automatic = cell(*f).secondary[0].xticks;
            check(!automatic.empty() && automatic.back().value == .3,
                  "secondary: rounded automatic endpoint remains on the closed table boundary");
            decimal->set_ticks(std::vector<double>{std::nextafter(.3, 1.)});
            check(cell(*f).secondary[0].xticks.empty(), "secondary: explicit values outside remain excluded");
            h->set_xlim(-.5, .1);
            h->secondary_xaxis(AxisTransform::table({-.5, .1}, {-.5, .1}));
            decimal->set_ticks({});
            const auto cancelled = cell(*f).secondary[0].xticks;
            check(!cancelled.empty() && cancelled.back().value == .1,
                  "secondary: endpoint after cancellation at -0.5 + 6 * 0.1");
            h->set_xlim(-.3, .3);
            h->secondary_xaxis(AxisTransform::table({-.3, .3}, {-.3, .3}));
            const auto both = cell(*f).secondary[0].xticks;
            check(both.size() == 7 && both.front().value == -.3 && both.back().value == .3,
                  "secondary: negative closed lower bound survives rounding before ceil");
            decimal->set_scale(Scale::Symlog, {.linthresh = 1});
            const auto central = cell(*f).secondary[0].xticks;
            check(central.size() == 7 && central.front().value == -.3 && central.back().value == .3,
                  "secondary: symlog linear fallback keeps both endpoints");
            decimal->set_scale(Scale::Linear);
            h->set_xlim(1, 1e12);
            h->secondary_xaxis(AxisTransform::reciprocal(1));
            const auto positive = cell(*f).secondary[0].xticks;
            check(!positive.empty() && positive.back().value < 1e12 && positive.back().label != "0",
                  "secondary: zero never snaps onto a positive reciprocal boundary");
            h->set_xlim(1, 1.01);
            h->secondary_xaxis(AxisTransform::affine(1, 0));
            decimal->set_scale(Scale::Log, {.base = 1.000001});
            const auto near_one = cell(*f).secondary[0].xticks;
            check(near_one.size() > 1 && near_one[1].label.find("1^{") == std::string::npos
                      && std::stod(near_one[1].label) == near_one[1].value,
                  "secondary: close bases use numeric values instead of powers of one");
            h->set_xlim(1, 2);
            for (double base : {1.000000001, std::nextafter(1., 2.)}) {
                for (auto scale : {Scale::Log, Scale::Symlog}) {
                    decimal->set_scale(scale, {.base = base});
                    const auto dense = cell(*f).secondary[0];
                    check(!dense.xticks.empty() && dense.xticks.size() <= 10 && dense.xminor.size() < 100000,
                          "secondary: bound near-unit log bases before generating powers");
                }
            }
            h->set_xlim(1, 100);
            decimal->set_scale(Scale::Log).set_style({.show_tick_labels = false, .minor_tick_length = 30});
            const auto marks = cell(*f);
            check(!marks.secondary[0].xminor.empty() && marks.reserved.top >= 30,
                  "secondary: long minors alone reserve a full band");
            decimal->set_style({.minor_tick_length = 30});
            const auto labels = cell(*f);
            check(labels.secondary[0].xlabel_top < labels.frame.y - 30 && labels.reserved.top > marks.reserved.top,
                  "secondary: labels clear long minors");
            h->set_xlim(0, 5);
            h->secondary_xaxis(AxisTransform::affine(1, 1e16));
            decimal->set_scale(Scale::Linear).set_ticks(std::vector<double>{1e16 + 4});
            const auto offset = cell(*f).secondary[0].xticks;
            check(offset.size() == 1 && offset.front().value == 4,
                  "secondary: prefer exact inverse to a rounded affine endpoint");
            h->set_xlim(0, 3);
            check(cell(*f).secondary[0].xticks.empty(),
                  "secondary: rounded affine endpoint cannot pull an outside inverse into view");
            h->set_xlim(1, 1.001);
            h->secondary_xaxis(AxisTransform::affine(1.8, 32));
            decimal->set_ticks(std::vector<double>{33.8});
            const auto fahrenheit = cell(*f).secondary[0].xticks;
            check(fahrenheit.size() == 1 && fahrenheit.front().value == 1,
                  "secondary: zoom retains a rounded Fahrenheit boundary");
            h->set_xlim(0, .25);
            decimal->set_ticks(std::vector<double>{32.45});
            const auto quarter = cell(*f).secondary[0].xticks;
            check(quarter.size() == 1 && quarter.front().value == .25,
                  "secondary: Fahrenheit upper endpoint survives offset cancellation");
            decimal->set_ticks({}).set_tick_count(9);
            const auto generated = cell(*f).secondary[0].xticks;
            check(!generated.empty() && generated.back().value == .25,
                  "secondary: automatic Fahrenheit upper endpoint also recovered");
            h->set_xlim(1e-15, 1).set_xscale(Scale::Log);
            decimal->set_ticks(std::vector<double>{32});
            check(cell(*f).secondary[0].xticks.empty(), "secondary: never snap zero onto a log host");
            decimal->set_ticks({});
            for (double lower : {1e-15, 1e-12}) {
                h->set_xlim(lower, 1);
                const auto positive_ticks = cell(*f).secondary[0].xticks;
                check(!positive_ticks.empty() && positive_ticks.front().value > lower,
                      "secondary: generated Fahrenheit ticks respect log host domain");
            }
            h->set_xlim(1, 2);
            h->secondary_xaxis(AxisTransform::table({1, 2, 3}, {0, 1e12 - 20, 1e12 - 10}));
            decimal->set_tick_count(5);
            const auto clipped = cell(*f).secondary[0].xticks;
            check(!clipped.empty() && clipped.back().value < 2,
                  "secondary: no snapping beyond a partial table's conversion domain");
            h->set_xlim(1, 3);
            const auto full = cell(*f).secondary[0].xticks;
            check(!full.empty() && full.back().value < 3,
                  "secondary: a ticker margin is not arithmetic roundoff at a table endpoint");
            h->set_xscale(Scale::Linear);
            decimal->remove();
            h->set_xlim(-5, 5).set_ylim(1000, 1).set_yscale(Scale::Log);
            auto top = h->secondary_xaxis(AxisTransform::table({0, 4, 8}, {12, 4, 0}));
            auto right = h->secondary_yaxis(AxisTransform::reciprocal(1000));
            right->set_scale(Scale::Log).set_tick_format("%.0f");
            const auto c = cell(*f);
            const auto& y = c.secondary[1];
            check(y.yticks.size() == 4 && y.yticks[1].label == "10" && y.yticks[1].value == 100
                      && std::abs(y.tr.to_py(100) - c.frame.y - c.frame.h * 2 / 3) < .01 && !y.yminor.empty(),
                  "secondary: reciprocal decades and minors on inverted log host");
            const auto& ticks = c.secondary[0].xticks;
            check(ticks.size() > 2 && ticks.front().value == 0 && ticks.back().value <= 5
                      && ticks.front().label == "12", "secondary: automatic ticks use only the visible table segment");
            top->set_ticks(std::vector<double>{-1, 0, 3, 4, 12, 13});
            const auto partial = cell(*f).secondary[0].xticks;
            check(partial.size() == 3 && partial[0].value == 0 && partial[1].value == 4 && partial[2].value == 5,
                  "secondary: explicit ticks clipped at both table and view boundaries");
            h->set_xlim(15, 9);
            check(cell(*f).secondary[0].xticks.empty(), "secondary: empty table intersection");
            h->set_xlim(10, 2);
            const auto reversed = cell(*f).secondary[0].xticks;
            check(reversed.size() == 3 && reversed.front().value == 8 && reversed.back().value == 4,
                  "secondary: reversed partial table recovers without extrapolation");
            h->set_yscale(Scale::Linear).set_ylim(0, 1000);
            right->set_ticks(std::vector<double>{1, 10, 100});
            auto fs = snapshot(*f);
            LayoutStore store;
            const auto touch = store.fit(fs, 800, 500).cells[0];
            const auto measure = store.load();
            auto& s = *fs.axes[0].snap2d();
            s.ymin = -10;
            const auto cross = store.fit(fs, 800, 500).cells[0];
            s.ymin = 50;
            const auto recover = store.fit(fs, 800, 500).cells[0];
            check(touch.secondary[1].yticks.empty() && touch.secondary[1].yminor.empty()
                      && cross.secondary[1].yticks.empty() && cross.secondary[1].yminor.empty()
                      && recover.secondary[1].yticks.size() == 2 && cross.frame.w == recover.frame.w
                      && measure == store.load(),
                  "secondary: frozen live fit suppresses reciprocal at zero and across it, recovers on pan");
            h->set_ylim(-8, 8);
            h->secondary_yaxis(AxisTransform::affine(1, 0));
            right->set_ticks({}).set_scale(Scale::Symlog, {.base = 2, .linthresh = 2});
            const auto sym = cell(*f).secondary[1].yticks;
            check(sym.size() == 7 && sym[0].value == -8 && sym[2].value == -2 && sym[3].value == 0
                      && sym[6].value == 8, "secondary: symlog in secondary units, custom base and threshold");
        }

        void test_shared_aspect() {
            auto f = Figure::create();
            auto h = f->add_subplot(2, 1, 1);
            auto peer = f->add_subplot(2, 1, 2);
            h->sharex(*peer).set_ylim(0, 1);
            peer->set_xlim(10, 0);
            auto top = h->secondary_xaxis(AxisTransform::affine(-2, 20));
            top->set_ticks(std::vector<double>{0, 5, 10, 15, 20});
            auto right = h->secondary_yaxis(AxisTransform::affine(1, 0));
            right->set_ticks(std::vector<double>{-1, 0, 1, 2});
            const auto original = snapshot(*f);
            peer->set_xlim(5, 0);
            h->set_aspect(1, Adjustable::Datalim);
            const auto wide = cell(*f);
            check(wide.tr.xmin == 5 && wide.tr.xmax == 0 && wide.secondary[0].xticks.size() == 3
                      && wide.secondary[0].xticks.front().value == 5 && wide.tr.ymin < 0
                      && wide.secondary[1].tr.ymin == wide.tr.ymin && wide.secondary[1].tr.ymax == wide.tr.ymax
                      && h->ylim().lo == 0 && h->ylim().hi == 1,
                  "secondary: shared inversion and drawn Datalim view without changing caller limits");
            top->set_visible(false);
            const auto old = compute_figure_layout(original, 800, 500).cells[0];
            check(old.secondary.size() == 2 && old.secondary[0].xticks.size() == 5
                      && old.secondary[1].yticks.size() == 2, "secondary: published snapshot owns settings and ticks");
            h->set_aspect(1, Adjustable::Box);
            const auto box = cell(*f);
            check(box.secondary.size() == 1 && box.secondary[0].frame.h == box.frame.h
                      && std::abs(box.frame.w / box.frame.h - 5) < .01,
                  "secondary: Box adjustment uses the final host frame");
        }

        void test_decoration() {
            auto f = Figure::create({.width = 800, .height = 500});
            auto h = f->add_subplot(1, 1, 1);
            h->set_xlim(0, 10).set_ylim(0, 1);
            auto twin = h->twinx();
            twin->set_ylim(0, 1).set_ytitle("Twin");
            const auto plain = f->render_rgba();
            const auto svg = f->render_svg().svg;
            auto a = h->secondary_xaxis(AxisTransform::affine(2, 0));
            SecondaryAxisStyle st;
            st.spine.color = Color{1, 0, 0, 1};
            st.spine_linewidth = 4.0f;
            st.tick_length = 16;
            st.tick_linewidth = 5;
            st.tick_color = Color{0, 0, 1, 1};
            a->set_style(st).set_ticks(std::vector<double>{10, 20}, {"Midpoint", "Upper endpoint"}).set_title("Converted");
            const auto c = cell(*f);
            const auto& edge = c.secondary[0];
            check(edge.xtitle_y < edge.xlabel_top && edge.xlabel_top < c.frame.y
                      && c.twins[0].ytitle_x > c.frame.x + c.frame.w && c.twins[0].ylabel_x < c.twins[0].ytitle_x,
                  "secondary: top title outside labels, opposite twin title beyond end-label reach");
            const auto im = f->render_rgba();
            const auto at = [&](float x, float y, int channel) {
                return im.pixels[(std::size_t(y) * im.width + std::size_t(x)) * 4 + channel];
            };
            const float x = c.frame.x + c.frame.w / 2, y = c.frame.y;
            check(at(x, y - 9, 2) > 220 && at(x, y - 9, 0) < 30 && at(x - 20, y, 0) > 220
                      && at(x - 20, y, 2) < 30 && at(x, y + 20, 0) > 220,
                  "secondary: blue mark at converted midpoint, red spine, no line through data");
            const auto drawn = f->render_svg().svg;
            check(drawn.find("Converted") != std::string::npos && drawn.find("Midpoint") != std::string::npos
                      && drawn.find("rgb(255,0,0)") != std::string::npos && drawn.find("rgb(0,0,255)") != std::string::npos,
                  "secondary: SVG includes title, labels and custom strokes");
            auto transparent = st;
            transparent.title_color = {1, 0, 0, 0};
            a->set_style(transparent);
            check(f->render_svg().svg.find("fill=\"rgb(255,0,0)\" fill-opacity=\"0\"") != std::string::npos,
                  "secondary: SVG honours transparent title colour");
            a->set_visible(false);
            check(same_render(plain, f->render_rgba(), false) && f->render_svg().svg == svg,
                  "secondary: invisible edge restores original raster and SVG");

            h->cla();
            f->remove_axes(twin);
            h->set_ylim(0, 1);
            auto upper = h->twiny();
            upper->set_xlim(0, 1).set_xticks(std::vector<double>{1}, {"Long upper-right label"});
            const auto before = cell(*f);
            auto side = h->secondary_yaxis(AxisTransform::affine(1, 0));
            side->set_ticks(std::vector<double>{1}, {"Right label"}).set_title("Right title");
            const auto after = cell(*f);
            const auto& r = after.secondary[0];
            check(r.ylabel_x > after.frame.x + after.frame.w + before.reserved.right
                      && r.ytitle_x > r.ylabel_x && after.reserved.right > before.reserved.right,
                  "secondary: right labels clear a long top twin end label");
            upper->set_xticks(std::vector<double>{1, 0}, {"Long upper-right label", "0"});
            side->set_tick_rotation(90);
            const auto unordered = cell(*f);
            check(unordered.secondary[0].ylabel_x > unordered.frame.x + unordered.frame.w + before.reserved.right,
                  "secondary: rotated right labels clear unordered top twin labels");
            st.show_tick_labels = false;
            st.spine.on = false;
            side->set_style(st);
            const auto marks = f->render_svg().svg;
            check(marks.find("Right title") != std::string::npos && marks.find("Right label") == std::string::npos
                      && marks.find("rgb(0,0,255)") != std::string::npos && marks.find("rgb(255,0,0)") == std::string::npos,
                  "secondary: hide labels and spine independently of marks and title");
        }

        void test_transforms() {
            using T = AxisTransform;
            const double inf = std::numeric_limits<double>::infinity();
            const double nan = std::numeric_limits<double>::quiet_NaN();
            const double max = std::numeric_limits<double>::max();
            const auto affine = T::affine(-2, 5), reciprocal = T::reciprocal(-12);
            const auto up = T::table({0, 2, 6}, {1, 9, 13});
            std::vector<double> x{0, 2, 6}, y{10, 6, -6};
            const auto down = T::table(x, y);
            auto assigned = affine;
            assigned = down;
            check(assigned.forward(2) == 6 && assigned.inverse(0) == 4,
                  "secondary: replacing an affine transform copies both sample arrays");
            x.clear();
            y[1] = 0;
            check(affine.forward(3) == -1 && affine.inverse(-1) == 3, "secondary: affine with offset");
            check(reciprocal.forward(-3) == 4 && reciprocal.inverse(4) == -3, "secondary: reciprocal");
            check(up.forward(1) == 5 && up.inverse(10) == 3, "secondary: distinct segment slopes");
            check(down.forward(1) == 8 && down.inverse(0) == 4 && down.forward(2) == 6,
                  "secondary: decreasing calibration owns samples and preserves knots");
            check(down.forward(0) == 10 && down.inverse(10) == 0 && down.forward(6) == -6 && down.inverse(-6) == 6,
                  "secondary: both ends included");
            for (const auto* t : {&affine, &reciprocal, &up, &down}) {
                for (double v : {1., 2., 3., 4., 6.}) {
                    const auto f = t->forward(v);
                    check(f && t->inverse(*f) == v, "secondary: inverse round trip");
                }
                check(!t->forward(inf) && !t->forward(nan) && !t->inverse(-inf) && !t->inverse(nan),
                      "secondary: nonfinite inputs undefined");
            }
            check(!down.forward(-1) && !down.forward(7) && !down.inverse(-7) && !down.inverse(11)
                      && !up.inverse(0) && !up.inverse(14), "secondary: no extrapolation in either direction");
            check(!reciprocal.forward(-0.) && !reciprocal.inverse(0), "secondary: reciprocal excludes zero");
            check(!affine.forward(max) && !T::affine(.5, 0).inverse(max) && !T::reciprocal(max).inverse(.5),
                  "secondary: overflowing result undefined");
            const auto tiny = T::reciprocal(std::numeric_limits<double>::min());
            check(!tiny.forward(max) && !tiny.inverse(-max), "secondary: underflow cannot return a reciprocal pole");
            const auto symmetric = T::table({-1e20, 1e20}, {-1e20, 1e20});
            check(symmetric.forward(1) == 1 && symmetric.inverse(-1) == -1,
                  "secondary: retain small offsets across zero");
            const auto shifted = T::table({-1e20, 1e20}, {-1e20, 1e20 + 16384});
            check(shifted.forward(1) == 8193 && std::abs(*shifted.inverse(8193) - 1) < 1e-10,
                  "secondary: retain the intercept when a large segment nearly passes through zero");
            const auto cancel = T::table({-1, 1}, {-0x1p159, 0x1.0000000000001p159});
            constexpr double near_zero = -0x1p-53 + 0x1p-106;
            check(cancel.forward(near_zero) == 1 && cancel.inverse(1) == near_zero,
                  "secondary: cancellation across several product residuals");
            constexpr double s = 0x1p1000;
            const auto huge = T::table({-.75*s, .5*s}, {-.5625*s, .375*s});
            check(huge.forward(0x1p-200) == 0x1.8p-201 && huge.inverse(0x1.8p-201) == 0x1p-200,
                  "secondary: equal cross products with different input exponents");
            const auto scaled = T::table({0, 1e300}, {0, 1e300});
            check(scaled.forward(1e-100) == 1e-100 && scaled.inverse(1e-100) == 1e-100,
                  "secondary: normalized fraction can underflow before a finite product");
            const auto wide = T::table({-1e20, 0}, {1e20, 0});
            check(wide.forward(-1) == 1 && wide.inverse(1) == -1, "secondary: retain small distance to last knot");
            const auto extreme = T::affine(1.5, -max / 2);
            check(extreme.forward(max) == max && extreme.inverse(max) == max,
                  "secondary: overflowing difference with finite affine inverse at the range limit");
            check(T::table({-max, max}, {max, -max}).inverse(0) == 0 && T::affine(2, -max).inverse(max) == max,
                  "secondary: finite conversion despite wide interval");
            for (double bad : {0., nan, inf}) {
                check(rejects([&] { T::affine(bad, 1); }) && rejects([&] { T::reciprocal(bad); }),
                      "secondary: finite nonzero coefficients required");
            }
            check(rejects([&] { T::affine(1, inf); }), "secondary: finite offset required");
            check(rejects([] { T::table({1}, {2}); }) && rejects([] { T::table({1, 2}, {2, 3, 4}); }),
                  "secondary: at least two matching samples");
            check(rejects([&] { T::table({0, inf}, {1, 2}); }) && rejects([&] { T::table({1, 2}, {nan, 1}); }),
                  "secondary: finite samples required");
            check(rejects([] { T::table({2, 1}, {1, 2}); }) && rejects([] { T::table({1, 1}, {2, 1}); }),
                  "secondary: strictly increasing x required");
            check(rejects([] { T::table({0, 1}, {2, 2}); }) && rejects([] { T::table({0, 1, 2}, {2, 1, 3}); })
                      && rejects([] { T::table({0, 1, 2}, {1, 2, 1}); }), "secondary: strictly monotonic y required");
        }
    }

    void test_secondary_axis() {
        test_transforms();
        test_ticks();
        test_controls();
        test_sampling_view();
        test_domains();
        test_shared_aspect();
        test_decoration();
        const auto t = AxisTransform::affine(2, 1);
        auto fig = Figure::create();
        auto host = fig->add_subplot(1, 1, 1);
        auto top = host->secondary_xaxis(t);
        check(rejects([&] { host->twiny(); }), "secondary: top alone blocks twiny");
        fig->remove_axes(host->twinx());
        auto right = host->secondary_yaxis(t);
        check(host->secondary_xaxis(AxisTransform::reciprocal(10)) == top && top->transform().forward(2) == 5
                  && top->transform().forward(1) == 10 && right->transform().forward(1) == 3,
              "secondary: replacing one transform retains identity and leaves the other alone");
        check(rejects([&] { host->twiny(); }) && rejects([&] { host->twinx(); }) && top->attached() && right->attached(),
              "secondary: same-edge twins refused");
        check(top->remove() && !top->attached() && top->transform().inverse(5) == 2, "secondary: removed handle readable");
        auto next = host->secondary_xaxis(t);
        check(next != top && !top->remove() && next->attached(), "secondary: stale remove cannot affect replacement");
        host->cla();
        check(!next->attached() && !right->attached(), "secondary: cla detaches both");
        auto tx = host->twinx();
        auto fresh = host->secondary_xaxis(t);
        check(fresh->attached() && !next->remove() && rejects([&] { host->secondary_yaxis(t); }),
              "secondary: twinx permits only the top edge");
        check(rejects([&] { tx->secondary_xaxis(t); }) && rejects([&] { tx->secondary_yaxis(t); }),
              "secondary: a twin cannot host either edge");
        auto free = fig->add_axes({0, 0, .5, .5});
        auto inset = free->inset_axes({.1, .1, .8, .8});
        auto side = free->secondary_yaxis(t);
        check(rejects([&] { free->twinx(); }), "secondary: right alone blocks twinx");
        auto ty = free->twiny();
        check(side->attached() && rejects([&] { free->secondary_xaxis(t); }) && rejects([&] { ty->secondary_yaxis(t); }),
              "secondary: free host permits opposite twin; twiny owns top");
        auto inner = inset->secondary_xaxis(t);
        check(inner->attached(), "secondary: inset host");
        fig->remove_axes(free);
        check(!inner->attached() && !side->attached() && fresh->attached(), "secondary: removing subtree detaches its handles");
        host.reset();
        fig.reset();
        check(!fresh->attached() && !fresh->remove(), "secondary: handle outlives destroyed host");
    }
} // namespace lt
