// Read-back and set_*_data() on Axes, Plane2D and Axes3D, and the journals
// and stamps that let panel edits reach them.
// Part of sextant_layout_test; see layout_test.h.
#include "layout_test.h"
#include "figure_impl.h"
#include "read_back.h"
#include "tick_style.h"
#include <cmath>
#include <stdexcept>

namespace lt {
    using namespace sextant;

    namespace {
        bool near(double a, double b) { return std::fabs(a - b) < 1e-12; }

        bool range_is(Range r, double lo, double hi) { return near(r.lo, lo) && near(r.hi, hi); }

        // A journal's style lane replayed as Figure::Impl::apply_edits_and_publish()
        // does: scales keep set limits, then the axes they wrote drop what they can't place.
        template <typename Styles>
        void replay_styles(RenderSnapshot& s, const Styles& styles) {
            ScaledAxes scaled;
            for (const auto& [i, e] : styles) {
                AxesEdit undo;
                apply_axes_edit(s, e, &undo, ScaleLimits::Keep);
                const ScaledAxes w = ScaledAxes::written(undo);
                scaled.x |= w.x;
                scaled.y |= w.y;
            }
            drop_unplaceable_limits(s, scaled);
        }

        template <typename F>
        bool throws_out_of_range(F&& f) {
            try { f(); } catch (const std::out_of_range&) { return true; } catch (...) {}
            return false;
        }
    } // namespace

    void test_read_back_2d() {
        std::printf("\n[read-back: Axes and Plane2D]\n");

        auto fig = Figure::create();
        auto ax = fig->axes();
        check(ax->title().empty() && ax->line_count() == 0 && ax->heatmap_count() == 0,
              "2d: a fresh axes has no titles and no objects");

        ax->set_title("T").set_xtitle("x").set_ytitle("y");
        check(ax->title() == "T" && ax->xtitle() == "x" && ax->ytitle() == "y",
              "2d: titles read back as set");

        // Auto limits are the padded data range, as drawn.
        const std::vector<double> x{0.0, 10.0}, y{-1.0, 3.0};
        ax->line(x, y);
        check(range_is(ax->xlim(), -0.5, 10.5) && range_is(ax->ylim(), -1.2, 3.2),
              "2d: auto limits are the data range padded by 5%");
        ax->set_axes_style({.origin_x = 20.0});
        check(range_is(ax->xlim(), -1.0, 21.0),
              "2d: an origin pin widens the auto limits exactly as layout does");
        ax->set_axes_style({});
        ax->set_ylim(5.0, -5.0);
        check(range_is(ax->ylim(), 5.0, -5.0) && range_is(ax->xlim(), -0.5, 10.5),
              "2d: explicit limits come back as set, reversed included; the other axis stays auto");

        const std::vector<double> z{0.25, 0.75};
        ax->line(y);
        ax->scatter(x, y);
        ax->scatter_z(x, y, z);
        ax->bar(x, y);
        const std::vector<double> samples{0.0, 0.1, 0.9, 1.0, 1.0};
        hist(*ax, samples, 2);
        const std::vector<double> cells{0.1, 0.4, 0.2, 0.5, 0.3, 0.6};
        ax->heatmap(cells, {10.0, 40.0}, {0.0, 2.0}, 3, 2);

        check(ax->line_count() == 2 && ax->scatter_count() == 1 && ax->scatter_z_count() == 1
              && ax->bar_count() == 2 && ax->heatmap_count() == 1,
              "2d: counts per kind, hist() counted as a bar plot");
        const LineData l0 = ax->line_data(0), l1 = ax->line_data(1);
        check(l0.x == x && l0.y == y, "2d: line data reads back as passed");
        check(l1.x == std::vector<double>{0.0, 1.0} && l1.y == y,
              "2d: line(y) reads back with x = 0, 1, ...");
        const ScatterZData sz = ax->scatter_z_data(0);
        check(ax->scatter_data(0).y == y && sz.x == x && sz.z == z,
              "2d: scatter and scatter_z data read back");
        const BarData b0 = ax->bar_data(0), hb = ax->bar_data(1);
        check(b0.x == x && b0.height == y, "2d: bar data is centers and heights");
        check(hb.x.size() == 2 && hb.height == std::vector<double>{2.0, 3.0},
              "2d: hist() reads back as bin centers and counts");
        const HeatmapData h = ax->heatmap_data(0);
        bool rounded = h.data.size() == cells.size();
        for (std::size_t i = 0; rounded && i < cells.size(); ++i)
            rounded = h.data[i] == static_cast<double>(static_cast<float>(cells[i]));
        check(rounded && h.nx == 3 && h.ny == 2 && range_is(h.xrange, 10.0, 40.0)
              && range_is(h.yrange, 0.0, 2.0),
              "2d: heatmap data reads back with its shape and extent, rounded to float");

        check(throws_out_of_range([&] { (void)ax->line_data(2); })
              && throws_out_of_range([&] { (void)ax->heatmap_data(1); }),
              "2d: an index past the count throws out_of_range");

        ax->cla();
        check(ax->title().empty() && ax->line_count() == 0 && ax->bar_count() == 0
              && range_is(ax->ylim(), -0.05, 1.05),
              "2d: cla() clears what reads back; an empty axes auto-scales to 0..1, padded");

        // A plane reads back its own objects; the parent's limits cover them.
        auto fig3 = Figure::create();
        auto ax3 = fig3->add_subplot3d(1, 1, 1);
        auto pl = ax3->plane(PlaneOrientation::XY, 0.5);
        pl->line(x, y);
        pl->heatmap(cells, {0.0, 3.0}, {0.0, 2.0}, 3, 2);
        check(pl->line_count() == 1 && pl->heatmap_count() == 1 && pl->scatter_count() == 0
              && pl->line_data(0).x == x && pl->heatmap_data(0).nx == 3,
              "plane: its objects read back through the Plane2D");
        check(throws_out_of_range([&] { (void)pl->bar_data(0); }),
              "plane: an index past the count throws out_of_range");
        check(ax3->xlim().lo <= 0.0 && ax3->xlim().hi >= 10.0 && ax3->bar3d_count() == 0,
              "plane: the parent's auto limits cover the plane's data, and it has no 3D objects of its own");
    }

    void test_read_back_3d() {
        std::printf("\n[read-back: Axes3D]\n");

        auto fig = Figure::create();
        auto ax = fig->add_subplot3d(1, 1, 1);
        ax->set_title("T").set_xtitle("x").set_ytitle("y").set_ztitle("z");
        check(ax->title() == "T" && ax->xtitle() == "x" && ax->ytitle() == "y" && ax->ztitle() == "z",
              "3d: titles read back as set");
        check(range_is(ax->xlim(), 0.0, 1.0) && range_is(ax->zlim(), 0.0, 1.0),
              "3d: an empty axes reads back its declared 0..1");

        const std::vector<double> u{0.0, 1.0}, v{0.0, 1.0, 2.0};
        const std::vector<double> hs{0.0, 1.0, 2.0, 3.0, 4.0, 5.0};
        ax->surface(PlaneOrientation::XY, u, v, hs);
        check(range_is(ax->zlim(), -0.25, 5.25) && range_is(ax->xlim(), -0.05, 1.05),
              "3d: auto limits are the padded data range per axis");
        ax->set_zlim(-1.0, 1.0);
        check(range_is(ax->zlim(), -1.0, 1.0), "3d: explicit limits come back as set");

        const std::vector<double> bottoms(6, -1.0);
        ax->bar3d(PlaneOrientation::YZ, u, v, hs);
        ax->bar3d(PlaneOrientation::XY, u, v, hs, bottoms);
        const std::vector<double> px{0.0, 1.0, 0.0}, py{0.0, 0.0, 1.0}, pz{1.0, 2.0, 3.0};
        const std::vector<double> colors{0.1, 0.5, 0.9};
        const std::vector<std::uint32_t> tri{0, 1, 2};
        ax->scatter3d(px, py, pz);
        ax->scatter3d(px, py, pz, colors);
        ax->line3d(px, py, pz);
        ax->surface_tri(px, py, pz, tri);

        check(ax->surface_count() == 1 && ax->bar3d_count() == 2 && ax->scatter3d_count() == 2
              && ax->line3d_count() == 1 && ax->surface_tri_count() == 1,
              "3d: counts per kind");
        const SurfaceData s = ax->surface_data(0);
        check(s.orient == PlaneOrientation::XY && s.u == u && s.v == v && s.heights == hs,
              "3d: surface data reads back with its orientation");
        const Bar3DData b0 = ax->bar3d_data(0), b1 = ax->bar3d_data(1);
        check(b0.orient == PlaneOrientation::YZ && b0.heights == hs && b0.bottoms.empty()
              && b1.bottoms == bottoms,
              "3d: bar3d data reads back, bottoms only when given");
        check(ax->scatter3d_data(0).colors.empty() && ax->scatter3d_data(1).colors == colors
              && ax->scatter3d_data(1).z == pz,
              "3d: scatter3d data reads back, colors only when colormapped");
        const SurfaceTriData m = ax->surface_tri_data(0);
        check(ax->line3d_data(0).x == px && m.tri == tri && m.z == pz && m.colors.empty(),
              "3d: line3d and surface_tri data read back");
        check(throws_out_of_range([&] { (void)ax->line3d_data(1); })
              && throws_out_of_range([&] { (void)ax->surface_data(1); }),
              "3d: an index past the count throws out_of_range");
    }

