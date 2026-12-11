#include "box3d.h"
#include "../axis_placement.h"
#include "../rich_text.h"
#include "../tick_style.h"
#include "figure_layout.h"   // kTickLabelGap, kTitleGap
#include <algorithm>
#include <cmath>

namespace sextant {
    namespace {
        struct Px2 {
            float x = 0.0f, y = 0.0f;
        };

        Px2 unit(Px2 v, Px2 fallback) {
            const float n = std::sqrt(v.x * v.x + v.y * v.y);
            return n > 1e-4f ? Px2{v.x / n, v.y / n} : fallback;
        }

        // Half the extent of `text` along `dir`, so labels clear their tick by the
        // same gap in any direction.
        float half_extent_along(const Box3DPlan::Label& l, Px2 dir) {
            const float w = label_width(l.font_path, l.fontsize, l.text);
            const float h = label_vmetrics(l.font_path, l.fontsize, l.text).line_height;
            return 0.5f * (std::fabs(dir.x) * w + std::fabs(dir.y) * h);
        }

        void add_poly(std::vector<Box3DPlan::Poly>& out, std::initializer_list<Px3> pts) {
            Box3DPlan::Poly p;
            p.xy.reserve(pts.size() * 2);
            for (const Px3& q: pts) {
                p.xy.push_back(q.x);
                p.xy.push_back(q.y);
            }
            out.push_back(std::move(p));
        }

        // Box-space geometry to polylines, clipped at the near plane (pass-through
        // under orthographic).
        void add_segment(std::vector<Box3DPlan::Poly>& out, const Projector3D& proj,
                         Vec3 a, Vec3 b) {
            Px3 pa, pb;
            if (!proj.project_segment(a, b, pa, pb)) return;
            add_poly(out, {pa, pb});
        }

        void add_polygon(std::vector<Box3DPlan::Poly>& out, const Projector3D& proj,
                         const std::vector<Vec3>& pts) {
            std::vector<Px3> clipped;
            proj.project_polygon(pts, clipped);
            if (clipped.size() < 3) return; // nothing left to fill
            Box3DPlan::Poly p;
            p.xy.reserve(clipped.size() * 2);
            for (const Px3& q: clipped) {
                p.xy.push_back(q.x);
                p.xy.push_back(q.y);
            }
            out.push_back(std::move(p));
        }
    } // namespace

