// Share groups: Axes::sharex()/sharey() -- one set of limits
// and one scale for every member, through the setters, the panel's edits (the
// snapshot patch and the caller's replay), undo and cla(); automatic limits
// over the whole group; the refusals; and the inner tick labels that hide by
// themselves. Part of sextant_layout_test.
#include "layout_test.h"
#include "figure_impl.h"

namespace lt {
    using namespace sextant;

    namespace {
        constexpr int W = 900, H = 600;

        const std::vector<double> kX1{0.0, 5.0, 10.0}, kY1{0.0, 1.0, 0.5};
        const std::vector<double> kX2{5.0, 12.0, 20.0}, kY2{3.0, 2.0, 4.0};

        bool same(Range a, Range b) { return a.lo == b.lo && a.hi == b.hi; }

        // Two rows sharing x, each with its own data.
        struct Column {
            std::shared_ptr<Figure> fig = Figure::create();
            std::shared_ptr<Axes> top, bottom;
            detail::FigureAccess::Impl* fi = nullptr;

            Column() {
                top = fig->add_subplot(2, 1, 1);
                bottom = fig->add_subplot(2, 1, 2);
                top->line(kX1, kY1);
                bottom->line(kX2, kY2);
                bottom->sharex(*top);
                fi = &detail::FigureAccess::impl(*fig);
            }
            FigureLayout layout() const { return compute_figure_layout(fi->build_figure_snapshot(), W, H); }
        };

        void test_detach() {
            for (bool top_first : {true, false}) {
                Column c;
                auto removed = top_first ? c.top : c.bottom;
                auto live = top_first ? c.bottom : c.top;
                removed->sharey(*live);
                auto twin = removed->twinx();
                const Range both = live->xlim();
                c.fig->remove_axes(removed);
                const Range alone = live->xlim();
                check(!same(both, alone) && !c.fi->find_slot_impl(live->cell_id())->xshare
                      && !c.fi->find_slot_impl(live->cell_id())->yshare,
                      "share: removing either member restores standalone auto limits and aspect freedom");
                live->set_ylim(1, 2);
                removed->set_xlim(40, 50).set_ylim(4, 5);
                twin->set_xlim(60, 70);
                check(same(live->xlim(), alone) && same(live->ylim(), {1, 2}),
                      "share: neither a removed host nor its retained twin writes the survivor");
                bool x = false, y = false;
                try { removed->sharex(*live); } catch (const std::invalid_argument&) { x = true; }
                try { live->sharey(*twin); } catch (const std::invalid_argument&) { y = true; }
                check(x && y, "share: no rejoins from either direction");
                c.fig->remove_axes(live);
                live->set_xlim(0, 1);
                check(same(removed->xlim(), {40, 50}), "share: both removal orders leave independent handles");
            }
        }

        void test_setters() {
            Column c;
            const Range x = c.top->xlim();
            check(same(x, c.bottom->xlim()), "share: both members report one x range");
            check(x.lo < 0.0 && x.hi > 20.0, "share: automatic x covers both members' data, padded once");
            check(!same(c.top->ylim(), c.bottom->ylim()), "share: y stays each axes' own");

            const FigureLayout l = c.layout();
            check(l.cells[0].tr.xmin == x.lo && l.cells[0].tr.xmax == x.hi
                      && l.cells[1].tr.xmin == x.lo && l.cells[1].tr.xmax == x.hi,
                  "share: layout draws both with the getter's x range");

            c.bottom->set_xlim(2.0, 8.0);
            check(same(c.top->xlim(), Range{2.0, 8.0}), "share: set_xlim() on one member moves the other");
            c.top->set_xscale(Scale::Log);
            check(c.bottom->xscale() == Scale::Log, "share: set_xscale() on one member is the group's");
            c.top->set_xscale(Scale::Linear);

            // cla() keeps membership and the group's limits.
            c.bottom->cla();
            check(same(c.bottom->xlim(), Range{2.0, 8.0}), "share: cla() keeps the group's set limits");
            c.bottom->set_xlim(1.0, 3.0);
            check(same(c.top->xlim(), Range{1.0, 3.0}), "share: and the cleared axes is still a member");

        }