    void test_title_journal() {
        std::printf("\n[read-back: the title journal]\n");

        FigureEditBox box;
        box.update(1, [](AxesEdit& e) { e.title = "a"; e.title_seen.title = 5; });
        box.load_and_clear_journaled();
        box.update(1, [](AxesEdit& e) {
            e.title = "ab"; e.title_seen.title = 5;
            e.xtitle = "x"; e.title_seen.xtitle = 6;
        });
        box.load_and_clear_journaled();
        box.update3d(2, [](AxesEdit3D& e) { e.ztitle = "z"; e.title_seen.ztitle = 7; });
        box.load_and_clear_journaled();
        auto j = box.take_journal();
        bool ok = j && j->per_axes.empty() && j->titles.size() == 2;
        if (ok) {
            const TitleEdits& t1 = j->titles[0].second;
            const TitleEdits& t2 = j->titles[1].second;
            ok = j->titles[0].first == 1 && t1.title == "ab" && t1.xtitle == "x" && !t1.ytitle
                 && t1.title_seen.title == 5 && t1.title_seen.xtitle == 6
                 && j->titles[1].first == 2 && t2.ztitle == "z" && t2.title_seen.ztitle == 7;
        }
        check(ok, "journal: titles from both lanes are journaled per slot, latest text with its own stamp");
        check(!box.take_journal().has_value(), "journal: taking it is destructive");

        box.update(1, [](AxesEdit& e) { e.grid_enabled = true; });
        box.load_and_clear_journaled();
        {
            auto sj = box.take_journal();
            check(sj && sj->titles.empty() && sj->styles.size() == 1 && sj->styles[0].second.grid_enabled,
                  "journal: a style edit goes to the style lane, not the title lane");
        }

        // The stamp rule, on the snapshot types (Axes::Impl shares the members).
        RenderSnapshot s;
        s.title = "caller";
        s.title_stamps.title = 10;
        TitleEdits typed;
        typed.title = "typed";
        typed.title_seen.title = 10;
        apply_title_edits(s, typed);
        check(s.title == "typed", "stamps: an edit typed over the current title applies");
        s.title = "newer";
        s.title_stamps.title = 11;
        apply_title_edits(s, typed);
        check(s.title == "newer", "stamps: a set_title() made since the edit was typed wins");
        s.title_stamps = {};
        apply_title_edits(s, typed);
        check(s.title == "typed", "stamps: after cla() the typed title applies again");

        s.xtitle = "keep";
        s.title_stamps.xtitle = 12;
        typed.xtitle = "typed x";
        typed.title_seen.xtitle = 10;
        s.title_stamps.title = 3;
        apply_title_edits(s, typed);
        check(s.xtitle == "keep" && s.title == "typed", "stamps: each title is judged by its own stamp");

        RenderSnapshot3D s3;
        s3.ztitle = "caller";
        s3.title_stamps.ztitle = 20;
        AxesEdit3D e3;
        e3.ztitle = "z typed";
        e3.title_seen.ztitle = 19;
        apply_axes3d_edit(s3, e3);
        check(s3.ztitle == "caller", "stamps: the 3D ztitle follows the same rule");
        e3.title_seen = TitleStamps::any();
        apply_axes3d_edit(s3, e3);
        check(s3.ztitle == "z typed", "stamps: an edit built without a snapshot applies over anything");
    }

    // A navigated 3D camera survives refresh(): journaled (latest only), stamped
    // against the camera setters, and the panel follows a camera the program set.
    void test_camera_journal() {
        std::printf("\n[read-back: the camera journal]\n");

        FigureEditBox box;
        Camera3D a, b;
        a.azimuth = 10.0;
        b.azimuth = 20.0;
        box.update3d(3, [&](AxesEdit3D& e) { e.camera = a; e.camera_seen = 4; });
        box.load_and_clear_journaled();
        box.update3d(3, [&](AxesEdit3D& e) { e.camera = b; e.camera_seen = 5; });
        box.load_and_clear_journaled();
        auto j = box.take_journal();
        check(j && j->cameras.size() == 1 && j->cameras[0].first == 3
              && j->cameras[0].second.camera.azimuth == 20.0 && j->cameras[0].second.seen == 5
              && j->per_axes.empty() && j->titles.empty(),
              "journal: a navigated camera is journaled, latest value only, with its stamp");
        check(!box.take_journal().has_value(), "journal: taking it is destructive");

        // The stamp rule, on the snapshot (Axes3D::Impl shares the members).
        RenderSnapshot3D s;
        s.camera.azimuth = -60.0;
        s.camera_stamp = 7;
        AxesEdit3D e;
        e.camera = b;
        e.camera_seen = 7;
        apply_axes3d_edit(s, e);
        check(s.camera.azimuth == 20.0, "stamps: a drag from the current camera applies");
        s.camera.azimuth = 45.0;
        s.camera_stamp = 8;
        apply_axes3d_edit(s, e);
        check(s.camera.azimuth == 45.0, "stamps: a camera set since the drag began wins");
        s.camera_stamp = 0;
        apply_axes3d_edit(s, e);
        check(s.camera.azimuth == 20.0, "stamps: after cla() the navigated camera applies again");

        // The panel's navigation copy: kept across a refresh that left the camera
        // alone, re-seeded when the program set it.
        FigureSnapshot fs;
        RenderSnapshot3D r;
        r.camera.azimuth = 30.0;
        r.camera_stamp = 9;
        fs.axes.push_back({{1, 1, 1}, r});
        FigureWindowState st;
        pulled_slot_view(fs, st);
        check(st.slot_view.camera_local.azimuth == 30.0, "panel: navigation starts from the snapshot's camera");
        st.slot_view.camera_local.azimuth = 55.0;   // dragged, not yet folded in
        pulled_slot_view(fs, st);
        check(st.slot_view.camera_local.azimuth == 55.0,
              "panel: a snapshot with the same camera stamp keeps the dragged camera");
        fs.axes[0].snap3d()->camera.azimuth = 90.0;
        fs.axes[0].snap3d()->camera_stamp = 10;
        pulled_slot_view(fs, st);
        check(st.slot_view.camera_local.azimuth == 90.0,
              "panel: a camera the program set is followed, so the next drag starts from it");
    }

    namespace {
        template <typename F>
        bool throws_invalid(F&& f) {
            try { f(); } catch (const std::invalid_argument&) { return true; } catch (...) {}
            return false;
        }
    } // namespace

    // set_*_data() on Axes and Plane2D: a round trip with the read-back structs,
    // validated as plotting, nothing changed when it throws.
    void test_set_data_2d() {
        std::printf("\n[set_data: Axes and Plane2D]\n");

        auto fig = Figure::create();
        auto ax = fig->axes();
        const std::vector<double> x{0.0, 1.0, 2.0}, y{1.0, 2.0, 3.0};
        ax->set_title("kept").line(x, y).set_xlim(-1.0, 5.0);

        LineData d = ax->line_data(0);
        d.y[1] = 20.0;
        ax->set_line_data(0, d);
        check(ax->line_data(0).y == std::vector<double>{1.0, 20.0, 3.0} && ax->title() == "kept"
              && range_is(ax->xlim(), -1.0, 5.0),
              "2d: set_line_data replaces the data and leaves titles and limits alone");
        ax->set_line_data(0, {{0.0, 1.0}, {5.0, 6.0}});
        check(ax->line_data(0).x.size() == 2 && ax->line_count() == 1,
              "2d: the point count may change; the object is replaced in place");
        check(throws_invalid([&] { ax->set_line_data(0, {{0.0, 1.0}, {5.0}}); })
              && ax->line_data(0).y == std::vector<double>{5.0, 6.0},
              "2d: mismatched lengths throw invalid_argument and change nothing");
        check(throws_out_of_range([&] { ax->set_line_data(1, d); })
              && throws_out_of_range([&] { ax->set_heatmap_data(0, {}); }),
              "2d: an index past the count throws out_of_range");

        // The span overload: a slice of a caller's buffer, as a matrix column.
        const double buf[] = {0.0, 1.0, 2.0, 30.0, 40.0, 50.0};
        const std::span<const double> all(buf);
        ax->set_line_data(0, all.first(3), all.last(3));
        check(ax->line_data(0).x == x && ax->line_data(0).y == std::vector<double>{30.0, 40.0, 50.0},
              "2d: set_line_data from spans copies the slices in");
        check(throws_invalid([&] { ax->set_line_data(0, all.first(2), all.last(3)); })
              && ax->line_data(0).y == std::vector<double>{30.0, 40.0, 50.0}
              && throws_out_of_range([&] { ax->set_line_data(1, all.first(3), all.last(3)); }),
              "2d: the span overload validates as the LineData one");

        ax->scatter(x, y).scatter_z(x, y, y).bar(x, y);
        ax->set_scatter_data(0, {{4.0}, {5.0}});
        ax->set_scatter_z_data(0, {{4.0}, {5.0}, {6.0}});
        ax->set_bar_data(0, {{10.0, 20.0}, {1.0, 2.0}});
        check(ax->scatter_data(0).x == std::vector<double>{4.0}
              && ax->scatter_z_data(0).z == std::vector<double>{6.0}
              && ax->bar_data(0).x == std::vector<double>{10.0, 20.0},
              "2d: scatter, scatter_z and bar data are replaced");
        check(throws_invalid([&] { ax->set_scatter_z_data(0, {{1.0}, {1.0}, {}}); })
              && throws_invalid([&] { ax->set_bar_data(0, {{1.0}, {}}); }),
              "2d: each kind validates its lengths");

        // Span overloads of the other kinds, from slices of one buffer.
        ax->set_scatter_data(0, all.first(3), all.last(3));
        ax->set_scatter_z_data(0, all.first(3), all.first(3), all.last(3));
        ax->set_bar_data(0, all.first(2), all.last(2));
        check(ax->scatter_data(0).y == std::vector<double>{30.0, 40.0, 50.0}
              && ax->scatter_z_data(0).z == std::vector<double>{30.0, 40.0, 50.0}
              && ax->bar_data(0).x == std::vector<double>{0.0, 1.0}
              && ax->bar_data(0).height == std::vector<double>{40.0, 50.0},
              "2d: scatter, scatter_z and bar data from spans");
        check(throws_invalid([&] { ax->set_scatter_data(0, all.first(2), all.last(3)); })
              && throws_invalid([&] { ax->set_scatter_z_data(0, all.first(3), all.first(3), all.last(2)); })
              && throws_invalid([&] { ax->set_bar_data(0, all.first(1), all.last(2)); })
              && ax->bar_data(0).x == std::vector<double>{0.0, 1.0},
              "2d: the span overloads validate their lengths and change nothing");

        const std::vector<double> cells{1.0, 2.0, 3.0, 4.0};
        imshow(*ax, cells, 2, 2);
        HeatmapData h = ax->heatmap_data(0);
        check(h.nx == 2 && h.ny == 2 && h.data == std::vector<double>{1.0, 3.0, 2.0, 4.0},
              "2d: imshow takes image rows and reads back x slowest");
        h.data = {1.0, 4.0, 2.0, 5.0, 3.0, 6.0};
        h.nx = 3;
        h.xrange = {0.0, 3.0};
        ax->set_heatmap_data(0, h);
        check(ax->heatmap_data(0).nx == 3 && ax->heatmap_data(0).data == h.data,
              "2d: a heatmap may change shape");
        h.ny = 3;
        check(throws_invalid([&] { ax->set_heatmap_data(0, h); })
              && ax->heatmap_data(0).ny == 2,
              "2d: heatmap data too small for nx x ny throws and changes nothing");
        h.ny = 2;
        h.yrange = {1.0, 1.0};
        check(throws_invalid([&] { ax->set_heatmap_data(0, h); }),
              "2d: a degenerate heatmap range throws, as heatmap() does");
        const double grid[] = {0.0, 2.0, 40.0, 1.0, 30.0, 50.0};
        ax->set_heatmap_data(0, grid, {0.0, 2.0}, {0.0, 3.0}, 2, 3);
        check(ax->heatmap_data(0).ny == 3 && ax->heatmap_data(0).data[4] == 30.0
              && ax->heatmap_data(0).yrange.hi == 3.0,
              "2d: heatmap data from a span, in heatmap()'s argument order");
        check(throws_invalid([&] { ax->set_heatmap_data(0, grid, {0.0, 2.0}, {0.0, 3.0}, 2, 4); })
              && ax->heatmap_data(0).ny == 3,
              "2d: a span too small for nx x ny throws and changes nothing");

        auto fig3 = Figure::create();
        auto plane = fig3->add_subplot3d(1, 1, 1)->plane(PlaneOrientation::XY, 0.0);
        plane->line(x, y);
        plane->set_line_data(0, {{7.0, 8.0}, {9.0, 10.0}});
        check(plane->line_data(0).x == std::vector<double>{7.0, 8.0},
              "plane: set_line_data replaces a plane's line");
        plane->set_line_data(0, all.first(3), all.last(3));
        check(plane->line_data(0).y == std::vector<double>{30.0, 40.0, 50.0},
              "plane: set_line_data from spans");
        check(throws_out_of_range([&] { plane->set_bar_data(0, {}); }),
              "plane: an index past the count throws out_of_range");
        plane->scatter(x, y).scatter_z(x, y, y).bar(x, y);
        imshow(*plane, cells, 2, 2);
        const double plane_grid[] = {0.0, 30.0, 1.0, 40.0, 2.0, 50.0};
        plane->set_scatter_data(0, all.first(3), all.last(3))
                .set_scatter_z_data(0, all.first(3), all.first(3), all.last(3))
                .set_bar_data(0, all.first(3), all.last(3))
                .set_heatmap_data(0, plane_grid, {0.0, 3.0}, {0.0, 2.0}, 3, 2);
        check(plane->scatter_data(0).y[0] == 30.0 && plane->scatter_z_data(0).z[2] == 50.0
              && plane->bar_data(0).height[1] == 40.0 && plane->heatmap_data(0).nx == 3,
              "plane: every set_*_data span overload");
    }