    Box3DPlan plan_box3d(const Projector3D& proj, const RenderSnapshot3D& snap,
                         const std::vector<Tick>& xticks,
                         const std::vector<Tick>& yticks,
                         const std::vector<Tick>& zticks,
                         const MinorTicks3D& minors) {
        Box3DPlan plan;

        const Transform3D& tf = proj.transform();
        const Vec3 h = tf.half_extent();
        const Vec3 e = proj.eye_dir();

        // The drawn pane on each axis is the face pointing away from the camera
        // (always three, for a camera outside the box).
        const double bx = (e.x >= 0.0) ? -h.x : h.x;
        const double by = (e.y >= 0.0) ? -h.y : h.y;
        const double bz = (e.z >= 0.0) ? -h.z : h.z;

        const auto P = [&](double x, double y, double z) { return proj.project_box({x, y, z}); };
        const auto S = [&](std::vector<Box3DPlan::Poly>& out, Vec3 a, Vec3 b) {
            add_segment(out, proj, a, b);
        };

        // ---- Panes and their grid -------------------------------------------
        // Each pane on its own (Box3DStyle::pane_yz, ...), in this order.
        const Box3DStyle& bs = snap.box_style;
        if (bs.pane_yz)
            add_polygon(plan.panes, proj, {
                            {bx, -h.y, -h.z}, {bx, h.y, -h.z},
                            {bx, h.y, h.z}, {bx, -h.y, h.z}
                        });
        if (bs.pane_zx)
            add_polygon(plan.panes, proj, {
                            {-h.x, by, -h.z}, {h.x, by, -h.z},
                            {h.x, by, h.z}, {-h.x, by, h.z}
                        });
        if (bs.pane_xy)
            add_polygon(plan.panes, proj, {
                            {-h.x, -h.y, bz}, {h.x, -h.y, bz},
                            {h.x, h.y, bz}, {-h.x, h.y, bz}
                        });
        plan.pane_edges = plan.panes;

        // Each pane carries the ticks of the two axes lying in it.
        const auto rule = [&](std::vector<Box3DPlan::Poly>& out, const auto& xs, const auto& ys, const auto& zs) {
            for (const double t: ys) {
                const double v = tf.box_y(t);
                S(out, {bx, v, -h.z}, {bx, v, h.z});
            }
            for (const double t: zs) {
                const double v = tf.box_z(t);
                S(out, {bx, -h.y, v}, {bx, h.y, v});
                S(out, {-h.x, by, v}, {h.x, by, v});
            }
            for (const double t: xs) {
                const double v = tf.box_x(t);
                S(out, {v, by, -h.z}, {v, by, h.z});
                S(out, {v, -h.y, bz}, {v, h.y, bz});
            }
            for (const double t: ys) {
                const double v = tf.box_y(t);
                S(out, {-h.x, v, bz}, {h.x, v, bz});
            }
        };
        if (snap.grid_enabled && snap.grid_opts.linestyle != LineStyle::None) {
            // A hidden axis (set_xaxis_visible(false)) rules no lines.
            const auto values = [](bool shown, const std::vector<Tick>& ts) {
                std::vector<double> v;
                if (!shown) return v;
                v.reserve(ts.size());
                for (const Tick& t: ts) v.push_back(t.value);
                return v;
            };
            const auto shown_or_none = [](bool shown, const std::vector<double>& v) {
                return shown ? v : std::vector<double>{};
            };
            if (snap.grid_opts.minor)
                rule(plan.minor_grid, shown_or_none(snap.xaxis_on, minors.x),
                     shown_or_none(snap.yaxis_on, minors.y), shown_or_none(snap.zaxis_on, minors.z));
            rule(plan.grid, values(snap.xaxis_on, xticks), values(snap.yaxis_on, yticks),
                 values(snap.zaxis_on, zticks));
        }

        // ---- The three labelled edges ---------------------------------------
        // Silhouette edges (between a drawn and an undrawn pane), so labels fall
        // outside the solid; they follow the camera via bx/by/bz.
        //
        //   x: along the bottom-front, on the drawn XY pane at the near y side
        //   y: along the bottom-side,  on the drawn XY pane at the near x side
        //   z: the vertical edge of the drawn YZ pane at the near y side
        struct AxisEdge {
            Vec3 a, b; // endpoints in box space, as placed
            Vec3 auto_a, auto_b; // the camera-chosen edge, always
            const std::vector<Tick>* ticks;
            const std::vector<double>* minors;

            double (Transform3D::*to_box)(double) const;

            int axis; // 0=x, 1=y, 2=z -- which coordinate moves
            const std::string* title;
            float title_fontsize;
            Color title_color;
            bool show_ticks; // AxesStyle::show_{x,y,z}ticks: marks and labels (the grid stays)
        };

        const auto& st = snap.axes_style;

        // Axis line position along its two other coordinates: Auto keeps the
        // silhouette edge; otherwise a data value converted to box space here. The
        // six are independent (`origin_z = 0` alone drops all three axes to z = 0).
        const auto coord = [&](AxisPosition p, const std::optional<double>& pin,
                               double lo, double hi,
                               double (Transform3D::*to_box)(double) const,
                               double auto_box, const AxisScale& s) {
            const AxisCoord3D c = place_axis3d(p, pin, lo, hi, s);
            return c.camera ? auto_box : (tf.*to_box)(c.at.pos);
        };
        const double xax_y = coord(st.xaxis_y, st.origin_y, tf.ymin, tf.ymax, &Transform3D::box_y, -by, tf.ys);
        const double xax_z = coord(st.xaxis_z, st.origin_z, tf.zmin, tf.zmax, &Transform3D::box_z, bz, tf.zs);
        const double yax_x = coord(st.yaxis_x, st.origin_x, tf.xmin, tf.xmax, &Transform3D::box_x, -bx, tf.xs);
        const double yax_z = coord(st.yaxis_z, st.origin_z, tf.zmin, tf.zmax, &Transform3D::box_z, bz, tf.zs);
        const double zax_x = coord(st.zaxis_x, st.origin_x, tf.xmin, tf.xmax, &Transform3D::box_x, bx, tf.xs);
        const double zax_y = coord(st.zaxis_y, st.origin_y, tf.ymin, tf.ymax, &Transform3D::box_y, -by, tf.ys);

        const AxisEdge edges[3] = {
            {
                {-h.x, xax_y, xax_z}, {h.x, xax_y, xax_z},
                {-h.x, -by, bz}, {h.x, -by, bz}, &xticks, &minors.x, &Transform3D::box_x, 0,
                &snap.xtitle, st.xtitle_fontsize, st.xtitle_color, st.show_xticks
            },
            {
                {yax_x, -h.y, yax_z}, {yax_x, h.y, yax_z},
                {-bx, -h.y, bz}, {-bx, h.y, bz}, &yticks, &minors.y, &Transform3D::box_y, 1,
                &snap.ytitle, st.ytitle_fontsize, st.ytitle_color, st.show_yticks
            },
            {
                {zax_x, zax_y, -h.z}, {zax_x, zax_y, h.z},
                {bx, -by, -h.z}, {bx, -by, h.z}, &zticks, &minors.z, &Transform3D::box_z, 2,
                &snap.ztitle, st.ztitle_fontsize, st.ztitle_color, st.show_zticks
            },
        };

        const Px3 centre = P(0.0, 0.0, 0.0);

        for (const AxisEdge& ax: edges) {
            plan.tick_begin[ax.axis] = plan.tick_marks.size();
            plan.minor_begin[ax.axis] = plan.minor_marks.size();
            const TickLook look = tick_look(st, static_cast<TickAxis>(ax.axis));
            // A hidden axis (set_xaxis_visible(false)) and one entirely behind
            // the eye draw nothing.
            const bool shown[3] = {snap.xaxis_on, snap.yaxis_on, snap.zaxis_on};
            if (!shown[ax.axis]) continue;
            Px3 pa, pb;
            if (!proj.project_segment(ax.a, ax.b, pa, pb)) continue;
            add_poly(plan.axis_lines, {pa, pb});

            // One outward direction per axis, from the camera-chosen edge's
            // midpoint (not the placed line's, which can reach the centre), so
            // labels stay parallel. The title stays on that edge too.
            Px3 qa, qb;
            const bool auto_seen = proj.project_segment(ax.auto_a, ax.auto_b, qa, qb);
            const Px2 mid = auto_seen
                                ? Px2{(qa.x + qb.x) * 0.5f, (qa.y + qb.y) * 0.5f}
                                : Px2{(pa.x + pb.x) * 0.5f, (pa.y + pb.y) * 0.5f};
            const Px2 dir = unit({mid.x - centre.x, mid.y - centre.y},
                                 ax.axis == 2 ? Px2{-1.0f, 0.0f} : Px2{0.0f, 1.0f});

            // On the placed line, as the majors; behind the eye, dropped.
            const auto at = [&](double value) {
                const double v = (tf.*ax.to_box)(value);
                Vec3 p = ax.a;
                if (ax.axis == 0) p.x = v;
                else if (ax.axis == 1) p.y = v;
                else p.z = v;
                return p;
            };
            if (ax.show_ticks)
                for (const double m: *ax.minors) {
                    const Vec3 p = at(m);
                    if (!proj.in_front(p)) continue;
                    const Px3 tp = proj.project_box(p);
                    add_poly(plan.minor_marks,
                             {tp, Px3{tp.x + dir.x * look.minor_length, tp.y + dir.y * look.minor_length, tp.depth,
                                      tp.w}});
                }

            // Thin the labels (not the marks or grid) to fit the projected edge,
            // whose length depends on the camera.
            const Px2 along = unit({pb.x - pa.x, pb.y - pa.y}, {1.0f, 0.0f});
            constexpr float kLabelGap = 4.0f;
            bool have_kept = false;
            float kept_pos = 0.0f, kept_half = 0.0f;

            float max_label_reach = 0.0f;
            const std::vector<Tick> no_ticks;
            for (const Tick& t: ax.show_ticks ? *ax.ticks : no_ticks) {
                const Vec3 p = at(t.value);

                // Drop a tick behind the eye (by its own position), mark and label.
                if (!proj.in_front(p)) continue;

                const Px3 tp = proj.project_box(p);
                const int tick_index = static_cast<int>(plan.tick_marks.size());
                add_poly(plan.tick_marks,
                         {
                             tp, Px3{
                                 tp.x + dir.x * look.length,
                                 tp.y + dir.y * look.length, tp.depth, tp.w
                             }
                         });

                Box3DPlan::Label lbl;
                lbl.text = t.label;
                lbl.fontsize = look.label_fontsize;
                lbl.color = look.label_color;
                lbl.font_path = st.font_path;
                lbl.tick = tick_index;
                const float reach = look.length + kTickLabelGap + half_extent_along(lbl, dir);
                lbl.x = tp.x + dir.x * reach;
                lbl.y = tp.y + dir.y * reach;
                // Clear the far edge of the labels, not their centres.
                max_label_reach = std::max(max_label_reach, reach + half_extent_along(lbl, dir));

                const float pos = lbl.x * along.x + lbl.y * along.y;
                const float half = half_extent_along(lbl, along);
                // Greedy from one end; the first label always survives.
                if (have_kept && std::fabs(pos - kept_pos) < half + kept_half + kLabelGap)
                    continue;
                have_kept = true;
                kept_pos = pos;
                kept_half = half;
                plan.tick_labels.push_back(std::move(lbl));
            }

            if (!ax.title->empty()) {
                Box3DPlan::Label lbl;
                lbl.text = *ax.title;
                lbl.fontsize = ax.title_fontsize;
                lbl.color = ax.title_color;
                lbl.font_path = st.font_path;
                // Clear of this axis's widest label.
                const float reach = (max_label_reach > 0.0f ? max_label_reach
                                     : ax.show_ticks        ? look.length + kTickLabelGap
                                                            : 0.0f)
                                    + kTitleGap + half_extent_along(lbl, dir);
                lbl.x = mid.x + dir.x * reach;
                lbl.y = mid.y + dir.y * reach;
                plan.axis_titles.push_back(std::move(lbl));
            }
        }

        return plan;
    }
} // namespace sextant

namespace sextant {
    std::vector<TickRun> tick_runs(const Box3DPlan& plan, const AxesStyle& style, bool minor) {
        const std::vector<Box3DPlan::Poly>& marks = minor ? plan.minor_marks : plan.tick_marks;
        const std::size_t* begin = minor ? plan.minor_begin : plan.tick_begin;
        std::vector<TickRun> runs;
        TickLook prev{};
        for (int a = 0; a < 3; ++a) {
            const std::size_t b = begin[a];
            const std::size_t e = a < 2 ? begin[a + 1] : marks.size();
            if (b >= e) continue;
            const TickLook k = tick_look(style, static_cast<TickAxis>(a));
            if (runs.empty() || !same_marks(prev, k)) runs.push_back({{}, k.color, k.linewidth});
            runs.back().marks.insert(runs.back().marks.end(), marks.begin() + static_cast<std::ptrdiff_t>(b),
                                     marks.begin() + static_cast<std::ptrdiff_t>(e));
            prev = k;
        }
        return runs;
    }
} // namespace sextant
