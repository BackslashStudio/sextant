// Paint and hover order: (zorder, ObjectId) in 2D, (zorder, depth) in 3D.
// Legend and colorbars stay in call order. Part of sextant_layout_test; see layout_test.h.
#include "layout_test.h"
#include "figure_impl.h"
#include <cstdlib>

namespace lt {
    using namespace sextant;

    namespace {
        // A hand-built 2D snapshot over 0..10 (ids and zorders set by the caller).
        RenderSnapshot snap_0_10() {
            RenderSnapshot s;
            s.xmin = s.ymin = 0.0;
            s.xmax = s.ymax = 10.0;
            s.xlim_auto = s.ylim_auto = false;
            return s;
        }

        template <class P>
        P with_id_z(ObjectId id, int z) {
            P p;
            p.id = id;
            p.opts.zorder = z;
            return p;
        }

        // Pixels within 6 of (r, g, b) on every channel.
        std::size_t count_rgb(const RgbaImage& im, int r, int g, int b) {
            std::size_t n = 0;
            for (std::size_t i = 0; i + 3 < im.pixels.size(); i += 4)
                if (std::abs(int(im.pixels[i]) - r) <= 6 && std::abs(int(im.pixels[i + 1]) - g) <= 6
                    && std::abs(int(im.pixels[i + 2]) - b) <= 6)
                    ++n;
            return n;
        }
        constexpr Color kRed{ 1.0f, 0.0f, 0.0f, 1.0f };
        std::size_t reds(const RgbaImage& im) { return count_rgb(im, 255, 0, 0); }
        std::size_t purples(const RgbaImage& im) { return count_rgb(im, 68, 1, 84); } // viridis at 0

        ScatterOptions red_square(float size, int zorder = 0) {
            ScatterOptions o;
            o.color = kRed;
            o.size = size;
            o.marker = MarkerStyle::Square;
            o.alpha = 1.0f;
            o.zorder = zorder;
            return o;
        }

        ScatterZOptions purple_square(float size, int zorder = 0) {
            ScatterZOptions o;
            o.size = size;
            o.marker = MarkerStyle::Square;
            o.alpha = 1.0f;
            o.cmap = Colormap::Viridis;
            o.vmin = 0.0f;
            o.vmax = 1.0f;
            o.zorder = zorder;
            return o;
        }

        std::shared_ptr<Figure> figure_0_10(std::shared_ptr<Axes>& ax) {
            auto fig = Figure::create({ .width = 300, .height = 300 });
            ax = fig->add_subplot(1, 1, 1);
            ax->set_xlim(0.0, 10.0).set_ylim(0.0, 10.0);
            return fig;
        }

        HeatmapPlot heat_0_10(ObjectId id, int z = 0) {
            HeatmapPlot hp;
            hp.data = std::vector<float>{ 0.0f, 0.0f, 0.0f, 0.0f };
            hp.rows = hp.cols = 2;
            hp.xrange = { 0.0, 10.0 };
            hp.yrange = { 0.0, 10.0 };
            hp.id = id;
            hp.opts.zorder = z;
            return hp;
        }

        bool is(const ObjectRef& r, PlotKind kind, std::size_t index) {
            return r.kind == kind && r.index == index;
        }
    } // namespace