    void test_set_data_3d() {
        std::printf("\n[set_data: Axes3D]\n");

        auto fig = Figure::create();
        auto ax = fig->add_subplot3d(1, 1, 1);
        const std::vector<double> u{0.0, 1.0}, v{0.0, 1.0, 2.0};
        const std::vector<double> hs{0.0, 1.0, 2.0, 3.0, 4.0, 5.0};
        const std::vector<double> px{0.0, 1.0, 0.0}, py{0.0, 0.0, 1.0}, pz{1.0, 2.0, 3.0};
        const std::vector<std::uint32_t> tri{0, 1, 2};
        ax->bar3d(PlaneOrientation::XY, u, v, hs).surface(PlaneOrientation::XY, u, v, hs);
        ax->surface_tri(px, py, pz, tri).scatter3d(px, py, pz).line3d(px, py, pz);

        Bar3DData b = ax->bar3d_data(0);
        b.heights[0] = 9.0;
        b.orient = PlaneOrientation::YZ;
        ax->set_bar3d_data(0, b);
        check(ax->bar3d_data(0).heights[0] == 9.0 && ax->bar3d_data(0).orient == PlaneOrientation::YZ,
              "3d: bar3d data and orientation are replaced");
        b.bottoms = {1.0};
        check(throws_invalid([&] { ax->set_bar3d_data(0, b); })
              && ax->bar3d_data(0).bottoms.empty(),
              "3d: bar3d bottoms of the wrong length throw and change nothing");

        SurfaceData s = ax->surface_data(0);
        s.u = {0.0};
        s.heights = {0.0, 1.0, 2.0};
        check(throws_invalid([&] { ax->set_surface_data(0, s); }),
              "3d: a surface below 2 x 2 samples throws, as surface() does");
        s = ax->surface_data(0);
        s.heights.back() = -1.0;
        ax->set_surface_data(0, s);
        check(ax->surface_data(0).heights.back() == -1.0, "3d: surface heights are replaced");

        SurfaceTriData m = ax->surface_tri_data(0);
        m.z = {5.0, 5.0, 5.0};
        m.colors = {0.0, 0.5, 1.0};
        ax->set_surface_tri_data(0, m);
        check(ax->surface_tri_data(0).colors.size() == 3 && ax->surface_tri_data(0).tri == tri,
              "3d: surface_tri data is replaced, a flat mesh may become colormapped");
        m.tri = {0, 1, 3};
        check(throws_invalid([&] { ax->set_surface_tri_data(0, m); }),
              "3d: a tri index past the vertex count throws");

        ax->set_scatter3d_data(0, {{1.0}, {2.0}, {3.0}, {}});
        check(ax->scatter3d_data(0).x.size() == 1, "3d: scatter3d data is replaced");
        check(throws_invalid([&] { ax->set_scatter3d_data(0, {{}, {}, {}, {}}); }),
              "3d: an empty scatter3d throws, as scatter3d() does");
        check(throws_invalid([&] { ax->set_line3d_data(0, {{1.0}, {2.0}, {3.0}, {}}); })
              && ax->line3d_data(0).x == px,
              "3d: a one-point path throws, as line3d() does, and changes nothing");
        const double nan = std::nan("");
        check(throws_invalid([&] { ax->set_line3d_data(0, {{0.0, nan}, {0.0, 1.0}, {0.0, 1.0}, {}}); }),
              "3d: non-finite values throw");
        check(throws_out_of_range([&] { ax->set_surface_data(1, s); }),
              "3d: an index past the count throws out_of_range");

        // Span overloads, from slices of one buffer.
        const double buf[] = {0.0, 1.0, 0.0, 0.0, 0.0, 1.0, 7.0, 8.0, 9.0};
        const std::span<const double> all(buf);
        const auto sx = all.first(3), sy = all.subspan(3, 3), sz = all.last(3);
        ax->set_bar3d_data(0, PlaneOrientation::ZX, u, v, all.last(6));
        check(ax->bar3d_data(0).heights[0] == 0.0 && ax->bar3d_data(0).heights[5] == 9.0
              && ax->bar3d_data(0).orient == PlaneOrientation::ZX && ax->bar3d_data(0).bottoms.empty(),
              "3d: bar3d data from spans; no bottoms means none");
        ax->set_bar3d_data(0, PlaneOrientation::XY, u, v, hs, all.first(6));
        check(ax->bar3d_data(0).bottoms.size() == 6, "3d: bar3d bottoms from a span");
        ax->set_surface_data(0, PlaneOrientation::YZ, u, v, all.last(6));
        check(ax->surface_data(0).heights[5] == 9.0 && ax->surface_data(0).orient == PlaneOrientation::YZ,
              "3d: surface data from spans");
        check(throws_invalid([&] { ax->set_surface_data(0, PlaneOrientation::XY, u, v, all.last(5)); })
              && ax->surface_data(0).heights[5] == 9.0,
              "3d: a surface span of the wrong size throws and changes nothing");

        ax->set_surface_tri_data(0, sx, sy, sz, tri, all.last(3));
        check(ax->surface_tri_data(0).z == std::vector<double>{7.0, 8.0, 9.0},
              "3d: surface_tri data from spans");
        check(ax->surface_tri_data(0).colors.size() == 3, "3d: surface_tri colors from a span");
        ax->set_surface_tri_data(0, sx, sy, sz, tri);
        check(ax->surface_tri_data(0).colors.empty(),
              "3d: surface_tri from spans without colors is flat, as surface_tri() plots it");
        const std::uint32_t bad_tri[] = {0, 1, 3};
        check(throws_invalid([&] { ax->set_surface_tri_data(0, sx, sy, sz, bad_tri); }),
              "3d: a span tri index past the vertex count throws");

        // With orient instead of tri: heights alone keep the triangles, moved
        // vertices or a new count are triangulated again in that plane.
        const std::uint32_t odd_tri[] = {0, 2, 1};
        ax->set_surface_tri_data(0, sx, sy, sz, odd_tri);
        const std::vector<double> qz{1.0, 2.0, 3.0};
        ax->set_surface_tri_data(0, sx, sy, qz, PlaneOrientation::XY);
        check(ax->surface_tri_data(0).tri == std::vector<std::uint32_t>{0, 2, 1} && ax->surface_tri_data(0).z == qz,
              "3d: surface_tri with orient keeps the triangles when only heights change");
        const std::vector<double> qx{0.0, 1.0, 0.0, 1.0}, qy{0.0, 0.0, 1.0, 1.0}, q4{1.0, 2.0, 3.0, 4.0};
        ax->set_surface_tri_data(0, qx, qy, q4, PlaneOrientation::XY, q4);
        check(ax->surface_tri_data(0).x.size() == 4 && ax->surface_tri_data(0).tri.size() == 6
              && ax->surface_tri_data(0).colors == q4,
              "3d: a new vertex count is triangulated again, colors taken");
        ax->set_surface_tri_data(0, qx, qy, q4, PlaneOrientation::ZX);
        check(ax->surface_tri_data(0).tri.size() == 6 && ax->surface_tri_data(0).colors.empty(),
              "3d: the plane named decides which coordinates must stay; colors dropped without them");
        const std::vector<double> line4{0.0, 1.0, 2.0, 3.0};
        check(throws_invalid([&] { ax->set_surface_tri_data(0, line4, line4, q4, PlaneOrientation::XY); })
              && ax->surface_tri_data(0).x == qx,
              "3d: vertices collinear in the plane throw and change nothing");
        ax->set_surface_tri_data(0, sx, sy, sz, tri);

        ax->set_scatter3d_data(0, sx, sy, sz, all.first(3));
        check(ax->scatter3d_data(0).z == std::vector<double>{7.0, 8.0, 9.0}
              && ax->scatter3d_data(0).colors.size() == 3,
              "3d: scatter3d data and colors from spans");
        ax->set_scatter3d_data(0, sx, sy, sz);
        check(ax->scatter3d_data(0).colors.empty(), "3d: scatter3d from spans without colors is flat");
        ax->set_line3d_data(0, sx, sy, sz, all.last(3));
        check(ax->line3d_data(0).x == std::vector<double>{0.0, 1.0, 0.0}
              && ax->line3d_data(0).colors.size() == 3,
              "3d: line3d data and colors from spans");
        check(throws_invalid([&] { ax->set_line3d_data(0, sx, sy, all.last(2)); })
              && ax->line3d_data(0).colors.size() == 3,
              "3d: line3d spans of mismatched length throw and change nothing");
        ax->set_line3d_data(0, sx, sy, sz);
        check(ax->line3d_data(0).colors.empty(), "3d: line3d from spans without colors is flat");
    }

    // What set_*_data() keeps: error bars and hint_labels while the count is
    // unchanged; a fresh data_stamp always.
    void test_set_data_keep_aligned() {
        std::printf("\n[set_data: aligned arrays and stamps]\n");

        LinePlot p;
        p.x = std::vector<double>{0.0, 1.0};
        p.err.y_cap_lo = std::vector<double>{0.1, 0.2};
        p.opts.hint_labels = {"a", "b"};
        p.data_stamp = 3;
        read_back::keep_aligned(p, true);
        check(p.err.y_cap_lo.size() == 2 && p.opts.hint_labels.size() == 2 && p.data_stamp > 3,
              "keep: the same count keeps error bars and labels, and takes a new stamp");
        const unsigned long long first = p.data_stamp;
        read_back::keep_aligned(p, false);
        check(p.err.y_cap_lo.empty() && p.opts.hint_labels.empty() && p.data_stamp > first,
              "keep: a new count drops them");

        Bar3DPlot b;
        b.opts.hint_labels = {"a"};
        read_back::keep_aligned(b, false);
        check(b.opts.hint_labels.empty(), "keep: kinds without error bars drop just the labels");
    }

