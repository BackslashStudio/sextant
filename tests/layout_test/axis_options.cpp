// Per-axis autoscaling across pans; 2D margins, tick counts and label rotation.
#include "layout_test.h"
#include "figure_impl.h"
#include "axis_placement.h"
#include "ticker.h"
#include "text_metrics.h"
#include <cstdio>

namespace lt {
    using namespace sextant;

    namespace {
        using V = std::vector<double>;

        bool spans(Range r, double lo, double hi) {
            return std::abs(r.lo - lo) < 1e-9 && std::abs(r.hi - hi) < 1e-9;
        }

        void margins() {
            auto fig = Figure::create();
            auto ax = fig->add_subplot(1, 1, 1);
            ax->line(V{1, 100}, V{10, 30}).set_xscale(Scale::Log).set_xticks(V{1, 10, 100});
            ax->set_xlim(5, 20).set_ylim(50, 40).set_xmargin(0).set_ymargin(0);
            check(spans(ax->xlim(), 5, 20) && spans(ax->ylim(), 50, 40), "margins leave fixed limits alone");
            ax->set_xlim_auto();
            check(spans(ax->xlim(), 1, 100) && spans(ax->ylim(), 50, 40), "zero margin on log x only");
            ax->set_ylim_auto().line(V{10, 10000}, V{20, 50});
            check(spans(ax->xlim(), 1, 10000) && spans(ax->ylim(), 10, 50),
                  "automatic limits follow new data and keep the old data");
            ax->set_xmargin(0.25).set_ymargin(0.1);
            check(spans(ax->xlim(), 0.1, 100000) && spans(ax->ylim(), 6, 54),
                  "margins pad each end by a fraction of the span in scale space");
            const auto fs = detail::FigureAccess::impl(*fig).build_figure_snapshot();
            const auto& s = *fs.axes[0].snap2d();
            check(ax->xscale() == Scale::Log && s.xticks_override && s.xticks_override->size() == 3,
                  "automatic limits keep the scale and ticks");
            for (double bad : {-0.1, std::numeric_limits<double>::infinity(), std::numeric_limits<double>::quiet_NaN()}) {
                bool x = false, y = false;
                try { ax->set_xmargin(bad); } catch (const std::invalid_argument&) { x = true; }
                try { ax->set_ymargin(bad); } catch (const std::invalid_argument&) { y = true; }
                check(x && y && spans(ax->xlim(), 0.1, 100000) && spans(ax->ylim(), 6, 54),
                      "invalid margins throw and keep both margins");
            }
            ax->cla().line(V{0, 20}, V{10, 50});
            check(spans(ax->xlim(), -1, 21) && spans(ax->ylim(), 8, 52), "cla restores both 5% margins");
            ax->set_axes_style({.origin_y = 0.0}).set_ylim(20, 30).set_ylim_auto().set_ymargin(0.2);
            check(spans(ax->ylim(), -10, 60), "automatic limits include the origin pin before padding");
            ax->cla().heatmap(V{1, 2, 3, 4}, {2, 6}, {4, 10}, 2, 2).set_xmargin(1).set_ymargin(2);
            check(spans(ax->xlim(), 2, 6) && spans(ax->ylim(), 4, 10), "heatmap extents stay unpadded");
        }

