// Axis scales on an Axes3D: the setters and their refusals, Transform3D placing
// data through the scale, auto limits worked out in scale space, log ticks on the
// box, the panel's edit lane and the style file; and per point kind (scatter3d,
// line3d, surface, surface_tri) a render whose pixels sit where the log scale,
// not the linear one, puts them. Part of sextant_layout_test.
#include "layout_test.h"
#include "axis_limits.h"
#include "figure_impl.h"
#include "figure_export.h"

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace lt {
    using namespace sextant;

    namespace {
        bool near(double a, double b, double rel = 1e-9) {
            return std::fabs(a - b) <= rel * std::max(1.0, std::max(std::fabs(a), std::fabs(b)));
        }

        template <class F>
        bool throws(F f) {
            try {
                f();
            } catch (const std::invalid_argument&) {
                return true;
            }
            return false;
        }

        AxisScale log10s() { return make_axis_scale(Scale::Log, {}); }

        std::shared_ptr<const FigureSnapshot> snap_of(Figure& fig) {
            auto& fi = detail::FigureAccess::impl(fig);
            fi.apply_edits_and_publish();
            return fi.snapshot_box.load();
        }

        std::vector<double> values(const std::vector<Tick>& t) {
            std::vector<double> v;
            for (const Tick& k: t) v.push_back(k.value);
            return v;
        }

        // A snapshot with one 3D cell over fixed limits and the given scales.
        FigureSnapshot fixed(double x0, double x1, double y0, double y1, double z0, double z1,
                             AxisScale xs, AxisScale ys, AxisScale zs) {
            FigureSnapshot fs = make_snapshot3d(1, 1, 1);
            RenderSnapshot3D* s = fs.axes[0].snap3d();
            s->xmin = x0;
            s->xmax = x1;
            s->ymin = y0;
            s->ymax = y1;
            s->zmin = z0;
            s->zmax = z1;
            s->xlim_auto = s->ylim_auto = s->zlim_auto = false;
            s->xscale = xs;
            s->yscale = ys;
            s->zscale = zs;
            return fs;
        }
    } // namespace

    void test_scale3d_api() {
        std::printf("\n[3D scales: setters, read-back, refusals]\n");

        auto fig = Figure::create({.width = 400, .height = 300});
        auto ax = fig->add_subplot3d(1, 1, 1);
        check(ax->xscale() == Scale::Linear && ax->yscale() == Scale::Linear && ax->zscale() == Scale::Linear,
              "3D scale: every axis starts Linear");
        ax->set_zscale(Scale::Log);
        ax->set_xscale(Scale::Symlog, {.linthresh = 2.0});
        check(ax->zscale() == Scale::Log && ax->xscale() == Scale::Symlog && ax->yscale() == Scale::Linear,
              "3D scale: each axis reads back its own scale");
        {
            const auto s = snap_of(*fig);
            const RenderSnapshot3D& r = *s->axes[0].snap3d();
            check(r.zscale.kind == Scale::Log && r.xscale.kind == Scale::Symlog && r.xscale.linthresh == 2.0,
                  "3D scale: the snapshot carries the scale and its options");
        }

        check(throws([&] { ax->set_yscale(Scale::Log, {.base = 1.0}); }),
              "3D scale: a base <= 1 throws, as in 2D");
        check(throws([&] { ax->set_yscale(Scale::Symlog, {.linthresh = 0.0}); }),
              "3D scale: a linthresh <= 0 throws");
        check(throws([&] { ax->set_yscale(Scale::Symlog, {.linscale = -1.0}); }),
              "3D scale: a linscale <= 0 throws");
        check(ax->yscale() == Scale::Linear, "3D scale: a refused call changes nothing");

        check(throws([&] { ax->set_zlim(0.0, 10.0); }), "3D scale: on log, a limit at 0 throws");
        check(throws([&] { ax->set_zlim(10.0, -1.0); }), "3D scale: and an inverted pair with an end <= 0");
        check(!throws([&] { ax->set_zlim(100.0, 1.0); }), "3D scale: an inverted pair above 0 is accepted on log");
        check(!throws([&] { ax->set_xlim(-5.0, 5.0); }), "3D scale: symlog takes limits through 0");

        // A set limit the new scale can't place goes back to automatic.
        auto fig2 = Figure::create({.width = 400, .height = 300});
        auto ax2 = fig2->add_subplot3d(1, 1, 1);
        ax2->set_xlim(-1.0, 10.0);
        ax2->set_xscale(Scale::Log);
        {
            const auto s = snap_of(*fig2);
            check(s->axes[0].snap3d()->xlim_auto, "3D scale: switching to log drops limits it can't place");
        }
        ax2->set_ylim(2.0, 20.0);
        ax2->set_yscale(Scale::Log);
        {
            const auto s = snap_of(*fig2);
            const RenderSnapshot3D& r = *s->axes[0].snap3d();
            check(!r.ylim_auto && r.ymin == 2.0 && r.ymax == 20.0, "3D scale: and keeps limits it can");
        }
    }

    void test_scale3d_transform() {
        std::printf("\n[3D scales: data -> box through the scale]\n");

        Transform3D tf{1.0, 1000.0, 1.0, 100.0, -10.0, 10.0, BoxAspect{}};
        tf.xs = log10s();
        tf.ys = log10s();
        tf.zs = make_axis_scale(Scale::Symlog, {.linthresh = 1.0, .linscale = 1.0});
        check(near(tf.box_x(1.0), -0.5) && near(tf.box_x(1000.0), 0.5) && near(tf.box_x(10.0), -0.5 + 1.0 / 3.0),
              "3D scale: a log axis places each decade an equal share of the box");
        check(near(tf.box_y(10.0), 0.0), "3D scale: the geometric middle is the box centre");
        check(near(tf.box_z(0.0), 0.0) && near(tf.box_z(-10.0), -0.5), "3D scale: symlog is odd about 0");
        check(near(tf.data_x(tf.box_x(37.0)), 37.0) && near(tf.data_z(tf.box_z(-3.5)), -3.5),
              "3D scale: data -> box -> data is the identity (the hover inverse)");
        check(tf.box_x(-1.0) < -1.0,
              "3D scale: a value <= 0 on log falls off the box, never onto it");

        Transform3D inv = tf;
        std::swap(inv.xmin, inv.xmax);
        check(near(inv.box_x(1000.0), -0.5) && near(inv.box_x(10.0), 0.5 - 1.0 / 3.0),
              "3D scale: inverted limits on log run the decades the other way");

        // A stated camera: eye on +x, ortho, a 200 px frame, no margin, so box y is
        // px x = 100 + 200 by and box z is px y = 100 - 200 bz.
        Transform3D t2{0.0, 1.0, 1.0, 100.0, 1.0, 1000.0, BoxAspect{}};
        t2.ys = log10s();
        t2.zs = log10s();
        Camera3D cam;
        cam.azimuth = 0.0;
        cam.elevation = 0.0;
        const Projector3D p(t2, cam, PlotRect{0.0f, 0.0f, 200.0f, 200.0f}, 0.0f);
        const Px3 q = p.project(0.5, 10.0, 100.0);
        check(near_px(q.x, 100.0f) && near_px(q.y, 100.0f - 200.0f / 6.0f),
              "3D scale: (y=10, z=100) on log projects to the hand-computed pixel (100, 66.7)");

        // box_affine: the GPU's affine map, fed scale-space positions about the
        // anchor, agrees with to_box.
        const double lo[3] = {0.0, 1.0, 1.0}, hi[3] = {1.0, 100.0, 1000.0};
        const Vec3 a = scale_anchor(t2, lo, hi);
        float sc[3], off[3];
        p.box_affine(a, sc, off);
        const double sy = t2.sy(10.0) - a.y, sz = t2.sz(100.0) - a.z;
        check(near(sc[1] * sy + off[1], t2.box_y(10.0), 1e-6) && near(sc[2] * sz + off[2], t2.box_z(100.0), 1e-6),
              "3D scale: the upload's affine map lands where to_box does");
    }

    void test_scale3d_limits() {
        std::printf("\n[3D scales: automatic limits in scale space]\n");

        FigureSnapshot fs = make_snapshot3d(1, 1, 1);
        RenderSnapshot3D* s = fs.axes[0].snap3d();
        s->xscale = s->zscale = log10s();
        Scatter3DPlot p;
        p.x = {1.0, 1000.0};
        p.y = {0.0, 1.0};
        p.z = {10.0, 100.0};
        s->scatter3d.push_back(p);
        const ResolvedLimits3D r = resolve_limits(*s);
        // x spans three decades: padded by 5% of that, 0.15 decade each side.
        check(near(r.xmin, std::pow(10.0, -0.15)) && near(r.xmax, std::pow(10.0, 3.15)),
              "3D scale: auto limits pad in decades on log (10^-0.15 .. 10^3.15)");
        check(near(r.zmin, std::pow(10.0, 0.95)) && near(r.zmax, std::pow(10.0, 2.05)),
              "3D scale: one decade pads 0.05 decade");
        check(near(r.ymin, -0.05) && near(r.ymax, 1.05), "3D scale: a Linear axis pads as before");

        Scatter3DPlot neg = p;
        neg.x = {-5.0, 1.0, 100.0};
        neg.y = {0.0, 1.0, 0.5};
        neg.z = {10.0, 100.0, 50.0};
        s->scatter3d = {neg};
        const ResolvedLimits3D rn = resolve_limits(*s);
        check(near(rn.xmin, std::pow(10.0, -0.1)) && near(rn.xmax, std::pow(10.0, 2.1)),
              "3D scale: a value <= 0 on log is left out of the limits");

        RenderSnapshot3D empty;
        empty.zscale = log10s();
        const ResolvedLimits3D re = resolve_limits(empty);
        check(re.zmin == 1.0 && re.zmax == 10.0 && re.xmin == 0.0 && re.xmax == 1.0,
              "3D scale: an empty log axis shows 1..10, a Linear one 0..1");

        RenderSnapshot3D bad;
        bad.xscale = log10s();
        bad.xmin = -1.0;
        bad.xmax = 5.0;
        bad.xlim_auto = false;
        const ResolvedLimits3D rb = resolve_limits(bad);
        check(rb.xmin > 0.0 && rb.xmax > rb.xmin, "3D scale: set limits the scale can't place read as automatic");
    }

    void test_scale3d_ticks() {
        std::printf("\n[3D scales: ticks on the box]\n");

        const FigureSnapshot fs = fixed(1.0, 1000.0, 0.0, 1.0, 1.0, 1e4, log10s(), {}, log10s());
        const FigureLayout lay = compute_figure_layout(fs, 480, 400);
        const Box3DLayout& b = *lay.cells[0].box3d;
        check(values(b.xticks) == std::vector<double>{1.0, 10.0, 100.0, 1000.0},
              "3D scale: a log x axis ticks at the decades");
        check(values(b.zticks) == std::vector<double>{1.0, 10.0, 100.0, 1000.0, 1e4},
              "3D scale: so does z");
        bool powers = !b.xticks.empty();
        for (const Tick& t: b.xticks)
            powers = powers && (t.label.find("10^{") != std::string::npos || t.label == "1" || t.label == "10" ||
                                t.label == "100" || t.label == "1000");
        check(powers, "3D scale: log labels are powers of the base, 2D's formatter");
        check(b.yticks.size() >= 3 && b.yticks.front().label.find("10^") == std::string::npos,
              "3D scale: a Linear axis beside it keeps plain ticks");

        const Box3DPlan plan = plan_box3d(b.proj, *fs.axes[0].snap3d(), b.xticks, b.yticks, b.zticks);
        const Transform3D& tf = b.proj.transform();
        check(near(tf.box_x(10.0) - tf.box_x(1.0), tf.box_x(1000.0) - tf.box_x(100.0)),
              "3D scale: the decade ticks sit evenly along the edge");
        check(!plan.grid.empty() && !plan.tick_marks.empty(), "3D scale: the box draws grid and marks for them");

        // Linear stays as it was.
        const FigureSnapshot lin = fixed(0.0, 1.0, 0.0, 1.0, 0.0, 1.0, {}, {}, {});
        const FigureLayout ll = compute_figure_layout(lin, 480, 400);
        check(values(ll.cells[0].box3d->xticks) == values(compute_figure_layout(make_snapshot3d(1, 1, 1), 480, 400)
                                                               .cells[0].box3d->xticks),
              "3D scale: a Linear 0..1 axis ticks as before");
    }

    void test_scale3d_edit() {
        std::printf("\n[3D scales: the panel's edit and its undo; the style file]\n");

        auto fig = Figure::create({.width = 480, .height = 360});
        auto ax = fig->add_subplot3d(1, 1, 1);
        const std::vector<double> x{1.0, 2.0, 3.0}, y{1.0, 10.0, 100.0}, z{5.0, 50.0, 500.0};
        ax->scatter3d(x, y, z);
        auto& fi = detail::FigureAccess::impl(*fig);
        const auto s0 = fi.host_frame();
        const std::string before = render_figure_svg(*s0, 480, 360);

        fi.edit_box.update3d(1, [](AxesEdit3D& e) {
            e.zscale = make_axis_scale(Scale::Log, {});
            e.yscale = make_axis_scale(Scale::Symlog, {.linthresh = 3.0});
        });
        FigureEdits inv;
        const auto s1 = fi.host_frame(&inv);
        const RenderSnapshot3D& r1 = *s1->axes[0].snap3d();
        const std::string edited = render_figure_svg(*s1, 480, 360);
        check(r1.zscale.kind == Scale::Log && r1.yscale.kind == Scale::Symlog && r1.yscale.linthresh == 3.0,
              "3D scale: the panel's edit reaches the snapshot");
        check(edited != before, "3D scale: and changes the picture");
        check(inv.per_axes3d.size() == 1 && inv.per_axes3d[0].second.zscale &&
              inv.per_axes3d[0].second.zscale->kind == Scale::Linear,
              "3D scale: the inverse holds the old scale");
        const FigureEdits redo = fi.apply_edits(inv);
        check(render_figure_svg(*fi.snapshot_box.load(), 480, 360) == before, "3D scale: undo restores the picture");
        fi.apply_edits(redo);
        check(render_figure_svg(*fi.snapshot_box.load(), 480, 360) == edited, "3D scale: redo re-does it");
        fi.apply_edits_and_publish();
        check(ax->zscale() == Scale::Log && ax->yscale() == Scale::Symlog,
              "3D scale: the journal replays the edit onto the live axes");

        // Style file: the scales travel and write back the same.
        const std::string text = fig->style_yaml();
        check(text.find("zscale") != std::string::npos, "3D scale: the style file writes the scales");
        auto fig2 = Figure::create({.width = 480, .height = 360});
        auto ax2 = fig2->add_subplot3d(1, 1, 1);
        ax2->scatter3d(x, y, z);
        const auto msgs = fig2->apply_style_yaml(text);
        check(msgs.empty(), "3D scale: the file applies clean");
        for (const std::string& m: msgs) std::printf("    %s\n", m.c_str());
        check(ax2->zscale() == Scale::Log && ax2->yscale() == Scale::Symlog && fig2->style_yaml() == text,
              "3D scale: and round-trips");
        check(same_render(fig->render_rgba(), fig2->render_rgba()), "3D scale: the two figures draw the same");
    }

    // ---- Per kind: rendered pixels sit where the log scale puts them.
    namespace {
        constexpr int RW = 400, RH = 400;

        bool red_at(const RgbaImage& img, float x, float y) {
            const int xi = static_cast<int>(std::lround(x)), yi = static_cast<int>(std::lround(y));
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int px = xi + dx, py = yi + dy;
                    if (px < 0 || py < 0 || px >= img.width || py >= img.height) continue;
                    const std::uint8_t* p = &img.pixels[(static_cast<std::size_t>(py) * img.width + px) * 4];
                    if (p[0] > p[1] + 40 && p[0] > p[2] + 40) return true;
                }
            return false;
        }

        // Eye on +x, ortho, z log 1..1000, x and y linear 0..1, no panes or grid.
        std::shared_ptr<Figure> log_z_fig(std::shared_ptr<Axes3D>& ax) {
            auto fig = Figure::create({.width = RW, .height = RH});
            ax = fig->add_subplot3d(1, 1, 1);
            Camera3D cam;
            cam.azimuth = 0.0;
            cam.elevation = 0.0;
            ax->set_camera(cam);
            Box3DStyle bs;
            bs.panes = false;
            ax->set_box_style(bs);
            ax->grid(false);
            ax->set_xticks(std::vector<double>{}).set_yticks(std::vector<double>{}).set_zticks(std::vector<double>{});
            ax->set_xlim(0.0, 1.0).set_ylim(0.0, 1.0).set_zscale(Scale::Log).set_zlim(1.0, 1000.0);
            return fig;
        }

        // Red where the log scale puts (y, z) and not where a linear z would.
        void check_placed(Figure& fig, double y, double z, const char* what) {
            const auto s = snap_of(fig);
            const FigureLayout lay = compute_figure_layout(*s, RW, RH);
            const Projector3D& proj = lay.cells[0].box3d->proj;
            const RgbaImage img = fig.render_rgba({.dpi = 96.0f});
            const Px3 at = proj.project(0.5, y, z);
            const Transform3D& tf = proj.transform();
            const double lin_bz = -0.5 + (z - 1.0) / 999.0;
            const Px3 lin = proj.project_box({tf.box_x(0.5), tf.box_y(y), lin_bz});
            check(red_at(img, at.x, at.y), (std::string(what) + ": drawn where the log scale puts it").c_str());
            check(!red_at(img, lin.x, lin.y), (std::string(what) + ": not where a linear z would").c_str());
        }
    } // namespace

    void test_scatter3d_log() {
        std::printf("\n[3D scales: scatter3d on a log axis]\n");
        std::shared_ptr<Axes3D> ax;
        auto fig = log_z_fig(ax);
        const std::vector<double> x{0.5}, y{0.5}, z{100.0};
        ax->scatter3d(x, y, z, {.color = Color::Red, .size = 12.0f});
        check_placed(*fig, 0.5, 100.0, "scatter3d");
    }

    void test_line3d_log() {
        std::printf("\n[3D scales: line3d on a log axis]\n");
        std::shared_ptr<Axes3D> ax;
        auto fig = log_z_fig(ax);
        const std::vector<double> x{0.5, 0.5}, y{0.2, 0.8}, z{100.0, 100.0};
        ax->line3d(x, y, z, {.color = Color::Red, .linewidth = 4.0f});
        check_placed(*fig, 0.5, 100.0, "line3d");
    }

    void test_surface3d_log() {
        std::printf("\n[3D scales: surface on a log axis]\n");
        std::shared_ptr<Axes3D> ax;
        auto fig = log_z_fig(ax);
        // A sheet facing the eye: u = y, v = z, heights = x.
        const std::vector<double> u{0.2, 0.8}, v{10.0, 100.0}, h{0.5, 0.5, 0.5, 0.5};
        ax->surface(PlaneOrientation::YZ, u, v, h, {.color = Color::Red});
        check_placed(*fig, 0.5, std::sqrt(1000.0), "surface");
    }

    void test_surface_tri_log() {
        std::printf("\n[3D scales: surface_tri on a log axis]\n");
        std::shared_ptr<Axes3D> ax;
        auto fig = log_z_fig(ax);
        const std::vector<double> x{0.5, 0.5, 0.5, 0.5}, y{0.2, 0.8, 0.2, 0.8}, z{10.0, 10.0, 100.0, 100.0};
        const std::vector<std::uint32_t> tri{0, 1, 3, 0, 3, 2};
        ax->surface_tri(x, y, z, tri, {.color = Color::Red});
        check_placed(*fig, 0.5, std::sqrt(1000.0), "surface_tri");
    }
} // namespace lt