    // Error bars read back and set on their own, or with new points.
    void test_set_errorbar() {
        std::printf("\n[set_data: error bars]\n");
        const std::vector<double> x{0.0, 1.0, 2.0}, y{1.0, 2.0, 3.0}, e{0.1, 0.2, 0.3};

        auto fig = Figure::create();
        auto ax = fig->add_subplot(1, 1, 1);
        ax->line(x, y).scatter(x, y, ErrorBar{.y_cap_lo = e}).scatter_z(x, y, y).bar(x, y);
        check(!ax->line_errorbar(0).any() && ax->scatter_errorbar(0).y_cap_lo == e
              && ax->scatter_errorbar(0).y_cap_hi.empty(),
              "err: read back as given at the plotting call, empty where none");

        ax->set_line_errorbar(0, ErrorBar{.x_box_lo = e, .y_cap_hi = e});
        const ErrorBarData le = ax->line_errorbar(0);
        check(le.x_box_lo == e && le.y_cap_hi == e && le.y_cap_lo.empty() && ax->line_data(0).y == y
              && ax->line_count() == 1,
              "err: set_line_errorbar adds error bars, the points kept");
        {
            LinePlot p;
            p.x = std::vector<double>{0.0, 1.0};
            p.data_stamp = 3;
            read_back::set_errorbar(p, ErrorBar{.y_cap_lo = std::span(e).first(2)}, 2, "t");
            check(p.err.y_cap_lo.size() == 2 && p.data_stamp > 3, "err: setting them takes a new data_stamp");
        }
        ax->set_line_errorbar(0, ErrorBar{});
        check(!ax->line_errorbar(0).any(), "err: an empty ErrorBar removes them");

        check(throws_invalid([&] { ax->set_scatter_errorbar(0, ErrorBar{.y_cap_lo = std::span(e).first(2)}); })
              && ax->scatter_errorbar(0).y_cap_lo == e,
              "err: a span of the wrong length throws and changes nothing");
        check(throws_out_of_range([&] { ax->set_bar_errorbar(1, ErrorBar{}); })
              && throws_out_of_range([&] { (void)ax->scatter_z_errorbar(1); }),
              "err: an index past the count throws out_of_range");

        ax->set_scatter_z_errorbar(0, ErrorBar{.y_cap_lo = e}).set_bar_errorbar(0, ErrorBar{.y_box_hi = e});
        check(ax->scatter_z_errorbar(0).y_cap_lo == e && ax->bar_errorbar(0).y_box_hi == e,
              "err: scatter_z and bar take error bars on their own");

        // A round trip: what the getter returns passes back as an ErrorBar.
        const ErrorBarData kept = ax->scatter_errorbar(0);
        ax->set_scatter_errorbar(0, kept);
        check(ax->scatter_errorbar(0).y_cap_lo == e, "err: ErrorBarData converts back to ErrorBar");

        // New points with new error bars: the way to change the count and keep them.
        const std::vector<double> x4{0.0, 1.0, 2.0, 3.0}, y4{4.0, 3.0, 2.0, 1.0}, e4{1.0, 1.0, 1.0, 1.0};
        ax->set_scatter_data(0, {x4, y4}, ErrorBar{.y_cap_lo = e4});
        check(ax->scatter_data(0).x.size() == 4 && ax->scatter_errorbar(0).y_cap_lo == e4,
              "err: set_scatter_data with err changes the count and keeps the new error bars");
        ax->set_scatter_data(0, ScatterData{x, y});
        check(!ax->scatter_errorbar(0).any(), "err: without err a new count still drops them");
        check(throws_invalid([&] { ax->set_bar_data(0, {x4, y4}, ErrorBar{.y_cap_lo = e}); })
              && ax->bar_data(0).x == x && ax->bar_errorbar(0).y_box_hi == e,
              "err: err checked against the new count; on failure nothing changes");
        ax->set_line_data(0, {x4, y4}, ErrorBar{.x_cap_lo = e4});
        ax->set_scatter_z_data(0, {x4, y4, y4}, ErrorBar{});
        ax->set_bar_data(0, {x4, y4}, ErrorBar{.y_box_hi = e4});
        check(ax->line_errorbar(0).x_cap_lo == e4 && !ax->scatter_z_errorbar(0).any()
              && ax->bar_errorbar(0).y_box_hi == e4,
              "err: line, scatter_z and bar take points with error bars");

        // A plane's 2D objects.
        auto fig3 = Figure::create();
        auto ax3 = fig3->add_subplot3d(1, 1, 1);
        auto plane = ax3->plane(PlaneOrientation::XY, 0.0);
        plane->line(x, y).scatter(x, y).scatter_z(x, y, y).bar(x, y);
        plane->set_line_errorbar(0, ErrorBar{.y_cap_lo = e})
             .set_scatter_errorbar(0, ErrorBar{.y_cap_lo = e})
             .set_scatter_z_errorbar(0, ErrorBar{.y_cap_lo = e})
             .set_bar_errorbar(0, ErrorBar{.y_cap_lo = e});
        check(plane->line_errorbar(0).y_cap_lo == e && plane->scatter_errorbar(0).y_cap_lo == e
              && plane->scatter_z_errorbar(0).y_cap_lo == e && plane->bar_errorbar(0).y_cap_lo == e,
              "plane: the four kinds take and read back error bars");
        plane->set_line_data(0, {x4, y4}, ErrorBar{.y_cap_lo = e4})
             .set_scatter_data(0, {x4, y4}, ErrorBar{})
             .set_scatter_z_data(0, {x4, y4, y4}, ErrorBar{.y_cap_lo = e4})
             .set_bar_data(0, {x4, y4}, ErrorBar{.y_cap_lo = e4});
        check(plane->line_errorbar(0).y_cap_lo == e4 && !plane->scatter_errorbar(0).any()
              && plane->scatter_z_errorbar(0).y_cap_lo == e4 && plane->bar_errorbar(0).y_cap_lo == e4,
              "plane: points with error bars");
        check(throws_invalid([&] { plane->set_line_errorbar(0, ErrorBar{.y_cap_lo = e}); }),
              "plane: checked against the current count");

        // scatter3d and line3d.
        ax3->scatter3d(x, y, y).line3d(x, y, y);
        ax3->set_scatter3d_errorbar(0, ErrorBar3D{.z_cap_lo = e}).set_line3d_errorbar(0, ErrorBar3D{.x_box_hi = e});
        check(ax3->scatter3d_errorbar(0).z_cap_lo == e && ax3->line3d_errorbar(0).x_box_hi == e
              && ax3->scatter3d_errorbar(0).x_cap_lo.empty(),
              "3d: scatter3d and line3d take and read back error bars");
        const ErrorBar3DData kept3 = ax3->scatter3d_errorbar(0);
        ax3->set_scatter3d_errorbar(0, kept3);
        check(ax3->scatter3d_errorbar(0).z_cap_lo == e, "3d: ErrorBar3DData converts back");
        ax3->set_scatter3d_data(0, {x4, y4, y4}, ErrorBar3D{.z_cap_hi = e4});
        ax3->set_line3d_data(0, {x4, y4, y4}, ErrorBar3D{});
        check(ax3->scatter3d_errorbar(0).z_cap_hi == e4 && !ax3->line3d_errorbar(0).any()
              && ax3->line3d_data(0).x.size() == 4,
              "3d: points with error bars, an empty one removes them");
        check(throws_invalid([&] { ax3->set_line3d_data(0, {x, y, y}, ErrorBar3D{.z_cap_lo = e4}); })
              && ax3->line3d_data(0).x.size() == 4
              && throws_invalid([&] { ax3->set_scatter3d_errorbar(0, ErrorBar3D{.z_cap_lo = e}); })
              && ax3->scatter3d_errorbar(0).z_cap_hi == e4,
              "3d: checked against the count; on failure nothing changes");
        check(throws_out_of_range([&] { (void)ax3->line3d_errorbar(1); })
              && throws_out_of_range([&] { ax3->set_scatter3d_data(1, {x, y, y}, ErrorBar3D{}); }),
              "3d: an index past the count throws out_of_range");
    }