        void huge_margins() {
            auto fig = Figure::create();
            auto ax = fig->add_subplot(1, 1, 1);
            ax->line(V{0, 1}, V{1, 1e200}).set_yscale(Scale::Log).set_xmargin(1e308).set_ymargin(1);
            check(spans(ax->xlim(), 0, 1), "a margin that overflows the span is dropped");
            const Range y = ax->ylim();
            check(std::abs(y.lo - 1) < 1e-9 && std::abs(y.hi / 1e200 - 1) < 1e-9,
                  "a margin that overflows a log end is dropped");
            check(generate_ticks(-1e308, 1e308).empty(), "a span that overflows gets no ticks");
            const auto top = generate_ticks(0.0, std::numeric_limits<double>::max());
            check(!top.empty() && top.size() < 20, "ticks up to the largest double end");
            ax->cla().line(V{-1e308, 1e308}, V{-std::exp2(930), std::exp2(930)});
            ax->set_xmargin(0).set_yscale(Scale::Symlog, {.base = 2.0});
            const Range x = ax->xlim(), sy = ax->ylim();
            check(x.lo == -1e308 && x.hi == 1e308, "no margin on a span that overflows keeps the data's ends");
            check(std::isfinite(sy.hi) && sy.hi > std::exp2(1000), "a span that fits in scale space keeps its margin");
            ax->cla().line(V{1, std::numeric_limits<double>::max()}, V{0, 1});
            ax->set_xscale(Scale::Log, {.base = 2.0}).set_xmargin(0);
            check(std::isfinite(ax->xlim().hi), "log limits stay finite at the largest double");
            check(scale_minor_ticks(1e15, 1e15 + 4.75, AxisScale{}, false).empty(),
                  "no minor ticks where a double no longer counts by one");
            const AxisScale lg{Scale::Log, 10.0, 1.0, 1.0};
            const AxisPlacement at = place_axis(AxisPosition::Low, 5.0, 1.0, std::nextafter(5.0, 6.0), lg);
            check(at.high && !at.interior, "an axis pinned at a rounded log end sits on that edge");
            check(place_axis(AxisPosition::Low, 4.999, 1.0, 5.0, lg).interior, "an axis pinned inside stays inside");
            const AxisPlacement far_end = place_axis(AxisPosition::Low, 0.0, 10.0, 0.0), mid = place_axis(AxisPosition::Mid, {}, 10.0, 0.0);
            const AxisPlacement low = place_axis(AxisPosition::Low, {}, 10.0, 0.0);
            check(far_end.high && !far_end.interior && mid.interior && !mid.high && !low.high && !low.interior,
                  "reversed limits place the axis by the end it is drawn at");
        }

        void shared_pan() {
            auto fig = Figure::create();
            auto a = fig->add_subplot(2, 1, 1);
            auto b = fig->add_subplot(2, 1, 2);
            a->line(V{0, 10}, V{10, 20}).set_xmargin(0.2);
            b->line(V{10, 20}, V{30, 40}).sharex(*a).sharey(*a);
            auto twin = a->twinx();
            check(spans(b->xlim(), -4, 24) && spans(twin->xlim(), -4, 24), "joining takes the group's margin");
            twin->set_xmargin(0.1);
            b->set_ymargin(0);
            auto& fi = detail::FigureAccess::impl(*fig);
            const auto frame = fi.host_frame();
            const auto layout = compute_figure_layout(*frame, 900, 600);
            for (const auto& cell : layout.cells)
                check(spans({cell.tr.xmin, cell.tr.xmax}, -2, 22) && spans({cell.tr.ymin, cell.tr.ymax}, 10, 40),
                      "layout pads the union once with the margins set on the twin and sibling");

            // Patch a pan on b, then change just x on the twin before caller-thread replay.
            fi.edit_box.update(2, [&](AxesEdit& e) {
                e.lim_seen = frame->axes[1].snap2d()->limit_stamps;
                e.xmin = 3; e.xmax = 8; e.xlim_auto = false;
                e.ymin = 7; e.ymax = 9; e.ylim_auto = false;
            });
            const auto patched = fi.host_frame();
            check(!patched->axes[0].snap2d()->xlim_auto, "pan reached the group's snapshot");
            twin->set_xlim_auto();
            fi.apply_edits_and_publish();
            check(spans(a->xlim(), -2, 22) && spans(b->xlim(), -2, 22) && spans(twin->xlim(), -2, 22),
                  "resetting already automatic x supersedes the pending pan for the whole group");
            check(spans(a->ylim(), 7, 9), "the same pan still folds into y");
            a->set_ylim_auto().line(V{10, 30}, V{20, 60});
            check(spans(b->xlim(), -3, 33) && spans(b->ylim(), 10, 60), "limits follow data after a folded-in pan");
            b->cla();
            check(spans(twin->xlim(), -1.5, 31.5) && spans(a->ylim(), 7.5, 62.5),
                  "cla resets both group margins, including the twin's");
        }