    void test_zorder_order() {
        std::printf("\n[zorder: draw_order is (zorder, id); call_order stays id-only]\n");

        {
            RenderSnapshot s = snap_0_10();
            s.lines.push_back(with_id_z<LinePlot>(2, -1));
            s.scatters.push_back(with_id_z<ScatterPlot>(1, 0));
            const auto d = draw_order(s);
            check(d.size() == 2 && is(d[0], PlotKind::Line, 0) && is(d[1], PlotKind::Scatter, 0),
                  "zorder: a lower zorder paints first although it was made later");
            const auto c = call_order(s);
            check(c.size() == 2 && is(c[0], PlotKind::Scatter, 0) && is(c[1], PlotKind::Line, 0),
                  "zorder: call_order ignores zorder (legend and colorbars)");
        }
        {
            RenderSnapshot s = snap_0_10();
            s.lines.push_back(with_id_z<LinePlot>(3, 0));
            s.scatters.push_back(with_id_z<ScatterPlot>(1, 0));
            s.bars.push_back(with_id_z<BarPlot>(2, 0));
            const auto d = draw_order(s);
            const auto c = call_order(s);
            bool same = d.size() == 3 && c.size() == 3;
            for (std::size_t i = 0; same && i < d.size(); ++i)
                same = d[i].kind == c[i].kind && d[i].index == c[i].index;
            check(same && is(d[0], PlotKind::Scatter, 0) && is(d[1], PlotKind::Bar, 0)
                      && is(d[2], PlotKind::Line, 0),
                  "zorder: equal zorders give call order across kinds");
        }
        {
            RenderSnapshot s = snap_0_10();
            s.lines.push_back(with_id_z<LinePlot>(1, std::numeric_limits<int>::max()));
            s.scatters.push_back(with_id_z<ScatterPlot>(2, 1));
            s.bars.push_back(with_id_z<BarPlot>(3, std::numeric_limits<int>::min()));
            const auto d = draw_order(s);
            check(d.size() == 3 && is(d[0], PlotKind::Bar, 0) && is(d[1], PlotKind::Scatter, 0)
                      && is(d[2], PlotKind::Line, 0),
                  "zorder: the full signed int range orders by value");
        }
        {
            RenderSnapshot s = snap_0_10();
            s.lines.push_back(with_id_z<LinePlot>(1, 1));
            s.lines.push_back(with_id_z<LinePlot>(2, 1));
            s.lines.push_back(with_id_z<LinePlot>(3, 0));
            const auto d = draw_order(s);
            check(d.size() == 3 && d[0].index == 2 && d[1].index == 0 && d[2].index == 1,
                  "zorder: ties keep call order");
        }
        {
            RenderSnapshot s = snap_0_10();
            s.lines.push_back(with_id_z<LinePlot>(1, 5));
            s.lines.back().opts.visible = false;
            s.scatters.push_back(with_id_z<ScatterPlot>(2, 0));
            const auto d = draw_order(s);
            check(d.size() == 1 && is(d[0], PlotKind::Scatter, 0),
                  "zorder: a hidden object is left out of draw_order too");
        }
    }

    namespace {
        struct ZMessages {
            std::vector<std::string> v;
            MessageHandler           old;
            ZMessages() { old = Figure::set_message_handler([this](std::string_view m) { v.emplace_back(m); }); }
            ~ZMessages() { Figure::set_message_handler(old); }
        };

        // One object of each 2D kind a holder takes, giving their ids.
        template <class H>
        std::vector<ObjectId> make_kinds(H& h, bool with_refs) {
            const std::vector<double> x{ 1.0, 2.0, 3.0 }, y{ 1.0, 2.0, 3.0 }, z{ 0.0, 0.5, 1.0 };
            const std::vector<double> cells{ 0.0, 1.0, 2.0, 3.0 };
            std::vector<ObjectId> ids;
            h.line(x, y);          ids.push_back(h.last_object());
            h.scatter(x, y);       ids.push_back(h.last_object());
            h.scatter_z(x, y, z);  ids.push_back(h.last_object());
            h.bar(x, y);           ids.push_back(h.last_object());
            h.heatmap(cells, 2, 2, { 0.0, 1.0 }, { 0.0, 1.0 }); ids.push_back(h.last_object());
            h.fill(x, y, 0.0);     ids.push_back(h.last_object());
            h.quiver(x, y, y, x);  ids.push_back(h.last_object());
            if constexpr (std::is_same_v<H, Axes>) {
                if (with_refs) {
                    h.axline(1.0); ids.push_back(h.last_object());
                    h.axspan(1.0, 2.0); ids.push_back(h.last_object());
                }
            }
            return ids;
        }
    } // namespace

    template <class H>
    constexpr bool int_zorder_api = std::is_same_v<decltype(&H::set_zorder), bool (H::*)(ObjectId, int)>
                                   && std::is_same_v<decltype(&H::zorder), std::optional<int> (H::*)(ObjectId) const>;

