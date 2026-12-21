#include "surface_tri.h"
#include "../colormaps.h"
#include <algorithm>
#include <cmath>
#include <limits>

namespace sextant {
    void surface_tri_face(const SurfaceTriPlot& s, std::size_t f,
                          const Transform3D& tf, SurfaceTriFace& out) {
        std::size_t a = 0, b = 0, c = 0;
        s.face_verts(f, a, b, c);
        out.vert[0] = a;
        out.vert[1] = b;
        out.vert[2] = c;
        out.p[0] = s.vertex(a);
        out.p[1] = s.vertex(b);
        out.p[2] = s.vertex(c);
        out.placed = true;
        for (const Vec3& p: out.p) out.placed = out.placed && tf.placeable(p.x, p.y, p.z);

        // Normal in box space (accounts for reversed limits and BoxAspect).
        const Vec3 b0 = tf.to_box(out.p[0].x, out.p[0].y, out.p[0].z);
        const Vec3 b1 = tf.to_box(out.p[1].x, out.p[1].y, out.p[1].z);
        const Vec3 b2 = tf.to_box(out.p[2].x, out.p[2].y, out.p[2].z);
        // Cross product of two edges (a triangle is always planar).
        const Vec3 n = cross(b1 - b0, b2 - b0);
        const double len = length(n);
        out.normal = len > 0.0 ? n * (1.0 / len) : Vec3{0.0, 0.0, 0.0};

        // |n.l|; a degenerate face takes the light head-on.
        const double ndotl = len > 0.0
                                 ? std::fabs(dot(out.normal, normalize(kBar3DLight)))
                                 : 1.0;
        const double sh = std::clamp(s.opts.shading, 0.0f, 1.0f);
        out.shade = static_cast<float>(std::clamp(1.0 - sh * (1.0 - ndotl), 0.0, 1.0));
    }

    Color surface_tri_vertex_color(const SurfaceTriPlot& s, std::size_t i,
                                   double vmin, double vmax) {
        return surface_tri_vertex_color(s, i, s.colormapped() ? ValueColoring(vmin, vmax, s.opts.norm)
                                                              : ValueColoring(vmin, vmax));
    }

    Color surface_tri_vertex_color(const SurfaceTriPlot& s, std::size_t i, const ValueColoring& k) {
        Color base = *s.opts.color;
        if (s.colormapped()) {
            // Same lookup and rounding as the other kinds.
            const double t = k.t(s.color_at(i));
            const int idx = colormaps::index(t, s.opts.cmap.is_cyclic());
            const uint8_t* lut = colormaps::get(s.opts.cmap) + idx * 4;
            base = {lut[0] / 255.0f, lut[1] / 255.0f, lut[2] / 255.0f, 1.0f};
        }
        return {base.r, base.g, base.b, surface_tri_alpha(s)};
    }

    Color surface_tri_shaded_color(const SurfaceTriPlot& s, const SurfaceTriFace& f,
                                   double t) {
        Color base = *s.opts.color;
        if (s.colormapped()) {
            const int idx = colormaps::index(t, s.opts.cmap.is_cyclic());
            const uint8_t* lut = colormaps::get(s.opts.cmap) + idx * 4;
            base = {lut[0] / 255.0f, lut[1] / 255.0f, lut[2] / 255.0f, 1.0f};
        }
        return {
            base.r * f.shade, base.g * f.shade, base.b * f.shade,
            surface_tri_alpha(s)
        };
    }

    void surface_tri_face_edges(const SurfaceTriFace& f, Vec3 out[3][2]) {
        for (int i = 0; i < 3; ++i) {
            out[i][0] = f.p[i];
            out[i][1] = f.p[(i + 1) % 3];
        }
    }

    static void mesh_draw_order(const auto& s, const Projector3D& proj, std::vector<std::size_t>& out) {
        const std::size_t n = s.face_count();
        out.clear();
        out.reserve(n);
        for (std::size_t f = 0; f < n; ++f) out.push_back(f);
        if (n < 2) return;

        const Transform3D& tf = proj.transform();
        std::vector<float> depth(n, 0.0f);
        for (std::size_t f = 0; f < n; ++f) {
            std::size_t a = 0, b = 0, c = 0;
            s.face_verts(f, a, b, c);
            const Vec3 pa = s.vertex(a), pb = s.vertex(b), pc = s.vertex(c);
            const Vec3 cen{
                (pa.x + pb.x + pc.x) / 3.0,
                (pa.y + pb.y + pc.y) / 3.0,
                (pa.z + pb.z + pc.z) / 3.0
            };
            // On a non-linear axis the drawn face's centre is the mean of its
            // placed corners, not the place of the mean.
            const Vec3 box = tf.linear()
                                 ? tf.to_box(cen.x, cen.y, cen.z)
                                 : (tf.to_box(pa.x, pa.y, pa.z) + tf.to_box(pb.x, pb.y, pb.z) +
                                    tf.to_box(pc.x, pc.y, pc.z)) * (1.0 / 3.0);
            depth[f] = proj.project_box(box).depth;
        }

        // Far to near, stable.
        std::stable_sort(out.begin(), out.end(),
                         [&](std::size_t a, std::size_t b) { return depth[a] > depth[b]; });
    }