        void tick_counts() {
            auto fig = Figure::create();
            auto a = fig->add_subplot(2, 1, 1);
            auto b = fig->add_subplot(2, 1, 2);
            auto layout = [&] {
                return compute_figure_layout(detail::FigureAccess::impl(*fig).build_figure_snapshot(), 800, 600);
            };
            a->set_xlim(0, 10).set_ylim(10, 0).set_axes_style({.minor_xticks = true});
            check(layout().cells[0].xticks.size() == 11, "default target seven rounds 10/7 down to a step of one");
            a->set_xtick_count(2).set_ytick_count(4);
            b->sharex(*a).sharey(*a);
            auto twin = a->twinx();
            auto l = layout();
            for (const auto& c : l.cells)
                check(c.xticks.size() == 3 && c.xticks[1].value == 5 && c.yticks.size() == 5 && c.yticks[1].value == 7.5,
                      "joining takes both tick targets, including on a reversed axis");
            check(l.cells[0].xminor == V{1, 2, 3, 4, 6, 7, 8, 9}, "minors subdivide the new major step");
            twin->set_xtick_count(1);
            b->set_ytick_count(2);
            bool x = false, y = false;
            try { a->set_xtick_count(0); } catch (const std::invalid_argument&) { x = true; }
            try { a->set_ytick_count(-1); } catch (const std::invalid_argument&) { y = true; }
            l = layout();
            check(x && y && l.cells[0].xticks.size() == 2 && l.cells[0].yticks.size() == 3 && l.cells[1].xticks.size() == 2,
                  "invalid targets leave the twin's and sibling's changes intact");
            a->set_xticks(V{1, 3, 4, 9}).set_xtick_count(4);
            l = layout();
            check(l.cells[0].xticks.size() == 4 && l.cells[0].xminor.empty() && l.cells[1].xticks.size() == 5,
                  "explicit ticks win locally over the group target");
            a->set_xticks({});
            check(layout().cells[0].xticks.size() == 5, "clearing the override reveals the latest count");
            b->cla();
            l = layout();
            check(l.cells[0].xticks.size() == 11 && l.cells[0].yticks.size() == 11 && l.cells[0].twins[0].xticks.size() == 11,
                  "cla resets both group targets");
            a->set_xlim(1, 1e8).set_xscale(Scale::Log).set_ylim(-1e3, 1e3).set_yscale(Scale::Symlog);
            l = layout();
            check(l.cells[0].xticks.size() == 9 && l.cells[0].yticks.size() == 9, "nine powers fit by default");
            a->set_xtick_count(1).set_ytick_count(1);
            l = layout();
            check(l.cells[0].xticks.size() == 3 && l.cells[0].xticks[1].value == 1e3 && l.cells[0].xminor.size() == 6
                      && l.cells[0].yticks.size() == 5 && l.cells[0].yticks[2].value == 0,
                  "log and symlog thin decades, retaining skipped log powers as minors and symlog zero");
        }