    void test_zorder_api() {
        std::printf("\n[zorder: set_zorder() / zorder(), validation]\n");
        check(int_zorder_api<Axes> && int_zorder_api<Plane2D> && int_zorder_api<PolarAxes> && int_zorder_api<Axes3D>,
              "zorder API: every axes and Plane2D sets and reads int values");
        constexpr bool plot_int = std::is_same_v<decltype(LineOptions::zorder), int>;
        constexpr bool derived_int = std::is_same_v<decltype(Hist2dOptions::zorder), int>;
        check(plot_int && derived_int, "zorder API: both plot and derived options take an int");
        const std::vector<double> x{ 5.0 }, y{ 5.0 }, z{ 0.0 };

        {
            auto fig = Figure::create();
            auto ax  = fig->add_subplot(1, 1, 1);
            const std::vector<ObjectId> ids = make_kinds(*ax, true);
            bool ok = ids.size() == 9;
            for (std::size_t i = 0; ok && i < ids.size(); ++i) {
                const int order = 1 + static_cast<int>(i);
                ok = ax->zorder(ids[i]) == 0 && ax->set_zorder(ids[i], order) && ax->zorder(ids[i]) == order;
            }
            check(ok, "zorder API: set/get round-trips on each of the nine Axes kinds");

            auto fig3 = Figure::create();
            auto ax3  = fig3->add_subplot3d(1, 1, 1);
            auto pl   = ax3->plane(PlaneOrientation::XY, 0.0);
            const std::vector<ObjectId> pids = make_kinds(*pl, false);
            ok = pids.size() == 7;
            for (std::size_t i = 0; ok && i < pids.size(); ++i) {
                const int order = -2 - static_cast<int>(i);
                ok = pl->set_zorder(pids[i], order) && pl->zorder(pids[i]) == order;
            }
            check(ok, "zorder API: set/get round-trips on each kind of a Plane2D");
        }

        {
            auto fig = Figure::create();
            auto ax  = fig->add_subplot(1, 1, 1);
            ax->line(x, y);
            const ObjectId ln = ax->last_object();
            ax->text("t", 1.0, 1.0);
            const ObjectId tx = ax->last_object();
            ax->scatter(x, y);
            const ObjectId sc = ax->last_object();
            ax->remove(sc);

            ZMessages msgs;
            check(!ax->set_zorder(sc, 3) && msgs.v.size() == 1
                      && msgs.v[0].find("Axes::set_zorder") != std::string::npos,
                  "zorder API: a removed id gives false and one message");
            check(!ax->set_zorder(tx, 3) && msgs.v.size() == 2 && !ax->zorder(tx),
                  "zorder API: a text gives false, a message, and no zorder");
            check(!ax->zorder(sc) && !ax->set_zorder(0, 1),
                  "zorder API: nothing for a removed id or id 0");
            check(ax->zorder(ln) == 0, "zorder API: a failed set changes nothing");
        }

        {
            auto fig = Figure::create();
            auto ax = fig->add_subplot_polar(1, 1, 1);
            ax->plot(x, y, { .zorder = -3 });
            const ObjectId ln = ax->last_object();
            check(ax->zorder(ln) == -3 && ax->set_zorder(ln, 4) && ax->zorder(ln) == 4,
                  "zorder API: a polar plot takes and changes a signed zorder");
        }

        {
            // Kept through set_*_data() and through removing a sibling; stack() hands it to every layer.
            auto fig = Figure::create();
            auto ax  = fig->add_subplot(1, 1, 1);
            ax->line(x, y);
            const ObjectId a = ax->last_object();
            ax->line(x, y);
            const ObjectId b = ax->last_object();
            ax->set_zorder(b, 4);
            ax->set_line_data(1, x, y);
            ax->remove(a);
            check(ax->zorder(b) == 4, "zorder API: kept by set_line_data() and by removing another object");

            const std::vector<double> sx{ 0.0, 1.0, 2.0 };
            const std::vector<std::vector<double>> ys{ { 1.0, 1.0, 1.0 }, { 2.0, 2.0, 2.0 } };
            ax->stack(sx, ys, { .zorder = 2 });
            const ObjectId s1 = ax->last_object();
            ax->set_stack_data(0, sx, ys);
            check(ax->stack_count() == 1 && ax->zorder(s1) == 2,
                  "zorder API: a stack takes StackOptions::zorder, kept by set_stack_data()");
        }

        {
            // set_zorder() flips the rendered winner.
            auto render = [&](bool flip) {
                std::shared_ptr<Axes> ax;
                auto fig = figure_0_10(ax);
                ax->scatter(x, y, red_square(40.0f));
                const ObjectId r = ax->last_object();
                ax->scatter_z(x, y, z, purple_square(40.0f));
                if (flip) ax->set_zorder(r, 1);
                return fig->render_rgba();
            };
            const RgbaImage a = render(false), b = render(true);
            check(purples(a) > 800 && reds(a) < 20 && reds(b) > 800 && purples(b) < 20,
                  "zorder API: set_zorder() changes which object paints on top");
        }
    }