        void test_merge_and_refusals() {
            auto fig = Figure::create();
            auto a = fig->add_subplot(2, 2, 1);
            auto b = fig->add_subplot(2, 2, 2);
            auto c = fig->add_subplot(2, 2, 3);
            auto d = fig->add_subplot(2, 2, 4);
            a->set_xlim(0.0, 1.0);
            b->sharex(*a);
            d->set_xlim(10.0, 20.0);
            c->sharex(*d);
            check(same(c->xlim(), Range{10.0, 20.0}), "share: joining takes the other's set limits");
            c->sharex(*a);
            check(same(d->xlim(), Range{0.0, 1.0}) && same(c->xlim(), Range{0.0, 1.0}),
                  "share: joining a group brings one's whole old group along");
            d->set_xlim(5.0, 6.0);
            check(same(a->xlim(), Range{5.0, 6.0}) && same(b->xlim(), Range{5.0, 6.0}),
                  "share: the merged group moves as one");
            a->sharex(*a);
            c->sharex(*b);
            check(same(a->xlim(), Range{5.0, 6.0}), "share: sharing with itself or within a group changes nothing");

            auto other = Figure::create()->add_subplot(1, 1, 1);
            bool threw = false;
            try { other->sharex(*a); } catch (const std::invalid_argument&) { threw = true; }
            check(threw, "share: an axes of another figure is refused");

            // A heatmap takes any scale, through the group too.
            auto fig2 = Figure::create();
            auto p = fig2->add_subplot(1, 3, 1);
            auto q = fig2->add_subplot(1, 3, 2);
            auto r = fig2->add_subplot(1, 3, 3);
            const std::vector<double> cells{1.0, 3.0, 2.0, 4.0};
            r->heatmap(cells, {1.0, 3.0}, {1.0, 3.0}, 2, 2);
            p->set_xscale(Scale::Log);
            r->sharex(*p);
            check(r->xscale() == Scale::Log, "share: a heatmap axes joins a log group and takes its scale");
            r->set_xlim(2.0, 9.0);
            check(same(p->xlim(), Range{2.0, 9.0}), "share: and it joined");
            q->sharex(*r);
            q->set_xscale(Scale::Symlog);
            check(p->xscale() == Scale::Symlog && r->xscale() == Scale::Symlog,
                  "share: set_xscale() moves a group that holds a heatmap");
        }

        void test_lifetime() {
            std::shared_ptr<Axes> kept;
            {
                auto fig = Figure::create();
                kept = fig->add_subplot(1, 2, 1);
                auto gone = fig->add_subplot(1, 2, 2);
                gone->line(kX2, kY2);
                kept->sharey(*gone);
            }
            // The other member died with its figure; the survivor no longer sees it.
            kept->line(kX1, kY1);
            const Range y = kept->ylim();
            check(y.lo < 0.0 && y.hi < 2.0, "share: a member that is gone leaves the group (no dangling member)");

            // Its figure is gone too: a new figure (which may sit at the old one's
            // address) is still another figure.
            auto fresh = Figure::create()->add_subplot(1, 1, 1);
            bool threw = false;
            try { fresh->sharex(*kept); } catch (const std::invalid_argument&) { threw = true; }
            check(threw, "share: an axes of a figure that is gone is not the new figure's");
        }

        void test_free_share_preflight() {
            auto fig = Figure::create();
            const AxesRect rect{0, 0, 1, 1};
            auto a = fig->add_axes(rect);
            auto b = fig->add_axes(rect);
            auto c = fig->add_axes(rect);
            a->set_xlim(0, 10);
            b->sharex(*c).set_aspect(1, Adjustable::Datalim);
            auto& fi = detail::FigureAccess::impl(*fig);
            const auto frame = fi.host_frame();
            fi.edit_box.update(a->cell_id(), [&](AxesEdit& e) {
                e.lim_seen = frame->axes[0].snap2d()->limit_stamps;
                e.xmin = 3; e.xmax = 8; e.xlim_auto = false;
            });
            fi.host_frame(); // pan drawn, but not yet replayed on the caller
            auto cell = fig->add_axes(rect);
            bool rejected = false;
            try { detail::CellSharing::join(*cell, *a, *b); }
            catch (const std::invalid_argument&) { rejected = true; }
            fig->remove_axes(cell);
            fi.apply_edits_and_publish();
            check(rejected && same(a->xlim(), {3, 8}),
                  "share: a refused second link preserves the first target's pending pan");
        }