        void one_tick() {
            for (double sign : {1.0, -1.0}) {
                const auto ticks = scale_ticks(sign * 1e16, sign * 1e26, AxisScale{Scale::Symlog}, {}, false, 1);
                check(ticks.size() == 3 && std::abs(ticks[0].value / 1e16 - sign) < 1e-12
                          && std::abs(ticks[1].value / 1e20 - sign) < 1e-12 && std::abs(ticks[2].value / 1e24 - sign) < 1e-12,
                      "symlog thins only the decades in view, on either side of zero");
            }
            const AxisScale narrow{Scale::Symlog, 10, 1, 1e-12};
            for (double sign : {1.0, -1.0}) {
                const auto t = scale_ticks(sign, sign * 100, narrow, {}, false, 1);
                check(t.size() == 3 && t[0].value == sign && t[1].value == sign * 10 && t[2].value == sign * 100,
                      "a narrow symlog centre cannot bring zero or the other sign into view");
            }
            const auto cross = scale_ticks(-0.5, 10, narrow, {}, false, 1);
            check(cross.size() == 3 && cross[0].value == 0 && cross[1].value == 1 && cross[2].value == 10,
                  "a compressed symlog centre does not pull the next negative power into view");
            const auto far = scale_ticks(1e6, 1e9, AxisScale{Scale::Symlog, 10, 1e-300}, {}, false);
            check(far.size() == 4 && far.front().value == 1e6 && far.back().value == 1e9,
                  "symlog keeps only visible powers when the ratio to linthresh overflows");
            const auto up = generate_ticks(1, 9, 1), down = generate_ticks(9, 1, 1);
            check(up.size() == 1 && up[0].value == 5 && down.size() == 1 && down[0].value == 5,
                  "a target of one still finds a tick when the rounded step has none in view");
            check(scale_minor_ticks(1, 9, AxisScale{}, false, 1) == V{1, 2, 3, 4, 6, 7, 8, 9}, "its minors subdivide the same step");
            check(!generate_ticks(10.000001, 18, 1).empty() && !generate_ticks(18, 10.000001, 1).empty(),
                  "a multiple just before the view doesn't count as in view");
            const auto inside = [](double lo, double hi) {
                V v;
                for (const Tick& t : generate_ticks(lo, hi, 1))
                    if (t.value >= std::min(lo, hi) && t.value <= std::max(lo, hi)) v.push_back(t.value);
                return v;
            };
            check(inside(2, 9.999995) == V{5} && inside(9.999995, 2) == V{5}, "nor does one just past it");
            check(scale_minor_ticks(0, 2500, AxisScale{}, false, 2500).size() == 10000, "a high tick count keeps its minors");
        }

        void ticks_out_of_view() {
            auto fig = Figure::create({.width = 640, .height = 520});
            auto ax = fig->add_subplot(1, 1, 1);
            ax->set_xlim(0, 1).grid(true);
            const auto frame = [&] {
                return compute_figure_layout(detail::FigureAccess::impl(*fig).build_figure_snapshot(), 640, 520).cells[0].frame;
            };
            const auto lines = [&] {
                const auto svg = fig->render_svg().svg;
                int n = 0;
                for (auto at = svg.find("<line "); at != std::string::npos; at = svg.find("<line ", at + 1)) ++n;
                return n;
            };
            ax->set_ylim(0, 1).set_yticks(V{0, 1}, {"C", "D"}).set_xticks(V{0, 1}, {"A", "B"});
            const auto plain = frame();
            const std::string wide(16, 'M');
            ax->set_xticks(V{-1, 0, 1, 2}, {wide, "A", "B", wide});
            check(frame().w == plain.w, "plain x labels outside either end take no room");
            ax->set_xticks(V{0, 1}, {"A", "B"}).set_yticks(V{0, 2, 1}, {"C", wide, "D"});
            check(frame().w == plain.w, "a plain y label outside the limits does not widen the band");
            ax->set_xlim(1, 0).set_xticks(V{1, 0}, {wide, "B"});
            const auto inverted = frame();
            ax->set_xticks(V{0, 1, 0.5}, {"B", wide, "C"});
            check(inverted.x > plain.x && frame().x == inverted.x, "unordered plain labels use the visual left end");
            ax->set_xlim(0, 1).set_xticks(V{0, 0.5, 1}, {"A", wide, "B"});
            const auto centred = frame();
            ax->set_xticks(V{0, 0.5, 1, 2}, {"A", wide, "B", "hidden\nlabel"});
            check(frame().w == centred.w && frame().h == centred.h && fig->render_svg().svg.find("hidden") == std::string::npos,
                  "a hidden multiline label cannot switch the visible labels to block layout");
            ax->set_xticks(V{0, 1, 1}, {"A", "B", wide});
            const auto tied = frame();
            ax->set_xticks(V{0, 1, 0.99}, {"A", "B", wide});
            const auto inset = frame();
            check(tied.w < plain.w && inset.w > tied.w && inset.w < plain.w && centred.w > inset.w,
                  "wide labels at duplicate and near-edge positions get their actual overhang");
            for (bool reverse : {false, true}) {
                ax->set_xlim(reverse ? 1 : 0, reverse ? 0 : 1).set_xticks(V{0, 1}, {wide, "B"});
                const auto edge = frame();
                ax->set_xticks(V{-5e-8, 1}, {wide, "B"});
                check(frame().x == edge.x && frame().w == edge.w && fig->render_svg().svg.find(wide) != std::string::npos,
                      "a plain tick within the edge tolerance is both measured and drawn");
            }
            ax->set_xlim(0, 1).set_xticks(V{0, 1}, {"A", "B"}).set_axes_style({.xtick_rotation = 90});
            const auto f = frame();
            const int n = lines();
            ax->set_xticks(V{0, 2, 1}, {"A", std::string(100, 'M'), "B"});
            const auto g = frame();
            check(f.y == g.y && f.h == g.h && f.x == g.x && f.w == g.w, "a rotated label out of view takes no room");
            check(lines() == n, "SVG draws no mark or grid line for a tick out of view");
            ax->set_xticks(V{0, 1, 1.0000005}, {"A", "B", std::string(100, 'M')});
            const auto near = frame();
            ax->set_xticks(V{0, 1}, {"A", "B"});
            const auto two = frame();
            check(near.h == two.h, "nor does one a hair past the end");
            ax->set_xticks(V{0, 1.00000001}, {"A", std::string(20, 'M')});
            check(frame().h < two.h, "one that rounds onto the edge is drawn, and has its room");
            ax->set_xlim(1, 1e8).set_xscale(Scale::Log).set_xticks(V{1, 1e8}, {"A", "B"});
            const auto u = frame();
            ax->set_xticks(V{0.1, 1, 1e8}, {std::string(100, 'M'), "A", "B"});
            check(u.h == frame().h, "nor does one just past a log axis' end");
            ax->set_axes_style({.xlabel_color = Color{1, 0, 0, 0.25f}});
            check(fig->render_svg().svg.find("fill=\"rgb(255,0,0)\" fill-opacity=\"0.25\"") != std::string::npos,
                  "SVG keeps a tick label's opacity");
        }