    void test_zorder_edit() {
        std::printf("\n[zorder: a Data-panel style edit and its stamp]\n");

        {
            RenderSnapshot3D scene;
            scene.surfaces.push_back(with_id_z<SurfacePlot>(1, -2));
            scene.planes.push_back(with_id_z<PlaneSnapshot>(2, 1));
            AxesEdit3D edit, undo;
            edit.surfaces.push_back({0, SurfaceOptions{.zorder = 3}});
            edit.planes.push_back({0, {}, {}, Plane2DOptions{.zorder = -1}});
            stamp_edit(edit, scene);
            apply_axes3d_edit(scene, edit, &undo);
            check(scene.surfaces[0].opts.zorder == 3 && scene.planes[0].opts.zorder == -1,
                  "3D zorder: Data-panel edits set object and plane groups");
            apply_axes3d_edit(scene, undo);
            check(scene.surfaces[0].opts.zorder == -2 && scene.planes[0].opts.zorder == 1,
                  "3D zorder: undo restores both groups");
            scene.surfaces[0].zorder_stamp = scene.planes[0].zorder_stamp = 5;
            apply_axes3d_edit(scene, edit);
            check(scene.surfaces[0].opts.zorder == -2 && scene.planes[0].opts.zorder == 1,
                  "3D zorder: a caller's set_zorder wins over a stale panel edit");
        }

        RenderSnapshot s = snap_0_10();
        s.lines.push_back(with_id_z<LinePlot>(1, 0));
        LineOptions styled;
        styled.zorder = 5;
        PlotStyleEdit ps{ 0, -1, styled };
        ps.id = 1;

        std::vector<PlotStyleEdit> inv;
        apply_plot_style_edits(s, { ps }, &inv);
        check(s.lines[0].opts.zorder == 5 && inv.size() == 1,
              "zorder edit: a style edit carrying zorder 5 sets it");
        apply_plot_style_edits(s, inv);
        check(s.lines[0].opts.zorder == 0, "zorder edit: its inverse restores the old zorder");

        // A set_zorder() since the panel drew wins, and visible_seen is unaffected.
        s.lines[0].zorder_stamp = 50;
        ps.zorder_seen = 40;
        apply_plot_style_edits(s, { ps });
        check(s.lines[0].opts.zorder == 0,
              "zorder edit: an edit over an older snapshot keeps the program's zorder");
        ps.zorder_seen = 50;
        apply_plot_style_edits(s, { ps });
        check(s.lines[0].opts.zorder == 5, "zorder edit: one over the current snapshot applies");

        s.lines[0].visible_stamp = 60;
        s.lines[0].opts.visible = false;
        LineOptions shown = styled;
        shown.visible = true;
        PlotStyleEdit pv{ 0, -1, shown };
        pv.id = 1;
        pv.visible_seen = 10;
        pv.zorder_seen = 50;
        apply_plot_style_edits(s, { pv });
        check(!s.lines[0].opts.visible, "zorder edit: visible_seen still keeps the program's visible");

        // stamp_edit() records both stamps.
        AxesEdit e;
        e.plot_styles.push_back(PlotStyleEdit{ 0, -1, styled });
        stamp_edit(e, s);
        check(e.plot_styles[0].zorder_seen == 50 && e.plot_styles[0].visible_seen == 60,
              "zorder edit: stamp_edit() records the object's zorder_stamp and visible_stamp");
    }

    namespace {
        constexpr Color kBlue{0.0f, 0.0f, 1.0f, 1.0f};