    // *_options() read back and set_*_options() replace a plot's options.
    void test_set_options() {
        std::printf("\n[set_data: options]\n");
        const std::vector<double> x{0.0, 1.0, 2.0}, y{1.0, 2.0, 3.0}, s3{10.0, 20.0, 30.0};

        auto fig = Figure::create();
        auto ax = fig->add_subplot(1, 1, 1);
        LineOptions lo;
        lo.name = "first";
        lo.hint_labels = {"a", "b", "c"};
        ax->line(x, y, lo).line(x, y);
        const LineOptions l0 = ax->line_options(0), l1 = ax->line_options(1);
        check(l0.color.has_value() && l1.color.has_value() && !same_color(*l0.color, *l1.color) && l0.name == "first",
              "options: read back with the color each call took from the cycle");

        LineOptions w = l0;
        w.linewidth = 4.0f;
        w.color.reset();
        w.hint_labels.clear();
        ax->set_line_options(0, w);
        const LineOptions l0b = ax->line_options(0);
        check(l0b.linewidth == 4.0f && l0b.color && same_color(*l0b.color, *l0.color) && l0b.hint_labels == lo.hint_labels
              && ax->line_data(0).y == y && ax->line_count() == 2,
              "options: replaced; an unset color and the hint_labels kept, the data untouched");

        w.zorder = -5;
        ax->set_line_options(0, w);
        check(ax->line_options(0).zorder == -5, "options: a negative zorder round-trips");
        check(throws_out_of_range([&] { (void)ax->line_options(2); })
              && throws_out_of_range([&] { ax->set_bar_options(0, BarOptions{}); }),
              "options: an index past the count throws out_of_range");

        // Data-like fields: a scatter's sizes, a bar's bottom.
        ax->scatter(x, y).bar(x, y);
        ScatterOptions so = ax->scatter_options(0);
        so.sizes = s3;
        ax->set_scatter_options(0, so);
        check(ax->scatter_options(0).sizes == s3 && ax->scatter_data(0).sizes == s3,
              "options: a scatter's sizes replaced through its options");
        so.sizes = {1.0};
        check(throws_invalid([&] { ax->set_scatter_options(0, so); }) && ax->scatter_options(0).sizes == s3,
              "options: sizes of the wrong length throw");
        BarOptions bo = ax->bar_options(0);
        bo.bottom = {1.0, 1.0, 1.0};
        bo.width = 0.4f;
        ax->set_bar_options(0, bo);
        check(ax->bar_options(0).bottom == bo.bottom && ax->bar_data(0).bottom == bo.bottom
              && ax->bar_options(0).width == 0.4f,
              "options: a bar's bottom and width replaced");

        // A contour is rebuilt from new levels.
        const std::vector<double> gx{0.0, 1.0, 2.0}, gy{0.0, 1.0}, gz{0.0, 1.0, 2.0, 3.0, 4.0, 5.0};
        ax->contour(gx, gy, gz);
        ContourOptions co = ax->contour_options(0);
        co.levels = {2.5, 1.5};
        co.filled = true;
        ax->set_contour_options(0, co);
        check(ax->contour_data(0).levels == std::vector<double>{1.5, 2.5} && ax->contour_data(0).filled,
              "options: a contour takes new levels (sorted) and fill");

        // heatmap, heatmap_tri and scatter_z: vmin/vmax rescale.
        const std::vector<double> hm{0.0, 2.0, 1.0, 3.0};
        ax->heatmap(hm, {0.0, 1.0}, {0.0, 1.0}, 2, 2).scatter_z(x, y, y).heatmap_tri(x, std::vector<double>{0.0, 1.0, 0.0}, y);
        HeatmapOptions ho = ax->heatmap_options(0);
        ho.vmin = 0.0;
        ho.vmax = 3.0;
        ScatterZOptions zo = ax->scatter_z_options(0);
        zo.vmin = 1.0;
        zo.vmax = 3.0;
        HeatmapTriOptions to = ax->heatmap_tri_options(0);
        to.vmin = 1.0;
        to.vmax = 3.0;
        ax->set_heatmap_options(0, ho).set_scatter_z_options(0, zo).set_heatmap_tri_options(0, to);
        check(ax->heatmap_options(0).vmax == 3.0 && ax->scatter_z_options(0).vmin == 1.0
              && ax->heatmap_tri_options(0).vmax == 3.0,
              "options: heatmap, scatter_z and heatmap_tri take a new colour range");

        // A Style-panel edit made before set_*_options() is dropped.
        {
            RenderSnapshot s;
            LinePlot p;
            p.id = 1;
            p.opts_stamp = 50;
            s.lines.push_back(p);
            LineOptions styled;
            styled.linewidth = 9.0f;
            PlotStyleEdit ps{ 0, -1, styled };
            ps.id = 1;
            ps.opts_seen = 40;
            apply_plot_style_edits(s, { ps });
            check(s.lines[0].opts.linewidth != 9.0f, "options: a style edit over older options is dropped");
            ps.opts_seen = 50;
            apply_plot_style_edits(s, { ps });
            check(s.lines[0].opts.linewidth == 9.0f, "options: one over the current options applies");
            AxesEdit e;
            e.plot_styles.push_back(PlotStyleEdit{ 0, -1, styled });
            stamp_edit(e, s);
            check(e.plot_styles[0].opts_seen == 50, "options: stamp_edit() records the opts_stamp");
        }

        // A plane and the 3D kinds.
        auto fig3 = Figure::create();
        auto ax3 = fig3->add_subplot3d(1, 1, 1);
        auto plane = ax3->plane(PlaneOrientation::XY, 0.0);
        plane->line(x, y).scatter(x, y).bar(x, y);
        LineOptions pl = plane->line_options(0);
        pl.linewidth = 5.0f;
        plane->set_line_options(0, pl);
        check(plane->line_options(0).linewidth == 5.0f && plane->line_options(0).color.has_value(),
              "plane: options read back and replaced");
        ax3->scatter3d(x, y, y).line3d(x, y, y).surface(PlaneOrientation::XY, gx, gy, gz);
        Scatter3DOptions s3o = ax3->scatter3d_options(0);
        s3o.sizes = s3;
        Line3DOptions l3o = ax3->line3d_options(0);
        l3o.linewidth = 6.0f;
        SurfaceOptions suo = ax3->surface_options(0);
        suo.vmin = 0.0;
        suo.vmax = 10.0;
        ax3->set_scatter3d_options(0, s3o).set_line3d_options(0, l3o).set_surface_options(0, suo);
        check(ax3->scatter3d_options(0).sizes == s3 && ax3->line3d_options(0).linewidth == 6.0f
              && ax3->surface_options(0).vmax == 10.0,
              "3d: scatter3d, line3d and surface options replaced");
        suo.vmax = INFINITY;
        check(throws_invalid([&] { ax3->set_surface_options(0, suo); }) && ax3->surface_options(0).vmax == 10.0,
              "3d: a non-finite vmax throws and changes nothing");
    }

    // A Data-panel op carries the data_stamp it was made over; a plot re-plotted
    // or given new data since drops it.
    void test_data_op_stamps() {
        std::printf("\n[set_data: Data-panel op stamps]\n");

        RenderSnapshot s;
        LinePlot lp;
        lp.x = std::vector<double>{0.0, 1.0};
        lp.y = std::vector<double>{0.0, 1.0};
        lp.data_stamp = 5;
        s.lines.push_back(lp);
        PlotCellEdit cell{PlotKind::Line, 0, 1, 0, 42.0};
        cell.seen = 5;
        apply_plot_data_ops(s, {cell});
        check(s.lines[0].y[0] == 42.0, "stamps: an op made over the current data applies");
        s.lines[0].data_stamp = 6;
        cell.value = 7.0;
        PlotRowEdit row{PlotRowEdit::Op::Insert, PlotKind::Line, 0, 2};
        row.seen = 5;
        apply_plot_data_ops(s, {cell, row});
        check(s.lines[0].y[0] == 42.0 && s.lines[0].x.size() == 2,
              "stamps: cell and row ops made before the data was replaced are dropped");
        cell.seen = ~0ull;
        apply_plot_data_ops(s, {cell});
        check(s.lines[0].y[0] == 7.0, "stamps: an op built without a snapshot applies over anything");

        RenderSnapshot3D s3;
        Bar3DPlot b;
        b.u = std::vector<double>{0.0, 1.0};
        b.v = std::vector<double>{0.0};
        b.heights = std::vector<double>{1.0, 2.0};
        b.data_stamp = 9;
        s3.bars3d.push_back(b);
        BarWidthEdit w{0, 0.25, -1, PlotKind::Bar3D, 0};
        w.seen = 8;
        MatrixLineEdit grow{MatrixLineEdit::Op::Insert, MatrixLineEdit::Axis::Row, 0, 2, -1,
                            PlotKind::Bar3D};
        grow.seen = 8;
        apply_plot_data_ops(s3, {PlotDataOp{w}, PlotDataOp{grow}});
        check(s3.bars3d[0].u_width == 1.0 && s3.bars3d[0].u.size() == 2,
              "stamps: the 3D kinds follow the same rule");

        // The Data panel stamps its ops from the table it drew.
        const std::vector<PlotDataTable> tables = collect_plot_data_tables(s);
        check(tables.size() == 1 && tables[0].data_stamp == 6,
              "panel: a table carries its plot's data_stamp");
    }

    // Pan/zoom and the Limits fields survive refresh(): journaled (latest
    // only), stamped per axis against set_xlim()/set_ylim()/set_zlim().
    void test_limit_journal() {
        std::printf("\n[limits: the limit journal]\n");

        FigureEditBox box;
        box.update(1, [](AxesEdit& e) {
            e.xmin = 0.0; e.xmax = 1.0; e.xlim_auto = false;
            e.ymin = 2.0; e.ymax = 3.0; e.ylim_auto = false;
            e.lim_seen = {4, 5, 0};
        });
        box.load_and_clear_journaled();
        box.update(1, [](AxesEdit& e) {
            e.xmin = 0.5; e.xmax = 1.5; e.xlim_auto = false;
            e.lim_seen = {6, 7, 0};
        });
        box.load_and_clear_journaled();
        box.update3d(2, [](AxesEdit3D& e) {
            e.zmin = -1.0; e.zmax = 1.0; e.zlim_auto = false;
            e.lim_seen.z = 8;
        });
        box.load_and_clear_journaled();
        auto j = box.take_journal();
        bool ok = j && j->limits.size() == 2 && j->per_axes.empty() && j->titles.empty();
        if (ok) {
            const LimitEdits& l1 = j->limits[0].second;
            const LimitEdits& l2 = j->limits[1].second;
            ok = j->limits[0].first == 1 && l1.xmin == 0.5 && l1.xmax == 1.5 && l1.ymin == 2.0
                 && l1.lim_seen.x == 6 && l1.lim_seen.y == 5
                 && j->limits[1].first == 2 && l2.zmin == -1.0 && l2.lim_seen.z == 8 && !l2.xmin;
        }
        check(ok, "journal: limits from both lanes are journaled per slot, each axis with its own stamp");
        check(!box.take_journal().has_value(), "journal: taking it is destructive");

        // The stamp rule, on the snapshot (Axes::Impl shares the members).
        RenderSnapshot s;
        s.limit_stamps = {10, 10, 0};
        LimitEdits panned;
        panned.xmin = -2.0; panned.xmax = 2.0; panned.xlim_auto = false;
        panned.ymin = -3.0; panned.ymax = 3.0; panned.ylim_auto = false;
        panned.lim_seen = {10, 10, 0};
        apply_limit_edits(s, panned);
        check(s.xmin == -2.0 && s.ymax == 3.0 && !s.xlim_auto,
              "stamps: a pan over the current limits applies");
        s.xmin = 7.0; s.xmax = 8.0;
        s.limit_stamps.x = 11;
        s.ymin = 0.0;
        apply_limit_edits(s, panned);
        check(s.xmin == 7.0 && s.ymin == -3.0,
              "stamps: an axis the program set since wins; the other axis still takes the pan");
        s.limit_stamps = {};
        s.xlim_auto = true;
        apply_limit_edits(s, panned);
        check(s.xmin == -2.0 && !s.xlim_auto, "stamps: after cla() the pan applies again");

        RenderSnapshot3D s3;
        s3.limit_stamps.z = 20;
        AxesEdit3D e3;
        e3.zmin = -5.0; e3.zmax = 5.0; e3.zlim_auto = false;
        e3.lim_seen.z = 19;
        apply_axes3d_edit(s3, e3);
        check(s3.zmin == 0.0 && s3.zlim_auto, "stamps: 3D limits follow the same rule");
        e3.lim_seen = LimitStamps::any();
        apply_axes3d_edit(s3, e3);
        check(s3.zmin == -5.0, "stamps: an edit built without a snapshot applies over anything");

        // The panel's Limits fields: kept while the stamps hold, re-seeded per
        // axis when the program sets one.
        FigureSnapshot fs;
        RenderSnapshot r;
        r.xmin = 1.0; r.xmax = 2.0; r.xlim_auto = false;
        r.ymin = 3.0; r.ymax = 4.0; r.ylim_auto = false;
        r.limit_stamps = {1, 1, 0};
        fs.axes.push_back({{1, 1, 1}, r});
        FigureWindowState st;
        pulled_slot_view(fs, st);
        check(st.slot_view.xmin_local == 1.0 && st.slot_view.ymin_local == 3.0, "panel: the fields seed from the snapshot");
        st.slot_view.xmin_local = 1.5;
        st.slot_view.ymin_local = 3.5;
        fs.axes[0].snap2d()->xmin = 9.0;
        fs.axes[0].snap2d()->limit_stamps.x = 2;
        pulled_slot_view(fs, st);
        check(st.slot_view.xmin_local == 9.0 && st.slot_view.ymin_local == 3.5,
              "panel: an axis the program set is re-seeded; the other keeps its edit");
    }