        void tick_reaches() {
            auto fig = Figure::create();
            auto ax = fig->add_subplot(1, 1, 1);
            ax->set_xlim(1, 100).set_xscale(Scale::Symlog, {.linscale = 8e-8}).set_xticks(V{-1, 0, 1});
            const auto snapshot = [&] { return detail::FigureAccess::impl(*fig).build_figure_snapshot(); };
            const auto clipped = compute_figure_layout(snapshot(), 640, 520).cells[0];
            check(clipped.xticks.size() == 1 && clipped.xticks[0].value == 1, "symlog never snaps the other sign or zero onto an edge");

            // Supply measured bands directly to keep these fits independent of installed fonts.
            ax->set_xscale(Scale::Linear).set_xlim(0, 1).set_ylim(0, 1);
            auto snap = snapshot();
            auto m = measure_figure(snap);
            const float w = clipped.cell.w - 2 * m.cells[0].frame_margin;
            m.cells[0].reach_l = {0, {{0.625f * w, 0.9f}, {0.42f * w, 0.1f}}};
            m.cells[0].reach_r = {0, {{0.42f * w, 0.9f}}};
            const auto opposed = compute_figure_layout(snap, m, 640, 520).cells[0];
            check(opposed.frame.w > 0.6f * w && opposed.extended.w <= opposed.cell.w + 0.01f,
                  "opposing label reaches fit even when the minimum frame would overflow");

            ax->set_aspect(5.0);
            snap = snapshot();
            m = measure_figure(snap);
            m.cells[0].reach_l = {0, {{0.48f * w, 0.1f}}};
            m.cells[0].reach_r = {0, {{0.48f * w, 0.9f}}};
            const auto box = compute_figure_layout(snap, m, 640, 520).cells[0];
            check(box.frame.w < 0.3f * w && box.extended.x + box.extended.w <= box.cell.x + box.cell.w + 0.01f,
                  "Box adjustment keeps a wide off-centre label in the cell");

            fig = Figure::create();
            const auto top = fig->add_subplot(2, 1, 1);
            fig->add_subplot(2, 1, 2)->sharex(*top);
            snap = snapshot();
            m = measure_figure(snap);
            m.cells[0].reach_l = {0.51f * w, {}};
            m.cells[0].reach_r = {};
            m.cells[1].reach_l = {0, {{0.48f * w, 0.1f}}};
            m.cells[1].reach_r = {0, {{0.48f * w, 0.9f}}};
            const auto shared = compute_figure_layout(snap, m, 640, 520);
            check(std::abs(shared.cells[1].frame.w - 0.1f * w) < 0.01f && shared.cells[0].frame.w == shared.cells[1].frame.w,
                  "shared frames fit the combined left band and right label reach");
        }