        // Looking straight down, every interior ray crosses each sheet once.
        ObjectId sheet(Axes3D& ax, double z, Color color, float alpha = 1.0f) {
            const std::vector<double> edge{0.0, 1.0}, h(4, z);
            ax.surface(PlaneOrientation::XY, edge, edge, h, {.color = color, .alpha = alpha, .shading = 0.0f});
            return ax.last_object();
        }

        void test_scene_order() {
            auto fig = Figure::create({.width = 300, .height = 300});
            auto ax = fig->add_subplot3d(1, 1, 1);
            ax->set_view(0.0, 90.0).set_xlim(0, 1).set_ylim(0, 1).set_zlim(0, 1);
            const auto far = sheet(*ax, 0.2, kRed);
            const auto near_id = sheet(*ax, 0.8, kBlue);
            const RgbaImage before = fig->render_rgba();
            const auto opts = SvgExportOptions{}.vectorize();
            const std::string original = fig->render_svg(opts).svg;
            const auto issues = fig->apply_style_yaml(
                "sextant_style: 1\naxes:\n  - cell: 1\n    kind: axes3d\n    surface:\n"
                "      - zorder: 1\n        shading: 0\n");
            check(issues.empty(), "3D zorder: the style file accepts a group");
            // Check the interiors, not the thin strip where projected edges differ.
            const auto raised = fig->render_rgba();
            check(count_rgb(before, 0, 0, 255) > 35000 && reds(raised) > 35000,
                  "3D zorder: a farther opaque sheet covers a nearer sheet in a lower group");
            auto centre_hit = [&] {
                const auto fs = detail::FigureAccess::impl(*fig).build_figure_snapshot();
                const auto layout = compute_figure_layout(fs, 300, 300);
                const auto& proj = layout.cells[0].box3d->proj;
                const auto at = proj.project(0.5, 0.5, 0.5);
                return find_pick3d(*fs.axes[0].snap3d(), proj, at.x, at.y);
            };
            const auto sheet_hit = centre_hit();
            check(sheet_hit && sheet_hit->kind == PickKind::Surface && sheet_hit->object == 0,
                  "3D zorder: pick returns the raised sheet");
            const auto svg = fig->render_svg(opts).svg;
            const auto red = "rgb(255,0,0)", blue = "rgb(0,0,255)";
            check(original.find(red) < original.find(blue) && svg.find(blue) < svg.find(red)
                      && svg.find(red) != std::string::npos,
                  "3D zorder: vector paint order reverses too");
            check(ax->zorder(far) == 1 && ax->zorder(near_id) == 0 && ax->set_zorder(far, 0)
                      && ax->set_zorder(near_id, 0) && same_render(before, fig->render_rgba())
                      && original == fig->render_svg(opts).svg,
                  "3D zorder: explicit zero reproduces default pixels and SVG bytes");

            auto pl = ax->plane(PlaneOrientation::XY, 0.0, {.zorder = 4});
            const auto plane = ax->last_plane();
            const std::vector<double> mid{0.5};
            auto square = red_square(48, -8);
            square.color = Color{0, 1, 0, 1};
            pl->scatter(mid, mid, square);
            ax->text("Upper", 0.5, 0.5, 0.5, {.zorder = 2});
            const auto label = ax->last_object();
            ax->annotate(0.5, 0.5, 0.5, "Lower", 10, 10, {.zorder = -1});
            const auto note = ax->last_object();
            const auto layered = fig->render_svg(opts).svg;
            const auto marker = layered.find("rgb(0,255,0)");
            check(ax->zorder(plane) == 4 && count_rgb(fig->render_rgba(), 0, 255, 0) > 500
                      && layered.find(blue) < marker && marker != std::string::npos,
                  "3D zorder: a plane rises as a unit despite a negative sheet order");
            const auto plane_hit = centre_hit();
            check(plane_hit && plane_hit->kind == PickKind::Scatter && plane_hit->plane == 0,
                  "3D zorder: pick returns the marker on the raised plane");
            check(layered.find("Lower") < layered.find("Upper") && layered.find("Upper") != std::string::npos,
                  "3D zorder: annotations are ordered within the text overlay");
            const auto yaml = fig->style_yaml();
            ax->set_zorder(plane, -3);
            ax->set_zorder(label, 0);
            ax->set_zorder(note, 0);
            check(count_rgb(fig->render_rgba(), 0, 255, 0) == 0,
                  "3D zorder: the plane drops below the opaque sheets");
            pl->set_zorder(pl->last_object(), 0);
            check(fig->apply_style_yaml(yaml).empty()
                      && ax->zorder(plane) == 4 && ax->zorder(label) == 2 && ax->zorder(note) == -1
                      && pl->zorder(pl->last_object()) == -8,
                  "3D zorder: style round trip, plane and its contents independent");
            const auto invalid = fig->apply_style_yaml(
                "sextant_style: 1\naxes:\n  - cell: 1\n    kind: axes3d\n    surface:\n"
                "      - zorder: 2.5\n    planes:\n      - options:\n          zorder: 3.5\n"
                "    text:\n      - text:\n          zorder: -1.5\n");
            check(invalid.size() == 3 && ax->zorder(far) == 0 && ax->zorder(plane) == 4 && ax->zorder(label) == 2,
                  "3D zorder: fractional values are reported without replacing the groups");
            ZMessages messages;
            ax->remove(near_id);
            check(!ax->set_zorder(near_id, 2) && !ax->zorder(near_id) && messages.v.size() == 2,
                  "3D zorder: stale ids warn and fail");
        }