        // Panel edits: the render thread's patch moves every member, the caller's
        // replay agrees, and undo puts the group back.
        void test_edits() {
            Column c;
            auto s0 = c.fi->host_frame();
            const Range x0 = c.top->xlim();
            c.fi->edit_box.update(2, [](AxesEdit& e) {
                e.xmin = 3.0; e.xmax = 7.0; e.xlim_auto = false;
            });
            FigureEdits inv;
            auto s1 = c.fi->host_frame(&inv);
            const RenderSnapshot& t1 = *s1->axes[0].snap2d();
            check(!t1.xlim_auto && t1.xmin == 3.0 && t1.xmax == 7.0,
                  "share edit: a limit edit on one member patches the other's snapshot");
            check(t1.limit_stamps.x == s1->axes[1].snap2d()->limit_stamps.x,
                  "share edit: and the members' limit stamps stay one");
            c.fi->apply_edits_and_publish();
            check(same(c.top->xlim(), Range{3.0, 7.0}) && same(c.bottom->xlim(), Range{3.0, 7.0}),
                  "share edit: the caller's replay moves every live member");

            c.fi->apply_edits(inv);
            c.fi->apply_edits_and_publish();
            check(same(c.top->xlim(), x0) && same(c.bottom->xlim(), x0),
                  "share edit: undo returns the whole group to automatic");

            // Edits on alternating members between publishes: the replay ends on
            // the latest one, whatever order the journal keeps its slots in.
            const auto lim = [](double lo, double hi) {
                return [lo, hi](AxesEdit& e) { e.xmin = lo; e.xmax = hi; e.xlim_auto = false; };
            };
            const auto scale = [](Scale k) {
                return [k](AxesEdit& e) { AxisScale s; s.kind = k; e.xscale = s; };
            };
            c.fi->host_frame();
            c.fi->edit_box.update(2, lim(1.0, 2.0));
            c.fi->edit_box.update(2, scale(Scale::Symlog));
            c.fi->host_frame();
            c.fi->edit_box.update(1, lim(3.0, 4.0));
            c.fi->edit_box.update(1, scale(Scale::Log));
            c.fi->host_frame();
            c.fi->edit_box.update(2, lim(5.0, 6.0));
            c.fi->edit_box.update(2, scale(Scale::Symlog));
            c.fi->host_frame();
            c.fi->edit_box.update(1, scale(Scale::Log));
            c.fi->host_frame();
            c.fi->apply_edits_and_publish();
            check(same(c.top->xlim(), Range{5.0, 6.0}) && same(c.bottom->xlim(), Range{5.0, 6.0}),
                  "share edit: the replay ends on the latest limits, B A B");
            check(c.top->xscale() == Scale::Log && c.bottom->xscale() == Scale::Log,
                  "share edit: and on the latest scale, A B A");
            c.top->set_xscale(Scale::Linear);

            // A scale edit reaches a group holding a heatmap, on both paths.
            auto fig = Figure::create();
            auto a = fig->add_subplot(1, 2, 1);
            auto h = fig->add_subplot(1, 2, 2);
            const std::vector<double> cells{1.0, 3.0, 2.0, 4.0};
            h->heatmap(cells, {1.0, 3.0}, {1.0, 3.0}, 2, 2);
            a->sharex(*h);
            auto& fi = detail::FigureAccess::impl(*fig);
            fi.host_frame();
            fi.edit_box.update(1, [](AxesEdit& e) {
                AxisScale s;
                s.kind = Scale::Log;
                e.xscale = s;
            });
            auto s2 = fi.host_frame();
            check(s2->axes[0].snap2d()->xscale.kind == Scale::Log && s2->axes[1].snap2d()->xscale.kind == Scale::Log,
                  "share edit: a log scale moves a group that holds a heatmap");
            fi.apply_edits_and_publish();
            check(a->xscale() == Scale::Log && h->xscale() == Scale::Log, "share edit: and the replay too");
            (void)s0;
        }