        void stored_math() {
            FigureOptions o;
            o.mathtext = false;
            auto fig = Figure::create(o);
            fig->add_subplot(1, 1, 1)->set_xlim(0, 1).set_xticks(V{0.5}, {"$x^2$"}).set_axes_style({.xtick_rotation = 45});
            auto snap = detail::FigureAccess::impl(*fig).build_figure_snapshot();
            snap.layout_generation = 1;
            LayoutStore store;
            const auto a = store.fit(snap, 640, 520), b = store.fit(snap, 640, 520);
            check(!a.cells[0].xblocks->at(0).math && !b.cells[0].xblocks->at(0).math,
                  "a stored layout keeps the figure's math setting for tick labels");
        }

        void rotation_style() {
            auto fig = Figure::create();
            auto ax = fig->add_subplot(1, 1, 1);
            auto style = [&] { return detail::FigureAccess::impl(*fig).build_figure_snapshot().axes[0].snap2d()->axes_style; };
            ax->set_axes_style({.xtick_rotation = 45, .ytick_rotation = -90});
            const auto saved = fig->style_yaml();
            const std::string head = "sextant_style: 1\naxes:\n  - cell: 1\n    kind: axes\n    axes_style: ";
            check(fig->apply_style_yaml(head + "{tick_length: 8}\n").empty() && style().tick_length == 8
                      && style().xtick_rotation == 0 && style().ytick_rotation == 0, "old styles reset rotations to zero");
            check(fig->apply_style_yaml(saved).empty() && style().xtick_rotation == 45 && style().ytick_rotation == -90,
                  "both rotations round trip through a style file");
            bool x = false, y = false;
            try { ax->set_axes_style({.xtick_rotation = INFINITY}); } catch (const std::invalid_argument&) { x = true; }
            try { ax->set_axes_style({.ytick_rotation = NAN}); } catch (const std::invalid_argument&) { y = true; }
            check(x && y && style().xtick_rotation == 45 && style().ytick_rotation == -90,
                  "non-finite rotations rejected before applying style");
            check(fig->apply_style_yaml(head + "{xtick_rotation: .inf, ytick_rotation: .nan}\n").size() == 2
                      && style().xtick_rotation == 45 && style().ytick_rotation == -90, "invalid rotation keys skipped");
        }

        void rotation_sides() {
            auto fig = Figure::create();
            auto a = fig->add_subplot(2, 1, 1);
            auto b = fig->add_subplot(2, 1, 2);
            a->set_xlim(0, 1).set_xticks(V{0.5}, {"inner"}).set_axes_style({.xtick_rotation = 45});
            b->sharex(*a).set_xticks(V{0.5}, {"outer"}).set_axes_style({.xtick_rotation = 45});
            const auto svg = fig->render_svg().svg;
            check(svg.find(">inner</text>") == std::string::npos && svg.find(">outer</text>") != std::string::npos,
                  "shared axes suppress inner rotated labels only");

            auto top = a->twiny();
            auto right = a->twinx();
            top->set_xlim(0, 1).set_xticks(V{0.25}, {"top"}).set_xtitle("TOP").set_axes_style({.xtick_rotation = -45});
            right->set_ylim(0, 1).set_yticks(V{0.75}, {"right"}).set_ytitle("RIGHT").set_axes_style({.ytick_rotation = 90});
            const auto l = compute_figure_layout(detail::FigureAccess::impl(*fig).build_figure_snapshot(), 800, 600);
            const auto& host = l.cells.front();
            for (const auto& t : host.twins) {
                const bool x = t.layer == kLayerTwinY;
                const auto& blocks = x ? t.xblocks : t.yblocks;
                bool ok = blocks && blocks->size() == 1;
                if (ok) {
                    const auto& d = blocks->front();
                    ok = x ? d.angle > 0 && std::abs(d.ax - t.tr.to_px(0.25)) < 0.01f
                             && d.ay < host.frame.y && d.ay > t.xtitle_y
                           : d.angle < 0 && std::abs(d.ay - t.tr.to_py(0.75)) < 0.01f
                             && d.ax > host.frame.x + host.frame.w && d.ax < t.ytitle_x;
                }
                check(ok, x ? "twiny: label centred above tick, below title" : "twinx: label between tick and right title");
            }
        }