    namespace {
        template <class A>
        void test_mixed_style_stamps(Figure& fig, A& ax) {
            constexpr bool is_3d = std::is_same_v<A, Axes3D>;
            using Edit = std::conditional_t<is_3d, AxesEdit3D, AxesEdit>;
            auto& fi = detail::FigureAccess::impl(fig);
            auto& live = [&]() -> auto& {
                if constexpr (is_3d) return *fi.find_slot_impl3d(1);
                else return *fi.find_slot_impl(1);
            }();
            // Stamp from the current drawn state and journal a frame without
            // replaying it to the caller. Keep its unmerged edit as a control.
            auto stage = [&](const Edit& edit) -> Edit {
                fi.edit_box.set_drawn(std::make_shared<FigureSnapshot>(fi.build_figure_snapshot()));
                FigureEdits batch;
                if constexpr (is_3d) batch.per_axes3d.emplace_back(1, edit);
                else batch.per_axes.emplace_back(1, edit);
                fi.edit_box.push(std::move(batch));
                auto drained = fi.edit_box.load_and_clear_journaled().value();
                if constexpr (is_3d) return std::move(drained.per_axes3d.front().second);
                else return std::move(drained.per_axes.front().second);
            };

            Edit old;
            old.grid_opts = GridOptions{.linewidth = 1.0f};
            old.legend_opts = LegendOptions{.fontsize = 6.0f};
            old.xticks_override = std::vector<Tick>{{2.0, "old x"}};
            old.xscale = AxisScale{.kind = Scale::Log};
            old.yscale = AxisScale{.kind = Scale::Log};
            old.ytick_format = "old %.1f";
            old.xaxis_on = false;
            old.axes_style = AxesStyle{.tick_length = 9.0f};
            if constexpr (is_3d) {
                old.ztick_format = "old %.1f";
                old.zscale = AxisScale{.kind = Scale::Log};
                old.zaxis_on = false;
                old.aspect = BoxAspect{1.0, 1.0, 1.0};
            } else {
                old.axis_on = false;
            }
            const auto first = stage(old);

            // Real setters advance only their groups before the next frame.
            const double x[] = {3.0};
            ax.grid(true, {.linewidth = 2.0f}).legend({.fontsize = 14.0f});
            ax.set_xticks(x).set_ytick_format("program %.2f").set_xaxis_visible(true);
            if constexpr (is_3d)
                ax.set_ztick_format("program %.3f").set_box_aspect({2.0, 3.0, 4.0});

            Edit newer;
            newer.grid_enabled = false;
            newer.xtick_format = "panel %.1f";
            newer.yaxis_on = false;
            const auto second = stage(newer);

            Edit last;
            last.legend_enabled = false;
            last.yticks_override = std::vector<Tick>{{5.0, "panel y"}};
            if constexpr (is_3d) {
                last.zticks_override = std::vector<Tick>{{6.0, "panel z"}};
                last.aspect_mode = Aspect3D::Equal;
            }
            const auto third = stage(last);

            auto unmerged = live;
            for (const Edit* e : {&first, &second, &third}) {
                if constexpr (is_3d) apply_axes3d_edit(unmerged, *e);
                else apply_axes_edit(unmerged, *e);
            }
            fi.apply_edits_and_publish();

            auto tick_at = [](const std::optional<std::vector<Tick>>& ticks, double value) {
                return ticks && ticks->size() == 1 && ticks->front().value == value;
            };
            auto expect = [](bool ok, const char* two_d, const char* three_d) {
                check(ok, is_3d ? three_d : two_d);
            };
            expect(!live.grid_enabled && live.grid_opts.linewidth == 2.0f,
                   "journal 2D grid: toggle applies, setter options survive",
                   "journal 3D grid: toggle applies, setter options survive");
            expect(!live.legend_enabled && live.legend_opts.fontsize == 14.0f,
                   "journal 2D legend: toggle applies, setter options survive",
                   "journal 3D legend: toggle applies, setter options survive");
            expect(tick_at(live.xticks_override, 3.0) && live.xscale.linear() && live.xtick_format == "panel %.1f",
                   "journal 2D xticks: panel format applies, setter ticks survive, stale scale drops",
                   "journal 3D xticks: panel format applies, setter ticks survive, stale scale drops");
            expect(tick_at(live.yticks_override, 5.0) && live.yscale.linear() && live.ytick_format == "program %.2f",
                   "journal 2D yticks: panel ticks apply, setter format survives, stale scale drops",
                   "journal 3D yticks: panel ticks apply, setter format survives, stale scale drops");
            if constexpr (is_3d) {
                check(live.xaxis_on && !live.yaxis_on && live.zaxis_on,
                      "journal 3D axis: panel y visibility applies, setter x survives, stale z edit drops");
                check(tick_at(live.zticks_override, 6.0) && live.zscale.linear() && live.ztick_format == "program %.3f",
                      "journal 3D zticks: panel ticks apply, set_ztick_format survives, stale scale drops");
                check(live.aspect_mode == Aspect3D::Equal && live.aspect.x == 2.0
                      && live.aspect.y == 3.0 && live.aspect.z == 4.0,
                      "journal 3D aspect: panel mode applies, setter box aspect survives");
            } else {
                check(live.axis_on && live.xaxis_on && !live.yaxis_on,
                      "journal 2D axis: panel y visibility applies, setter x survives, stale master toggle drops");
            }

            auto common_style = [](const auto& s) {
                auto tick = [](const auto& ts) { return ts && !ts->empty() ? ts->front().value : -1.0; };
                return std::tuple(s.grid_enabled, s.grid_opts.linewidth, s.legend_enabled, s.legend_opts.fontsize,
                                  s.axes_style.tick_length, s.xaxis_on, s.yaxis_on, s.xscale.kind, s.yscale.kind,
                                  s.xtick_format, s.ytick_format, tick(s.xticks_override), tick(s.yticks_override));
            };
            bool same = common_style(live) == common_style(unmerged);
            if constexpr (is_3d) {
                same = same && live.zaxis_on == unmerged.zaxis_on && live.zscale.kind == unmerged.zscale.kind
                       && live.ztick_format == unmerged.ztick_format && tick_at(unmerged.zticks_override, 6.0)
                       && tick_at(live.zticks_override, 6.0) && live.aspect_mode == unmerged.aspect_mode
                       && live.aspect.x == unmerged.aspect.x && live.aspect.y == unmerged.aspect.y
                       && live.aspect.z == unmerged.aspect.z;
            } else {
                same = same && live.axis_on == unmerged.axis_on;
            }
            expect(same, "journal 2D: mixed-stamp replay matches three unmerged frames",
                   "journal 3D: mixed-stamp replay matches three unmerged frames");
        }

