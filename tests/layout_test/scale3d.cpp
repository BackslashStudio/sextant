// Axis scales on an Axes3D: the setters and their refusals, Transform3D placing
// data through the scale, auto limits worked out in scale space, log ticks on the
// box, the panel's edit lane and the style file; and per kind (scatter3d, line3d,
// surface, surface_tri, bar3d, error bars, quiver3d, planes) a check that it sits
// where the log scale, not the linear one, puts it, and that a value the log axis
// can't place is dropped or stands on the axis' low end; minor ticks and the
// tick format. Part of sextant_layout_test.
#include "layout_test.h"
#include "axis_limits.h"
#include "figure_impl.h"
#include "figure_export.h"
#include "axis_placement.h"
#include "hint.h"
#include "heatmap_tri_geometry.h"
#include "renderer/bar3d.h"
#include "renderer/error_bar3d.h"
#include "renderer/plane2d.h"
#include "renderer/line3d.h"
#include "renderer/quiver3d.h"
#include "renderer/scatter3d.h"
#include "renderer/surface.h"
#include "renderer/surface_tri.h"
#include "ticker.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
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

        // Same camera, but the y and reversed z spans exceed double's range.
        const Transform3D wide{1e308, 1.5e308, -1e308, 1e308, 1e308, -1e308, BoxAspect{}};
        const Projector3D wp(wide, cam, p.frame(), 0.0f);
        const Px3 pt = wp.project(1.25e308, 5e307, 5e307);
        check(near_px(pt.x, 150.0f) && near_px(pt.y, 150.0f) && wide.box_y(1e308) == 0.5 && wide.box_z(-1e308) == 0.5,
              "3D scale: overflowing spans project interior points and far ends in both directions");
        check(wide.data_y(0.0) == 0.0 && wide.data_z(0.5) == -1e308 &&
              std::fabs(wide.data_y(0.25) / 1e308 - 0.5) < 1e-12,
              "3D scale: the hover inverse interpolates across overflowing spans");
        const auto factors = wide.box_scales();
        check(std::fabs(factors[1] * 1e308 - 0.5) < 1e-12 && std::fabs(factors[2] * 1e308 + 0.5) < 1e-12,
              "3D scale: box-space normal factors retain the sign of an overflowing span");
        const double low[3] = {1e308, 0.0, 0.0}, high[3] = {1.5e308, 1e308, 1e308};
        wp.box_affine(scale_anchor(wide, low, high), sc, off);
        check(near(off[0], 0.0) && near(off[1], 0.25) && near(off[2], -0.25),
              "3D scale: large same-sign anchors and overflowing spans give finite box offsets");
        const BufferFrame3D buffer(wide, low, high);
        std::vector<float> vertex;
        buffer.append(vertex, {1.5e308, 7.5e307, 2.5e307});
        buffer.affine(wp, sc, off);
        check(near(vertex[0] * sc[0] + off[0], 0.5, 1e-6) && near(vertex[1] * sc[1] + off[1], 0.375, 1e-6)
              && near(vertex[2] * sc[2] + off[2], -0.125, 1e-6),
              "3D scale: packed vertices match box coordinates on offset and reversed axes");
        const Transform3D zoom{-1e-10, 1e-10, 0, 1, 0, 1, BoxAspect{}};
        const Projector3D zp(zoom, cam, p.frame(), 0.0f);
        const double left[] = {-1e30, 0, 0}, right[] = {1e30, 0, 0};
        const BufferFrame3D large(zoom, left, right);
        large.affine(zp, sc, off);
        vertex.clear();
        large.append(vertex, {5e-11, 0, 0});
        check(near(vertex[0] * sc[0] + off[0], 0.25, 1e-6),
              "3D scale: zooming into a large dataset keeps the centre and nearby points visible");

        RenderSnapshot3D snap;
        snap.axes_style.yaxis_z = AxisPosition::Mid;
        const auto plan = plan_box3d(wp, snap, {}, {{5e307, "tick"}}, {});
        check(plan.tick_marks.size() == 1 && near_px(plan.tick_marks[0].xy[0], 150.0f) &&
              near_px(plan.tick_marks[0].xy[1], 100.0f),
              "3D scale: a tick on a Mid axis lies on the box centre line despite overflowing spans");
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

        Scatter3DPlot gap = p;
        gap.x = {1.0, 1000.0, std::numeric_limits<double>::infinity()};
        gap.y = {0.0, 1.0, 1000.0};
        gap.z = {10.0, 100.0, 1e9};
        s->scatter3d = {gap};
        const auto rg = resolve_limits(*s);
        check(rg.xmax == r.xmax && rg.ymax == r.ymax && rg.zmax == r.zmax,
              "3D scale: an infinite coordinate excludes the point from all three axes");

        Scatter3DPlot errors = p;
        errors.y = {0.0, 1e308};
        errors.err.cap_lo[1] = std::vector<double>{0, 1e308};
        errors.err.box_lo[1] = std::vector<double>{0, 2e307};
        const auto ext = auto_scale3d({}, {}, {}, {errors}, {}, {}, 0.0);
        check(near(ext.ymax, 1.2e308), "3D limits: overflowing cap does not hide a finite box endpoint");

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
        const auto opts = SvgExportOptions{}.vectorize();
        const std::string before = render_figure_svg(*s0, 480, 360, opts);

        fi.edit_box.update3d(1, [](AxesEdit3D& e) {
            e.zscale = make_axis_scale(Scale::Log, {});
            e.yscale = make_axis_scale(Scale::Symlog, {.linthresh = 3.0});
        });
        FigureEdits inv;
        const auto s1 = fi.host_frame(&inv);
        const RenderSnapshot3D& r1 = *s1->axes[0].snap3d();
        const std::string edited = render_figure_svg(*s1, 480, 360, opts);
        check(r1.zscale.kind == Scale::Log && r1.yscale.kind == Scale::Symlog && r1.yscale.linthresh == 3.0,
              "3D scale: the panel's edit reaches the snapshot");
        check(edited != before, "3D scale: and changes the picture");
        check(inv.per_axes3d.size() == 1 && inv.per_axes3d[0].second.zscale &&
              inv.per_axes3d[0].second.zscale->kind == Scale::Linear,
              "3D scale: the inverse holds the old scale");
        const FigureEdits redo = fi.apply_edits(inv);
        check(render_figure_svg(*fi.snapshot_box.load(), 480, 360, opts) == before, "3D scale: undo restores the picture");
        fi.apply_edits(redo);
        check(render_figure_svg(*fi.snapshot_box.load(), 480, 360, opts) == edited, "3D scale: redo re-does it");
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

        // A scale the setter would refuse (base 1) is reported and leaves the axis as it was.
        std::string bad = text;
        const std::size_t zs = bad.find("zscale");
        // The default base (10) isn't written: add one after the kind.
        const std::size_t kp = bad.find("kind:", zs);
        const std::size_t eol = kp == std::string::npos ? kp : bad.find('\n', kp);
        const std::size_t bp = eol;
        if (zs != std::string::npos && eol != std::string::npos)
            bad.insert(eol + 1, std::string(kp - bad.rfind('\n', kp) - 1, ' ') + "base: 1\n");
        auto fig3 = Figure::create({.width = 480, .height = 360});
        auto ax3 = fig3->add_subplot3d(1, 1, 1);
        ax3->scatter3d(x, y, z);
        const auto msgs3 = fig3->apply_style_yaml(bad);
        check(bp != std::string::npos && !msgs3.empty() && ax3->zscale() == Scale::Linear,
              "3D scale: a file's scale the setter would refuse (base 1) is reported, not applied");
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
            bs.pane_xy = bs.pane_yz = bs.pane_zx = false;
            ax->set_box_style(bs);
            ax->grid(false);
            ax->set_xticks(std::vector<double>{}).set_yticks(std::vector<double>{}).set_zticks(std::vector<double>{});
            ax->set_xlim(0.0, 1.0).set_ylim(0.0, 1.0).set_zscale(Scale::Log).set_zlim(1.0, 1000.0);
            return fig;
        }

        // Bright where a viridis 1 sits, dark where a 0 does (the default colormap).
        bool bright_at(const RgbaImage& img, float x, float y) {
            const int xi = static_cast<int>(std::lround(x)), yi = static_cast<int>(std::lround(y));
            if (xi < 0 || yi < 0 || xi >= img.width || yi >= img.height) return false;
            return img.pixels[(static_cast<std::size_t>(yi) * img.width + xi) * 4 + 1] > 180;
        }
        bool dark_at(const RgbaImage& img, float x, float y) {
            const int xi = static_cast<int>(std::lround(x)), yi = static_cast<int>(std::lround(y));
            if (xi < 0 || yi < 0 || xi >= img.width || yi >= img.height) return false;
            const std::uint8_t* p = &img.pixels[(static_cast<std::size_t>(yi) * img.width + xi) * 4];
            return p[1] < 80 && p[2] > 40; // viridis 0 is (68, 1, 84)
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

    void test_bar3d_log() {
        std::printf("\n[3D scales: bar3d on a log axis]\n");
        std::shared_ptr<Axes3D> ax;
        auto fig = log_z_fig(ax);
        // Base 0 (the default) on log z 1..1000: the bar stands on the floor.
        const std::vector<double> u{0.5}, v{0.5}, h{100.0};
        ax->bar3d(PlaneOrientation::XY, u, v, h, {.color = Color::Red});

        const auto s = snap_of(*fig);
        const FigureLayout lay = compute_figure_layout(*s, RW, RH);
        const Projector3D& proj = lay.cells[0].box3d->proj;
        const Transform3D& tf = proj.transform();
        const Bar3DPlot& b = s->axes[0].snap3d()->bars3d[0];
        double lo[3], hi[3];
        bar3d_placed_bounds(b, 0, tf, lo, hi);
        check(lo[2] == 1.0 && hi[2] == 100.0, "bar3d log: a base of 0 stands on the axis' low end (1), the tip at 100");
        Bar3DFace f[6];
        bar3d_faces(b, 0, tf, f);
        double zmin = 1e300;
        for (const Bar3DFace& face: f)
            for (const Vec3& p: face.p) zmin = std::min(zmin, p.z);
        check(zmin == 1.0, "bar3d log: no face reaches below the floor");

        const RgbaImage img = fig->render_rgba({.dpi = 96.0f});
        const Px3 mid = proj.project(0.5, 0.5, 10.0);     // a third of the way up on log
        const Px3 low = proj.project(0.5, 0.5, 1.5);
        const Px3 over = proj.project(0.5, 0.5, 300.0);   // above the tip
        check(red_at(img, mid.x, mid.y) && red_at(img, low.x, low.y),
              "bar3d log: drawn from the floor to z = 100 as the log scale places them");
        check(!red_at(img, over.x, over.y), "bar3d log: nothing above the tip");
        float depth = 0.0f;
        check(bar3d_ray_hit(b, 0, proj, mid.x, mid.y, depth) && !bar3d_ray_hit(b, 0, proj, over.x, over.y, depth),
              "bar3d log: hover meets the bar where it is drawn");
    }

    void test_errorbar3d_log() {
        std::printf("\n[3D scales: error bars on a log axis]\n");
        std::shared_ptr<Axes3D> ax;
        auto fig = log_z_fig(ax);
        // Point 0 at z = 10: its low end (10 - 20) is not on a log axis, its high end is 100.
        // Point 1 at z = -1 is off the box, and so are its bars (its high end, 4, included).
        const std::vector<double> x{0.5, 0.5}, y{0.5, 0.5}, z{10.0, -1.0};
        const std::vector<double> lo{20.0, 0.5}, hi{90.0, 5.0};
        ax->scatter3d(x, y, z, ErrorBar3D{.z_cap_lo = lo, .z_cap_hi = hi}, {.color = Color::Red});
        const std::vector<double> lo2{5.0, 0.5};
        ax->scatter3d(x, y, z, ErrorBar3D{.z_cap_lo = lo2, .z_cap_hi = hi}, {.color = Color::Red});

        const auto s = snap_of(*fig);
        const FigureLayout lay = compute_figure_layout(*s, RW, RH);
        const Projector3D& proj = lay.cells[0].box3d->proj;
        const Transform3D& tf = proj.transform();
        std::vector<ErrorBar3DPiece> cut, whole;
        errorbar3d_pieces(proj, s->axes[0].snap3d()->scatter3d[0], 0, cut);
        errorbar3d_pieces(proj, s->axes[0].snap3d()->scatter3d[1], 1, whole);

        bool only_p0 = !cut.empty(), in_range = true, reaches_hi = false;
        const double b10 = tf.box_z(10.0), b100 = tf.box_z(100.0);
        for (const ErrorBar3DPiece& p: cut) {
            only_p0 = only_p0 && p.point == 0;
            for (int i = 0; i < 2; ++i) {
                in_range = in_range && p.p[i].z >= b10 - 1e-9 && p.p[i].z <= b100 + 1e-9;
                reaches_hi = reaches_hi || std::fabs(p.p[i].z - b100) < 1e-9;
            }
        }
        check(only_p0, "errorbar3d log: a point a log axis can't place has no bars");
        check(in_range && reaches_hi, "errorbar3d log: the whisker runs from the point to its high end (100), mapped");
        check(cut.size() < whole.size(), "errorbar3d log: an end <= 0 is dropped (no low half, no low cap)");
    }

    void test_quiver3d_log() {
        std::printf("\n[3D scales: quiver3d on a log axis]\n");
        std::shared_ptr<Axes3D> ax;
        auto fig = log_z_fig(ax);
        // Arrow 0 runs 10 -> 100 on log z; arrow 1's tail (z = -5) is not on the axis.
        const std::vector<double> x{0.5, 0.5}, y{0.5, 0.5}, z{10.0, -5.0};
        const std::vector<double> u{0.0, 0.0}, v{0.0, 0.0}, w{90.0, 50.0};
        Quiver3DOptions qo;
        qo.amp = 1.0;
        qo.color = Color::Red;
        ax->quiver3d(x, y, z, u, v, w, qo);

        const auto s = snap_of(*fig);
        const FigureLayout lay = compute_figure_layout(*s, RW, RH);
        const Projector3D& proj = lay.cells[0].box3d->proj;
        const Transform3D& tf = proj.transform();
        std::vector<Quiver3DArrow> arrows;
        quiver3d_arrows(proj, s->axes[0].snap3d()->quivers3d[0], 0, arrows);
        check(arrows.size() == 1 && arrows[0].arrow == 0, "quiver3d log: an arrow with an end <= 0 is not drawn");
        if (arrows.size() == 1 && arrows[0].points == 7) {
            check(std::fabs(arrows[0].p[3].z - tf.box_z(100.0)) < 1e-9,
                  "quiver3d log: the tip lands where the log scale puts z = 100");
        } else {
            check(false, "quiver3d log: one full arrow");
        }
        const RgbaImage img = fig->render_rgba({.dpi = 96.0f});
        const Px3 mid = proj.project(0.5, 0.5, std::sqrt(1000.0) * 0.9);
        const Px3 lin = proj.project_box({tf.box_x(0.5), tf.box_y(0.5), -0.5 + (95.0 - 1.0) / 999.0 * 0.5});
        check(red_at(img, mid.x, mid.y) && !red_at(img, lin.x, lin.y),
              "quiver3d log: the shaft is drawn where the log scale places it");
    }

    void test_plane2d_log() {
        std::printf("\n[3D scales: planes on a log axis]\n");
        // ---- Offset through the scale; one a log axis can't place stands on its low end.
        {
            Transform3D tf;
            tf.xmin = 1.0;
            tf.xmax = 1000.0;
            tf.xs = log10s();
            const PlaneRaster r = plane_raster(tf, PlaneOrientation::YZ, 100.0, 64);
            check(r.offset == 100.0 && near(tf.box_x(r.p[0].x), 2.0 / 3.0 - 0.5),
                  "plane log: a YZ plane at x = 100 stands two thirds along a log x 1..1000");
            check(plane_raster(tf, PlaneOrientation::YZ, 0.0, 64).offset == 1.0 &&
                  plane_raster(tf, PlaneOrientation::YZ, -3.0, 64).offset == 1.0,
                  "plane log: an offset <= 0 stands on the axis' low end");
            const PlaneRaster xy = plane_raster(tf, PlaneOrientation::XY, 0.5, 64);
            check(xy.tr.xs == tf.xs && xy.tr.ys.linear(), "plane log: the sheet keeps the parent's in-plane scales");
        }

        // ---- A YZ plane at x = 0.5 under log z 1..1000, eye on +x: cell edges on the decades.
        std::shared_ptr<Axes3D> ax;
        auto fig = log_z_fig(ax);
        auto pl = ax->plane(PlaneOrientation::YZ, 0.5);
        pl->heatmap_rec(std::vector<double>{0, 1, 0}, std::vector<double>{0.2, 0.8},
                        std::vector<double>{1, 10, 100, 1000});
        const auto s = snap_of(*fig);
        const FigureLayout lay = compute_figure_layout(*s, RW, RH);
        const Projector3D& proj = lay.cells[0].box3d->proj;
        const RgbaImage img = fig->render_rgba({.dpi = 96.0f});
        auto at = [&](double z) { return proj.project(0.5, 0.5, z); };
        const Px3 r0 = at(std::sqrt(10.0)), r1 = at(std::pow(10.0, 1.5)), r2 = at(std::pow(10.0, 2.5));
        check(dark_at(img, r0.x, r0.y) && bright_at(img, r1.x, r1.y) && dark_at(img, r2.x, r2.y),
              "plane log PNG: each decade row is drawn on its own third of the box");

        check(plane_image_matches(*s, RW, RH), "plane log SVG: the mesh image has one row per decade");

        // ---- An even heatmap on the log axis: cells even in data, so uneven on the box.
        std::shared_ptr<Axes3D> ax2;
        auto fig2 = log_z_fig(ax2);
        auto pl2 = ax2->plane(PlaneOrientation::YZ, 0.5);
        pl2->heatmap(std::vector<double>{0, 1, 0}, {0.2, 0.8}, {1.0, 1000.0}, 1, 3);
        const auto s2 = snap_of(*fig2);
        const FigureLayout lay2 = compute_figure_layout(*s2, RW, RH);
        const Projector3D& proj2 = lay2.cells[0].box3d->proj;
        const RgbaImage img2 = fig2->render_rgba({.dpi = 96.0f});
        // Rows 1..334, 334..667, 667..1000: z = 200 in row 0, 500 in row 1, 800 in row 2.
        const Px3 q0 = proj2.project(0.5, 0.5, 200.0), q1 = proj2.project(0.5, 0.5, 500.0),
                  q2 = proj2.project(0.5, 0.5, 800.0);
        check(dark_at(img2, q0.x, q0.y) && bright_at(img2, q1.x, q1.y) && dark_at(img2, q2.x, q2.y),
              "plane log PNG: an even heatmap's rows follow the scale");
        check(plane_image_matches(*s2, RW, RH), "plane log SVG: even data rows occupy unequal image heights");
        auto tilted = *s2;
        tilted.axes[0].snap3d()->camera.projection = Projection::Perspective;
        tilted.axes[0].snap3d()->camera.elevation = 25;
        check(plane_image_matches(tilted, RW, RH), "plane log SVG: log rows survive the perspective warp");

        // A large image straddling the log domain.
        std::shared_ptr<Axes3D> ax3;
        auto fig3 = log_z_fig(ax3);
        auto pl3 = ax3->plane(PlaneOrientation::YZ, 0.5);
        const int n = 150;
        std::vector<double> big(static_cast<std::size_t>(n) * n);
        for (int i = 0; i < n; ++i)
            for (int j = 0; j < n; ++j) big[static_cast<std::size_t>(i) * n + j] = j < n / 3 ? 0.0 : 1.0;
        // Its range starts at 0: only the visible decades (1..1000) are sampled.
        pl3->heatmap(big, {0.2, 0.8}, {0.0, 1000.0}, n, n);
        const auto s3 = snap_of(*fig3);
        const FigureLayout lay3 = compute_figure_layout(*s3, RW, RH);
        const std::vector<PlanePlanItem> plan3 = plan_planes3d(lay3.cells[0].box3d->proj, s3->axes[0].snap3d()->planes);
        check(plan3.size() == 1 && plan3[0].form == PlanePlanItem::Form::Image &&
              plan3[0].warning.empty() && plane_image_matches(*s3, RW, RH),
              "plane log SVG: a large image samples only the visible range without a warning");
        if (plan3.size() == 1) {
            const Projector3D& p3 = lay3.cells[0].box3d->proj;
            const float span = p3.project(0.5, 0.2, 1.0).y - p3.project(0.5, 0.2, 1000.0).y;
            check(std::fabs(plan3[0].matrix[3] - span) < 1.0f,
                  "plane log SVG: the resampled image spans only the visible decades");
        }
    }


    namespace {
        // An XY plane at z = 0 under log x 1..1000, seen from above.
        std::shared_ptr<Figure> log_x_plane_fig(std::shared_ptr<Axes3D>& ax, std::shared_ptr<Plane2D>& pl) {
            auto fig = Figure::create({.width = RW, .height = RH});
            ax = fig->add_subplot3d(1, 1, 1);
            Camera3D cam;
            cam.azimuth = -90.0;
            cam.elevation = 89.0;
            ax->set_camera(cam);
            ax->set_xscale(Scale::Log).set_xlim(1.0, 1000.0).set_ylim(0.0, 1.0).set_zlim(-1.0, 1.0);
            pl = ax->plane(PlaneOrientation::XY, 0.0);
            return fig;
        }

        struct PlaneCase {
            std::shared_ptr<const FigureSnapshot> snap;
            FigureLayout lay;
            const Projector3D& proj() const { return lay.cells[0].box3d->proj; }
            const RenderSnapshot3D& s3() const { return *snap->axes[0].snap3d(); }
            std::vector<PlanePlanItem> plan() const { return plan_planes3d(proj(), s3().planes); }
        };

        PlaneCase plane_case(Figure& fig) {
            PlaneCase c{snap_of(fig), {}};
            c.lay = compute_figure_layout(*c.snap, RW, RH);
            return c;
        }
    } // namespace

    // A plane's SVG contents and its picking on a log in-plane axis are
    // laid out in the plane's scale space, as its raster and 2D are.
    void test_plane2d_log_contents() {
        std::printf("\n[3D scales: plane contents on a log in-plane axis (SVG and picking)]\n");
        using V = std::vector<double>;

        // ---- Error caps: their pixel sizes are even in decades, not 1000/400 data units.
        {
            std::shared_ptr<Axes3D> ax;
            std::shared_ptr<Plane2D> pl;
            auto fig = log_x_plane_fig(ax, pl);
            const V x{1.0, 100.0}, y{0.5, 0.5}, e{0.1, 0.1};
            pl->line(x, y, ErrorBar{.y_cap_lo = e, .y_cap_hi = e}, {.linewidth = 1.0f});
            const PlaneCase c = plane_case(*fig);
            const float lo = c.proj().project(1.0, 0.5, 0.0).x, hi = c.proj().project(1000.0, 0.5, 0.0).x;
            bool inside = true;
            std::size_t n = 0;
            for (const PlanePlanItem& it: c.plan())
                for (const auto& st: it.strokes)
                    for (std::size_t i = 0; i < st.xy.size(); i += 2, ++n)
                        inside = inside && st.xy[i] > lo - 20.0f && st.xy[i] < hi + 20.0f;
            check(n > 0 && inside, "plane log SVG: error caps at x = 1 stay a few pixels wide");
        }
        {
            // A cap's width is pixels of the plane's raster, so a point far outside
            // the limits (widening the sheet's own bounds) leaves it alone.
            const auto cap_width = [](bool far) {
                std::shared_ptr<Axes3D> ax;
                std::shared_ptr<Plane2D> pl;
                auto fig = log_x_plane_fig(ax, pl);
                const V x{100.0, 100.0}, y{0.4, 0.6}, e{0.05, 0.05};
                pl->line(x, y, ErrorBar{.y_cap_lo = e, .y_cap_hi = e}, {.linewidth = 1.0f});
                if (far) pl->line(V{1e-6, 1e9}, V{0.5, 0.5});
                const PlaneCase c = plane_case(*fig);
                const float x0 = c.proj().project(100.0, 0.5, 0.0).x;
                float w = 0.0f;
                for (const PlanePlanItem& it: c.plan())
                    for (const auto& st: it.strokes)
                        for (std::size_t i = 0; i < st.xy.size(); i += 2)
                            if (std::fabs(st.xy[i + 1] - c.proj().project(100.0, 0.5, 0.0).y) < 200.0f &&
                                std::fabs(st.xy[i] - x0) < 50.0f)
                                w = std::max(w, std::fabs(st.xy[i] - x0));
                return w;
            };
            const float alone = cap_width(false), with_far = cap_width(true);
            check(alone > 1.5f && std::fabs(alone - with_far) < 0.05f,
                  "plane log SVG: a cap's width is the raster's pixels, not the sheet's extent");
        }

        // ---- Quiver: an arrow's shape is pixels in scale space, so one doubling x
        // looks the same in any decade, and lies between its tail and tip.
        {
            std::shared_ptr<Axes3D> ax;
            std::shared_ptr<Plane2D> pl;
            auto fig = log_x_plane_fig(ax, pl);
            pl->quiver(V{2.0, 200.0}, V{0.3, 0.7}, V{2.0, 200.0}, V{0.0, 0.0}, {.amp = 1.0});
            const PlaneCase c = plane_case(*fig);
            // Each arrow's vertex offsets from its tail, sorted.
            auto offsets = [&](double x0, double y) {
                const Px3 t = c.proj().project(x0, y, 0.0), h = c.proj().project(2.0 * x0, y, 0.0);
                std::vector<float> d;
                bool between = true;
                for (const PlanePlanItem& it: c.plan())
                    for (const auto& poly: it.polys)
                        for (std::size_t i = 0; i + 1 < poly.xy.size(); i += 2)
                            if (std::fabs(poly.xy[i + 1] - t.y) < 30.0f) {
                                between = between && poly.xy[i] > t.x - 1.0f && poly.xy[i] < h.x + 1.0f;
                                d.push_back(poly.xy[i] - t.x);
                            }
                std::sort(d.begin(), d.end());
                return std::pair{d, between && !d.empty() && std::fabs(d.back() - (h.x - t.x)) < 1.0f};
            };
            const auto [d0, ok0] = offsets(2.0, 0.3);
            const auto [d1, ok1] = offsets(200.0, 0.7);
            bool same = d0.size() == d1.size() && !d0.empty();
            for (std::size_t i = 0; same && i < d0.size(); ++i) same = std::fabs(d0[i] - d1[i]) < 0.5f;
            check(ok0 && ok1, "plane log SVG: an arrow x -> 2x lies between its tail and tip, its point at 2x");
            check(same, "plane log SVG: arrows doubling x in different decades have the same shape");
        }

        // ---- Fill: where the curves cross is found in scale space (x = 10^1.5, not 500.5).
        {
            std::shared_ptr<Axes3D> ax;
            std::shared_ptr<Plane2D> pl;
            auto fig = log_x_plane_fig(ax, pl);
            pl->fill(V{1.0, 1000.0}, V{0.0, 1.0}, V{1.0, 0.0});
            const PlaneCase c = plane_case(*fig);
            const Px3 cross = c.proj().project(std::pow(10.0, 1.5), 0.5, 0.0);
            bool found = false;
            for (const PlanePlanItem& it: c.plan())
                for (const auto& poly: it.polys)
                    for (std::size_t i = 0; i + 1 < poly.xy.size(); i += 2)
                        found = found || (std::fabs(poly.xy[i] - cross.x) < 0.5f &&
                                          std::fabs(poly.xy[i + 1] - cross.y) < 0.5f);
            check(found, "plane log SVG: a fill's crossing sits at the scale-space midpoint");

            // Picked as drawn: at x = 100 the band spans y 1/3..2/3 (linear: 0.1..0.9).
            const Px3 in = c.proj().project(100.0, 0.5, 0.0), out = c.proj().project(100.0, 0.2, 0.0);
            const auto hin = find_pick3d(c.s3(), c.proj(), in.x, in.y, nullptr, 2.0f);
            const auto hout = find_pick3d(c.s3(), c.proj(), out.x, out.y, nullptr, 2.0f);
            check(hin && hin->kind == PickKind::Fill && hin->plane == 0 && (!hout || hout->kind != PickKind::Fill),
                  "plane log pick: a fill is hit where the log scale draws it");
        }

        // ---- A polygon: picked through the plane's scales.
        {
            std::shared_ptr<Axes3D> ax;
            std::shared_ptr<Plane2D> pl;
            auto fig = log_x_plane_fig(ax, pl);
            // Hypotenuse (1, 1) -> (1000, 0): at x = 100 it is at y = 1/3 (linear: 0.9).
            pl->shape_poly(V{1.0, 1000.0, 1.0}, V{0.0, 0.0, 1.0});
            const PlaneCase c = plane_case(*fig);
            const Px3 in = c.proj().project(100.0, 0.2, 0.0), out = c.proj().project(100.0, 0.5, 0.0);
            const auto hin = find_pick3d(c.s3(), c.proj(), in.x, in.y, nullptr, 2.0f);
            const auto hout = find_pick3d(c.s3(), c.proj(), out.x, out.y, nullptr, 2.0f);
            check(hin && hin->kind == PickKind::Poly && (!hout || hout->kind != PickKind::Poly),
                  "plane log pick: a polygon is hit where the log scale draws it");
        }
        {
            // A vertex at x = -1 is clipped to the log floor in the drawing: the
            // area left of x = 10 still draws, and is still hit.
            std::shared_ptr<Axes3D> ax;
            std::shared_ptr<Plane2D> pl;
            auto fig = log_x_plane_fig(ax, pl);
            pl->shape_poly(V{-1.0, 10.0, 10.0}, V{0.5, 0.0, 1.0});
            const PlaneCase c = plane_case(*fig);
            const Px3 in = c.proj().project(5.0, 0.5, 0.0), out = c.proj().project(20.0, 0.5, 0.0);
            const auto hin = find_pick3d(c.s3(), c.proj(), in.x, in.y, nullptr, 2.0f);
            const auto hout = find_pick3d(c.s3(), c.proj(), out.x, out.y, nullptr, 2.0f);
            check(hin && hin->kind == PickKind::Poly && (!hout || hout->kind != PickKind::Poly),
                  "plane log pick: a polygon with a vertex log clips is hit where it draws");
        }

        // ---- heatmap_tri: resampled even in decades; under orthographic one exact <image>.
        {
            std::shared_ptr<Axes3D> ax;
            std::shared_ptr<Plane2D> pl;
            auto fig = log_x_plane_fig(ax, pl);
            const V x{1.0, 1000.0, 1.0, 1000.0}, y{0.0, 0.0, 1.0, 1.0}, v{0.0, 3.0, 0.0, 3.0};
            const std::vector<std::uint32_t> tri{0, 1, 3, 0, 3, 2};
            pl->heatmap_tri(x, y, v, tri, {.vmin = 0.0f, .vmax = 3.0f});
            const PlaneCase c = plane_case(*fig);
            const HeatmapTriPlot& tp = c.s3().planes[0].sheet.heatmap_tris[0];
            const HeatmapPlot g = heatmap_tri_grid(tp, 30, log10s(), AxisScale{});
            check(g.mesh() && near(g.x_edge(10), 10.0, 1e-9) && near(g.x_edge(20), 100.0, 1e-9),
                  "plane log heatmap_tri: the resampled cells are even in decades");
            // The value grows with log10 x, as drawn: the cell over x = 10 holds ~1.
            const int col = static_cast<int>(g.col_at(std::pow(10.0, 1.05)));
            check(col == 10 && std::fabs(g.data[static_cast<std::size_t>(col) * 30 + 15] - 1.05) < 0.06,
                  "plane log heatmap_tri: a cell's value is the one interpolated in scale space");
            const std::vector<PlanePlanItem> plan = c.plan();
            check(plan.size() == 1 && plan[0].form == PlanePlanItem::Form::Image && plan[0].warning.empty(),
                  "plane log SVG: an orthographic heatmap_tri is one <image>, no warning");
            const HeatmapPlot lin = heatmap_tri_grid(tp, 30);
            check(!lin.mesh() && lin.xrange.lo == 1.0 && lin.xrange.hi == 1000.0,
                  "heatmap_tri grid: linear scales keep an even grid without edges");
        }
        {
            // A vertex no triangle draws (decades off, NaN) does not spread the
            // grid, and the grid stops at the plane's limits.
            std::shared_ptr<Axes3D> ax;
            std::shared_ptr<Plane2D> pl;
            auto fig = log_x_plane_fig(ax, pl);
            const double nan = std::numeric_limits<double>::quiet_NaN();
            const V x{100.0, 1e5, 100.0, 1e5, 1e-300}, y{0.0, 0.0, 1.0, 1.0, 0.5}, v{0.0, 3.0, 0.0, 3.0, nan};
            const std::vector<std::uint32_t> tri{0, 1, 3, 0, 3, 2};
            pl->heatmap_tri(x, y, v, tri, {.vmin = 0.0f, .vmax = 3.0f});
            const PlaneCase c = plane_case(*fig);
            const HeatmapTriPlot& tp = c.s3().planes[0].sheet.heatmap_tris[0];
            CoordTransform view{};
            view.xmin = 1.0; view.xmax = 1000.0; view.ymin = 0.0; view.ymax = 1.0;
            const HeatmapPlot g = heatmap_tri_grid(tp, 30, log10s(), AxisScale{}, &view);
            check(g.mesh() && near(g.x_edge(0), 100.0, 1e-6) && near(g.x_edge(30), 1000.0, 1e-6),
                  "plane log heatmap_tri: the grid spans the drawn triangles inside the limits");
            const std::vector<PlanePlanItem> plan = c.plan();
            bool ink = false;
            if (plan.size() == 1 && plan[0].form == PlanePlanItem::Form::Image)
                for (std::size_t i = 3; i < plan[0].rgba.size(); i += 4) ink = ink || plan[0].rgba[i] > 0;
            check(ink, "plane log SVG: a heatmap_tri with a far unused vertex still shows");
        }

        // ---- contourf of log10 x: band edges on the half decades, in the PNG and the SVG.
        {
            std::shared_ptr<Axes3D> ax;
            std::shared_ptr<Plane2D> pl;
            auto fig = log_x_plane_fig(ax, pl);
            V cx, cy{0.0, 1.0}, cz;
            for (int i = 0; i <= 30; ++i) cx.push_back(std::pow(10.0, i / 10.0));
            for (double xv: cx) cz.insert(cz.end(), cy.size(), std::log10(xv));
            pl->contour(cx, cy, cz, {.levels = {0.0, 1.0, 2.0, 3.0}, .filled = true, .cmap = Colormap::Gray});
            const PlaneCase c = plane_case(*fig);
            const std::vector<PlanePlanItem> plan = c.plan();
            check(plan.size() == 1 && plan[0].form == PlanePlanItem::Form::Image && plan[0].warning.empty(),
                  "plane log SVG: an orthographic contourf is one <image>, no warning");
            if (plan.size() == 1 && plan[0].form == PlanePlanItem::Form::Image) {
                // The band 1..2 is texels from 1/3 to 2/3 across the image.
                const PlanePlanItem& it = plan[0];
                auto texel = [&](double f) {
                    const int col = std::clamp(static_cast<int>(f * it.cols), 0, it.cols - 1);
                    return it.rgba[(static_cast<std::size_t>(it.rows / 2) * it.cols + col) * 4];
                };
                check(texel(0.323) != texel(0.343) && texel(0.343) == texel(0.657) && texel(0.657) != texel(0.677),
                      "plane log SVG: a contourf band 1..2 spans the decade 10..100");
            }
        }
    }

    void test_scale3d_drops() {
        std::printf("\n[3D scales: what a log axis can't place widens nothing, draws nothing, picks nothing]\n");

        // ---- Automatic limits.
        {
            auto limits = [](auto plot) {
                auto f = Figure::create({.width = 400, .height = 400});
                auto a = f->add_subplot3d(1, 1, 1);
                a->set_zscale(Scale::Log);
                plot(*a);
                return resolve_limits(*snap_of(*f)->axes[0].snap3d());
            };
            // A bar with base 0 on log z: the tip still widens the axis.
            const ResolvedLimits3D r = limits([](Axes3D& a) {
                a.bar3d(PlaneOrientation::XY, std::vector<double>{0.5}, std::vector<double>{0.5},
                        std::vector<double>{100.0});
            });
            check(r.zmax >= 100.0, "3D scale limits: a bar whose base log can't place keeps its tip in");

            // The bars of a point log can't place widen nothing.
            const ResolvedLimits3D re = limits([](Axes3D& a) {
                const std::vector<double> x{0.5, 0.5}, y{0.5, 0.5}, z{10.0, -1.0};
                const std::vector<double> lo{1.0, 0.0}, hi{10.0, 5000.0};
                a.scatter3d(x, y, z, ErrorBar3D{.z_cap_lo = lo, .z_cap_hi = hi});
            });
            check(re.zmax < 1000.0, "3D scale limits: the bars of a point log can't place widen nothing");

            // An arrow with an end log can't place widens nothing, its other end (5000) included.
            const ResolvedLimits3D rq = limits([](Axes3D& a) {
                const std::vector<double> x{0.5, 0.5}, y{0.5, 0.5}, z{10.0, 5000.0};
                const std::vector<double> u{0.0, 0.0}, v{0.0, 0.0}, w{90.0, -6000.0};
                Quiver3DOptions qo;
                qo.amp = 1.0;
                a.quiver3d(x, y, z, u, v, w, qo);
            });
            check(rq.zmax < 1000.0 && rq.zmin > 1.0, "3D scale limits: an arrow log can't place widens nothing");

            // A surface sample whose height log can't place is left out, its u and v too.
            const ResolvedLimits3D rs = limits([](Axes3D& a) {
                a.surface(PlaneOrientation::XY, std::vector<double>{0.0, 1.0, 5.0}, std::vector<double>{0.0, 1.0},
                          std::vector<double>{10.0, 100.0, 10.0, 100.0, -1.0, -1.0});
            });
            // u = 5 holds only heights log can't place: x stops near 1.
            check(rs.zmin > 5.0 && rs.zmax < 200.0 && rs.xmax < 3.0, "3D scale limits: a surface sample log can't place is left out");
        }

        // ---- Drawn and picked: scatter, line, surface, surface_tri, quiver.
        std::shared_ptr<Axes3D> ax;
        auto fig = log_z_fig(ax);
        const std::vector<double> sx{0.5, 0.5}, sy{0.3, 0.7}, sz{100.0, -1.0};
        ax->scatter3d(sx, sy, sz, {.color = Color::Red, .size = 12.0f});
        // 10 -> 100 -> -1 -> 100: only the first segment stays.
        const std::vector<double> lx{0.5, 0.5, 0.5, 0.5}, ly{0.1, 0.2, 0.3, 0.4}, lz{10.0, 100.0, -1.0, 100.0};
        ax->line3d(lx, ly, lz, {.color = Color::Red});
        const std::vector<double> u{0.2, 0.5, 0.8}, v{10.0, 100.0};
        ax->surface(PlaneOrientation::YZ, u, v, std::vector<double>{0.5, 0.5, 0.5, 0.5, 0.5, 0.5});
        const std::vector<double> mx{0.5, 0.5, 0.5, 0.5}, my{0.2, 0.8, 0.2, 0.8}, mz{10.0, 10.0, -1.0, 100.0};
        const std::vector<std::uint32_t> tri{0, 1, 3, 0, 3, 2};
        ax->surface_tri(mx, my, mz, tri);
        const std::vector<double> qx{0.5}, qy{0.9}, qz{10.0}, qu{0.0}, qv{0.0}, qw{-50.0};
        Quiver3DOptions qo;
        qo.amp = 1.0;
        ax->quiver3d(qx, qy, qz, qu, qv, qw, qo);

        const auto s = snap_of(*fig);
        const FigureLayout lay = compute_figure_layout(*s, RW, RH);
        const Projector3D& proj = lay.cells[0].box3d->proj;
        const RenderSnapshot3D& s3 = *s->axes[0].snap3d();

        const auto marks = plan_scatter3d(proj, s3.scatter3d);
        check(marks.size() == 1, "3D scale draw: a scatter point log can't place has no marker");
        check(plan_lines3d(proj, s3.lines3d).size() == 1,
              "3D scale draw: a line breaks at a vertex log can't place (both its segments go)");

        // The surface's u (y) and v (z) on a linear and log axis; set one height <= 0
        // on a second surface with log on its height axis.
        std::shared_ptr<Axes3D> axs;
        auto figs = log_z_fig(axs);
        const std::vector<double> su{0.2, 0.5, 0.8}, sv{0.2, 0.8};
        axs->surface(PlaneOrientation::XY, su, sv, std::vector<double>{10.0, 10.0, 10.0, 10.0, 10.0, 10.0});
        axs->surface(PlaneOrientation::XY, su, sv, std::vector<double>{10.0, 10.0, 10.0, 10.0, 10.0, -1.0});
        const auto ss = snap_of(*figs);
        const FigureLayout lays = compute_figure_layout(*ss, RW, RH);
        const Projector3D& projs = lays.cells[0].box3d->proj;
        const RenderSnapshot3D& ss3 = *ss->axes[0].snap3d();
        const std::size_t whole = plan_surfaces3d(projs, {ss3.surfaces[0]}).size();
        const std::size_t cut = plan_surfaces3d(projs, {ss3.surfaces[1]}).size();
        check(whole > 0 && cut * 2 == whole, "3D scale draw: a surface cell with a corner log can't place is not drawn");
        check(plan_surface_tri3d(proj, s3.surface_tri).size() == 1,
              "3D scale draw: a surface_tri face with a corner log can't place is not drawn");

        std::vector<Quiver3DArrow> arrows;
        quiver3d_arrows(proj, s3.quivers3d[0], 0, arrows);
        check(arrows.empty(), "3D scale draw: an arrow whose head log can't place is not drawn");
        const Px3 tail = proj.project(0.5, 0.9, 10.0);
        const auto qhit = find_pick3d(s3, proj, tail.x, tail.y, nullptr, 5.0f);
        check(!qhit || qhit->kind != PickKind::Quiver3D, "3D scale pick: an arrow not drawn is not picked");

        // The GPU picture still shows the scatter point log can place.
        const RgbaImage img = fig->render_rgba({.dpi = 96.0f});
        const Px3 at = proj.project(0.5, 0.3, 100.0);
        check(red_at(img, at.x, at.y), "3D scale draw: the points log can place are drawn where it puts them");

        // ---- Mid on a log axis is the middle of the box, in decades.
        const AxisCoord3D mid = place_axis3d(AxisPosition::Mid, std::nullopt, 1.0, 1000.0, log10s());
        check(near(mid.at.pos, std::sqrt(1000.0)), "3D scale: Mid on log 1..1000 is 10^1.5");
        const AxisCoord3D inv = place_axis3d(AxisPosition::Auto, std::optional<double>{2.5}, 10.0, 0.0);
        check(inv.at.pos == 2.5, "3D axis: a pin inside inverted limits stays");
    }

    void test_scale3d_minor() {
        std::printf("\n[3D minor ticks and minor grid]\n");

        // Log x 1..1000, Linear y, log z 1..100, on an empty box.
        const auto make = [](int w, int h, const AxesStyle& st, std::optional<GridOptions> grid) {
            auto fig = Figure::create({.width = w, .height = h});
            auto ax = fig->add_subplot3d(1, 1, 1);
            ax->set_xscale(Scale::Log).set_zscale(Scale::Log);
            ax->set_xlim(1.0, 1000.0).set_ylim(0.0, 1.0).set_zlim(1.0, 100.0);
            ax->set_axes_style(st);
            if (grid) ax->grid(true, *grid);
            return fig;
        };
        struct Box {
            std::shared_ptr<const FigureSnapshot> snap;
            MinorTicks3D minors;
            Box3DPlan plan;
            std::size_t marks(int a) const {
                return (a < 2 ? plan.minor_begin[a + 1] : plan.minor_marks.size()) - plan.minor_begin[a];
            }
        };
        const auto box = [](Figure& fig, int w, int h) {
            Box r;
            r.snap = snap_of(fig);
            const FigureLayout lay = compute_figure_layout(*r.snap, w, h);
            const Box3DLayout& b = *lay.cells[0].box3d;
            r.minors = b.minors;
            r.plan = plan_box3d(b.proj, *r.snap->axes[0].snap3d(), b.xticks, b.yticks, b.zticks, b.minors);
            return r;
        };
        const auto len = [](const Box3DPlan::Poly& p) {
            return std::hypot(p.xy[2] - p.xy[0], p.xy[3] - p.xy[1]);
        };

        const Box def = box(*make(640, 520, {}, std::nullopt), 640, 520);
        std::vector<double> want;
        for (double d: {1.0, 10.0, 100.0})
            for (int m = 2; m <= 9; ++m) want.push_back(m * d);
        bool on_want = def.minors.x.size() == want.size();
        for (std::size_t i = 0; on_want && i < want.size(); ++i) on_want = near(def.minors.x[i], want[i]);
        check(on_want, "3D minor: a log 1..1000 edge has minors at 2..9 x 10^k");
        check(def.minors.z.size() == 16 && def.minors.y.empty(),
              "3D minor: by default on for log, off for Linear");
        check(def.marks(0) == 24 && def.marks(1) == 0 && def.marks(2) == 16,
              "3D minor: one mark per minor on each edge, none on the Linear one");
        bool lengths = !def.plan.minor_marks.empty() && !def.plan.tick_marks.empty();
        for (const auto& p: def.plan.minor_marks) lengths = lengths && std::fabs(len(p) - 2.5) < 1e-3;
        check(lengths && std::fabs(len(def.plan.tick_marks.front()) - 5.0) < 1e-3,
              "3D minor: marks are minor_tick_length long, majors tick_length");
        check(def.plan.minor_grid.empty(), "3D minor: no minor grid without the grid's minor");

        // Overrides: off on log x, on for Linear y, z's own length.
        AxesStyle st;
        st.minor_xticks = false;
        st.minor_yticks = true;
        st.minor_ztick_length = 7.0f;
        const Box ov = box(*make(640, 520, st, std::nullopt), 640, 520);
        bool between = !ov.minors.y.empty();
        for (double v: ov.minors.y)
            between = between && v > 0.0 && v < 1.0 && std::fabs(v * 5.0 - std::round(v * 5.0)) > 1e-6;
        check(ov.minors.x.empty() && ov.marks(0) == 0, "3D minor: minor_xticks = false turns a log edge's off");
        check(between && ov.marks(1) == ov.minors.y.size(),
              "3D minor: minor_yticks = true gives a Linear edge minors between its majors");
        bool zlen = ov.marks(2) == 16;
        for (std::size_t i = ov.plan.minor_begin[2]; i < ov.plan.minor_marks.size(); ++i)
            zlen = zlen && std::fabs(len(ov.plan.minor_marks[i]) - 7.0) < 1e-3;
        check(zlen && std::fabs(len(ov.plan.minor_marks[ov.plan.minor_begin[1]]) - 2.5) < 1e-3,
              "3D minor: minor_ztick_length sets z's minors only");
        AxesStyle hidden;
        hidden.show_zticks = false;
        check(box(*make(640, 520, hidden, std::nullopt), 640, 520).marks(2) == 0,
              "3D minor: show_zticks = false hides z's minor marks too");

        // The minor grid: each axis' minors on the two panes it lies in, under the majors.
        GridOptions g;
        g.minor = true;
        g.minor_color = {1.0f, 0.0f, 0.0f, 1.0f};
        auto gfig = make(640, 520, {}, g);
        const Box gr = box(*gfig, 640, 520);
        check(gr.plan.minor_grid.size() == 2 * (24 + 16), "3D minor: the minor grid rules both panes of each axis");
        check(gr.plan.grid.size() == box(*make(640, 520, {}, GridOptions{}), 640, 520).plan.grid.size(),
              "3D minor: the major grid is unchanged by it");
        g.linestyle = LineStyle::None;
        check(box(*make(640, 520, {}, g), 640, 520).plan.minor_grid.empty(), "3D minor: a None grid draws no minors");

        // Labels thin on a small box; minor marks do not.
        const Box tiny = box(*make(200, 170, {}, std::nullopt), 200, 170);
        check(tiny.plan.tick_labels.size() < tiny.plan.tick_marks.size() && tiny.marks(0) == 24 && tiny.marks(2) == 16,
              "3D minor: labels thin to fit the edge, minor marks never");

        // Both outputs draw them.
        const auto opts = SvgExportOptions{}.vectorize();
        const std::string svg_on = render_figure_svg(*gr.snap, 640, 520, opts);
        const std::string svg_off = render_figure_svg(*box(*make(640, 520, {}, GridOptions{}), 640, 520).snap,
                                                      640, 520, opts);
        const auto count_of = [](const std::string& hay, const std::string& needle) {
            int n = 0;
            for (std::size_t p = hay.find(needle); p != std::string::npos; p = hay.find(needle, p + 1)) ++n;
            return n;
        };
        check(count_of(svg_on, "<polyline") - count_of(svg_off, "<polyline") ==
                  static_cast<int>(gr.plan.minor_grid.size()),
              "3D minor: every minor grid line reaches the SVG");
        check(count_of(svg_off, "<polyline") >= static_cast<int>(def.plan.minor_marks.size() + def.plan.tick_marks.size()),
              "3D minor: minor marks reach the SVG");
        AxesStyle no_minor;
        no_minor.minor_xticks = no_minor.minor_zticks = false;
        const GridOptions red_minor{.minor = true, .minor_color = {1.0f, 0.0f, 0.0f, 1.0f}};
        auto fig_on = make(640, 520, {}, red_minor);
        auto fig_off = make(640, 520, no_minor, red_minor);
        const auto red = [](const std::vector<std::uint8_t>& px) {
            int n = 0;
            for (std::size_t i = 0; i + 3 < px.size(); i += 4)
                if (px[i] > 200 && px[i + 1] < 120 && px[i + 2] < 120) ++n;
            return n;
        };
        check(red(fig_on->render_rgba().pixels) > 200 && red(fig_off->render_rgba().pixels) == 0,
              "3D minor: the PNG draws the minor grid in minor_color, and none with the minors off");

        // ---- A huge base has no minors (2 .. base-1 per decade would be ink); base 100 still has 98.
        const auto minors = [](double base, double hi) {
            return scale_minor_ticks(1.0, hi, make_axis_scale(Scale::Log, {.base = base}), false).size();
        };
        check(minors(1e9, 1e9) == 0 && minors(100.0, 100.0) == 98,
              "minor ticks: none above base 100, every integer multiple up to it");
    }
    void test_scale3d_format() {
        std::printf("\n[3D tick format]\n");

        const auto labels = [](const std::vector<Tick>& t) {
            std::vector<std::string> v;
            for (const Tick& k: t) v.push_back(k.label);
            return v;
        };
        const auto formatted = [](const std::vector<Tick>& t, const char* fmt) {
            bool ok = !t.empty();
            for (const Tick& k: t) ok = ok && k.label == format_tick(fmt, k.value);
            return ok;
        };
        const auto box_of = [](const FigureSnapshot& s) {
            return *compute_figure_layout(s, 480, 400).cells[0].box3d;
        };

        // ---- The setters: the format reaches each axis' labels, empty restores the default.
        auto fig = Figure::create({.width = 480, .height = 400});
        auto ax = fig->add_subplot3d(1, 1, 1);
        ax->set_xlim(0.0, 1.0).set_ylim(0.0, 1.0).set_zlim(0.0, 1.0);
        const Box3DLayout plain = box_of(*snap_of(*fig));
        ax->set_ztick_format("%.1f");
        {
            const auto s = snap_of(*fig);
            const Box3DLayout b = box_of(*s);
            check(s->axes[0].snap3d()->ztick_format == "%.1f", "3D format: the snapshot carries it");
            check(formatted(b.zticks, "%.1f") && labels(b.zticks) != labels(plain.zticks),
                  "3D format: set_ztick_format(\"%.1f\") labels z's ticks 0.0, 0.2 ...");
            check(labels(b.xticks) == labels(plain.xticks) && labels(b.yticks) == labels(plain.yticks),
                  "3D format: x and y keep \"%g\"");
        }
        ax->set_xtick_format("%.2f").set_ytick_format("$%.0f$%%");
        {
            const Box3DLayout b = box_of(*snap_of(*fig));
            check(formatted(b.xticks, "%.2f") && formatted(b.yticks, "$%.0f$%%"),
                  "3D format: each axis takes its own, math and %% included");
        }

        // ---- Refusals: 2D's grammar and throw; a refused call changes nothing.
        bool all_throw = true;
        for (const char* f: {"%d", "%s", "%.1f %.1f", "no conversion", "%", "%.1f%", "%lf", "%*f"})
            all_throw = all_throw && throws([&] { ax->set_xtick_format(f); }) &&
                        throws([&] { ax->set_ytick_format(f); }) && throws([&] { ax->set_ztick_format(f); });
        check(all_throw, "3D format: %d, %s, two conversions, none, a dangling % ... throw on every axis");
        {
            const RenderSnapshot3D& r = *snap_of(*fig)->axes[0].snap3d();
            check(r.xtick_format == "%.2f" && r.ytick_format == "$%.0f$%%" && r.ztick_format == "%.1f",
                  "3D format: a refused format leaves the one set");
        }
        ax->set_xtick_format("").set_ytick_format("").set_ztick_format("");
        {
            const Box3DLayout b = box_of(*snap_of(*fig));
            check(labels(b.xticks) == labels(plain.xticks) && labels(b.zticks) == labels(plain.zticks),
                  "3D format: empty restores \"%g\"");
        }
        ax->set_ztick_format("%.1f");
        ax->cla();
        check(snap_of(*fig)->axes[0].snap3d()->ztick_format.empty(), "3D format: cla() clears it");

        // ---- Log: the format replaces the power labels; set_zticks() labels stay.
        {
            FigureSnapshot fs = fixed(0.0, 1.0, 0.0, 1.0, 1.0, 1e4, {}, {}, log10s());
            const Box3DLayout pw = box_of(fs);
            check(!pw.zticks.empty() && pw.zticks[2].label.find("10^{") != std::string::npos,
                  "3D format: a log z labels powers by default");
            fs.axes[0].snap3d()->ztick_format = "%.0e";
            const Box3DLayout b = box_of(fs);
            check(values(b.zticks) == values(pw.zticks) && formatted(b.zticks, "%.0e") && b.zticks[2].label == "1e+02",
                  "3D format: on log the format replaces the power labels, positions unchanged");

            const double pos[] = {10.0, 100.0, 1000.0};
            fs.axes[0].snap3d()->zticks_override = make_tick_override(pos, {"ten"});
            check(labels(box_of(fs).zticks) == std::vector<std::string>{"ten", "1e+02", "1e+03"},
                  "3D format: set_zticks() positions without a label take it, a given label stays");
        }

        // ---- PNG and SVG: a formatted axis draws as the same labels given by hand.
        // 1: by the format, 2: the same labels through set_zticks(), 0: neither.
        const auto make = [](int by_format) {
            auto f = Figure::create({.width = 480, .height = 400});
            auto a = f->add_subplot3d(1, 1, 1);
            a->set_xlim(0.0, 1.0).set_ylim(0.0, 1.0).set_zscale(Scale::Log).set_zlim(1.0, 1000.0);
            const double pos[] = {1.0, 10.0, 100.0, 1000.0};
            if (by_format == 1) a->set_ztick_format("%.1f");
            if (by_format == 2) a->set_zticks(pos, {"1.0", "10.0", "100.0", "1000.0"});
            return f;
        };
        auto by_fmt = make(1), by_hand = make(2), unformatted = make(0);
        const auto sf = snap_of(*by_fmt);
        const Box3DLayout bf = box_of(*sf);
        const Box3DPlan plan = plan_box3d(bf.proj, *sf->axes[0].snap3d(), bf.xticks, bf.yticks, bf.zticks, bf.minors);
        const auto opts = SvgExportOptions{}.vectorize();
        const std::string svg = render_figure_svg(*sf, 480, 400, opts);
        bool in_svg = false;
        for (const auto& lb: plan.tick_labels)
            if (lb.text == "100.0") in_svg = svg.find(">100.0</text>") != std::string::npos;
        check(in_svg, "3D format: the SVG writes the formatted label");
        check(svg == render_figure_svg(*snap_of(*by_hand), 480, 400, opts),
              "3D format: the SVG matches the same labels given through set_zticks()");
        const RgbaImage png = by_fmt->render_rgba();
        check(same_render(png, by_hand->render_rgba()), "3D format: so does the PNG");
        check(render_differs(png, unformatted->render_rgba()), "3D format: and both differ from the power labels");

        // ---- The panel's edit lane, its undo, and the style file.
        auto efig = Figure::create({.width = 480, .height = 400});
        auto eax = efig->add_subplot3d(1, 1, 1);
        eax->set_xlim(0.0, 1.0).set_ylim(0.0, 1.0).set_zlim(0.0, 1.0);
        auto& fi = detail::FigureAccess::impl(*efig);
        fi.host_frame();
        fi.edit_box.update3d(1, [](AxesEdit3D& e) { e.ztick_format = std::string("%.2f"); });
        FigureEdits inv;
        const auto s1 = fi.host_frame(&inv);
        check(s1->axes[0].snap3d()->ztick_format == "%.2f" && formatted(box_of(*s1).zticks, "%.2f"),
              "3D format: the panel's edit reaches the snapshot and the labels");
        check(inv.per_axes3d.size() == 1 && inv.per_axes3d[0].second.ztick_format &&
                  inv.per_axes3d[0].second.ztick_format->empty(),
              "3D format: the inverse holds the old (empty) format");
        const FigureEdits redo = fi.apply_edits(inv);
        check(fi.snapshot_box.load()->axes[0].snap3d()->ztick_format.empty(), "3D format: undo restores it");
        fi.apply_edits(redo);
        fi.apply_edits_and_publish();
        check(fi.snapshot_box.load()->axes[0].snap3d()->ztick_format == "%.2f",
              "3D format: redo re-does it and the journal keeps it");

        eax->set_xtick_format("%.1e");
        const std::string text = efig->style_yaml();
        check(text.find("ztick_format") != std::string::npos && text.find("xtick_format") != std::string::npos,
              "3D format: the style file writes the formats");
        auto f2 = Figure::create({.width = 480, .height = 400});
        auto a2 = f2->add_subplot3d(1, 1, 1);
        const auto msgs = f2->apply_style_yaml(text);
        for (const std::string& m: msgs) std::printf("    %s\n", m.c_str());
        const RenderSnapshot3D& r2 = *snap_of(*f2)->axes[0].snap3d();
        check(msgs.empty() && r2.ztick_format == "%.2f" && r2.xtick_format == "%.1e" && f2->style_yaml() == text,
              "3D format: and round-trips");

        // A file's format the setter would refuse is reported and not applied, 3D, 2D and polar alike.
        const auto refused = [](const std::string& yaml, const std::string& key) {
            std::string bad = yaml;
            const std::size_t k = bad.find(key + ":");
            if (k == std::string::npos) return std::string{};
            const std::size_t eol = bad.find('\n', k);
            bad.replace(k, eol - k, key + ": \"%s\"");
            return bad;
        };
        auto f3 = Figure::create({.width = 480, .height = 400});
        auto a3 = f3->add_subplot3d(1, 1, 1);
        a3->set_ztick_format("%.3f");
        const std::string bad3 = refused(f3->style_yaml(), "ztick_format");
        const auto m3 = f3->apply_style_yaml(bad3);
        check(!bad3.empty() && m3.size() == 1 && m3[0].find("ztick_format") != std::string::npos &&
                  snap_of(*f3)->axes[0].snap3d()->ztick_format == "%.3f",
              "3D format: a file's \"%s\" is reported and leaves the axis' format");

        auto f4 = Figure::create({.width = 480, .height = 400});
        auto a4 = f4->add_subplot(1, 2, 1);
        a4->set_xtick_format("%.1f");
        auto p4 = f4->add_subplot_polar(1, 2, 2);
        p4->set_rtick_format("%.1f");
        std::string bad4 = refused(refused(f4->style_yaml(), "xtick_format"), "rtick_format");
        const auto m4 = f4->apply_style_yaml(bad4);
        check(!bad4.empty() && m4.size() == 2 && f4->style_yaml().find("\"%s\"") == std::string::npos,
              "style file: a 2D or polar format the setter would refuse is reported, not applied");
    }
} // namespace lt