        void test_crossing_sheet_groups() {
            // Looking down on two single-cell sheets, the front sheet changes
            // at x = 0.5, through the interiors of both triangles of each cell.
            Transform3D tf;
            tf.xmin = tf.ymin = tf.zmin = 0;
            tf.xmax = tf.ymax = tf.zmax = 1;
            const Projector3D proj(tf, {.azimuth = 0, .elevation = 90}, {0, 0, 300, 300}, 0.1f);
            RenderSnapshot3D scene;
            SurfacePlot rising;
            rising.u = rising.v = std::vector<double>{0, 1};
            rising.heights = std::vector<double>{0.2, 0.2, 0.8, 0.8};
            rising.opts.alpha = 0.5f;
            rising.opts.color = kRed;
            SurfacePlot falling = rising;
            falling.heights = std::vector<double>{0.8, 0.8, 0.2, 0.2};
            falling.opts.color = kBlue;
            scene.surfaces = {rising, falling};

            const auto triangles = plan_surfaces3d(proj, scene.surfaces);
            auto paint = [&](PaintOrderStats& stats) {
                return plan_scene3d(proj, {}, triangles, {}, {}, {}, {}, {}, {}, &stats, 0, 0, &scene);
            };
            PaintOrderStats together, apart;
            paint(together);
            const char* env = std::getenv("SEXTANT_NEWELL");
            if (!env || std::atoi(env) != 0)
                check(!together.bailed && together.splits > 0,
                      "3D zorder SVG: Newell splits crossing sheets in the same group");

            // Raise the first sheet, reversing call order without changing geometry.
            scene.surfaces[0].opts.zorder = 1;
            const auto order = paint(apart);
            check(!apart.bailed && apart.splits == 0,
                  "3D zorder SVG: crossing sheets in separate groups need no splits");
            std::vector<std::size_t> plots;
            for (const auto& item : order) plots.push_back(triangles.at(item.index).plot);
            check(plots == std::vector<std::size_t>{1, 1, 0, 0},
                  "3D zorder SVG: both lower triangles precede both upper triangles");
        }

