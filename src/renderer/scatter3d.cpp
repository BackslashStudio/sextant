#include "scatter3d.h"
#include "../colormaps.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace sextant {
    Color scatter3d_point_color(const Scatter3DPlot& s, std::size_t i,
                                double vmin, double vmax) {
        return scatter3d_point_color(s, i, s.colormapped() ? ValueColoring(vmin, vmax, s.opts.norm)
                                                           : ValueColoring(vmin, vmax));
    }

    Color scatter3d_point_color(const Scatter3DPlot& s, std::size_t i, const ValueColoring& k) {
        Color base = *s.opts.color;
        if (s.colormapped()) {
            // Same lookup and rounding as surface_cell_color().
            const double t = k.t(s.color_at(i));
            const int idx = colormaps::index(t, s.opts.cmap.is_cyclic());
            const uint8_t* lut = colormaps::get(s.opts.cmap) + idx * 4;
            base = {lut[0] / 255.0f, lut[1] / 255.0f, lut[2] / 255.0f, 1.0f};
        }
        return {base.r, base.g, base.b, scatter3d_alpha(s)};
    }

    double scatter3d_plot_distance(const Scatter3DPlot& s, const Projector3D& proj) {
        if (s.count() == 0) return 0.0;
        const Transform3D& tf = proj.transform();
        // Bounding-box centre (not the point mean), as the other kinds.
        double lo[3] = {
            std::numeric_limits<double>::max(),
            std::numeric_limits<double>::max(),
            std::numeric_limits<double>::max()
        };
        double hi[3] = {
            -std::numeric_limits<double>::max(),
            -std::numeric_limits<double>::max(),
            -std::numeric_limits<double>::max()
        };
        for (std::size_t i = 0; i < s.count(); ++i) {
            if (!tf.placeable(s.x[i], s.y[i], s.z[i])) continue;
            const double p[3] = {s.x[i], s.y[i], s.z[i]};
            for (int a = 0; a < 3; ++a) {
                lo[a] = std::min(lo[a], p[a]);
                hi[a] = std::max(hi[a], p[a]);
            }
        }
        const Vec3 c = scale_mid(tf, lo, hi);
        return length(tf.to_box(c.x, c.y, c.z) - eye_coord(proj));
    }

    void scatter3d_draw_order(const Scatter3DPlot& s, const Projector3D& proj,
                              std::vector<std::size_t>& out) {
        const std::size_t n = s.count();
        out.clear();
        out.reserve(n);
        for (std::size_t i = 0; i < n; ++i) out.push_back(i);

        const Transform3D& tf = proj.transform();
        std::vector<float> depth(n, 0.0f);
        for (std::size_t i = 0; i < n; ++i)
            depth[i] = proj.project_box(tf.to_box(s.x[i], s.y[i], s.z[i])).depth;

        // Far to near, stable, by Px3::depth (what the depth buffer and painter
        // use).
        std::stable_sort(out.begin(), out.end(),
                         [&](std::size_t a, std::size_t b) { return depth[a] > depth[b]; });
    }

    std::vector<Scatter3DMarker> plan_scatter3d(const Projector3D& proj,
                                                const std::vector<Scatter3DPlot>& points) {
        std::vector<Scatter3DMarker> out;
        const Transform3D& tf = proj.transform();

        // The depth ramp: the same two numbers the shader gets.
        float dmin = 0.0f, dmax = 1.0f;
        box_depth_range(proj, dmin, dmax);
        const float dspan = (dmax - dmin) != 0.0f ? 1.0f / (dmax - dmin) : 0.0f;

        for (std::size_t pi = 0; pi < points.size(); ++pi) {
            const Scatter3DPlot& s = points[pi];
            if (!object_shown(s) || s.opts.marker == MarkerStyle::None) continue;
            const ValueColoring vc = scatter3d_coloring(s);
            for (std::size_t i = 0; i < s.count(); ++i) {
                if (marker_hidden(s, i) || scatter3d_masked(s, vc, i) || !tf.placeable(s.x[i], s.y[i], s.z[i])) continue;
                const Vec3 b = tf.to_box(s.x[i], s.y[i], s.z[i]);
                // Drop points behind a perspective eye.
                if (!proj.in_front(b)) continue;
                const Px3 q = proj.project_box(b);
                Scatter3DMarker m;
                m.cx = q.x;
                m.cy = q.y;
                m.radius = std::max(0.0f, marker_size_at(s, i) * 0.5f);
                m.marker = s.opts.marker;
                m.color = scatter3d_depth_shade(scatter3d_point_color(s, i, vc),
                                                s.opts.depthshade,
                                                (q.depth - dmin) * dspan);
                if (s.opts.edge_linewidth > 0.0f) {
                    const Color fill = scatter3d_point_color(s, i, vc);
                    const Color ec = s.opts.edgecolor ? *s.opts.edgecolor : fill;
                    m.edge = scatter3d_depth_shade(
                        {ec.r, ec.g, ec.b, scatter3d_edge_alpha(s.opts, s.colormapped())},
                        s.opts.depthshade, (q.depth - dmin) * dspan);
                    m.edge_width = s.opts.edge_linewidth;
                }
                m.depth = q.depth;
                m.box = b;
                m.plot = pi;
                m.index = i;
                out.push_back(m);
            }
        }

        std::stable_sort(out.begin(), out.end(),
                         [](const Scatter3DMarker& a, const Scatter3DMarker& b) {
                             return a.depth > b.depth;
                         });
        return out;
    }
} // namespace sextant