        void rotation_output(bool x, int degrees) {
            constexpr int w = 640, h = 520;
            auto fig = Figure::create({.width = w, .height = h});
            auto ax = fig->add_subplot(1, 1, 1);
            AxesStyle st;
            st.label_fontsize = 16;
            st.label_color = {1, 0, 0, 1};
            st.xtitle_color = st.ytitle_color = {0, 0, 1, 1};
            (x ? st.xtick_rotation : st.ytick_rotation) = static_cast<float>(degrees);
            ax->set_xlim(0, 1).set_ylim(0, 1).set_axes_style(st);
            const std::string end = "MMMMMMMM";
            const std::vector<std::string> labels{end, "mid\n$\\frac{1}{2}$", end};
            if (x) ax->set_xticks(V{0, 0.5, 1}, labels).set_xtitle("TITLE", 16).set_yaxis_visible(false);
            else ax->set_yticks(V{0, 0.5, 1}, labels).set_ytitle("TITLE", 16).set_xaxis_visible(false);
            const auto stem = std::string("tick_rotation_") + (x ? "x" : "y") + std::to_string(degrees);
            fig->savefig(stem + ".png");
            int pw = 0, ph = 0, channels = 0;
            auto* pixels = stbi_load((stem + ".png").c_str(), &pw, &ph, &channels, 4);
            int left = w, top = h, right = -1, bottom = -1, title = x ? h : -1;
            if (pixels) {
                for (int j = 0; j < ph; ++j) for (int i = 0; i < pw; ++i) {
                    const auto* p = pixels + 4 * (j * pw + i);
                    if (p[0] > p[2] + 40) {
                        left = std::min(left, i); right = std::max(right, i);
                        top = std::min(top, j); bottom = std::max(bottom, j);
                    }
                    if (p[2] > p[0] + 40) title = x ? std::min(title, j) : std::max(title, i);
                }
                stbi_image_free(pixels);
            }
            const auto which = std::string(x ? "x" : "y") + std::to_string(degrees);
            check(pw == w && ph == h && left > 0 && right < w - 1 && top > 0 && bottom < h - 1
                      && right - left > (x ? 300 : degrees == 45 ? 65 : 10) && bottom - top > (x ? 70 : 300)
                      && (x ? bottom < title && title < h : left > title && title >= 0),
                  "PNG " + which + ": rotated labels visible, inside the page and clear of the axis title");

            // Recover the centres from the exported transforms. Project the end labels' corners
            // independently (the 45-degree diagonal or a quarter turn), against the title's baseline.
            const auto svg = fig->render_svg().svg;
            const auto name = svg.find(">TITLE</text>");
            const auto anchor = svg.rfind(x ? "<text x=" : "rotate(-90,", name);
            float tx = 0, ty = 0;
            bool ok = name != std::string::npos && anchor != std::string::npos
                   && std::sscanf(svg.c_str() + anchor, x ? "<text x=\"%f\" y=\"%f\"" : "rotate(-90,%f,%f)", &tx, &ty) == 2;
            const auto vm = font_vmetrics("", 16);
            const float width = text_width("", 16, end);
            const float diagonal = (width + vm.line_height) / std::sqrt(2.0f);
            const float dx = (degrees == 45 ? diagonal : vm.line_height) / 2;
            const float dy = (degrees == 45 ? diagonal : width) / 2;
            int ends = 0;
            for (auto at = svg.find("translate("); at != std::string::npos; at = svg.find("translate(", at + 1)) {
                float cx = 0, cy = 0, angle = 0;
                if (std::sscanf(svg.c_str() + at, "translate(%f,%f) rotate(%f)", &cx, &cy, &angle) != 3) continue;
                ok = ok && std::abs(angle + static_cast<float>(degrees)) < 0.001f;
                if (svg.find(end, at) > svg.find("</g>", at)) continue;
                ++ends;
                ok = ok && cx > dx && cx + dx < w && cy > dy && cy + dy < h
                     && (x ? cy + dy < ty - vm.ascent : cx - dx > tx + vm.line_height / 2);
            }
            check(ok && ends == 2 && svg.find(">mid</text>") != std::string::npos && svg.find("<tspan") != std::string::npos,
                  "SVG " + which + ": CCW rotation, separate lines with math, end boxes inside the page and clear of title");
        }