        // The journal on a share group: a member's copy of a panel scale edit is
        // rejected with its source (one ticks stamp per group), and the limits a
        // scale drops are journaled from what the patch saw, in batch order.
        void test_journal_stamps() {
            const auto log_x = [](AxesEdit& e) { AxisScale s; s.kind = Scale::Log; e.xscale = s; };
            const auto log_y = [](AxesEdit& e) { AxisScale s; s.kind = Scale::Log; e.yscale = s; };
            {
                // A panel Log on top, then top->set_xtick_format() before the replay:
                // top's entry is rejected, and so is bottom's copy.
                Column c;
                c.fi->host_frame();
                c.fi->edit_box.update(1, log_x);
                c.fi->host_frame();
                c.top->set_xtick_format("%.1f");
                c.fi->apply_edits_and_publish();
                check(c.top->xscale() == Scale::Linear && c.bottom->xscale() == Scale::Linear,
                      "share journal: a member's copy doesn't apply a scale its source rejects");
            }
            {
                // The same with set_xticks() on the other member.
                Column c;
                c.fi->host_frame();
                c.fi->edit_box.update(1, log_x);
                c.fi->host_frame();
                const std::vector<double> at{2.0, 4.0};
                c.bottom->set_xticks(at);
                c.fi->apply_edits_and_publish();
                check(c.top->xscale() == Scale::Linear && c.bottom->xscale() == Scale::Linear,
                      "share journal: another member's set_xticks() rejects the scale on all");
            }
            {
                // sharey, set_ytick_format() on the edited member.
                auto fig = Figure::create();
                auto l = fig->add_subplot(1, 2, 1);
                auto r = fig->add_subplot(1, 2, 2);
                l->line(kX1, kY2);
                r->line(kX2, kY2);
                r->sharey(*l);
                auto& fi = detail::FigureAccess::impl(*fig);
                fi.host_frame();
                fi.edit_box.update(2, log_y);
                fi.host_frame();
                r->set_ytick_format("%.2f");
                fi.apply_edits_and_publish();
                check(l->yscale() == Scale::Linear && r->yscale() == Scale::Linear,
                      "share journal: sharey's copy is rejected with its source");
            }
            {
                // twinx: the host's setter rejects the twin's copy.
                auto fig = Figure::create();
                auto host = fig->add_subplot(1, 1, 1);
                host->line(kX2, kY2);
                auto twin = host->twinx();
                auto& fi = detail::FigureAccess::impl(*fig);
                fi.host_frame();
                fi.edit_box.update(1, log_x);
                fi.host_frame();
                host->set_xtick_format("%.1f");
                fi.apply_edits_and_publish();
                check(host->xscale() == Scale::Linear && twin->xscale() == Scale::Linear,
                      "share journal: a twin's copy is rejected with its host's");
            }
            {
                // Log pushed over the drawn snapshot; the caller then sets a tick
                // format and publishes before the render patch, which patches that
                // newer snapshot. Bottom's copy keeps top's old stamp: rejected too.
                Column c;
                c.fi->host_frame();
                c.fi->edit_box.update(1, log_x);
                c.top->set_xtick_format("%.1f");
                c.fi->snapshot_box.store(std::make_shared<const FigureSnapshot>(c.fi->build_figure_snapshot()));
                c.fi->host_frame();
                c.fi->apply_edits_and_publish();
                check(c.top->xscale() == Scale::Linear && c.bottom->xscale() == Scale::Linear,
                      "share journal: a copy patched over a newer publish keeps its source's stamp");
            }
            {
                // A panel Log journaled, top->set_xscale(Linear), then bottom->cla():
                // the reset gives the group a new ticks stamp, not bottom alone a zero.
                Column c;
                c.fi->host_frame();
                c.fi->edit_box.update(1, log_x);
                c.fi->host_frame();
                c.top->set_xscale(Scale::Linear);
                c.bottom->cla();
                c.fi->apply_edits_and_publish();
                check(c.top->xscale() == Scale::Linear && c.bottom->xscale() == Scale::Linear,
                      "share journal: a member's cla() doesn't let its copy through");
            }
            {
                // Without a setter the copy still lands (control).
                Column c;
                c.fi->host_frame();
                c.fi->edit_box.update(1, log_x);
                c.fi->host_frame();
                c.fi->apply_edits_and_publish();
                check(c.top->xscale() == Scale::Log && c.bottom->xscale() == Scale::Log,
                      "share journal: an unopposed panel scale reaches every member");
            }
            {
                // A panel Log placed [1, 10] when drawn; set_xlim(-2, 2) before the
                // replay. Log is still accepted (a limit setter isn't a ticks one), so
                // the limits it can't place turn auto at the end of the replay.
                Column c;
                c.top->set_xlim(1.0, 10.0);
                c.fi->host_frame();
                c.fi->edit_box.update(1, log_x);
                c.fi->host_frame();
                c.top->set_xlim(-2.0, 2.0);
                c.fi->apply_edits_and_publish();
                const FigureSnapshot s = c.fi->build_figure_snapshot();
                check(c.top->xscale() == Scale::Log && s.find2d(1)->xlim_auto && s.find2d(2)->xlim_auto,
                      "share journal: limits the replayed scale can't place turn auto on the group");
            }
            {
                // Only an axis whose scale the replay wrote is checked: limits a Log
                // axis can't place, from the panel with a grid toggle, stay as the
                // patch left them.
                auto fig = Figure::create();
                auto a = fig->add_subplot(1, 1, 1);
                a->line(kX2, kY2);
                a->set_xscale(Scale::Log);
                a->set_xlim(1.0, 10.0);
                auto& fi = detail::FigureAccess::impl(*fig);
                fi.host_frame();
                fi.edit_box.update(1, [](AxesEdit& e) { e.xmin = -1.0; e.grid_enabled = true; });
                fi.host_frame();
                fi.apply_edits_and_publish();
                const FigureSnapshot fs = fi.build_figure_snapshot();
                const RenderSnapshot& s = *fs.find2d(1);
                check(!s.xlim_auto && s.xmin == -1.0 && s.grid_enabled,
                      "share journal: the replay's limit check leaves axes no scale was written to");
            }
            {
                // Setters and joins give the whole group one ticks stamp.
                auto fig = Figure::create();
                auto a = fig->add_subplot(1, 3, 1);
                auto b = fig->add_subplot(1, 3, 2);
                auto c = fig->add_subplot(1, 3, 3);
                a->set_xtick_format("%.1f");
                b->set_xtick_format("%.2f");
                b->sharex(*a);
                auto& fi = detail::FigureAccess::impl(*fig);
                const auto stamps = [&] {
                    const FigureSnapshot s = fi.build_figure_snapshot();
                    return std::tuple(s.find2d(1)->style_stamps.xticks, s.find2d(2)->style_stamps.xticks,
                                      s.find2d(3)->style_stamps.xticks);
                };
                auto [s1, s2, s3] = stamps();
                check(s1 == s2 && s1 > s3, "share journal: a join gives the group one ticks stamp");
                c->set_xtick_format("%.3f");
                c->sharex(*b);
                auto [t1, t2, t3] = stamps();
                check(t1 == t2 && t2 == t3 && t1 > s1, "share journal: and a later join a new one for all");
                a->set_xtick_format("%g");
                auto [u1, u2, u3] = stamps();
                check(u1 == u2 && u2 == u3 && u1 > t1, "share journal: a member's tick setter stamps the group");
            }
            {
                // One apply_edits() batch, top [1, 10] then Log on bottom, over manual
                // [-1, 1]: the patch sees [1, 10] when Log lands, which it places.
                Column c;
                c.top->set_xlim(-1.0, 1.0);
                c.fi->host_frame();
                FigureEdits batch;
                AxesEdit lim;
                lim.xmin = 1.0; lim.xmax = 10.0; lim.xlim_auto = false;
                AxesEdit sc;
                log_x(sc);
                batch.per_axes.push_back({1, lim});
                batch.per_axes.push_back({2, sc});
                c.fi->apply_edits(batch);
                const RenderSnapshot& b = *c.fi->snapshot_box.load()->find2d(2);
                check(!b.xlim_auto && b.xmin == 1.0 && b.xmax == 10.0, "share journal: the batch patch keeps [1, 10]");
                c.fi->apply_edits_and_publish();
                check(c.bottom->xscale() == Scale::Log && same(c.bottom->xlim(), Range{1.0, 10.0})
                          && same(c.top->xlim(), Range{1.0, 10.0}),
                      "share journal: and the replay agrees (resets from the batch's own order)");
            }
            {
                // Undo of a shared batch: top [-1, 1], then Log on bottom (which turns
                // them auto), over Linear [1, 10]. The inverse runs bottom's first, so
                // top's brings back the starting limits.
                Column c;
                c.top->set_xlim(1.0, 10.0);
                c.fi->host_frame();
                FigureEdits batch;
                AxesEdit lim;
                lim.xmin = -1.0; lim.xmax = 1.0; lim.xlim_auto = false;
                AxesEdit sc;
                log_x(sc);
                batch.per_axes.push_back({1, lim});
                batch.per_axes.push_back({2, sc});
                const FigureEdits undo = c.fi->apply_edits(batch);
                c.fi->apply_edits(undo);
                const auto snap = c.fi->snapshot_box.load();
                for (int k : {1, 2}) {
                    const RenderSnapshot& s = *snap->find2d(k);
                    check(s.xscale.linear() && !s.xlim_auto && s.xmin == 1.0 && s.xmax == 10.0,
                          "share journal: undo of a shared batch restores the starting scale and limits");
                }
            }
            {
                // The reverse: top [-1, 1] then Log on bottom, over manual [1, 10].
                Column c;
                c.top->set_xlim(1.0, 10.0);
                c.fi->host_frame();
                FigureEdits batch;
                AxesEdit lim;
                lim.xmin = -1.0; lim.xmax = 1.0; lim.xlim_auto = false;
                AxesEdit sc;
                log_x(sc);
                batch.per_axes.push_back({1, lim});
                batch.per_axes.push_back({2, sc});
                c.fi->apply_edits(batch);
                const RenderSnapshot& b = *c.fi->snapshot_box.load()->find2d(2);
                check(b.xlim_auto, "share journal: Log over the batch's [-1, 1] turns the patch auto");
                c.fi->apply_edits_and_publish();
                check(c.bottom->xscale() == Scale::Log && c.top->xscale() == Scale::Log
                          && c.fi->build_figure_snapshot().find2d(1)->xlim_auto
                          && c.fi->build_figure_snapshot().find2d(2)->xlim_auto,
                      "share journal: and the replay too");
            }
        }