    void surface_tri_draw_order(const SurfaceTriPlot& s, const Projector3D& proj, std::vector<std::size_t>& out) {
        mesh_draw_order(s, proj, out);
    }

    void surface_tri_draw_order(const IsosurfaceMesh& s, const Projector3D& proj, std::vector<std::size_t>& out) {
        mesh_draw_order(s, proj, out);
    }

    static double mesh_distance(const auto& s, const Projector3D& proj) {
        if (s.count() == 0) return 0.0;
        const Transform3D& tf = proj.transform();
        // Bounding-box centre (not the vertex mean), as the other kinds.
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
            const Vec3 p = s.vertex(i);
            if (!tf.placeable(p.x, p.y, p.z)) continue;
            const double c[3] = {p.x, p.y, p.z};
            for (int a = 0; a < 3; ++a) {
                lo[a] = std::min(lo[a], c[a]);
                hi[a] = std::max(hi[a], c[a]);
            }
        }
        const Vec3 c = scale_mid(tf, lo, hi);
        return length(tf.to_box(c.x, c.y, c.z) - eye_coord(proj));
    }

    double surface_tri_plot_distance(const SurfaceTriPlot& s, const Projector3D& proj) {
        return mesh_distance(s, proj);
    }

    double surface_tri_plot_distance(const IsosurfaceMesh& s, const Projector3D& proj) {
        return mesh_distance(s, proj);
    }

    static double isosurface_level_t(const ValueColoring& vc, double level) {
        // Opposite finite field extremes can overflow the linear span.
        // Halving all three values preserves the level's position.
        if (vc.kind == ColorNorm::Kind::Linear && std::isinf(vc.vmax - vc.vmin))
            return (level * 0.5 - vc.vmin * 0.5) / (vc.vmax * 0.5 - vc.vmin * 0.5);
        return vc.t(level);
    }

    static std::vector<IsosurfaceLevel> cached_levels(const IsosurfacePlot& s, auto extract) {
        const auto vc = isosurface_coloring(s);
        std::vector<IsosurfaceLevel> out;
        auto& cache = *s.meshes;
        std::lock_guard lock(cache.mutex);
        // A different snapshot's selection must not evict a mesh still in
        // use. Only renderers and in-flight exports keep levels alive.
        std::erase_if(cache.levels, [](const auto& entry) { return entry.second.expired(); });
        for (double level : s.levels) {
            if (vc.masks(level)) continue;
            auto& entry = cache.levels[level];
            auto mesh = entry.lock();
            if (!mesh) {
                ++cache.extractions;
                mesh = std::make_shared<IsosurfaceMesh>(extract(level));
                entry = mesh;
            }
            Color c = *s.opts.color;
            if (s.opts.colormap) {
                const auto t = isosurface_level_t(vc, level);
                const auto* rgb = colormaps::get(s.opts.cmap) + 4 * colormaps::index(t, s.opts.cmap.is_cyclic());
                c = {rgb[0] / 255.0f, rgb[1] / 255.0f, rgb[2] / 255.0f, 1};
            }
            c.a = std::clamp(c.a * s.opts.alpha, 0.0f, 1.0f);
            out.push_back({level, c, std::move(mesh)});
        }
        return out;
    }

    std::vector<IsosurfaceLevel> isosurface_levels(const IsosurfacePlot& s) {
        return cached_levels(s, [&](double level) { return extract_isosurface(s.x, s.y, s.z, s.values, level); });
    }

    std::vector<IsosurfaceLevel> isosurface_levels(const IsosurfaceTetPlot& s) {
        return cached_levels(s, [&](double level) {
            return extract_isosurface_tet(s.x, s.y, s.z, s.values, s.tets, level);
        });
    }

    // A gradient is a covector: take the inverse transpose of the local
    // data-to-box transform, including each nonlinear scale's derivative.
    static double inverse_slope(const AxisScale& scale, double v) {
        if (scale.linear()) return 1.0;
        if (scale.kind == Scale::Log) return v * std::log(scale.base);
        if (std::abs(v) <= scale.linthresh) return (1.0 - 1.0 / scale.base) / scale.linscale;
        return std::abs(v) * std::log(scale.base) / scale.linthresh;
    }

    float isosurface_shade(Vec3 p, Vec3 n, const Transform3D& tf,
                           const std::array<double, 3>& scale, double shading) {
        const Vec3 normal{n.x * inverse_slope(tf.xs, p.x) / scale[0],
                          n.y * inverse_slope(tf.ys, p.y) / scale[1],
                          n.z * inverse_slope(tf.zs, p.z) / scale[2]};
        const double len = std::hypot(normal.x, normal.y, normal.z);
        if (!(len > 0) || !std::isfinite(len)) return 1.0f;
        const double light = std::abs(dot(normal, normalize(kBar3DLight))) / len;
        return static_cast<float>(std::clamp(1.0 - shading * (1.0 - light), 0.0, 1.0));
    }

    static bool mesh_ray_hit(const auto& s, const std::size_t vi[3],
                             const Projector3D& proj, float px, float py,
                             float& depth, std::size_t& vertex) {
        const Transform3D& tf = proj.transform();
        Vec3 b[3];
        for (int c = 0; c < 3; ++c) {
            const Vec3 p = s.vertex(vi[c]);
            if (!tf.placeable(p.x, p.y, p.z)) return false;
            b[c] = tf.to_box(p.x, p.y, p.z);
        }

        const Projector3D::Ray3 r = proj.ray_from_pixel(px, py);
        const double t = tri_ray_t(r, b[0], b[1], b[2]);
        if (t == kTriRayMiss) return false;

        const Vec3 hit = r.origin + r.dir * t;
        if (!proj.in_front(hit)) return false;

        // Nearest of the three vertices, in box space (the hint_labels index).
        int best = 0;
        double best_d2 = -1.0;
        for (int c = 0; c < 3; ++c) {
            const Vec3 d = hit - b[c];
            const double d2 = dot(d, d);
            if (best_d2 < 0.0 || d2 < best_d2) {
                best_d2 = d2;
                best = c;
            }
        }
        vertex = vi[best];
        depth = proj.project_box(hit).depth;
        return true;
    }

    bool surface_tri_ray_hit(const SurfaceTriPlot& s, std::size_t f,
                             const Projector3D& proj, float px, float py,
                             float& depth, std::size_t& vertex, const ValueColoring* vc) {
        if (f >= s.face_count()) return false;
        std::size_t vi[3]{};
        s.face_verts(f, vi[0], vi[1], vi[2]);
        if (vc)
            for (const std::size_t v: vi)
                if (vc->masks(s.color_at(v))) return false;
        return mesh_ray_hit(s, vi, proj, px, py, depth, vertex);
    }

    bool surface_tri_ray_hit(const IsosurfaceMesh& s, std::size_t f,
                             const Projector3D& proj, float px, float py,
                             float& depth, std::size_t& vertex) {
        if (f >= s.face_count()) return false;
        return mesh_ray_hit(s, s.tri.data() + 3 * f, proj, px, py, depth, vertex);
    }

    namespace {
        // Fits the affine function through three (x, y) -> value samples (the 3x3
        // system [[x0,y0,1],[x1,y1,1],[x2,y2,1]]). False when the projected triangle has
        // no area (edge-on: flat fill). Used for both t/w and 1/w.
        bool fit_affine(const float x[3], const float y[3], const double v[3],
                        double det, float& a, float& bx, float& by) {
            if (det == 0.0) return false;
            // Cramer's rule on the caller's determinant.
            const double d0 = v[0] * (y[1] - y[2]) + v[1] * (y[2] - y[0]) + v[2] * (y[0] - y[1]);
            const double d1 = v[0] * (x[2] - x[1]) + v[1] * (x[0] - x[2]) + v[2] * (x[1] - x[0]);
            const double d2 = v[0] * (static_cast<double>(x[1]) * y[2] - static_cast<double>(x[2]) * y[1])
                              + v[1] * (static_cast<double>(x[2]) * y[0] - static_cast<double>(x[0]) * y[2])
                              + v[2] * (static_cast<double>(x[0]) * y[1] - static_cast<double>(x[1]) * y[0]);
            bx = static_cast<float>(d0 / det);
            by = static_cast<float>(d1 / det);
            a = static_cast<float>(d2 / det);
            return true;
        }

        // Fit through the unclipped corners: t/w and 1/w are affine in
        // screen space. The plane's coefficients survive any painter splits.
        void fit_gradient(SurfaceTriPolygon& poly, const Projector3D& proj, const double tv[3]) {
            if (tv[0] == tv[1] && tv[1] == tv[2]) return;
            float px[3], py[3];
            double num[3], den[3];
            for (int c = 0; c < 3; ++c) {
                const Px3 q = proj.project_box(poly.box[c]);
                if (!(q.w > 0.0f)) return;
                px[c] = q.x;
                py[c] = q.y;
                den[c] = 1.0 / q.w;
                num[c] = tv[c] * den[c];
            }
            const double det = static_cast<double>(px[0]) * (py[1] - py[2])
                             + static_cast<double>(px[1]) * (py[2] - py[0])
                             + static_cast<double>(px[2]) * (py[0] - py[1]);
            if (!fit_affine(px, py, num, det, poly.na, poly.nx, poly.ny) ||
                !fit_affine(px, py, den, det, poly.wa, poly.wx, poly.wy)) return;
            // Gradient direction at the centroid; the w^2 denominator only scales it.
            const float cx = (px[0] + px[1] + px[2]) / 3.0f;
            const float cy = (py[0] + py[1] + py[2]) / 3.0f;
            const float nc = poly.na + poly.nx * cx + poly.ny * cy;
            const float wc = poly.wa + poly.wx * cx + poly.wy * cy;
            const float gx = poly.nx * wc - nc * poly.wx;
            const float gy = poly.ny * wc - nc * poly.wy;
            const float gl = std::hypot(gx, gy);
            if (gl > 1e-12f) {
                poly.gx = gx / gl;
                poly.gy = gy / gl;
            }
        }
    } // namespace

    std::vector<SurfaceTriPolygon> plan_surface_tri3d(const Projector3D& proj,
                                                      const std::vector<SurfaceTriPlot>& meshes,
                                                      const std::vector<IsosurfacePlot>& isosurfaces,
                                                      const std::vector<IsosurfaceTetPlot>& isosurface_tets,
                                                      std::vector<std::shared_ptr<const IsosurfaceMesh>>* keep_alive) {
        std::vector<SurfaceTriPolygon> out;
        const Transform3D& tf = proj.transform();
        // Box units per pixel at the box centre; wireframe widths scale from it.
        const double ref = proj.box_units_per_pixel(Vec3{0.0, 0.0, 0.0});

        std::vector<std::size_t> plot_order;
        for (std::size_t i = 0; i < meshes.size(); ++i)
            if (object_shown(meshes[i]) && meshes[i].face_count() > 0) plot_order.push_back(i);
        std::stable_sort(plot_order.begin(), plot_order.end(),
                         [&](std::size_t a, std::size_t b) {
                             return surface_tri_plot_distance(meshes[a], proj) >
                                    surface_tri_plot_distance(meshes[b], proj);
                         });

        std::vector<Px3> ring;
        std::vector<Vec3> box_ring;
        std::vector<std::size_t> order;
        for (const std::size_t mi: plot_order) {
            const SurfaceTriPlot& s = meshes[mi];
            const float plot_depth = static_cast<float>(surface_tri_plot_distance(s, proj));
            const ValueColoring vc = surface_tri_coloring(s);
            Color edge = s.opts.edgecolor;
            edge.a = surface_tri_edge_alpha(s);
            const bool wire = s.opts.edges && s.opts.edge_linewidth > 0.0f;

            // Back to front by centroid (heuristic); the painter refines it.
            surface_tri_draw_order(s, proj, order);

            SurfaceTriFace face;
            for (const std::size_t f: order) {
                surface_tri_face(s, f, tf, face);
                if (!face.placed || surface_tri_face_masked(s, face, vc)) continue;

                box_ring.clear();
                for (const Vec3& p: face.p) box_ring.push_back(tf.to_box(p.x, p.y, p.z));

                proj.project_polygon(box_ring, ring);
                if (ring.size() >= 3) {
                    SurfaceTriPolygon poly;
                    poly.box = box_ring;
                    poly.xy.reserve(ring.size() * 2);
                    for (const Px3& q: ring) {
                        poly.xy.push_back(q.x);
                        poly.xy.push_back(q.y);
                    }

                    // The centroid value: the flat fill and degenerate fallback.
                    double tv[3] = {0.0, 0.0, 0.0};
                    for (int c = 0; c < 3; ++c)
                        tv[c] = s.colormapped()
                                    ? surface_tri_vertex_t(s, face.vert[c], vc)
                                    : 0.0;
                    const double tc = (tv[0] + tv[1] + tv[2]) / 3.0;
                    poly.fill = surface_tri_shaded_color(s, face, surface_tri_value_t(tc, vc));
                    poly.shade = face.shade;
                    poly.alpha = surface_tri_alpha(s);
                    poly.colormapped = s.colormapped();
                    poly.cmap = s.opts.cmap;
                    poly.vc = vc;

                    if (poly.colormapped) fit_gradient(poly, proj, tv);

                    poly.stroke_width = 0.0f;
                    poly.depth = proj.project_box((box_ring[0] + box_ring[1] + box_ring[2])
                                                  * (1.0 / 3.0)).depth;
                    poly.plot_depth = plot_depth;
                    poly.plot = mi;
                    poly.face = f;
                    out.push_back(std::move(poly));
                }

                if (!wire) continue;

                // All three edges from every face, as two-point rings (ordered by
                // stroke_vs_polygon(), never a blade).
                Vec3 seg[3][2];
                surface_tri_face_edges(face, seg);
                for (const auto& e: seg) {
                    const Vec3 a = tf.to_box(e[0].x, e[0].y, e[0].z);
                    const Vec3 b = tf.to_box(e[1].x, e[1].y, e[1].z);
                    Px3 pa, pb;
                    if (!proj.project_segment(a, b, pa, pb)) continue;
                    // Width measured at the segment's midpoint.
                    const double here = proj.box_units_per_pixel((a + b) * 0.5);
                    SurfaceTriPolygon s2;
                    s2.box = {a, b};
                    s2.xy = {pa.x, pa.y, pb.x, pb.y};
                    s2.filled = false;
                    s2.stroke = edge;
                    s2.stroke_width = here > 0.0
                                          ? static_cast<float>(s.opts.edge_linewidth * ref / here)
                                          : s.opts.edge_linewidth;
                    s2.depth = (pa.depth + pb.depth) * 0.5f;
                    s2.plot_depth = plot_depth;
                    s2.plot = mi;
                    s2.face = f;
                    out.push_back(std::move(s2));
                }
            }
        }
        const auto mesh_count = out.size();
        const auto scales = tf.box_scales();
        for_each_isosurface(isosurfaces, isosurface_tets, [&](const auto& s, std::size_t i, PlotKind kind) {
            if (!object_shown(s)) return;
            const float shading = std::clamp(s.opts.shading, 0.0f, 1.0f);
            for (const auto& [level, base, mesh] : isosurface_levels(s)) {
                if (keep_alive) keep_alive->push_back(mesh);
                const auto depth = static_cast<float>(mesh_distance(*mesh, proj));
                mesh_draw_order(*mesh, proj, order);
                for (auto f : order) {
                    double shade[3]{};
                    box_ring.clear();
                    for (int j = 0; j < 3; ++j) {
                        const auto k = mesh->tri[3 * f + j];
                        const Vec3 p = mesh->positions[k];
                        if (!tf.placeable(p.x, p.y, p.z)) break;
                        box_ring.push_back(tf.to_box(p.x, p.y, p.z));
                        shade[j] = isosurface_shade(p, mesh->normals[k], tf, scales, shading);
                    }
                    if (box_ring.size() != 3) continue;
                    proj.project_polygon(box_ring, ring);
                    if (ring.size() < 3) continue;
                    SurfaceTriPolygon poly;
                    poly.box = box_ring;
                    for (const auto& q : ring) {
                        poly.xy.push_back(q.x);
                        poly.xy.push_back(q.y);
                    }
                    poly.source = kind;
                    poly.base = base;
                    poly.alpha = base.a;
                    const float mean = static_cast<float>((shade[0] + shade[1] + shade[2]) / 3);
                    poly.fill = {base.r * mean, base.g * mean, base.b * mean, base.a};
                    fit_gradient(poly, proj, shade);
                    poly.depth = proj.project_box((box_ring[0] + box_ring[1] + box_ring[2]) * (1.0 / 3.0)).depth;
                    poly.plot_depth = depth;
                    poly.plot = i;
                    poly.face = f;
                    out.push_back(std::move(poly));
                }
            }
        });
        // The whole-object painter merges this stream by plot depth.
        if (out.size() != mesh_count)
            std::stable_sort(out.begin(), out.end(), [](const auto& a, const auto& b) {
                return a.plot_depth > b.plot_depth;
            });
        return out;
    }
} // namespace sextant