        void test_style_stamp_controls() {
            auto replay = [](unsigned long long first, unsigned long long second, std::size_t entries = 1) {
                FigureEditBox box;
                box.update(1, [=](AxesEdit& e) { e.style_seen.grid = first; e.grid_enabled = true; });
                box.load_and_clear_journaled();
                box.update(1, [=](AxesEdit& e) {
                    e.style_seen.grid = second;
                    e.grid_opts = GridOptions{.linewidth = 3.0f};
                });
                box.load_and_clear_journaled();
                const auto journal = box.take_journal().value();
                RenderSnapshot s;
                s.style_stamps.grid = 5;
                for (const auto& [idx, e] : journal.styles) apply_axes_edit(s, e);
                return journal.styles.size() == entries && s.grid_enabled && s.grid_opts.linewidth == 3.0f;
            };
            const auto any = StyleStamps::any().grid;
            check(replay(5, 5), "journal grid: equal stamps keep both siblings");
            check(replay(any, any), "journal grid: two unstamped edits keep both siblings");
            check(replay(5, any, 2), "journal grid: an unstamped source keeps the stamped sibling");

            // Merged replay against the edits applied one by one, on `s`. Each
            // edit is drained over a snapshot that has the ones before it, as
            // the render thread does.
            auto journal_vs_unmerged = [](const std::vector<AxesEdit>& edits, const RenderSnapshot& s,
                                          std::size_t& entries) {
                FigureEditBox box;
                FigureSnapshot fs = make_snapshot(1, 1, 1);
                const int idx = fs.axes[0].slot.cell_id;
                *fs.find2d(idx) = s;
                for (const AxesEdit& e : edits) {
                    box.update(idx, [&](AxesEdit& d) { d = e; });
                    const FigureEdits drained = box.load_and_clear_journaled(&fs).value();
                    for (const auto& [i, d] : drained.per_axes) apply_axes_edit(*fs.find2d(i), d);
                }
                const auto journal = box.take_journal().value();
                entries = journal.styles.size();
                RenderSnapshot merged = s, unmerged = s;
                for (const auto& [i, l] : journal.limits) apply_limit_edits(merged, l);
                replay_styles(merged, journal.styles);
                for (const AxesEdit& e : edits) apply_axes_edit(unmerged, e);
                return std::pair(merged, unmerged);
            };
            {
                // An unstamped edit, then the same group under a finite stamp.
                AxesEdit a, b;
                a.grid_enabled = true;
                b.style_seen.grid = 5;
                b.grid_opts = GridOptions{.linewidth = 3.0f};
                RenderSnapshot s;
                s.style_stamps.grid = 7;
                std::size_t n = 0;
                const auto [m, u] = journal_vs_unmerged({a, b}, s, n);
                check(n == 2 && m.grid_enabled && u.grid_enabled && m.grid_opts.linewidth == u.grid_opts.linewidth,
                      "journal grid: an unstamped destination keeps its sibling past a lower stamp");
            }
            {
                // cla() resets stamps: the later edit carries the lower one.
                AxesEdit a, b;
                a.style_seen.grid = 7;
                a.grid_enabled = true;
                b.style_seen.grid = 5;
                b.grid_opts = GridOptions{.linewidth = 3.0f};
                RenderSnapshot s;
                s.style_stamps.grid = 7;
                std::size_t n = 0;
                const auto [m, u] = journal_vs_unmerged({a, b}, s, n);
                check(n == 2 && m.grid_enabled && u.grid_enabled && m.grid_opts.linewidth == u.grid_opts.linewidth
                      && m.grid_opts.linewidth != 3.0f,
                      "journal grid: a lower incoming stamp keeps the valid toggle (replays as unmerged)");
            }
            {
                // Log can't place [-1, 1] and turns the limits to auto; Linear after it keeps them auto.
                AxesEdit a, b;
                a.style_seen.xticks = b.style_seen.xticks = 0;
                a.xscale = AxisScale{.kind = Scale::Log};
                b.xscale = AxisScale{};
                RenderSnapshot s;
                s.xlim_auto = false;
                s.xmin = -1.0;
                s.xmax = 1.0;
                std::size_t n = 0;
                const auto [m, u] = journal_vs_unmerged({a, b}, s, n);
                check(n == 1 && m.xscale.linear() && u.xscale.linear() && m.xlim_auto && u.xlim_auto,
                      "journal xscale: Log then Linear keeps Log's limit reset (replays as unmerged)");
            }
            {
                // Edits that lose nothing still make one entry.
                AxesEdit a, b, c;
                a.style_seen.grid = b.style_seen.grid = 5;
                a.grid_enabled = true;
                b.grid_opts = GridOptions{.linewidth = 3.0f};
                c.style_seen.yticks = 2;
                c.yscale = AxisScale{.kind = Scale::Log};
                RenderSnapshot s;
                std::size_t n = 0;
                const auto [m, u] = journal_vs_unmerged({a, b, c}, s, n);
                check(n == 1 && m.grid_enabled && m.grid_opts.linewidth == 3.0f && !m.yscale.linear(),
                      "journal: edits that lose nothing merge into one entry");
            }
            {
                // Log, Linear, then limits Log can't place: the limit lane replays
                // first, so the limits must replay after the log scale too.
                AxesEdit a, b, c;
                a.style_seen.xticks = b.style_seen.xticks = 0;
                a.xscale = AxisScale{.kind = Scale::Log};
                b.xscale = AxisScale{};
                c.lim_seen.x = 0;
                c.xlim_auto = false;
                c.xmin = -1.0;
                c.xmax = 1.0;
                RenderSnapshot s;
                s.xlim_auto = false;
                s.xmin = 1.0;
                s.xmax = 10.0;
                std::size_t n = 0;
                const auto [m, u] = journal_vs_unmerged({a, b, c}, s, n);
                check(!u.xlim_auto && !m.xlim_auto && m.xmin == -1.0 && m.xmax == 1.0 && m.xscale.linear(),
                      "journal xscale: limits set after Log then Linear survive the replay");
            }
            {
                // The same with only one bound set: Log placed [1, 10], so nothing
                // turned auto.
                AxesEdit a, b, c;
                a.style_seen.xticks = b.style_seen.xticks = 0;
                a.xscale = AxisScale{.kind = Scale::Log};
                b.xscale = AxisScale{};
                c.lim_seen.x = 0;
                c.xmin = -1.0;
                RenderSnapshot s;
                s.xlim_auto = false;
                s.xmin = 1.0;
                s.xmax = 10.0;
                std::size_t n = 0;
                const auto [m, u] = journal_vs_unmerged({a, b, c}, s, n);
                check(!u.xlim_auto && !m.xlim_auto && m.xmin == -1.0 && m.xmax == 10.0,
                      "journal xscale: one bound set after Log then Linear survives the replay");
            }
            {
                // Log drops [-1, 1] and Linear follows (then `more`, if any); the
                // program calls a setter before the journal is replayed onto `caller`.
                auto replay_after_setter = [](const std::vector<AxesEdit>& more, RenderSnapshot caller) {
                    AxesEdit a, b;
                    a.style_seen.xticks = b.style_seen.xticks = 0;
                    a.xscale = AxisScale{.kind = Scale::Log};
                    b.xscale = AxisScale{};
                    std::vector<AxesEdit> edits{a, b};
                    edits.insert(edits.end(), more.begin(), more.end());
                    FigureEditBox box;
                    FigureSnapshot fs = make_snapshot(1, 1, 1);
                    const int idx = fs.axes[0].slot.cell_id;
                    RenderSnapshot& drawn = *fs.find2d(idx);
                    drawn.xlim_auto = false;
                    drawn.xmin = -1.0;
                    drawn.xmax = 1.0;
                    for (const AxesEdit& e : edits) {
                        box.update(idx, [&](AxesEdit& d) { d = e; });
                        const FigureEdits drained = box.load_and_clear_journaled(&fs).value();
                        for (const auto& [i, d] : drained.per_axes) apply_axes_edit(*fs.find2d(i), d);
                    }
                    const auto journal = box.take_journal().value();
                    for (const auto& [i, l] : journal.limits) apply_limit_edits(caller, l);
                    replay_styles(caller, journal.styles);
                    return caller;
                };
                RenderSnapshot set;   // set_xlim(-2, 2) since
                set.xlim_auto = false;
                set.xmin = -2.0;
                set.xmax = 2.0;
                set.limit_stamps.x = 9;
                const RenderSnapshot r1 = replay_after_setter({}, set);
                check(!r1.xlim_auto && r1.xmin == -2.0 && r1.xmax == 2.0,
                      "journal xscale: a limit setter after Log then Linear keeps its limits");

                RenderSnapshot fmt;   // set_xtick_format() since: both scales are rejected
                fmt.xlim_auto = false;
                fmt.xmin = -1.0;
                fmt.xmax = 1.0;
                fmt.style_stamps.xticks = 9;
                const RenderSnapshot r2 = replay_after_setter({}, fmt);
                check(!r2.xlim_auto && r2.xscale.linear(),
                      "journal xscale: a rejected scale doesn't turn the limits auto");

                AxesEdit bound;   // an unstamped bound after the reset
                bound.xmin = -3.0;
                const RenderSnapshot r3 = replay_after_setter({bound}, set);
                check(!r3.xlim_auto && r3.xmin == -3.0 && r3.xmax == 2.0,
                      "journal xscale: a later bound doesn't restamp the reset");
            }
            {
                // Log @7, then Linear @0 (after cla()) stay two entries; then limits
                // Log can't place. The replay's style lane keeps set limits, so the
                // kept Log entry doesn't turn them auto.
                AxesEdit a, b, c;
                a.style_seen.xticks = 7;
                a.xscale = AxisScale{.kind = Scale::Log};
                b.style_seen.xticks = 0;
                b.xscale = AxisScale{};
                c.lim_seen.x = 0;
                c.xlim_auto = false;
                c.xmin = -1.0;
                c.xmax = 1.0;
                RenderSnapshot s;
                s.xlim_auto = false;
                s.xmin = 1.0;
                s.xmax = 10.0;
                std::size_t n = 0;
                const auto [m, u] = journal_vs_unmerged({a, b, c}, s, n);
                check(n == 2 && !u.xlim_auto && !m.xlim_auto && m.xmin == -1.0 && m.xmax == 1.0,
                      "journal xscale: a kept Log entry doesn't turn later limits auto");

                // The same two entries replayed after set_xlim(-2, 2): the setter's
                // limits stand.
                auto replay_onto = [](const std::vector<AxesEdit>& edits, const RenderSnapshot& drawn_s,
                                      RenderSnapshot caller) {
                    FigureEditBox box;
                    FigureSnapshot fs = make_snapshot(1, 1, 1);
                    const int idx = fs.axes[0].slot.cell_id;
                    *fs.find2d(idx) = drawn_s;
                    for (const AxesEdit& e : edits) {
                        box.update(idx, [&](AxesEdit& d) { d = e; });
                        const FigureEdits drained = box.load_and_clear_journaled(&fs).value();
                        for (const auto& [i, d] : drained.per_axes) apply_axes_edit(*fs.find2d(i), d);
                    }
                    const auto journal = box.take_journal().value();
                    for (const auto& [i, l] : journal.limits) apply_limit_edits(caller, l);
                    replay_styles(caller, journal.styles);
                    return caller;
                };
                RenderSnapshot set;
                set.xlim_auto = false;
                set.xmin = -2.0;
                set.xmax = 2.0;
                set.limit_stamps.x = 9;
                const RenderSnapshot r = replay_onto({a, b}, s, set);
                check(!r.xlim_auto && r.xmin == -2.0 && r.xmax == 2.0 && r.xscale.linear(),
                      "journal xscale: a kept Log entry doesn't turn a newer set_xlim() auto");

                // Only Log (it placed [1, 10] when drawn); the setter's [-2, 2] can't be
                // placed by it: the final guard turns them auto.
                const RenderSnapshot g = replay_onto({a}, s, set);
                check(g.xlim_auto && g.xscale.kind == Scale::Log,
                      "journal xscale: limits the final scale can't place turn auto after the replay");
            }
            {
                // compare_and_store(): stores and commits only over the snapshot expected.
                SnapshotBox box;
                auto s1 = std::make_shared<const FigureSnapshot>();
                auto s2 = std::make_shared<const FigureSnapshot>();
                auto s3 = std::make_shared<const FigureSnapshot>();
                box.store(s1);
                int commits = 0;
                const bool stale = box.compare_and_store(s2, s3, [&] { ++commits; });
                check(!stale && commits == 0 && box.load() == s1,
                      "snapshot box: a stale compare_and_store() neither stores nor commits");
                const bool fresh = box.compare_and_store(s1, s3, [&] { ++commits; });
                check(fresh && commits == 1 && box.load() == s3,
                      "snapshot box: a current one stores and commits once");
            }
            {
                // A column drag drained by the render thread, then set_col_ratios()
                // (discard_ratios()) before it journals: the drag isn't journaled.
                FigureEditBox box;
                FigureEdits drag;
                drag.col_ratios = std::vector<float>{1.0f, 2.0f};
                drag.row_ratios = std::vector<float>{3.0f, 1.0f};
                box.push(drag);
                FigureEditBox::DrainMark mark;
                const FigureEdits drained = box.load_and_clear(mark).value();
                box.discard_ratios(true, false);
                box.journal(drained, JournalViews{}, mark);
                const auto journal = box.take_journal().value();
                check(!journal.col_ratios && journal.row_ratios,
                      "edit box: ratios discarded after the drain aren't journaled, the others are");
            }
            {
                // A base drag: log after log drops nothing new, so it merges.
                std::vector<AxesEdit> drag(40);
                for (std::size_t i = 0; i < drag.size(); ++i) {
                    drag[i].style_seen.xticks = 3;
                    drag[i].xscale = AxisScale{.kind = Scale::Log, .base = 2.0 + 0.1 * static_cast<double>(i)};
                }
                RenderSnapshot s;
                std::size_t n = 0;
                const auto [m, u] = journal_vs_unmerged(drag, s, n);
                check(n == 1 && m.xscale.base == u.xscale.base && m.xscale.kind == Scale::Log,
                      "journal xscale: a log base drag stays one entry");
            }
            {
                // A finite-stamped toggle, then the same group unstamped: merged,
                // the toggle would apply past the newer setter with any()'s stamp.
                AxesEdit a, b;
                a.style_seen.grid = 5;
                a.grid_enabled = true;
                b.style_seen.grid = any;
                b.grid_opts = GridOptions{.linewidth = 3.0f};
                RenderSnapshot s;
                s.style_stamps.grid = 7;
                std::size_t n = 0;
                const auto [m, u] = journal_vs_unmerged({a, b}, s, n);
                check(n == 2 && !m.grid_enabled && !u.grid_enabled && m.grid_opts.linewidth == 3.0f,
                      "journal grid: an unstamped edit doesn't carry a stale stamped sibling");
            }

            AxesEdit a, b;
            a.style_seen.grid = 5;
            a.grid_enabled = true;
            b.style_seen.grid = 7;   // Seen only; the source does not edit grid.
            b.legend_enabled = true;
            merge_style_edits(a, b);
            check(a.grid_enabled == true && a.style_seen.grid == 5 && a.legend_enabled == true,
                  "journal grid: a stamp without a payload does not change another group's edit");
        }
    } // namespace