        // Inner tick labels hide by themselves and give their room back.
        void test_inner_labels() {
            auto plain = Figure::create();
            plain->add_subplot(2, 1, 1)->line(kX1, kY1);
            plain->add_subplot(2, 1, 2)->line(kX2, kY2);
            const FigureLayout lp = compute_figure_layout(
                detail::FigureAccess::impl(*plain).build_figure_snapshot(), W, H);

            Column c;
            const FigureLayout l = c.layout();
            check(!l.cells[0].xlabels && l.cells[1].xlabels && l.cells[0].ylabels,
                  "labels: the upper member hides its x labels, the lower keeps them, y stays");
            check(l.cells[0].frame.h > lp.cells[0].frame.h, "labels: the hidden labels' band is given back");
            check(!l.cells[0].xticks.empty(), "labels: the ticks (marks) are still there");

            AxesStyle st;
            st.show_xtick_labels = true;
            c.top->set_axes_style(st);
            check(c.layout().cells[0].xlabels, "labels: show_xtick_labels = true keeps them");
            st.show_xtick_labels = false;
            c.top->set_axes_style(st);
            st.show_xtick_labels.reset();
            c.bottom->set_axes_style(st);
            const FigureLayout l2 = c.layout();
            check(!l2.cells[0].xlabels && l2.cells[1].xlabels, "labels: false hides them, unset follows the rule");

            // The SVG agrees: fewer labels than the unshared figure.
            const std::string shared = c.fig->render_svg().svg;
            const std::string unshared = plain->render_svg().svg;
            std::size_t ns = 0, nu = 0;
            for (std::size_t at = shared.find("<text"); at != std::string::npos; at = shared.find("<text", at + 1)) ++ns;
            for (std::size_t at = unshared.find("<text"); at != std::string::npos; at = unshared.find("<text", at + 1)) ++nu;
            check(ns < nu, "labels: the SVG draws no labels where they are hidden");

            // sharey across a row: the right member hides its y labels; a member to
            // the right of an axes with its y axis on the right hides that one's.
            auto fig = Figure::create();
            auto left = fig->add_subplot(1, 2, 1);
            auto right = fig->add_subplot(1, 2, 2);
            left->line(kX1, kY1);
            right->line(kX2, kY2);
            right->sharey(*left);
            const FigureLayout lr = compute_figure_layout(detail::FigureAccess::impl(*fig).build_figure_snapshot(), W, H);
            check(lr.cells[0].ylabels && !lr.cells[1].ylabels && lr.cells[1].xlabels,
                  "labels: sharey hides the right member's y labels only");
            AxesStyle hi;
            hi.yaxis_x = AxisPosition::High;
            left->set_axes_style(hi);
            right->set_axes_style(hi);
            const FigureLayout lh = compute_figure_layout(detail::FigureAccess::impl(*fig).build_figure_snapshot(), W, H);
            check(!lh.cells[0].ylabels && lh.cells[1].ylabels,
                  "labels: with y on the right it is the left member that hides them");
        }