        void limits3d() {
            auto fig = Figure::create();
            auto ax = fig->add_subplot3d(1, 1, 1);
            ax->set_xlim(3, 6).set_ylim(2, 7).set_zscale(Scale::Log).set_zlim(2, 8);
            ax->set_zlim_auto();
            check(spans(ax->zlim(), 1, 10) && spans(ax->xlim(), 3, 6) && spans(ax->ylim(), 2, 7),
                  "empty 3D log axis returns to one decade, other limits stay fixed");
            ax->set_xlim_auto().set_ylim_auto().set_zscale(Scale::Linear);
            check(spans(ax->xlim(), 0, 1) && spans(ax->ylim(), 0, 1), "empty 3D axes forget fixed limits");
            ax->line3d(V{0, 20}, V{10, 50}, V{30, 90});
            auto& fi = detail::FigureAccess::impl(*fig);
            const auto frame = fi.host_frame();
            fi.edit_box.update3d(1, [&](AxesEdit3D& e) {
                e.lim_seen = frame->axes[0].snap3d()->limit_stamps;
                e.zmin = 5; e.zmax = 8; e.zlim_auto = false;
            });
            fi.host_frame();
            ax->set_zlim_auto();
            fi.apply_edits_and_publish();
            check(spans(ax->xlim(), -1, 21) && spans(ax->ylim(), 8, 52) && spans(ax->zlim(), 27, 93),
                  "3D automatic limits follow data with default padding and reject a stale zoom");
        }

        void radius() {
            auto fig = Figure::create();
            auto ax = fig->add_subplot_polar(1, 1, 1);
            ax->plot(V{0, 1}, V{1, 2.6}).set_thetalim(0, 180).set_theta_offset(35).set_theta_direction(-1).set_rlim(1, 8);
            auto& fi = detail::FigureAccess::impl(*fig);
            const auto frame = fi.host_frame();
            const auto& s = *frame->axes[0].snappolar();
            fi.edit_box.update(1, [&](AxesEdit& e) {
                e.polar_seen = s.stamps;
                e.polar_view = s.view;
                e.polar_view->theta_offset = 90;
            });
            fi.host_frame();
            ax->set_rlim_auto();
            fi.apply_edits_and_publish();
            check(spans(ax->rlim(), 0, 3) && spans(ax->thetalim(), 0, 180) && ax->theta_offset() == 35
                      && ax->theta_direction() == -1, "automatic r keeps the sector and turn, rejecting an older view");
            ax->plot(V{0, 1}, V{1, 10});
            check(spans(ax->rlim(), 0, 10), "automatic r follows new data");
        }
    } // namespace

    void test_axis_options() {
        margins();
        huge_margins();
        shared_pan();
        tick_counts();
        one_tick();
        ticks_out_of_view();
        tick_reaches();
        stored_math();
        rotation_style();
        rotation_sides();
        for (int angle : {45, 90}) {
            rotation_output(true, angle);
            rotation_output(false, angle);
        }
        limits3d();
        radius();
    }
} // namespace lt