    // Every other panel edit survives refresh() too: journaled as its latest
    // value, stamped per setter group from the snapshot the panel drew, and
    // guarded against cla() reusing object and plane indices.
    void test_style_journal() {
        std::printf("\n[styles: the style journal]\n");

        // The latest value per field, per slot and lane.
        FigureEditBox box;
        AxesStyle a, b;
        a.tick_length = 3.0f;
        b.tick_length = 9.0f;
        LineOptions red, blue;
        red.color = Color::Red;
        blue.color = Color::Blue;
        box.update(1, [&](AxesEdit& e) {
            e.axes_style = a;
            e.grid_enabled = true;
            e.plot_styles.push_back({0, -1, red});
        });
        box.load_and_clear_journaled();
        box.update(1, [&](AxesEdit& e) {
            e.axes_style = b;
            e.legend_enabled = true;
            e.plot_styles.push_back({0, -1, blue});
            e.plot_styles.push_back({1, -1, red});
        });
        box.update3d(2, [](AxesEdit3D& e) {
            e.box_style = Box3DStyle{};
            e.planes.push_back({0, PlaneOrientation::YZ, std::nullopt, std::nullopt});
        });
        box.load_and_clear_journaled();
        box.update3d(2, [](AxesEdit3D& e) {
            e.planes.push_back({0, std::nullopt, 0.5, std::nullopt});
            e.bars3d.push_back({0, Bar3DOptions{}});
        });
        box.update_figure([](FigureEdits& f) { f.suptitle = "sup"; f.margins = FigureMargins{}; });
        box.load_and_clear_journaled();
        auto j = box.take_journal();
        bool ok = j && j->styles.size() == 1 && j->styles3d.size() == 1 && j->titles.empty()
                  && j->limits.empty() && j->per_axes.empty();
        if (ok) {
            const AxesEdit& s = j->styles[0].second;
            ok = s.axes_style && s.axes_style->tick_length == 9.0f && s.grid_enabled
                 && s.legend_enabled && s.plot_styles.size() == 2
                 && std::get<LineOptions>(s.plot_styles[0].opts).color->b == Color::Blue.b;
        }
        check(ok, "journal: 2D styles merge to the latest value per field, plot styles per object");
        ok = j && !j->styles3d.empty();
        if (ok) {
            const AxesEdit3D& s = j->styles3d[0].second;
            ok = s.box_style && s.planes.size() == 1 && s.planes[0].orient == PlaneOrientation::YZ
                 && s.planes[0].offset == 0.5 && s.bars3d.size() == 1;
        }
        check(ok, "journal: 3D box, planes (field by field) and object options are journaled");
        check(j && j->figure.suptitle == "sup" && j->figure.margins && j->figure.per_axes.empty(),
              "journal: the suptitle and margins are journaled");

        // The drawn snapshot's stamps, and the ids of what each edit names by
        // index, land on every pushed edit.
        auto fs = std::make_shared<FigureSnapshot>();
        RenderSnapshot r2;
        r2.style_stamps.grid = 5;
        r2.lines.push_back(LinePlot{});
        r2.lines[0].id = 21;
        RenderSnapshot3D r3;
        r3.style_stamps.box = 7;
        r3.surfaces.push_back(SurfacePlot{});
        r3.surfaces[0].id = 41;
        PlaneSnapshot plane;
        plane.placement_stamp = 8;
        plane.id = 81;
        plane.sheet.lines.push_back(LinePlot{});
        plane.sheet.lines[0].id = 91;
        r3.planes.push_back(plane);
        fs->axes.push_back({{1, 2, 1}, r2});
        fs->axes.push_back({{1, 2, 2, 0, 2}, r3});
        fs->stamps.margins = 6;
        box.set_drawn(fs);
        box.update(1, [&](AxesEdit& e) {
            e.grid_enabled = false;
            e.plot_styles.push_back({0, -1, red});
            e.plot_styles.push_back({3, -1, red});   // nothing at index 3
        });
        box.update3d(2, [&](AxesEdit3D& e) {
            e.planes.push_back({0, std::nullopt, 1.0, std::nullopt});
            e.plot_styles.push_back({0, 0, red});
            e.surfaces.push_back({0, SurfaceOptions{}});
            e.plot_ops.push_back(PlotCellEdit{PlotKind::Line, 0, 1, 0, 2.0, 0});
        });
        box.update_figure([](FigureEdits& f) { f.margins = FigureMargins{}; });
        auto p = box.load_and_clear_journaled();
        ok = p && p->per_axes.size() == 1 && p->per_axes3d.size() == 1;
        if (ok) {
            const AxesEdit& e2 = p->per_axes[0].second;
            const AxesEdit3D& e3 = p->per_axes3d[0].second;
            const auto& op = std::get<PlotCellEdit>(e3.plot_ops[0]);
            ok = e2.style_seen.grid == 5 && e2.plot_styles[0].id == 21
                 && e2.plot_styles[1].id == kNoObject
                 && e3.style_seen.box == 7 && e3.planes[0].seen == 8 && e3.planes[0].id == 81
                 && e3.plot_styles[0].id == 91 && e3.plot_styles[0].plane_id == 81
                 && e3.surfaces[0].id == 41 && op.id == 91 && op.plane_id == 81
                 && p->fig_seen.margins == 6;
        }
        check(ok, "stamps: edits record the drawn snapshot's stamps and the ids of what they name");

        // The stamp rule per group, on the snapshot types.
        RenderSnapshot s;
        s.style_stamps.grid = 10;
        AxesEdit e;
        e.grid_enabled = true;
        e.axes_style = b;
        e.style_seen.grid = 10;
        e.style_seen.style = 0;
        apply_axes_edit(s, e);
        check(s.grid_enabled && s.axes_style.tick_length == 9.0f,
              "stamps: a style edit over the current setters applies");
        s.grid_enabled = false;
        s.style_stamps.grid = 11;
        s.style_stamps.style = 11;
        s.axes_style = a;
        apply_axes_edit(s, e);
        check(!s.grid_enabled && s.axes_style.tick_length == 3.0f,
              "stamps: grid() or set_axes_style() made since wins, group by group");
        s.style_stamps = {};
        apply_axes_edit(s, e);
        check(s.grid_enabled, "stamps: after cla() the group stamps are 0 and the edit applies again");

        // Object- and plane-addressed edits follow their object's id: past a
        // reorder, and not onto whatever took the index after a removal or cla().
        LinePlot lp;
        s.lines.push_back(lp);
        s.lines.push_back(lp);
        s.lines[0].id = 2;   // the edited object, moved to the front
        s.lines[1].id = 1;
        s.lines[0].opts.linewidth = s.lines[1].opts.linewidth = 1.0f;
        LineOptions thick;
        thick.linewidth = 4.0f;
        PlotStyleEdit ps{1, -1, thick};
        ps.id = 2;
        apply_plot_style_edits(s, {ps});
        check(s.lines[0].opts.linewidth == 4.0f && s.lines[1].opts.linewidth == 1.0f,
              "ids: a plot style edit follows its object to its new index");
        s.lines[0].opts.linewidth = 1.0f;
        ps.id = 3;   // removed
        apply_plot_style_edits(s, {ps});
        ps.id = kNoObject;   // there was nothing at its index when it was made
        apply_plot_style_edits(s, {ps});
        check(s.lines[0].opts.linewidth == 1.0f && s.lines[1].opts.linewidth == 1.0f,
              "ids: one whose object is gone drops");
        ps.id = 0;
        apply_plot_style_edits(s, {ps});
        check(s.lines[1].opts.linewidth == 4.0f, "ids: one without an id goes by its index");

        RenderSnapshot3D s3;
        s3.bars3d.push_back(Bar3DPlot{});
        s3.bars3d[0].id = 5;
        s3.planes.push_back(PlaneSnapshot{});
        s3.planes[0].placement_stamp = 31;
        s3.planes[0].id = 7;
        AxesEdit3D e3;
        Bar3DOptions wide;
        wide.width = 0.25f;
        e3.bars3d.push_back({0, wide, 6});
        e3.planes.push_back({0, std::nullopt, 2.0, std::nullopt, 31, 8});
        apply_axes3d_edit(s3, e3);
        check(s3.bars3d[0].opts.width != 0.25f && s3.planes[0].offset == 0.0,
              "ids: a 3D object edit and a plane edit for objects since removed drop");
        e3.bars3d[0].id = 5;
        e3.planes[0] = {0, std::nullopt, 2.0, std::nullopt, 30, 7};
        apply_axes3d_edit(s3, e3);
        check(s3.bars3d[0].opts.width == 0.25f && s3.planes[0].offset == 0.0,
              "ids: on its own object, a 3D edit applies; a plane edit made before set_offset() drops");
        e3.planes[0].seen = 31;
        apply_axes3d_edit(s3, e3);
        check(s3.planes[0].offset == 2.0, "ids: made over the current placement, it applies");

        // Figure level.
        FigureEdits f;
        f.suptitle = "typed";
        f.fig_seen.suptitle = 5;
        FigureStamps have;
        have.suptitle = 6;
        std::string sup = "program";
        SuptitleOptions so;
        FigureMargins m;
        Color bg = Color::White;
        float cg = 1.0f, rg = 1.0f;
        f.col_gap = 7.0f;
        apply_figure_edits(f, have, sup, so, m, bg, cg, rg);
        check(sup == "program" && cg == 7.0f,
              "figure: a suptitle() made since wins; the gaps (no setter) always apply");
        have.suptitle = 5;
        apply_figure_edits(f, have, sup, so, m, bg, cg, rg);
        check(sup == "typed", "figure: otherwise the typed suptitle applies");

        f.background = Color::Red;
        f.fig_seen.background = 3;
        have.background = 4;
        apply_figure_edits(f, have, sup, so, m, bg, cg, rg);
        check(bg.g == Color::White.g, "figure: a set_background() made since wins");
        have.background = 3;
        FigureEdits inv;
        apply_figure_edits(f, have, sup, so, m, bg, cg, rg, &inv);
        check(bg.g == Color::Red.g && inv.background && inv.background->g == Color::White.g,
              "figure: otherwise the typed background applies, and its inverse holds the old one");

        auto fig2 = Figure::create();
        test_mixed_style_stamps(*fig2, *fig2->axes());
        auto fig3 = Figure::create();
        test_mixed_style_stamps(*fig3, *fig3->add_subplot3d(1, 1, 1));
        test_style_stamp_controls();
    }
} // namespace lt