        // Frames along a shared axis keep one extent: hiding the other axis in a
        // member gives no room back on those sides (it would misalign the ticks).
        void test_shared_extent() {
            auto fig = Figure::create();
            std::shared_ptr<Axes> col[3];
            for (int i = 0; i < 3; ++i) {
                col[i] = fig->add_subplot(3, 2, 1 + 2 * i);
                col[i]->line(kX1, kY1).set_ytitle("y");
                fig->add_subplot(3, 2, 2 + 2 * i)->line(kX2, kY2);
                if (i) col[i]->sharex(*col[0]);
            }
            auto& fi = detail::FigureAccess::impl(*fig);
            const FigureLayout before = compute_figure_layout(fi.build_figure_snapshot(), W, H);
            AxesStyle st;
            st.show_yticks = false;
            col[0]->set_axes_style(st);
            const FigureLayout after = compute_figure_layout(fi.build_figure_snapshot(), W, H);
            bool aligned = true;
            for (int i : {0, 2, 4})
                aligned = aligned && after.cells[i].frame.x == after.cells[0].frame.x
                          && after.cells[i].frame.w == after.cells[0].frame.w;
            check(aligned, "extent: hiding y in one sharex member keeps the column's frames on one x span");
            check(after.cells[0].frame.x == before.cells[0].frame.x
                      && after.cells[0].frame.w == before.cells[0].frame.w,
                  "extent: the member's frame does not widen");
            check(after.cells[1].frame.x == before.cells[1].frame.x
                      && after.cells[1].frame.w == before.cells[1].frame.w,
                  "extent: and the unshared column beside it does not move");

            // sharey across a row: hiding x in one member keeps one y span.
            auto f2 = Figure::create();
            auto l = f2->add_subplot(1, 2, 1);
            auto r = f2->add_subplot(1, 2, 2);
            l->line(kX1, kY1);
            r->line(kX2, kY2);
            r->sharey(*l);
            AxesStyle nx;
            nx.show_xticks = false;
            l->set_axes_style(nx);
            const FigureLayout lr = compute_figure_layout(detail::FigureAccess::impl(*f2).build_figure_snapshot(), W, H);
            check(lr.cells[0].frame.y == lr.cells[1].frame.y && lr.cells[0].frame.h == lr.cells[1].frame.h,
                  "extent: hiding x in one sharey member keeps the row's frames on one y span");
        }

