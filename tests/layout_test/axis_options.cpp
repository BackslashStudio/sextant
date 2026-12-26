// Returning individual limits to automatic, including across a pan, and
// the margins used by 2D axes and share groups. Part of sextant_layout_test.
#include "layout_test.h"
#include "figure_impl.h"
#include "axis_placement.h"
#include "ticker.h"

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
        limits3d();
        radius();
    }
} // namespace lt