        void test_group_rays() {
            auto fig = Figure::create({.width = 300, .height = 300});
            auto ax = fig->add_subplot3d(1, 1, 1);
            ax->set_view(0, 90).set_xlim(0, 1).set_ylim(0, 1).set_zlim(0, 1);
            // An opaque white backdrop, then two groups of two half-opaque sheets.
            // Each ray sees blue over red in the lower, green over black in the upper.
            sheet(*ax, 0.05, Color::White);
            const auto green = sheet(*ax, 0.4, Color{0, 1, 0, 1}, 0.5f);
            sheet(*ax, 0.9, kBlue, 0.5f);
            const auto black = sheet(*ax, 0.2, Color::Black, 0.5f);
            sheet(*ax, 0.7, kRed, 0.5f);
            ax->set_zorder(green, 1);
            ax->set_zorder(black, 1);
            // Back to front: (1,1,1) -> (1,.5,.5) -> (.5,.25,.75)
            // -> (.25,.125,.375) -> (.125,.5625,.1875).
            check(count_rgb(fig->render_rgba({.peel_layers = 2}), 32, 143, 48) > 1000,
                  "3D zorder: each ray gets a fresh peel budget and depth order in each group");

            RenderSnapshot3D s;
            Transform3D tf;
            tf.xmin = tf.ymin = tf.zmin = 0;
            tf.xmax = tf.ymax = tf.zmax = 1;
            const Projector3D proj(tf, {.azimuth = 0, .elevation = 90}, {0, 0, 300, 300}, 0.1f);
            for (const double z : {0.4, 0.9, 0.2}) {
                Scatter3DPlot p;
                p.x = p.y = std::vector<double>{0.5};
                p.z = std::vector<double>{z};
                p.opts.zorder = z > 0.5 ? -1 : 0;
                s.scatter3d.push_back(p);
            }
            PlaneSnapshot pl;
            pl.orient = PlaneOrientation::XY;
            auto hp = heat_0_10(1);
            hp.xrange = hp.yrange = {0, 1};
            hp.data = std::vector<float>{0, 1, 0, 1};
            hp.opts.contours = {0.5};
            pl.sheet.heatmaps.push_back(hp);
            std::vector<PlaneSnapshot> planes{pl, pl};
            planes[0].opts.zorder = 1;
            auto contours = plan_plane_contours(proj, planes, "", nullptr, 0, 0);
            check(contours.size() == 2 && contours[0].plane == 1 && contours[1].plane == 0,
                  "3D zorder: plane contour overlays follow the plane groups");

            const auto at = proj.project(0.5, 0.5, 0.5);
            const auto hit = find_pick3d(s, proj, at.x, at.y);
            const auto hint = find_hint3d(s, proj, at.x, at.y);
            check(hit && hit->object == 0 && hint && hint->text == format_pick3d(s, *hit),
                  "3D zorder: pick and hover choose the nearest hit in the highest group");
        }
    } // namespace