        // Outside legends and colorbars: members along a shared axis on
        // the same grid lines reserve alike, so their frames keep one span.
        void test_shared_decorations() {
            const auto snap = [](const std::shared_ptr<Figure>& f) {
                return detail::FigureAccess::impl(*f).build_figure_snapshot();
            };
            const auto same_x = [](const PlotRect& a, const PlotRect& b) { return a.x == b.x && a.w == b.w; };
            const auto same_y = [](const PlotRect& a, const PlotRect& b) { return a.y == b.y && a.h == b.h; };

            // A column: a legend on the right of the top cell, a colorbar on the bottom one's.
            const auto column = [&](bool shared) {
                auto fig = Figure::create();
                auto top = fig->add_subplot(2, 1, 1);
                auto bottom = fig->add_subplot(2, 1, 2);
                top->line(kX1, kY1, {.name = "a long legend entry"}).legend();
                bottom->scatter_z(kX2, kY2, kY2, {.colorbar = true});
                if (shared) bottom->sharex(*top);
                return fig;
            };
            const auto plain = column(false), shared = column(true);
            const FigureLayout lp = compute_figure_layout(snap(plain), W, H);
            const FigureLayout ls = compute_figure_layout(snap(shared), W, H);
            check(!same_x(lp.cells[0].frame, lp.cells[1].frame),
                  "decorations: unshared, a legend and a colorbar give a column two frame widths");
            check(same_x(ls.cells[0].frame, ls.cells[1].frame),
                  "decorations: sharing x, the column's frames keep one x span");
            check(ls.cells[0].frame.w <= lp.cells[0].frame.w && ls.cells[0].frame.w <= lp.cells[1].frame.w,
                  "decorations: the narrower reservation wins (each takes the larger)");
            check(ls.cells[0].has_legend() && ls.cells[1].has_colorbar(),
                  "decorations: each keeps its own legend or colorbar");

            // The inverse agrees, for the member without the legend.
            const FigureSnapshot fs = snap(shared);
            const LayoutSize sz = figure_size_for_frame(fs, 2, 320.0f, 180.0f);
            const FigureLayout inv = compute_figure_layout(fs, int(std::lround(sz.width)), int(std::lround(sz.height)));
            check(near_px(inv.cells[1].frame.w, 320.0f, 1.0f) && near_px(inv.cells[1].frame.h, 180.0f, 1.0f),
                  "decorations: figure_size_for_frame() gives a shared member the frame asked for");

            // A row sharing y: a legend wrapped above the left cell keeps one y span.
            auto row = Figure::create();
            auto l = row->add_subplot(1, 2, 1);
            auto r = row->add_subplot(1, 2, 2);
            l->line(kX1, kY1, {.name = "one"}).line(kX2, kY2, {.name = "two"})
              .legend({.anchor = LegendAnchor::OutsideTL});
            r->line(kX2, kY2);
            r->sharey(*l);
            const FigureSnapshot rs = snap(row);
            const FigureLayout lr = compute_figure_layout(rs, W, H);
            check(same_y(lr.cells[0].frame, lr.cells[1].frame),
                  "decorations: sharing y, a legend above one member keeps the row on one y span");
            const LayoutSize rz = figure_size_for_frame(rs, 2, 300.0f, 200.0f);
            const FigureLayout rinv = compute_figure_layout(rs, int(std::lround(rz.width)), int(std::lround(rz.height)));
            check(near_px(rinv.cells[1].frame.w, 300.0f, 1.0f) && near_px(rinv.cells[1].frame.h, 200.0f, 1.0f),
                  "decorations: and the inverse gives the other member its frame");
        }
    } // namespace

    void test_share() {
        std::printf("\n[share groups: sharex / sharey]\n");
        test_detach();
        test_setters();
        test_merge_and_refusals();
        test_free_share_preflight();
        test_lifetime();
        test_edits();
        test_inner_labels();
        test_shared_extent();
        test_shared_decorations();
        test_journal_stamps();
    }
} // namespace lt
