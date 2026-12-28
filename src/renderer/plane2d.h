#pragma once
#include "../coord_transform.h"
#include "../coord_transform3d.h"
#include "../plot_objects.h"
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace sextant {
    // A 2D plane in the 3D scene, reduced to what each output path draws. Shared by
    // DataRenderer and the SVG writer so both place a plane's contents identically.

    // A heatmap's four corners on a plane, in parent data space (the GPU buffer
    // survives limit changes and orbits), with texture coordinates. Ring order and
    // uv match DataRenderer::draw_heatmap(): corner 0 is (xrange.lo, yrange.lo) at
    // uv (0,1); v = 0 is the first uploaded row.
    struct PlaneQuad {
        Vec3 p[4];
        float uv[4][2];
        // The plane's normal axis index (0/1/2), where the offset was applied.
        int normal_axis = 2;
    };

    PlaneQuad plane_heatmap_quad(const HeatmapPlot& hp, PlaneOrientation orient,
                                 double offset);

    // ---------------------------------------------------------------------------
    // The plane's raster
    // ---------------------------------------------------------------------------
    // A plane's contents are rendered in 2D call order into their own
    // framebuffer and enter the scene as one textured quad. The raster spans the
    // parent's limits (the box face), so content outside them is clipped. No GL
    // here, so it is testable without a context.
    struct PlaneRaster {
        // Sheet allocation, which can be smaller than the nominal sheet for a
        // large, clipped cell. The nominal sheet still defines artist pixel sizes.
        int w = 1, h = 1;
        float sample_ratio = 1.0f;

        // Map parent limits onto the nominal sheet for ordinary 2D draw calls.
        CoordTransform tr;

        // The quad in parent data space; corner 0 is (u_min, v_min), running u
        // then v.
        Vec3 p[4];
        float uv[4][2];
        int normal_axis = 2;

        // Box units per nominal sheet pixel (square). Shared with SVG so stroke
        // widths on a plane match in both outputs.
        double box_per_px = 1.0;

        // Where the plane stands on its normal axis (plane_offset()).
        double offset = 0.0;
    };

    // The raster's longer side in logical pixels, from the frame.
    int plane_raster_cap(const PlotRect& frame);

    PlaneRaster plane_raster(const Transform3D& tf, PlaneOrientation orient,
                             double offset, int max_dim, int nominal_dim = 0);

    // Preferred overload: the cap comes from the projector's frame.
    PlaneRaster plane_raster(const Projector3D& proj, PlaneOrientation orient,
                             double offset);

    // Colormapped RGBA, rows top-down with the origin flip applied (row 0 is the
    // yrange.hi edge), for both the texture upload and the SVG <image>.
    std::vector<std::uint8_t> plane_heatmap_rgba(const HeatmapPlot& hp);

    // ---------------------------------------------------------------------------
    // The other 2D kinds as primitives in parent data space
    // ---------------------------------------------------------------------------
    //   Tri     a filled area in the plane      -- bar bodies, error-bar boxes
    //   Seg     a stroke in the scene           -- lines, bar edges, whiskers
    //   Marker  a symbol                        -- scatter and scatter_z points
    //   Heatmap one of the sheet's heatmaps, by index (the batch's `begin`); its
    //           pixels are plane_heatmap_rgba()'s
    //
    // A Seg's width is pixels at the box centre, converted to a box length.
    struct PlaneGeometry {
        struct Tri {
            Vec3 p[3];
            Color fill;
        };

        struct Seg {
            Vec3 a, b;
            Color color;
            float width_px = 1.0f;
        };

        struct Marker {
            Vec3 p;
            Color color;
            float size_px = 1.0f;
            MarkerStyle marker = MarkerStyle::Circle;
            // Outline inside the boundary, in raster pixels (0 = none).
            Color edge{};
            float edge_px = 0.0f;
        };

        std::vector<Tri> tris;
        std::vector<Seg> segs;
        std::vector<Marker> markers;

        // The 2D call order as consecutive ranges into the three lists, or a
        // heatmap, heatmap_tri or contourf by its index in the sheet (fills and
        // strokes alternate, and coplanar primitives can't be depth-sorted).
        struct Batch {
            enum class Kind { Tri, Seg, Marker, Heatmap, HeatmapTri, Contour } kind = Kind::Tri;

            std::size_t begin = 0, end = 0;
        };

        std::vector<Batch> batches;

        bool empty() const { return batches.empty(); }
    };

    // Everything on `p`, in 2D draw order (draw_order()). Used by the SVG
    // writer only; the raster path draws into the plane's framebuffer instead.
    // `raster` is the plane's raster (plane_raster()): its transform, in which shapes
    // and spans are laid out as the raster path lays them out, and its offset; null =
    // a stand-in transform and the plane's own offset.
    // Markers are drawn into the plane, so they foreshorten with it; `size` is in
    // raster pixels.
    PlaneGeometry plane_geometry(const PlaneSnapshot& p, const PlaneRaster* raster = nullptr);

    // Distance of the plane's centre from the eye; the whole-object heuristic,
    // comparable with bar3d_plot_distance().
    double plane_distance(const PlaneSnapshot& p, const Projector3D& proj);

    // Number of sheet or image corners in front of the near plane.
    int plane_front_corners(const Projector3D& proj, const Vec3 (&corners)[4]);

    // ---------------------------------------------------------------------------
    // SVG: the warp problem
    // ---------------------------------------------------------------------------
    // Perspective images are pre-warped unless an affine approximation is
    // requested. Fills, strokes and markers stay vector either way.
    struct PlaneImageOptions {
        bool affine = false;
        std::function<float(int zorder)> dpi{};
        std::optional<PlotRect> viewport{}; // bounds a free cell's raster allocations
    };
    struct PlanePlanItem {
        // Which form this item took; exactly one payload is populated. One ordered
        // list because the order runs across forms (layers of one picture).
        enum class Form { Image, Polys, Strokes, Markers };

        Form form = Form::Image;

        // Form::Image -- colormapped pixels, plus the matrix(a b c d e f) mapping
        // the unit image square (0,0 top-left) onto figure pixels.
        std::vector<std::uint8_t> rgba;
        int rows = 0, cols = 0;
        float matrix[6] = {1, 0, 0, 1, 0, 0};

        // A pre-warped image uses this pixel rect instead of the matrix, with
        // the near-clipped plane outline as its clip when Newell hasn't split it.
        PlotRect rect{};
        std::vector<float> outline;

        // Form::Polys -- the plane's filled areas, near-plane clipped.
        struct Poly {
            std::vector<float> xy;
            Color fill;
        };

        std::vector<Poly> polys;

        // Form::Strokes -- open pixel polylines, one width each.
        struct Stroke {
            std::vector<float> xy;
            Color color;
            float width = 1.0f;
        };

        std::vector<Stroke> strokes;

        // Form::Markers -- a symbol at a pixel, at its pixel size.
        struct Mark {
            float x = 0, y = 0, size = 0;
            Color color;
            MarkerStyle marker = MarkerStyle::Circle;
            // Outline inside the boundary (0 wide = none), final RGBA.
            Color edge{};
            float edge_width = 0.0f;
        };

        std::vector<Mark> marks;

        // Whole-plane opacity; per-primitive colors carry only their own alpha.
        float alpha = 1.0f;

        // The plane's distance from the eye (larger is further); the same for all
        // of a plane's items, so a stable sort keeps them together.
        float depth = 0.0f;

        // Provenance (plane, plot object); a warped run names its first plot.
        std::size_t plane = 0, plot = 0;

        // The plane's quad in box space, which the painter orders and splits the
        // plane by; split pieces are drawn through the piece's outline.
        Vec3 quad[4]{};

        // Approximation, near-plane fallback or reduced image resolution, for the report and SVG.
        std::string warning;
    };

    // Every plane's items, ordered back to front by plane distance, 2D painter
    // order within a plane. Empty planes produce nothing.
    std::vector<PlanePlanItem> plan_planes3d(const Projector3D& proj,
                                             const std::vector<PlaneSnapshot>& planes,
                                             const PlaneImageOptions& images = {});
} // namespace sextant
