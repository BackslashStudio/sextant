#pragma once
#include "../coord_transform3d.h"
#include "../plot_objects.h"
#include "../isosurface.h"
#include "bar3d.h"
#include "surface.h"
#include <algorithm>
#include <cstddef>
#include <vector>

namespace sextant {
    // Rules both outputs share for a triangulated mesh: face corners, normal and
    // shade, vertex color, and order. Shares tri_ray_t() and the two-sided shading
    // rule with surface.h, nothing else.

    // True when the mesh must be composited (alpha < 1); `colors` has no alpha.
    inline bool surface_tri_translucent(const SurfaceTriPlot& s) {
        return s.opts.alpha < 1.0f || (!s.colormapped() && s.opts.color->a < 1.0f);
    }

    inline float surface_tri_alpha(const SurfaceTriPlot& s) {
        const float base = s.colormapped() ? 1.0f : s.opts.color->a;
        return std::clamp(base * s.opts.alpha, 0.0f, 1.0f);
    }

    inline float surface_tri_edge_alpha(const SurfaceTriPlot& s) {
        return std::clamp(s.opts.edgecolor.a * s.opts.alpha, 0.0f, 1.0f);
    }

    // One face: corners in data space, normal in box space (as SurfaceCell), with
    // a value per vertex since mesh colors interpolate.
    struct SurfaceTriFace {
        Vec3 p[3]; // corners, in the winding `tri` gave
        bool placed = true; // false: a corner a log axis can't place; the face isn't drawn
        std::size_t vert[3] = {0, 0, 0}; // which vertices they are
        Vec3 normal; // unit, box space, sign arbitrary
        float shade = 1.0f; // multiplies the face's colour, flat
        double value[3] = {0.0, 0.0, 0.0}; // each vertex's own colormap value
    };

    // Face `f`. Shade is two-sided |n.l| (mesh winding is often inconsistent); a
    // degenerate face takes the light head-on rather than going black.
    void surface_tri_face(const SurfaceTriPlot& s, std::size_t f,
                          const Transform3D& tf, SurfaceTriFace& out);

    // One vertex's color before the shade (flat or colormapped). Triangles
    // interpolate between vertex values.
    Color surface_tri_vertex_color(const SurfaceTriPlot& s, std::size_t i, const ValueColoring& k);
    // Over vmin..vmax under the mesh's own norm.
    Color surface_tri_vertex_color(const SurfaceTriPlot& s, std::size_t i,
                                   double vmin, double vmax);

    // What a vertex carries to be interpolated across a face: its normalized
    // colormap position, unclamped (the SVG gradient fit needs it affine), or
    // under a non-linear norm the value itself, normalized per pixel
    // (surface_tri_value_t()).
    inline double surface_tri_vertex_t(const SurfaceTriPlot& s, std::size_t i, const ValueColoring& k) {
        return k.kind == ColorNorm::Kind::Linear ? k.t(s.color_at(i)) : s.color_at(i);
    }
    inline double surface_tri_vertex_t(const SurfaceTriPlot& s, std::size_t i,
                                       double vmin, double vmax) {
        const double span = vmax - vmin;
        return span != 0.0 ? (s.color_at(i) - vmin) / span : 0.0;
    }
    // An interpolated surface_tri_vertex_t() as a colormap position.
    inline double surface_tri_value_t(double v, const ValueColoring& k) {
        return k.kind == ColorNorm::Kind::Linear ? v : k.t(v);
    }

    // True when the face is not drawn: a vertex the norm gives no colour.
    inline bool surface_tri_face_masked(const SurfaceTriPlot& s, const SurfaceTriFace& f,
                                        const ValueColoring& k) {
        for (std::size_t v: f.vert)
            if (k.masks(s.color_at(v))) return true;
        return false;
    }

    // A face's final color at a given colormap position: lookup, then shade,
    // then alpha (the shader's order).
    Color surface_tri_shaded_color(const SurfaceTriPlot& s, const SurfaceTriFace& f,
                                   double t);

    // The three edges of one face as data-space endpoint pairs. Shared edges are
    // drawn twice (no edge map); the depth test keeps one.
    void surface_tri_face_edges(const SurfaceTriFace& f, Vec3 out[3][2]);

    // Back-to-front face order by centroid depth. A heuristic (meshes can fold
    // over themselves); the raster path uses depth peeling instead.
    void surface_tri_draw_order(const SurfaceTriPlot& s, const Projector3D& proj,
                                std::vector<std::size_t>& out);