    void test_zorder_render() {
        test_scene_order();
        test_crossing_sheet_groups();
        test_group_rays();
        std::printf("\n[zorder: the raster, SVG, plane, hover and twins paint by zorder]\n");
        const std::vector<double> x{ 5.0 }, y{ 5.0 }, z{ 0.0 };

        // Raster: a heatmap made after a line covers it unless its zorder is lower.
        auto line_and_heat = [&](int heat_z) {
            std::shared_ptr<Axes> ax;
            auto fig = figure_0_10(ax);
            const std::vector<double> lx{ 0.0, 10.0 }, ly{ 5.0, 5.0 };
            const std::vector<double> cells{ 0.0, 0.0, 0.0, 0.0 };
            LineOptions lo;
            lo.color = kRed;
            lo.linewidth = 6.0f;
            ax->line(lx, ly, lo);
            ax->heatmap(cells, 2, 2, { 0.0, 10.0 }, { 0.0, 10.0 }, { .zorder = heat_z });
            return fig->render_rgba();
        };
        check(reds(line_and_heat(0)) < 20 && reds(line_and_heat(-1)) > 300,
              "zorder raster: a heatmap made after a line is under it with zorder -1");

        // SVG: a scatter made first with zorder 1 is written after a later line.
        {
            std::shared_ptr<Axes> ax;
            auto fig = figure_0_10(ax);
            const std::vector<double> lx{ 0.0, 10.0 }, ly{ 5.0, 5.0 };
            ScatterOptions so;
            so.marker = MarkerStyle::Circle;
            so.zorder = 1;
            ax->scatter(x, y, so);
            ax->line(lx, ly);
            const std::string svg = fig->render_svg().svg;
            const auto pl = svg.find("<polyline"), ci = svg.find("<circle");
            check(pl != std::string::npos && ci != std::string::npos && pl < ci,
                  "zorder SVG: a scatter with a higher zorder is written after a later line");
        }

        // A plane: raster and SVG plan.
        {
            auto squares = [&](int scatter_z_z) {
                auto fig = Figure::create({ .width = 360, .height = 320 });
                auto ax = fig->add_subplot3d(1, 1, 1);
                ax->set_xlim(0.0, 10.0).set_ylim(0.0, 10.0).set_zlim(0.0, 10.0);
                auto pl = ax->plane(PlaneOrientation::XY, 0.0);
                pl->scatter(x, y, red_square(60.0f));
                pl->scatter_z(x, y, z, purple_square(60.0f, scatter_z_z));
                return fig->render_rgba();
            };
            const RgbaImage a = squares(0), b = squares(-1);
            check(purples(a) > 300 && reds(a) < 20 && reds(b) > 300 && purples(b) < 20,
                  "zorder plane raster: a lower zorder puts the later square under");

            using Kind = PlaneGeometry::Batch::Kind;
            PlaneSnapshot p;
            LinePlot lp;
            lp.x = std::vector<double>{ 0.0, 10.0 };
            lp.y = std::vector<double>{ 5.0, 5.0 };
            lp.id = 2;
            p.sheet.lines.push_back(lp);
            p.sheet.heatmaps.push_back(heat_0_10(1, 3));
            std::vector<Kind> kinds;
            for (const auto& bt: plane_geometry(p).batches) kinds.push_back(bt.kind);
            check(kinds == std::vector<Kind>{ Kind::Seg, Kind::Heatmap },
                  "zorder plane SVG plan: a heatmap made first with a higher zorder batches last");
        }

        // Hover.
        {
            const CoordTransform tr{0.0, 10.0, 0.0, 10.0, 0.0f, 0.0f, 400.0f, 400.0f, 400.0f, 400.0f};
            auto pick = [&](int line_z, int scatter_z, bool heat) {
                RenderSnapshot s = snap_0_10();
                LinePlot lp;
                lp.x = std::vector<double>{ 5.0 };
                lp.y = std::vector<double>{ 5.0 };
                lp.id = 1;
                lp.opts.zorder = line_z;
                s.lines.push_back(lp);
                ScatterPlot sp;
                sp.x = std::vector<double>{ 5.0 };
                sp.y = std::vector<double>{ 5.0 };
                sp.id = 2;
                sp.opts.zorder = scatter_z;
                s.scatters.push_back(sp);
                if (heat) s.heatmaps.push_back(heat_0_10(3, 100));
                const auto hit = find_pick(s, tr, tr.to_px(5.0), tr.to_py(5.0));
                return hit ? std::optional<PickKind>(hit->kind) : std::nullopt;
            };
            check(pick(0, 0, false) == PickKind::Scatter && pick(1, 0, false) == PickKind::Line,
                  "zorder hover: of equal distances, the topmost by zorder, then by call");
            check(pick(0, 0, true) == PickKind::Scatter,
                  "zorder hover: a point still beats a heatmap whatever its zorder");
        }

        // A twinned cell sorts across layers.
        {
            auto build = [&](int host_z) {
                std::shared_ptr<Axes> ax;
                auto fig = figure_0_10(ax);
                auto twin = ax->twinx();
                twin->set_ylim(0.0, 10.0);
                twin->scatter_z(x, y, z, purple_square(60.0f));
                ax->scatter(x, y, red_square(60.0f, host_z));
                return fig->render_rgba();
            };
            const RgbaImage a = build(0), b = build(-1);
            check(reds(a) > 300 && purples(a) < 20 && purples(b) > 300 && reds(b) < 20,
                  "zorder twins: a host object made later goes under a twin's by zorder");
        }

        // The legend keeps call order.
        {
            RenderSnapshot s = snap_0_10();
            LinePlot lp;
            lp.id = 1;
            lp.opts.name = "first";
            lp.opts.zorder = 9;
            s.lines.push_back(lp);
            ScatterPlot sp;
            sp.id = 2;
            sp.opts.name = "second";
            sp.opts.zorder = -9;
            s.scatters.push_back(sp);
            const auto e = collect_legend_entries(s);
            check(e.size() == 2 && e[0].name == "first" && e[1].name == "second",
                  "zorder legend: entries stay in call order");
        }
    }
} // namespace lt