    // The mesh's bounding-box centre distance, comparable with the other kinds'.
    double surface_tri_plot_distance(const SurfaceTriPlot& s, const Projector3D& proj);

    // Ray/face intersection depth (Px3::depth, comparable with the other hit
    // tests); `vertex` is the nearest of the three. False on a miss or behind the
    // eye, or for a face `vc` (surface_tri_coloring(), when given) masks.
    bool surface_tri_ray_hit(const SurfaceTriPlot& s, std::size_t f,
                             const Projector3D& proj, float px, float py,
                             float& depth, std::size_t& vertex,
                             const ValueColoring* vc = nullptr);

    bool surface_tri_ray_hit(const IsosurfaceMesh& s, std::size_t f,
                             const Projector3D& proj, float px, float py,
                             float& depth, std::size_t& vertex);

    // Each extracted level is an indexed mesh with a constant base colour
    // and one shade per vertex, shared by GL and the vector mesh plan.
    struct IsosurfaceLevel {
        double level;
        Color color;
        std::shared_ptr<const IsosurfaceMesh> mesh;
    };
    std::vector<IsosurfaceLevel> isosurface_levels(const IsosurfacePlot& s);
    std::vector<IsosurfaceLevel> isosurface_levels(const IsosurfaceTetPlot& s);
    float isosurface_shade(Vec3 p, Vec3 n, const Transform3D& tf,
                           const std::array<double, 3>& scale, double shading);
    void surface_tri_draw_order(const IsosurfaceMesh& s, const Projector3D& proj,
                                std::vector<std::size_t>& out);
    double surface_tri_plot_distance(const IsosurfaceMesh& s, const Projector3D& proj);

    // One projected face for the SVG path.
    struct SurfaceTriPolygon {
        std::vector<float> xy; // pixel ring, x,y pairs
        std::vector<Vec3> box; // the same ring in box space, for Newell
        Color fill{0, 0, 0, 1}; // already shaded and alpha'd
        Color stroke{0, 0, 0, 1};
        float stroke_width = 0.0f; // 0 = no wireframe
        bool filled = true; // false = one two-point wireframe edge

        // ---- The gradient, for a colormapped mesh or a shaded level -------------
        // On an isosurface, t is the vertex shade and the base colour is fixed.
        PlotKind source = PlotKind::SurfaceTri;
        bool isosurface() const { return source != PlotKind::SurfaceTri; }
        Color base{0, 0, 0, 1};
        // The interpolated value is affine in the triangle's plane, so under
        // orthographic one <linearGradient> per triangle is exact. Under
        // perspective it is a ratio of affine functions of pixel position:
        //
        //     t(x, y) = (na + nx*x + ny*y) / (wa + wx*x + wy*y)
        //
        // (pixels, unclamped t; all w are 1 under ortho). Stops sampled through it
        // are exact along the gradient axis. Split pieces re-derive the axis from
        // their own ring. Under a non-linear norm (`vc`, the mesh's) t is the value
        // itself, normalized per stop.
        bool colormapped = false;
        Colormap cmap = Colormap::Viridis;
        float na = 0.0f, nx = 0.0f, ny = 0.0f;
        float wa = 1.0f, wx = 0.0f, wy = 0.0f;
        ValueColoring vc;
        // Gradient axis at the centroid (unit pixel direction); zero when there is
        // no screen-space gradient, meaning use the flat `fill`.
        float gx = 0.0f, gy = 0.0f;
        // Shade and alpha applied after each stop's colormap lookup.
        float shade = 1.0f;
        float alpha = 1.0f;

        float depth = 0.0f; // the face's own centroid depth
        // The owning mesh's distance, so the SVG writer can merge plans.
        float plot_depth = 0.0f;
        std::size_t plot = 0, face = 0;
    };

    // Every face, projected and ordered back to front, each followed (with the
    // wireframe) by its three edges; shared edges appear twice. Anything behind
    // the eye is clipped.
    std::vector<SurfaceTriPolygon> plan_surface_tri3d(const Projector3D& proj,
                                                      const std::vector<SurfaceTriPlot>& meshes,
                                                      const std::vector<IsosurfacePlot>& isosurfaces = {},
                                                      const std::vector<IsosurfaceTetPlot>& isosurface_tets = {},
                                                      std::vector<std::shared_ptr<const IsosurfaceMesh>>* keep_alive = nullptr);
} // namespace sextant
