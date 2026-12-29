#pragma once
#include "events.h"
#include "export.h"
#include "style.h"
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace sextant {
    // A point or direction in box coordinates.
    class PolarAxes;
    namespace detail { struct CellAccess; }

    struct Vec3 {
        double x = 0.0, y = 0.0, z = 0.0;
    };

    // Side lengths of the box every 3D axes normalizes its data onto, centred on
    // the origin. Camera values are in box units, so they are independent of data
    // units. {1,1,1} is a cube; {2,1,1} draws x twice as long as y.
    struct BoxAspect {
        double x = 1.0, y = 1.0, z = 1.0;
    };

    // How Axes3D::set_aspect() sizes the box, as matplotlib's 3D set_aspect():
    //
    //   Auto     the BoxAspect (set_box_aspect()).
    //   Equal    one unit as long on every axis: the sides follow the limit
    //            spans in scale space (decades on a log axis), the longest as
    //            long as the BoxAspect's longest side.
    //   EqualXY  the same for the two named axes only; the third keeps its
    //   EqualXZ  BoxAspect side, scaled as the pair's diagonal is.
    //   EqualYZ
    //
    // The box changes, never the limits.
    enum class Aspect3D { Auto, Equal, EqualXY, EqualXZ, EqualYZ };

    // Orthographic (default) keeps parallel edges parallel, so lengths are
    // comparable anywhere in the box; perspective adds depth cues.
    enum class Projection {
        Orthographic,
        Perspective,
    };

    // Orbit camera in box coordinates. The box is fitted to the cell every frame,
    // so `zoom` scales that fit and there is no distance to set.
    struct Camera3D {
        // Degrees. Azimuth is about the box's z axis (0 looks along +x); elevation
        // is above the xy plane, clamped to +-89.
        double azimuth = -60.0;
        double elevation = 30.0;

        // Box-space point the camera orbits; defaults to the box centre.
        Vec3 target{0.0, 0.0, 0.0};

        // Magnifies the fitted picture (> 1 in, < 1 out). Does not change the
        // amount of perspective; that is `fov`.
        double zoom = 1.0;

        Projection projection = Projection::Orthographic;

        // Vertical field of view in degrees, perspective only; clamped to [5, 120].
        // The eye distance is derived from it: narrow = distant and nearly
        // parallel, wide = close and strongly foreshortened.
        double fov = 45.0;
    };

    // A pair of box axes, named by the two it spans; the third is its normal.
    // bar3d: the axis bars stand along. Plane2D: the plane's facing.
    //
    //   XY -> bars stand along z, on an x-y grid
    //   YZ -> along x, on a y-z grid
    //   ZX -> along y, on a z-x grid
    enum class PlaneOrientation { XY, YZ, ZX };

    struct Plane2DOptions {
        // Whole-plane opacity; multiplies the objects' own alpha. Below 1 the plane
        // must be depth-sorted per camera, so 1 is the cheap path.
        float alpha = 1.0f;

        // Hides the drawing only; limits, colorbars and legend keys stay, so
        // toggling a slice off never rescales the box.
        bool visible = true;
        int zorder = 0; // the whole plane, independent of the order on its sheet
    };

    struct Bar3DOptions {
        // Unset = the axes' next color-cycle color, taken at the call (see
        // Axes3D::set_color_cycle()). The Data panel shows the color taken.
        std::optional<Color> color;

        // Multiplies the own alpha of `color` and `edgecolor`. Below 1 bars are
        // translucent and every face is drawn back to front. This needs
        // per-camera ordering every frame; exactly 1 keeps the cheap depth-buffer
        // path.
        float alpha = 1.0f;

        // Footprint as a fraction of the grid spacing in each direction; 1.0 makes
        // neighbours touch.
        float width = 0.8f; // along u
        float depth = 0.8f; // along v

        // Base of every bar, unless the `bottoms` overload is used.
        double bottom = 0.0;

        // Per-face flat shading from a light fixed in box space, so a face keeps
        // its brightness while orbiting. 0 = flat `color`, 1 = dimmest face black.
        float shading = 0.45f;

        // Bar outlines. Width is in pixels at the bar's depth (thinner when
        // distant under perspective). Translucent bars show all twelve edges;
        // for solid outlines on faint bars, lower `color`'s alpha, not `alpha`.
        bool edges = false;
        Color edgecolor = Color::Black;
        float edge_linewidth = 1.0f;

        // Legend key: a swatch of `color`. Empty draws no key.
        std::string name;
        bool show_legend = true;
        bool visible = true;     // see LineOptions::visible

        // Optional hover text per bar, below the default "x=.., y=.., height=.."
        // line. Indexed like `heights`. Empty or out of range = none.
        std::vector<std::string> hint_labels;
        int zorder = 0; // see Axes3D::set_zorder()
    };

    // A surface over the same `u x v` grid as bar3d, with `heights` laid out the
    // same way (row-major, u major).
    struct SurfaceOptions {
        // Flat color of every cell, unless `colormap` is on. Unset: see
        // Bar3DOptions::color; with `colormap` on it takes the next color without
        // advancing the cycle.
        std::optional<Color> color;

        // Color each cell by its height instead.
        bool colormap = false;
        Colormap cmap = Colormap::Viridis;

        // Colormap range in data units. Equal (default) means the surface's own
        // range -- unlike HeatmapOptions/ScatterZOptions, whose default is 0..1
        // (under log, from the smallest height above 0).
        float vmin = 0.0f, vmax = 0.0f;

        // See ColorNorm; over the resolved range, with `colormap` on. A cell is
        // coloured by its four heights' mean; one the norm gives no colour (<= 0
        // under log, outside the boundaries) is not drawn.
        ColorNorm norm;

        // Draw a colorbar (only with `colormap` on). It spans the resolved range.
        bool colorbar = false;

        // Names the colorbar scale when `colormap` is on; otherwise keys the
        // legend with a swatch of `color`. A colormapped surface has no legend key.
        std::string name;
        bool show_legend = true; // see LineOptions::show_legend
        bool visible = true;     // see LineOptions::visible

        // Multiplies the own alpha of `color` and `edgecolor`. Below 1 the surface
        // is translucent. Against other translucent objects the ordering is a
        // heuristic.
        float alpha = 1.0f;

        // Per-cell flat shading from bar3d's box-space light. 0 = flat, 1 = unlit
        // cells black.
        float shading = 0.45f;

        // Wireframe along the sampling grid. Width is in pixels at the box centre
        // and thins with distance.
        bool edges = false;
        Color edgecolor = Color::Black;
        float edge_linewidth = 1.0f;

        // Optional hover text per sample (not per cell), below the default
        // "x=.., y=.., z=.." line; indexed like `heights`. The tooltip reports the
        // nearest of a cell's four samples.
        std::vector<std::string> hint_labels;
        int zorder = 0;
    };

    struct IsosurfaceOptions {
        // One color across levels. Unset: see SurfaceOptions::color.
        std::optional<Color> color;
        // Color each level by `cmap` at the level's value through vmin/vmax and
        // `norm` instead; a level the norm cannot map is not drawn.
        bool colormap = false;
        Colormap cmap = Colormap::Viridis;
        float vmin = 0.0f, vmax = 0.0f; // equal: the field's finite range
        ColorNorm norm;
        bool colorbar = false;
        std::string name;
        bool show_legend = true;
        bool visible = true;
        float alpha = 1.0f;
        // Two-sided illumination at each vertex from the field gradient,
        // interpolated across the triangle. 0 = unshaded.
        float shading = 0.45f;
        int zorder = 0;
    };

    // A point of a volume's opacity curve: `alpha` in 0..1 at `value` (data units).
    struct VolumeOpacity {
        double value = 0.0;
        float alpha = 0.0f;
        bool operator==(const VolumeOpacity&) const = default;
    };

    // Color is the colormap's, unlit: for a lit shape add an isosurface() of the
    // same field. A volume has no legend key and takes no color from the cycle.
    struct VolumeOptions {
        Colormap cmap = Colormap::Viridis;
        float vmin = 0.0f, vmax = 0.0f; // equal: the field's finite range
        ColorNorm norm;
        // Up to 16384 points, strictly increasing in value: straight between points
        // along the colorbar (so through `norm`), flat past the ends. Empty: a ramp
        // from 0 at vmin to 0.3 at vmax. A value the norm gives no color is transparent.
        std::vector<VolumeOpacity> opacity;
        // The thickness of material an opacity refers to, as a fraction (> 0) of
        // the volume's longest drawn side: at 0.1, an alpha of 0.3 means a slab a
        // tenth of the volume thick hides 30% of what is behind it. 1 is solid at
        // any thickness.
        float opacity_depth = 0.1f;
        float alpha = 1.0f; // multiplies the curve
        bool colorbar = false;
        std::string name;
        bool visible = true;
        int zorder = 0;
    };

    // A sheet on a triangulated mesh, for data without a `u x v` grid.
    //
    // Color is per vertex and interpolates across a triangle; shading is flat per
    // face. The *value* is interpolated and then colormapped per fragment, so every
    // color on the mesh appears on the colorbar.
    struct SurfaceTriOptions {
        // Flat color of the whole mesh, unless a `colors` vector was given (which
        // is what makes a mesh colormapped; there is no `colormap` flag since a
        // mesh has no height axis). Unset: see SurfaceOptions::color, `colors`
        // standing for `colormap`.
        std::optional<Color> color;

        // Colormap for a `colors` vector; read only by the overloads that take one.
        Colormap cmap = Colormap::Viridis;

        // Colormap range. Equal (default) means the mesh's own range (under log,
        // from the smallest value above 0).
        float vmin = 0.0f, vmax = 0.0f;

        // See ColorNorm; over the resolved range, with a `colors` vector. The value
        // is interpolated and the norm applied per pixel. A triangle with a vertex
        // the norm gives no colour (<= 0 under log, outside the boundaries) is not
        // drawn.
        ColorNorm norm;

        // Draw a colorbar (only with a `colors` vector).
        bool colorbar = false;

        // Names the colorbar scale when colormapped; otherwise keys the legend with
        // a swatch of `color`. A colormapped mesh has no legend key.
        std::string name;
        bool show_legend = true; // see LineOptions::show_legend
        bool visible = true;     // see LineOptions::visible

        // Multiplies the own alpha of `color` and `edgecolor`. Below 1 the mesh is
        // translucent. A mesh can occlude itself; depth peeling resolves that
        // exactly, the sorted fallback approximately.
        float alpha = 1.0f;

        // Per-face flat shading, as SurfaceOptions::shading. Two-sided (|n.l|) and
        // never backface-culled, since mesh winding is often inconsistent.
        float shading = 0.45f;

        // Wireframe: all three edges of every triangle (shared edges drawn twice).
        // Width is in pixels at the box centre and thins with distance.
        bool edges = false;
        Color edgecolor = Color::Black;
        float edge_linewidth = 1.0f;

        // Optional hover text per vertex, index-aligned with x/y/z, below the
        // default "x=.., y=.., z=.." line.
        std::vector<std::string> hint_labels;
        int zorder = 0;
    };

    // Error-bar data in a scene: per-point spans passed to scatter3d()/line3d().
    // A parameter rather than an options field because options are copied into
    // every snapshot. Write with designated initializers:
    //
    //     ax3->scatter3d(x, y, z, {.z_cap_lo = err}, opts);
    //
    // Same rules as the 2D ErrorBar: offsets, magnitude-valued; one end given means
    // symmetric; cap data draws the whisker, box data the box; zero draws nothing
    // on that side and non-finite reads as zero. A non-empty span must hold one
    // entry per point, or the method throws. The spans are copied during the call.
    //
    // In a scene, each whisker and its caps are a flat billboard facing the eye at
    // the point (a whisker pointing at the camera draws nothing). The box is a
    // block per point: `[p - box_lo, p + box_hi]` on axes with box data,
    // ErrorBar3DOptions::boxwidth wide on the others.
    struct ErrorBar3D {
        std::span<const double> x_cap_lo, x_cap_hi, x_box_lo, x_box_hi;
        std::span<const double> y_cap_lo, y_cap_hi, y_box_lo, y_box_hi;
        std::span<const double> z_cap_lo, z_cap_hi, z_box_lo, z_box_hi;

        // True when anything at all has been set.
        bool any() const {
            for (std::span<const double> s: {
                     x_cap_lo, x_cap_hi, x_box_lo, x_box_hi,
                     y_cap_lo, y_cap_hi, y_box_lo, y_box_hi,
                     z_cap_lo, z_cap_hi, z_box_lo, z_box_hi
                 })
                if (!s.empty()) return true;
            return false;
        }
    };

    // A scatter3d's or line3d's error bars as it holds them (Axes3D::scatter3d_errorbar()):
    // ErrorBarData's rule with z added. Converts to ErrorBar3D.
    struct ErrorBar3DData {
        std::vector<double> x_cap_lo, x_cap_hi, x_box_lo, x_box_hi;
        std::vector<double> y_cap_lo, y_cap_hi, y_box_lo, y_box_hi;
        std::vector<double> z_cap_lo, z_cap_hi, z_box_lo, z_box_hi;

        bool any() const { return static_cast<ErrorBar3D>(*this).any(); }

        operator ErrorBar3D() const {
            return { x_cap_lo, x_cap_hi, x_box_lo, x_box_hi, y_cap_lo, y_cap_hi, y_box_lo, y_box_hi,
                     z_cap_lo, z_cap_hi, z_box_lo, z_box_hi };
        }
    };

    // Error-bar style in a scene. Pixel lengths (`linewidth`, `capsize`,
    // `boxwidth`) are measured at the box centre and converted to box units, so a
    // distant error bar keeps its proportions under perspective.
    struct ErrorBar3DOptions {
        // Unset = the series' flat `color`, or black for a series with `colors`.
        std::optional<Color> color;

        // Whisker, caps and box edges. 0 draws no error bar at all.
        float linewidth = 1.0f;

        // Total cap length across each whisker end. 0 = no caps.
        float capsize = 6.0f;

        // Flat crossbar, or an open chevron `capsize` wide and 0.87 x `capsize`
        // long, shrunk when the whisker is shorter.
        CapStyle capstyle = CapStyle::Flat;

        // Block extent on each axis without box data.
        float boxwidth = 10.0f;

        // Opacity of the block's faces as a fraction of `color`'s alpha; 0 drops
        // them. The whole error bar also takes the series' `alpha`.
        float box_alpha = 0.25f;
    };

    // Markers at points in the scene: the 3D scatter() and scatter_z() in one. A
    // `colors` vector makes it colormapped. Note: in 3D `z` is a coordinate; the
    // color dimension is `colors` (unlike 2D scatter_z, where z is the color).
    struct Scatter3DOptions {
        // Flat color of every marker, unless a `colors` vector was given. Unset:
        // see SurfaceTriOptions::color.
        std::optional<Color> color;

        // Marker diameter in pixels, constant regardless of depth.
        float size = 20.0f;
        // Per-point diameters; see ScatterOptions::sizes (read back through
        // Scatter3DData::sizes).
        std::vector<double> sizes;
        MarkerStyle marker = MarkerStyle::Circle;

        // Multiplies the own alpha of every color (fill, outline, error bars), as
        // ScatterOptions::alpha. Below 1 markers are translucent (the expensive
        // path). Defaults to 1, unlike ScatterOptions::alpha's 0.8.
        float alpha = 1.0f;
        bool filled = true; // see ScatterOptions::filled

        // Marker outline; see ScatterOptions::edgecolor. Unset color = the
        // marker's own fill color. `depthshade` darkens the outline with the fill;
        // a marker with an outline below full alpha takes the translucent path.
        std::optional<Color> edgecolor;
        float edge_linewidth = 0.0f;

        // Darken markers toward black with distance: `depthshade * t`, t from 0 at
        // the box's near face to 1 at its far face (the box's extent, not the
        // series'). 0 = off. The legend key and colorbar are never darkened.
        float depthshade = 0.0f;

        // Colormap for a `colors` vector; read only by the overloads that take one.
        Colormap cmap = Colormap::Viridis;

        // Colormap range. Equal (default) means the series' own range (under log,
        // from the smallest value above 0).
        float vmin = 0.0f, vmax = 0.0f;

        // See ColorNorm; over the resolved range, with a `colors` vector. A point
        // the norm gives no colour (<= 0 under log, outside the boundaries) is not
        // drawn or hovered; its error bars still are.
        ColorNorm norm;

        // Draw a colorbar (only with a `colors` vector). It spans the resolved range.
        bool colorbar = false;

        // Legend key: the marker filled with `color`, or for a `colors` series
        // filled white with a black edge. With `colors` it also names the
        // colorbar scale.
        std::string name;
        bool show_legend = true; // see LineOptions::show_legend
        bool visible = true;     // see LineOptions::visible

        // Style of the error bars passed as an ErrorBar3D.
        ErrorBar3DOptions errorbar;

        // Optional hover text per point, index-aligned with x/y/z, below the
        // default "x=.., y=.., z=.." line (plus "c=.." with `colors`).
        std::vector<std::string> hint_labels;
        int zorder = 0;
    };

    // A path through the points in the order given: the 3D line().
    struct Line3DOptions {
        // Flat color of the path, unless a `colors` vector was given. Unset: see
        // SurfaceTriOptions::color.
        std::optional<Color> color;

        // Width in pixels at the box centre, converted once to a length in the box,
        // so under perspective a distant stretch is thinner.
        float linewidth = 1.5f;

        // No `linestyle`: a world-space ribbon has no pixel arc length to dash.

        // Multiplies `color`'s own alpha, and the error bars'. Below 1 the path
        // is translucent (the expensive path).
        float alpha = 1.0f;

        // Add a closing segment from the last point to the first. No point is
        // added; with `colors` it ramps from the last color back to the first.
        bool loop = false;

        // Darken toward black with distance, as Scatter3DOptions::depthshade.
        float depthshade = 0.0f;

        // Colormap for a `colors` vector; read only by the overloads that take one.
        Colormap cmap = Colormap::Viridis;

        // Colormap range. Equal (default) means the series' own range (under log,
        // from the smallest value above 0).
        float vmin = 0.0f, vmax = 0.0f;

        // See ColorNorm; over the resolved range, with a `colors` vector. A
        // segment's value is interpolated and the norm applied per pixel; a
        // segment with an end the norm gives no colour (<= 0 under log, outside
        // the boundaries) is not drawn.
        ColorNorm norm;

        // Draw a colorbar (only with a `colors` vector).
        bool colorbar = false;

        // Legend key: a short segment in `color`, or for a `colors` series the
        // colormap swept along it.
        std::string name;
        bool show_legend = true; // see LineOptions::show_legend
        bool visible = true;     // see LineOptions::visible

        // Style of the error bars passed as an ErrorBar3D.
        ErrorBar3DOptions errorbar;

        // Optional hover text per vertex, index-aligned with x/y/z.
        std::vector<std::string> hint_labels;
        int zorder = 0;
    };

    // An arrow field in the scene: the 3D quiver() (Axes3D::quiver3d()).
    struct Quiver3DOptions {
        // Unset: see SurfaceTriOptions::color. With a `c` per arrow each arrow is
        // its c through cmap/vmin/vmax/norm instead, `color` is unused, and the
        // cycle is not advanced (as QuiverOptions::color).
        std::optional<Color> color;

        // Multiplies the colour's own alpha. Below 1 the arrows are translucent
        // (the expensive path).
        float alpha = 1.0f;

        // Colormap for `c`; read only by the overload that takes it.
        Colormap cmap = Colormap::Viridis;

        // Colormap range. Equal (default) means the arrows' own c range (under
        // log, from the smallest c above 0).
        float vmin = 0.0f, vmax = 0.0f;

        // See ColorNorm; over the resolved range. Under log an arrow with c <= 0
        // is not drawn, under boundaries one outside them.
        ColorNorm norm;

        // A colorbar for the mapped colours (only with `c`); `name` labels it.
        bool colorbar = false;

        // Data units of arrow per unit of vector, as QuiverOptions::amp: an arrow
        // runs from (x, y, z) to (x, y, z) + amp * (u, v, w), so it points along
        // (u, v, w) only where one unit is as long on every axis (see
        // BoxAspect). Unset = chosen at the call from the data, as 2D's (the x
        // extent of the anchors, else y, else z, over the mean 3D length) and
        // kept.
        std::optional<double> amp;
        QuiverPivot pivot = QuiverPivot::Tail;

        // The arrow's shape in pixels at the box centre (converted once to box
        // lengths, as Line3DOptions::linewidth): a shaft `width` wide, then a
        // triangular head `head_length` long and `head_width` across. An arrow
        // shorter than its head is all head, scaled down to its length. The
        // arrow is flat and turned to face the eye, so one pointing straight at
        // the eye draws nothing.
        float width = 2.0f;
        float head_width = 7.0f;
        float head_length = 8.0f;

        // Darken toward black with distance, as Scatter3DOptions::depthshade.
        float depthshade = 0.0f;

        // Legend key: an arrow in `color`, or for a `c` field white with a black
        // edge (the colorbar explains the colours).
        std::string name;
        bool show_legend = true; // see LineOptions::show_legend
        bool visible = true;     // see LineOptions::visible

        // Optional hover text per arrow, below the default
        // "x=.., y=.., z=..\nu=.., v=.., w=.." (plus ", c=.." with `c`).
        std::vector<std::string> hint_labels;
        int zorder = 0;
    };

    // The box's own furniture; axis annotation is AxesStyle, shared with 2D.
    struct Box3DStyle {
        // The three back panes, named by the axes each spans (pane_xy lies
        // across z); the camera picks which of the two faces is the back one.
        // Off hides that pane's fill and edges; its grid lines stay. See
        // Axes3D::set_box_visible().
        bool pane_xy = true, pane_yz = true, pane_zx = true;
        Color pane_color = {0.94f, 0.94f, 0.96f, 1.0f};
        Color pane_edge_color = {0.75f, 0.75f, 0.78f, 1.0f};

        // Fraction of the frame left empty around the projected box for tick
        // labels and titles. Fixed, not measured from the text, because 3D label
        // positions depend on the camera fit, which depends on the frame.
        float margin = 0.12f;
    };

    // Read-back copies of the 3D kinds, as LineData is for 2D.
    struct Bar3DData {
        PlaneOrientation orient = PlaneOrientation::XY;
        std::vector<double> u, v, heights;
        // Empty = every bar stands on Bar3DOptions::bottom.
        std::vector<double> bottoms;
    };

    struct SurfaceData {
        PlaneOrientation orient = PlaneOrientation::XY;
        std::vector<double> u, v, heights;
    };

    struct IsosurfaceData {
        std::vector<double> x, y, z, values, levels;
    };

    struct VolumeData {
        std::vector<double> x, y, z, values;
    };

    struct IsosurfaceTetData {
        std::vector<double> x, y, z, values;
        std::vector<std::uint32_t> tets; // four indices per tetrahedron, including when generated
        std::vector<double> levels;
    };

    struct SurfaceTriData {
        std::vector<double> x, y, z;
        // As passed, or the Delaunay triangulation derived from an orientation.
        std::vector<std::uint32_t> tri;
        // Empty for a flat mesh.
        std::vector<double> colors;
    };

    struct Scatter3DData {
        std::vector<double> x, y, z;
        // Empty for a flat series.
        std::vector<double> colors;
        // Per-point diameters; see ScatterData::sizes.
        std::vector<double> sizes;
    };

    struct Line3DData {
        std::vector<double> x, y, z;
        // Empty for a flat path.
        std::vector<double> colors;
    };

    struct Quiver3DData {
        std::vector<double> x, y, z, u, v, w;
        // Empty for a flat field.
        std::vector<double> c;
    };

    // Axes3D::text(), text2d() and annotate(): the string and where it is.
    //   text()      (x, y, z) the data point it is drawn at.
    //   text2d()    `in_frame`: (x, y) fractions of the frame; z unused.
    //   annotate()  `arrow`: (x, y, z) the point, the text (dx, dy) pixels from
    //               it, y up.
    struct Text3DData {
        std::string text;
        double x = 0.0, y = 0.0, z = 0.0;
        bool in_frame = false;
        bool arrow = false;
        double dx = 0.0, dy = 0.0;
    };

    // A 2D plane in the 3D scene: one of the three orientations, at an offset along
    // its normal, carrying the 2D plot kinds. In-plane coordinates are the parent's
    // data coordinates (a plane at XY, offset 0.5 spans x and y at z = 0.5), and
    // its data feeds the parent's auto limits. Not an Axes: limits, ticks and
    // titles belong to the parent. Threads: as Axes (see Figure). A Plane2D keeps
    // no pointer to its parent, so one outliving it is safe, merely inert.
    class SEXTANT_API Plane2D {
    public:
        ~Plane2D();

        // The 2D plot kinds, in the parent's data coordinates along the plane's two
        // axes: XY -> (x, y), YZ -> (y, z), ZX -> (z, x). Options mean what they
        // mean in 2D, except that line widths, bar edges and error-bar strokes are
        // pixels at the box centre (they scale with depth under perspective), while
        // markers and contours keep a fixed screen size. An unset `color` comes
        // from the parent axes' color cycle (see Axes3D::set_color_cycle()).
        Plane2D& line(std::span<const double> x, std::span<const double> y,
                      LineOptions opts = {});

        Plane2D& line(std::span<const double> y, LineOptions opts = {});

        Plane2D& scatter(std::span<const double> x, std::span<const double> y,
                         ScatterOptions opts = {});

        Plane2D& scatter_z(std::span<const double> x, std::span<const double> y,
                           std::span<const double> z, ScatterZOptions opts = {});

        Plane2D& bar(std::span<const double> x, std::span<const double> height,
                     BarOptions opts = {});

        // With error bars, as on Axes. See ErrorBar.
        Plane2D& line(std::span<const double> x, std::span<const double> y,
                      const ErrorBar& err, LineOptions opts = {});

        Plane2D& line(std::span<const double> y, const ErrorBar& err, LineOptions opts = {});

        Plane2D& scatter(std::span<const double> x, std::span<const double> y,
                         const ErrorBar& err, ScatterOptions opts = {});

        Plane2D& scatter_z(std::span<const double> x, std::span<const double> y,
                           std::span<const double> z, const ErrorBar& err,
                           ScatterZOptions opts = {});

        Plane2D& bar(std::span<const double> x, std::span<const double> height,
                     const ErrorBar& err, BarOptions opts = {});

        // X slowest, ranges at the outer edges, as Axes::heatmap(). Reversed mirrors,
        // degenerate throws. Contours keep a fixed width on screen.
        Plane2D& heatmap(std::span<const double> data, Range xrange, Range yrange,
                         int nx, int ny, HeatmapOptions opts = {});

        // An RGB or RGBA image, as Axes::imshow_rgb().
        Plane2D& imshow_rgb(std::span<const double> data, int rows, int cols, int channels,
                            ImageOptions opts = {});

        Plane2D& imshow_rgb(std::span<const std::uint8_t> data, int rows, int cols, int channels,
                            ImageOptions opts = {});

        // Cells of any size, as Axes::heatmap_rec().
        Plane2D& heatmap_rec(std::span<const double> data,
                             std::span<const double> x_edges, std::span<const double> y_edges,
                             HeatmapRecOptions opts = {});

        // A heatmap over triangles, as Axes::heatmap_tri() (both forms).
        Plane2D& heatmap_tri(std::span<const double> x, std::span<const double> y,
                             std::span<const double> values, std::span<const std::uint32_t> tri,
                             HeatmapTriOptions opts = {});

        Plane2D& heatmap_tri(std::span<const double> x, std::span<const double> y,
                             std::span<const double> values, HeatmapTriOptions opts = {});

        // Contour lines, or filled contours with ContourOptions::filled, as
        // Axes::contour(): z[i * y.size() + j] at (x[i], y[j]).
        Plane2D& contour(std::span<const double> x, std::span<const double> y, std::span<const double> z,
                         ContourOptions opts = {});

        // The area between two curves, as Axes::fill().
        Plane2D& fill(std::span<const double> x, std::span<const double> y1,
                              std::span<const double> y2, FillOptions opts = {});

        Plane2D& fill(std::span<const double> x, std::span<const double> y1,
                              double y2 = 0.0, FillOptions opts = {});

        // A band across the plane between two values: over the plane's v by default,
        // its u with Vertical, as Axes::axspan(); the frame it spans is the plane.
        // Axes::axline() has no counterpart on a plane.
        Plane2D& axspan(double lo, double hi, AxSpanOptions opts = {});

        // Filled shapes, as Axes::shape_poly(), shape_circle() and shape_wedge();
        // Pixels and Fraction positions are on the plane's own sheet.
        Plane2D& shape_poly(std::span<const double> x, std::span<const double> y, PolyOptions opts = {});

        Plane2D& shape_circle(Pos cx, Pos cy, Pos r, CircleOptions opts = {});

        Plane2D& shape_wedge(Pos cx, Pos cy, Pos r, double theta1, double theta2, WedgeOptions opts = {});

        // Stacked areas, as Axes::stack().
        Plane2D& stack(std::span<const double> x, std::span<const std::vector<double>> ys,
                       StackOptions opts = {});

        // Stacked bars, as Axes::bar_stack().
        Plane2D& bar_stack(std::span<const double> x, std::span<const std::vector<double>> heights,
                           BarStackOptions opts = {});

        // An arrow field, as Axes::quiver().
        Plane2D& quiver(std::span<const double> x, std::span<const double> y,
                        std::span<const double> u, std::span<const double> v,
                        QuiverOptions opts = {});

        Plane2D& quiver(std::span<const double> x, std::span<const double> y,
                        std::span<const double> u, std::span<const double> v,
                        std::span<const double> c, QuiverOptions opts = {});

        // Position along the plane's normal axis, in data units.
        Plane2D& set_offset(double offset);

        // Whole-plane opacity; multiplies the objects' own alpha.
        Plane2D& set_alpha(float alpha);

        // Clears the plane's objects; the parent's color cycle carries on.
        Plane2D& cla();

        PlaneOrientation orientation() const;

        double offset() const;

        // Identity, as on Axes: id() is the plane's own (Axes3D::remove_plane() takes
        // it), last_object() the latest object made on it, remove() and
        // find_object() as Axes's, over the plane's objects.
        ObjectId id() const;
        ObjectId last_object() const;
        bool remove(ObjectId id);
        std::optional<ObjectLocation> find_object(ObjectId id) const;

        // Paint order within the plane, as Axes::set_zorder() and zorder().
        bool set_zorder(ObjectId id, int zorder);
        std::optional<int> zorder(ObjectId id) const;

        // Read-back of the plane's own objects, as on Axes (limits and titles
        // are the parent's).
        // Plot objects of each kind, in the order they were added. `*_data(i)`
        // returns a copy and throws std::out_of_range for i >= `*_count()`.
        std::size_t line_count() const;
        LineData line_data(std::size_t i) const;

        std::size_t scatter_count() const;
        ScatterData scatter_data(std::size_t i) const;

        std::size_t scatter_z_count() const;
        ScatterZData scatter_z_data(std::size_t i) const;

        // bar() and hist() alike.
        std::size_t bar_count() const;
        BarData bar_data(std::size_t i) const;

        // heatmap() and imshow() alike.
        std::size_t heatmap_count() const;
        HeatmapData heatmap_data(std::size_t i) const;

        std::size_t fill_count() const;
        FillData fill_data(std::size_t i) const;

        std::size_t stack_count() const;
        StackData stack_data(std::size_t i) const;

        std::size_t bar_stack_count() const;
        BarStackData bar_stack_data(std::size_t i) const;

        std::size_t axspan_count() const;
        AxSpanData axspan_data(std::size_t i) const;

        std::size_t shape_poly_count() const;
        PolyData shape_poly_data(std::size_t i) const;

        std::size_t shape_circle_count() const;
        CircleData shape_circle_data(std::size_t i) const;

        std::size_t shape_wedge_count() const;
        WedgeData shape_wedge_data(std::size_t i) const;

        std::size_t heatmap_tri_count() const;
        HeatmapTriData heatmap_tri_data(std::size_t i) const;

        std::size_t contour_count() const;
        ContourData contour_data(std::size_t i) const;

        std::size_t quiver_count() const;
        QuiverData quiver_data(std::size_t i) const;

        // Replace object i's data, as Axes::set_line_data() and its siblings.
        Plane2D& set_line_data(std::size_t i, const LineData& data);

        Plane2D& set_line_data(std::size_t i, std::span<const double> x, std::span<const double> y);

        Plane2D& set_scatter_data(std::size_t i, const ScatterData& data);

        Plane2D& set_scatter_data(std::size_t i, std::span<const double> x, std::span<const double> y);

        Plane2D& set_scatter_z_data(std::size_t i, const ScatterZData& data);

        Plane2D& set_scatter_z_data(std::size_t i, std::span<const double> x,
                                    std::span<const double> y, std::span<const double> z);

        Plane2D& set_bar_data(std::size_t i, const BarData& data);

        Plane2D& set_bar_data(std::size_t i, std::span<const double> x,
                              std::span<const double> height);

        // Points with error bars, and the error bars on their own, as
        // Axes::set_line_data(i, data, err), Axes::line_errorbar() and
        // Axes::set_line_errorbar().
        Plane2D& set_line_data(std::size_t i, const LineData& data, const ErrorBar& err);

        Plane2D& set_scatter_data(std::size_t i, const ScatterData& data, const ErrorBar& err);

        Plane2D& set_scatter_z_data(std::size_t i, const ScatterZData& data, const ErrorBar& err);

        Plane2D& set_bar_data(std::size_t i, const BarData& data, const ErrorBar& err);

        ErrorBarData line_errorbar(std::size_t i) const;

        ErrorBarData scatter_errorbar(std::size_t i) const;

        ErrorBarData scatter_z_errorbar(std::size_t i) const;

        ErrorBarData bar_errorbar(std::size_t i) const;

        Plane2D& set_line_errorbar(std::size_t i, const ErrorBar& err);

        Plane2D& set_scatter_errorbar(std::size_t i, const ErrorBar& err);

        Plane2D& set_scatter_z_errorbar(std::size_t i, const ErrorBar& err);

        Plane2D& set_bar_errorbar(std::size_t i, const ErrorBar& err);

        // A plot's options read back and replaced, as Axes::line_options() and
        // Axes::set_line_options().
        LineOptions line_options(std::size_t i) const;

        ScatterOptions scatter_options(std::size_t i) const;

        ScatterZOptions scatter_z_options(std::size_t i) const;

        BarOptions bar_options(std::size_t i) const;

        HeatmapOptions heatmap_options(std::size_t i) const;

        HeatmapTriOptions heatmap_tri_options(std::size_t i) const;

        ContourOptions contour_options(std::size_t i) const;

        Plane2D& set_line_options(std::size_t i, LineOptions opts);

        Plane2D& set_scatter_options(std::size_t i, ScatterOptions opts);

        Plane2D& set_scatter_z_options(std::size_t i, ScatterZOptions opts);

        Plane2D& set_bar_options(std::size_t i, BarOptions opts);

        Plane2D& set_heatmap_options(std::size_t i, HeatmapOptions opts);

        Plane2D& set_heatmap_tri_options(std::size_t i, HeatmapTriOptions opts);

        Plane2D& set_contour_options(std::size_t i, ContourOptions opts);

        Plane2D& set_heatmap_data(std::size_t i, const HeatmapData& data);

        Plane2D& set_heatmap_data(std::size_t i, std::span<const double> data, Range xrange, Range yrange,
                                  int nx, int ny);

        Plane2D& set_fill_data(std::size_t i, const FillData& data);

        Plane2D& set_fill_data(std::size_t i, std::span<const double> x, std::span<const double> y1,
                               std::span<const double> y2);

        // As Axes::set_stack_data().
        Plane2D& set_stack_data(std::size_t i, const StackData& data);

        Plane2D& set_stack_data(std::size_t i, std::span<const double> x,
                                std::span<const std::vector<double>> ys);

        // As Axes::set_bar_stack_data().
        Plane2D& set_bar_stack_data(std::size_t i, const BarStackData& data);

        Plane2D& set_bar_stack_data(std::size_t i, std::span<const double> x,
                                    std::span<const std::vector<double>> heights);

        Plane2D& set_axspan_data(std::size_t i, const AxSpanData& data);

        Plane2D& set_shape_poly_data(std::size_t i, const PolyData& data);

        Plane2D& set_shape_poly_data(std::size_t i, std::span<const double> x, std::span<const double> y);

        Plane2D& set_shape_circle_data(std::size_t i, const CircleData& data);

        Plane2D& set_shape_wedge_data(std::size_t i, const WedgeData& data);

        // A heatmap_tri()'s vertices, values and triangles, checked as the explicit
        // form of heatmap_tri() checks them (`tri` is required; nothing re-triangulates).
        // The span form without `tri` keeps the triangles, so the vertex count must
        // stay. hint_labels are kept while the vertex count is unchanged.
        Plane2D& set_heatmap_tri_data(std::size_t i, const HeatmapTriData& data);

        Plane2D& set_heatmap_tri_data(std::size_t i, std::span<const double> x, std::span<const double> y,
                                      std::span<const double> values, std::span<const std::uint32_t> tri);

        Plane2D& set_heatmap_tri_data(std::size_t i, std::span<const double> x, std::span<const double> y,
                                      std::span<const double> values);

        // As Axes::set_contour_data().
        Plane2D& set_contour_data(std::size_t i, const ContourData& data);
        Plane2D& set_contour_data(std::size_t i, std::span<const double> x, std::span<const double> y,
                                  std::span<const double> z);

        Plane2D& set_quiver_data(std::size_t i, const QuiverData& data);

        Plane2D& set_quiver_data(std::size_t i, std::span<const double> x, std::span<const double> y,
                                 std::span<const double> u, std::span<const double> v);

        // Show or hide object i, as Axes::set_line_visible() and its siblings:
        // a hidden object leaves the box's auto limits, the legend and the
        // colorbars (unlike the plane's own Plane2DOptions::visible), and a
        // plane whose objects are all hidden counts as empty.
        Plane2D& set_line_visible(std::size_t i, bool visible);
        bool line_visible(std::size_t i) const;

        Plane2D& set_scatter_visible(std::size_t i, bool visible);
        bool scatter_visible(std::size_t i) const;

        Plane2D& set_scatter_z_visible(std::size_t i, bool visible);
        bool scatter_z_visible(std::size_t i) const;

        Plane2D& set_bar_visible(std::size_t i, bool visible);
        bool bar_visible(std::size_t i) const;

        Plane2D& set_heatmap_visible(std::size_t i, bool visible);
        bool heatmap_visible(std::size_t i) const;

        Plane2D& set_fill_visible(std::size_t i, bool visible);
        bool fill_visible(std::size_t i) const;

        Plane2D& set_stack_visible(std::size_t i, bool visible);
        bool stack_visible(std::size_t i) const;

        Plane2D& set_bar_stack_visible(std::size_t i, bool visible);
        bool bar_stack_visible(std::size_t i) const;

        Plane2D& set_axspan_visible(std::size_t i, bool visible);
        bool axspan_visible(std::size_t i) const;

        Plane2D& set_shape_poly_visible(std::size_t i, bool visible);
        bool shape_poly_visible(std::size_t i) const;

        Plane2D& set_shape_circle_visible(std::size_t i, bool visible);
        bool shape_circle_visible(std::size_t i) const;

        Plane2D& set_shape_wedge_visible(std::size_t i, bool visible);
        bool shape_wedge_visible(std::size_t i) const;
        Plane2D& set_heatmap_tri_visible(std::size_t i, bool visible);
        bool heatmap_tri_visible(std::size_t i) const;
        Plane2D& set_contour_visible(std::size_t i, bool visible);
        bool contour_visible(std::size_t i) const;

        Plane2D& set_quiver_visible(std::size_t i, bool visible);
        bool quiver_visible(std::size_t i) const;

    private:
        struct Impl;
        std::unique_ptr<Impl> d;
        friend class Axes3D;
        friend class Figure;

        Plane2D(PlaneOrientation orient, double offset, Plane2DOptions opts);
    };

    // Threads: as Axes (see Figure).
    class SEXTANT_API Axes3D {
    public:
        ~Axes3D();

        // This cell's stable identity in its Figure (see Event::cell_id).
        CellId cell_id() const;

        // Whole decorated cells in fractions of this data frame (see Axes::inset_axes).
        std::shared_ptr<Axes> inset_axes(AxesRect rect);
        std::shared_ptr<Axes3D> inset_axes3d(AxesRect rect);
        std::shared_ptr<PolarAxes> inset_axes_polar(AxesRect rect);

        // The free cell's whole rectangle, not its data frame. Both calls throw
        // std::invalid_argument for grid axes.
        AxesRect position() const;
        Axes3D& set_position(AxesRect rect);

        // Whole-cell paint order, independent of scene groups (see Axes::cell_zorder).
        int cell_zorder() const;
        Axes3D& set_cell_zorder(int zorder);

        // ----------------------------------------------------------------
        // Plot types
        // ----------------------------------------------------------------
        // Bars on the grid `u` x `v`, standing along `orient`'s normal. `heights`
        // is |u| x |v| row-major, u major. Throws if a vector is empty or
        // non-finite, or `heights` is not |u| * |v| long. `bottoms`, indexed like
        // `heights`, gives each bar its own base (default Bar3DOptions::bottom).
        Axes3D& bar3d(PlaneOrientation orient,
                      std::span<const double> u, std::span<const double> v,
                      std::span<const double> heights, Bar3DOptions opts = {});

        Axes3D& bar3d(PlaneOrientation orient,
                      std::span<const double> u, std::span<const double> v,
                      std::span<const double> heights,
                      std::span<const double> bottoms, Bar3DOptions opts = {});

        // A surface over the grid `u` x `v`, rising along `orient`'s normal. Same
        // layout and throw conditions as bar3d; the grid must be at least 2 x 2.
        Axes3D& surface(PlaneOrientation orient,
                        std::span<const double> u, std::span<const double> v,
                        std::span<const double> heights, SurfaceOptions opts = {});

        // One surface per level of a scalar field. As in contour(), x varies
        // slowest: values[(i * y.size() + j) * z.size() + k] at (x[i], y[j], z[k]).
        // Each axis must be finite and strictly monotone either way, with at least
        // two samples, and `values` must hold x.size() * y.size() * z.size()
        // samples. A NaN skips adjoining cells. Levels must be finite and
        // nonempty; they are sorted and duplicates removed. A level outside the
        // field draws nothing. Automatic limits use the whole grid.
        Axes3D& isosurface(std::span<const double> x, std::span<const double> y,
                           std::span<const double> z, std::span<const double> values,
                           std::span<const double> levels, IsosurfaceOptions opts = {});

        // The same field drawn as a translucent medium: each value has a color and
        // an opacity, accumulated along the line of sight. Same layout and throw
        // conditions as isosurface(); also throws unless `opts.opacity` has at
        // most 16384 finite points, strictly increasing in value and in 0..1 in
        // alpha, and `opts.opacity_depth` is finite and > 0. A NaN empties the
        // cells it touches.
        // SVG requires a raster group for a visible volume. Export throws
        // std::invalid_argument if its group is vector (use raster_res() to
        // override vectorize()), std::runtime_error if rasterization is unavailable.
        Axes3D& volume(std::span<const double> x, std::span<const double> y,
                       std::span<const double> z, std::span<const double> values,
                       VolumeOptions opts = {});

        // As isosurface(), with values[i] at the point (x[i], y[i], z[i]).
        // Throws unless all four arrays have the same length (at least four),
        // coordinates are finite and `tets` holds one or more groups of four
        // point indices in range, one group per tetrahedron. A NaN value skips
        // adjoining tetrahedra. Automatic limits use all points.
        Axes3D& isosurface_tet(std::span<const double> x, std::span<const double> y,
                               std::span<const double> z, std::span<const double> values,
                               std::span<const std::uint32_t> tets, std::span<const double> levels,
                               IsosurfaceOptions opts = {});

        // Without `tets`, compute a Delaunay tetrahedralization once. Coincident
        // points keep their slots; generated tetrahedra reference only the first
        // occurrence. isosurface_tet_data() returns the generated indices into the
        // original arrays. Coplanar input throws. This fills the convex hull;
        // pass `tets` for a concave domain.
        Axes3D& isosurface_tet(std::span<const double> x, std::span<const double> y,
                               std::span<const double> z, std::span<const double> values,
                               std::span<const double> levels, IsosurfaceOptions opts = {});

        // A sheet on a triangulated mesh: vertices (x[i], y[i], z[i]) and `tri`,
        // 3 indices per triangle (row-major, as matplotlib's `triangles`).
        // Throws if a vector is empty or non-finite, the coordinate lengths differ,
        // there are fewer than three vertices, `tri` is empty or not a multiple of
        // three, or an index is >= |x|. Degenerate triangles are kept, so the face
        // count matches the caller's.
        Axes3D& surface_tri(std::span<const double> x, std::span<const double> y,
                            std::span<const double> z,
                            std::span<const std::uint32_t> tri,
                            SurfaceTriOptions opts = {});

        // The same, colored per vertex by `colors` through opts.cmap/vmin/vmax
        // (overrides opts.color). `colors` is indexed like x/y/z; a triangle
        // interpolates between its vertices' values. Empty = the overload above.
        Axes3D& surface_tri(std::span<const double> x, std::span<const double> y,
                            std::span<const double> z,
                            std::span<const std::uint32_t> tri,
                            std::span<const double> colors,
                            SurfaceTriOptions opts = {});

        // The same two, with the topology derived: a Delaunay triangulation of the
        // vertices projected onto the plane `orient` names. It runs once at
        // ingest; editing a vertex later does not re-triangulate.
        //   - duplicate points keep their slots (so `colors`/`hint_labels` align);
        //   - collinear input throws;
        //   - a concave domain is filled to its convex hull -- pass `tri`
        //     explicitly for a non-convex domain.
        Axes3D& surface_tri(std::span<const double> x, std::span<const double> y,
                            std::span<const double> z, PlaneOrientation orient,
                            SurfaceTriOptions opts = {});

        Axes3D& surface_tri(std::span<const double> x, std::span<const double> y,
                            std::span<const double> z, PlaneOrientation orient,
                            std::span<const double> colors,
                            SurfaceTriOptions opts = {});

        // Markers at the points (x[i], y[i], z[i]). Throws if a vector is empty or
        // non-finite, the lengths differ, or a non-empty ErrorBar3D span does not
        // hold one entry per point. `scatter3d(x, y, z, {}, opts)` is ambiguous;
        // name a field (`{.z_cap_lo = e}`) or pass a real vector.
        Axes3D& scatter3d(std::span<const double> x, std::span<const double> y,
                          std::span<const double> z, Scatter3DOptions opts = {});

        // With error bars. See ErrorBar3D.
        Axes3D& scatter3d(std::span<const double> x, std::span<const double> y,
                          std::span<const double> z, const ErrorBar3D& err,
                          Scatter3DOptions opts = {});

        // With a fourth dimension coloring each marker through opts.cmap/vmin/vmax
        // (overrides opts.color). `colors` is indexed like x/y/z; empty = the
        // overload above.
        Axes3D& scatter3d(std::span<const double> x, std::span<const double> y,
                          std::span<const double> z, std::span<const double> colors,
                          Scatter3DOptions opts = {});

        // Both at once.
        Axes3D& scatter3d(std::span<const double> x, std::span<const double> y,
                          std::span<const double> z, std::span<const double> colors,
                          const ErrorBar3D& err, Scatter3DOptions opts = {});

        // A path through the points (x[i], y[i], z[i]) in the order given. Throws
        // as scatter3d does, and for fewer than two points.
        Axes3D& line3d(std::span<const double> x, std::span<const double> y,
                       std::span<const double> z, Line3DOptions opts = {});

        // With error bars. See ErrorBar3D.
        Axes3D& line3d(std::span<const double> x, std::span<const double> y,
                       std::span<const double> z, const ErrorBar3D& err,
                       Line3DOptions opts = {});

        // With a fourth dimension coloring the path through opts.cmap/vmin/vmax
        // (overrides opts.color). `colors` is indexed like x/y/z; a segment ramps
        // between its endpoints' colors. Empty = the overload above.
        Axes3D& line3d(std::span<const double> x, std::span<const double> y,
                       std::span<const double> z, std::span<const double> colors,
                       Line3DOptions opts = {});

        // Both at once.
        Axes3D& line3d(std::span<const double> x, std::span<const double> y,
                       std::span<const double> z, std::span<const double> colors,
                       const ErrorBar3D& err, Line3DOptions opts = {});

        // An arrow per point (matplotlib's 3D quiver): from (x, y, z) along
        // (u, v, w) times Quiver3DOptions::amp, in data units, shifted by
        // Quiver3DOptions::pivot. One value each per arrow, else
        // std::invalid_argument; so is a norm that doesn't fit the resolved
        // range (with `c`). An arrow with a NaN or a zero vector is not drawn.
        // Automatic limits take both ends of every arrow drawn. Hovered at
        // (x, y, z).
        Axes3D& quiver3d(std::span<const double> x, std::span<const double> y,
                         std::span<const double> z, std::span<const double> u,
                         std::span<const double> v, std::span<const double> w,
                         Quiver3DOptions opts = {});

        // The same, each arrow coloured by its value in `c` (one per arrow)
        // through cmap/vmin/vmax/norm. An arrow whose c is NaN is not drawn.
        Axes3D& quiver3d(std::span<const double> x, std::span<const double> y,
                         std::span<const double> z, std::span<const double> u,
                         std::span<const double> v, std::span<const double> w,
                         std::span<const double> c, Quiver3DOptions opts = {});

        // A 2D plane spanning the two axes `orient` names, at `offset` (data units)
        // along the third. Returns the plane for drawing on:
        //
        //     ax3->plane(PlaneOrientation::XY, 0.5)->heatmap(field, {400,700}, {-1,1}, nx, ny);
        //
        // Any number of planes; insertion order only breaks depth ties. Throws on a
        // non-finite offset.
        std::shared_ptr<Plane2D> plane(PlaneOrientation orient, double offset,
                                       Plane2DOptions opts = {});

        // The planes made so far, in the order plane() made them. plane_at() returns
        // the same object plane() did; throws std::out_of_range for i >= plane_count().
        std::size_t plane_count() const;

        std::shared_ptr<Plane2D> plane_at(std::size_t i) const;

        // Planes by identity (Plane2D::id()): last_plane() is what the latest plane()
        // call made, 0 before any. remove_plane() takes a plane out of the box and
        // returns true; the Plane2D the caller holds keeps working but is no longer
        // drawn. An id that is not one of this axes' planes changes nothing, returns
        // false and sends a message. The later planes move down one in plane_at().
        // plane_index() is the `i` of plane_at(i) now, nothing for an unknown id --
        // what a Pick event's `pick_plane` needs.
        ObjectId last_plane() const;
        bool remove_plane(ObjectId id);
        std::optional<std::size_t> plane_index(ObjectId id) const;

        // The axes' own objects (not a plane's), as Axes: last_object(), remove(),
        // find_object().
        ObjectId last_object() const;
        bool remove(ObjectId id);
        std::optional<ObjectLocation> find_object(ObjectId id) const;

        // ----------------------------------------------------------------
        // Higher groups paint over lower ones, regardless of distance. Within
        // each group (default 0), depth decides. Accepts last_object() and
        // last_plane() ids. Text is ordered separately above the scene.
        // A missing id warns and returns false or nullopt.
        bool set_zorder(ObjectId id, int zorder);
        std::optional<int> zorder(ObjectId id) const;

        // Text -- as Axes::text(); drawn over the scene at a fixed pixel
        // size whatever the camera, and never hidden behind geometry
        // ----------------------------------------------------------------
        // `s` at the data point (x, y, z), projected. Hidden while the point is
        // outside the limits or behind the camera. Throws std::invalid_argument
        // for a non-finite coordinate.
        Axes3D& text(std::string_view s, double x, double y, double z, TextOptions opts = {});

        // `s` at (fx, fy), fractions of the frame from its bottom-left corner,
        // whatever the camera does.
        Axes3D& text2d(std::string_view s, double fx, double fy, TextOptions opts = {});

        // `s` dx, dy pixels (y up) from the projected point (x, y, z), with an
        // arrow to the point. Hidden as text() is.
        Axes3D& annotate(double x, double y, double z, std::string_view s, double dx, double dy,
                         TextOptions opts = {}, ArrowOptions arrow = {});

        // ----------------------------------------------------------------
        // Decoration -- all return *this for chaining, like Axes
        // ----------------------------------------------------------------
        Axes3D& set_title(std::string_view text, float fontsize = 18.0f);

        Axes3D& set_xtitle(std::string_view text, float fontsize = 16.5f);

        Axes3D& set_ytitle(std::string_view text, float fontsize = 16.5f);

        Axes3D& set_ztitle(std::string_view text, float fontsize = 16.5f);

        Axes3D& set_xlim(double lo, double hi);

        Axes3D& set_ylim(double lo, double hi);

        Axes3D& set_zlim(double lo, double hi);

        // Follow the data again on just this axis.
        Axes3D& set_xlim_auto();

        Axes3D& set_ylim_auto();

        Axes3D& set_zlim_auto();

        // The axis' scale, as Axes::set_xscale(): the limits stay in data units,
        // options the scale cannot use throw std::invalid_argument, switching to
        // Log drops set limits that reach 0 or below back to automatic, and on
        // a log axis set_xlim() throws for an end <= 0. Every 3D kind is drawn
        // through it (a value <= 0 on log is clipped, as in 2D). Limits may be
        // inverted (set_xlim(hi, lo)) on any scale.
        Axes3D& set_xscale(Scale scale, ScaleOptions opts = {});

        Axes3D& set_yscale(Scale scale, ScaleOptions opts = {});

        Axes3D& set_zscale(Scale scale, ScaleOptions opts = {});

        Axes3D& set_xticks(std::span<const double> positions,
                           std::vector<std::string> labels = {});

        Axes3D& set_yticks(std::span<const double> positions,
                           std::vector<std::string> labels = {});

        Axes3D& set_zticks(std::span<const double> positions,
                           std::vector<std::string> labels = {});

        // The axis' tick label format, as Axes::set_xtick_format(): one %f, %F,
        // %e, %E, %g or %G plus any %% and text ("%.1f", "%.0f%%", "$%.2g$ m"),
        // used for the generated labels and set_xticks() positions given
        // without one. Throws std::invalid_argument otherwise. Empty restores
        // the scale's default ("%g", powers on log and symlog).
        Axes3D& set_xtick_format(std::string_view fmt);

        Axes3D& set_ytick_format(std::string_view fmt);

        Axes3D& set_ztick_format(std::string_view fmt);

        // Grid lines on the three back panes at the tick positions. On by default.
        Axes3D& grid(bool enable = true, GridOptions opts = {});

        Axes3D& set_axes_style(AxesStyle opts = {});

        Axes3D& set_box_style(Box3DStyle opts = {});

        // Sets the aspect back to Aspect3D::Auto.
        Axes3D& set_box_aspect(BoxAspect aspect);

        // See Aspect3D. set_box_aspect() returns to Auto; cla() too.
        Axes3D& set_aspect(Aspect3D aspect);

        Aspect3D aspect() const;

        // One axis drawn or not: off hides its axis line, tick marks and
        // labels, title and its (major and minor) grid lines on both panes it
        // lies in. The panes stay, as does Box3DStyle::margin's room.
        // cla() turns every axis back on.
        Axes3D& set_xaxis_visible(bool on = true);

        Axes3D& set_yaxis_visible(bool on = true);

        Axes3D& set_zaxis_visible(bool on = true);

        bool xaxis_visible() const;

        bool yaxis_visible() const;

        bool zaxis_visible() const;

        // Every axis and every pane at once, as matplotlib's set_axis_off()
        // and set_axis_on(). axis_visible() is true while all six are on.
        Axes3D& set_axis_visible(bool on = true);

        bool axis_visible() const;

        // The panes (Box3DStyle::pane_xy, ...): all three, or the one spanning
        // `pane`'s two axes.
        Axes3D& set_box_visible(bool on = true);

        Axes3D& set_box_visible(PlaneOrientation pane, bool on);

        bool box_visible(PlaneOrientation pane) const;

        // Keys every named series of this axes, then of its planes in plane order.
        Axes3D& legend(LegendOptions opts = {});
        Axes3D& remove_legend();

        // Styling only, for every colorbar in the cell (including those requested by
        // plot objects on planes). A colorbar is requested by the plot object.
        Axes3D& set_colorbar_style(ColorbarOptions opts = {});

        // As Axes::set_color_cycle(), for bar3d(), surface(), surface_tri(), isosurface(),
        // isosurface_tet(), scatter3d(), line3d() and the 2D calls on this axes' planes, which
        // share the cycle. A colormapped object takes the next color without
        // advancing the cycle.
        Axes3D& set_color_cycle(std::vector<Color> colors);

        // ----------------------------------------------------------------
        // Camera
        // ----------------------------------------------------------------
        // Elevation is clamped to +-89 degrees (see Camera3D).
        Axes3D& set_view(double azimuth_deg, double elevation_deg);

        Axes3D& set_camera(Camera3D cam);

        // Includes navigation in the window once Figure::refresh() has folded it
        // in, unless a camera setter was called after it.
        Camera3D camera() const;

        // Projection mode and perspective field of view (clamped to [5, 120]).
        // Neither changes the box's size on screen.
        Axes3D& set_projection(Projection mode);

        Axes3D& set_fov(double degrees);

        // The camera a double-click (and the window's Edit > Home) resets to.
        // Unaffected by set_camera() and drags. Never called: those go back to
        // the camera of the last set_camera()/set_view().
        Axes3D& set_default_camera(Camera3D cam);

        // Clears the objects and planes and resets the rest, the color cycle included.
        Axes3D& cla();

        // ----------------------------------------------------------------
        // Read-back
        // ----------------------------------------------------------------
        // As on Axes: the caller's calls plus panel edits to titles, limits and
        // plot data once Figure::refresh() has folded them in.
        std::string title() const;

        std::string xtitle() const;

        std::string ytitle() const;

        std::string ztitle() const;

        // The limits as drawn: set_xlim()'s, or the auto scale of the data.
        Range xlim() const;

        Range ylim() const;

        Range zlim() const;

        Scale xscale() const;

        Scale yscale() const;

        Scale zscale() const;

        // The axes' own objects in the order they were added; a plane's are
        // read from the Plane2D. `*_data(i)` throws std::out_of_range for
        // i >= `*_count()`.
        std::size_t bar3d_count() const;
        Bar3DData bar3d_data(std::size_t i) const;

        std::size_t surface_count() const;
        SurfaceData surface_data(std::size_t i) const;

        std::size_t isosurface_count() const;
        IsosurfaceData isosurface_data(std::size_t i) const;

        std::size_t volume_count() const;
        VolumeData volume_data(std::size_t i) const;

        std::size_t isosurface_tet_count() const;
        IsosurfaceTetData isosurface_tet_data(std::size_t i) const;

        std::size_t surface_tri_count() const;
        SurfaceTriData surface_tri_data(std::size_t i) const;

        std::size_t scatter3d_count() const;
        Scatter3DData scatter3d_data(std::size_t i) const;

        std::size_t line3d_count() const;
        Line3DData line3d_data(std::size_t i) const;

        std::size_t quiver3d_count() const;
        Quiver3DData quiver3d_data(std::size_t i) const;

        // text(), text2d() and annotate() alike.
        std::size_t text_count() const;
        Text3DData text_data(std::size_t i) const;

        // ----------------------------------------------------------------
        // Updating plotted data
        // ----------------------------------------------------------------
        // Replace object i's data, as Axes::set_line_data() and its siblings:
        // validated as the plotting call would, hint_labels (and error bars)
        // kept while the point count or grid shape is unchanged. A bar
        // footprint is kept unless its u or v changes. set_surface_tri_data()
        // takes the topology as given, or with `orient` re-triangulates when the
        // vertices moved.
        //
        // Each also takes its data as spans, in the plotting call's argument
        // order (see Axes::set_line_data()). As with the plotting calls, the
        // overload without `bottoms` stands every bar on Bar3DOptions::bottom,
        // and the one without `colors` makes the object flat-coloured.
        Axes3D& set_bar3d_data(std::size_t i, const Bar3DData& data);

        Axes3D& set_bar3d_data(std::size_t i, PlaneOrientation orient,
                               std::span<const double> u, std::span<const double> v,
                               std::span<const double> heights);

        Axes3D& set_bar3d_data(std::size_t i, PlaneOrientation orient,
                               std::span<const double> u, std::span<const double> v,
                               std::span<const double> heights, std::span<const double> bottoms);

        Axes3D& set_surface_data(std::size_t i, const SurfaceData& data);

        Axes3D& set_surface_data(std::size_t i, PlaneOrientation orient,
                                 std::span<const double> u, std::span<const double> v,
                                 std::span<const double> heights);

        // The struct replaces the field and levels. The span overload keeps
        // the levels; set_isosurface_levels() keeps the field without copying it.
        Axes3D& set_isosurface_data(std::size_t i, const IsosurfaceData& data);
        Axes3D& set_isosurface_data(std::size_t i, std::span<const double> x,
                                    std::span<const double> y, std::span<const double> z,
                                    std::span<const double> values);
        Axes3D& set_isosurface_levels(std::size_t i, std::span<const double> levels);

        // The second form replaces the values alone, on the grid it has.
        Axes3D& set_volume_data(std::size_t i, const VolumeData& data);
        Axes3D& set_volume_data(std::size_t i, std::span<const double> values);

        // The struct replaces points, values, tetrahedra and levels. The span
        // overload keeps the levels and, at the same point count, the tetrahedra.
        // A changed count runs Delaunay even if the original `tets` were explicit.
        // set_isosurface_tet_levels() keeps the field and mesh without copying them.
        Axes3D& set_isosurface_tet_data(std::size_t i, const IsosurfaceTetData& data);
        Axes3D& set_isosurface_tet_data(std::size_t i, std::span<const double> x,
                                        std::span<const double> y, std::span<const double> z,
                                        std::span<const double> values);
        Axes3D& set_isosurface_tet_levels(std::size_t i, std::span<const double> levels);

        Axes3D& set_surface_tri_data(std::size_t i, const SurfaceTriData& data);

        Axes3D& set_surface_tri_data(std::size_t i, std::span<const double> x,
                                     std::span<const double> y, std::span<const double> z,
                                     std::span<const std::uint32_t> tri);

        Axes3D& set_surface_tri_data(std::size_t i, std::span<const double> x,
                                     std::span<const double> y, std::span<const double> z,
                                     std::span<const std::uint32_t> tri,
                                     std::span<const double> colors);

        // The same without `tri`, as surface_tri() with `orient`: the mesh keeps
        // its triangles while the two coordinates `orient` projects onto are
        // unchanged (only the heights moved), and is triangulated again in that
        // plane otherwise (throws, as surface_tri(), when it can't be).
        Axes3D& set_surface_tri_data(std::size_t i, std::span<const double> x,
                                     std::span<const double> y, std::span<const double> z,
                                     PlaneOrientation orient);

        Axes3D& set_surface_tri_data(std::size_t i, std::span<const double> x,
                                     std::span<const double> y, std::span<const double> z,
                                     PlaneOrientation orient, std::span<const double> colors);

        Axes3D& set_scatter3d_data(std::size_t i, const Scatter3DData& data);

        Axes3D& set_scatter3d_data(std::size_t i, std::span<const double> x,
                                   std::span<const double> y, std::span<const double> z);

        Axes3D& set_scatter3d_data(std::size_t i, std::span<const double> x,
                                   std::span<const double> y, std::span<const double> z,
                                   std::span<const double> colors);

        Axes3D& set_line3d_data(std::size_t i, const Line3DData& data);

        Axes3D& set_line3d_data(std::size_t i, std::span<const double> x,
                                std::span<const double> y, std::span<const double> z);

        Axes3D& set_line3d_data(std::size_t i, std::span<const double> x,
                                std::span<const double> y, std::span<const double> z,
                                std::span<const double> colors);

        // scatter3d / line3d points with error bars, and the error bars on their
        // own: as Axes::set_line_data(i, data, err), Axes::line_errorbar() and
        // Axes::set_line_errorbar(), with z.
        Axes3D& set_scatter3d_data(std::size_t i, const Scatter3DData& data, const ErrorBar3D& err);

        Axes3D& set_line3d_data(std::size_t i, const Line3DData& data, const ErrorBar3D& err);

        ErrorBar3DData scatter3d_errorbar(std::size_t i) const;

        ErrorBar3DData line3d_errorbar(std::size_t i) const;

        Axes3D& set_scatter3d_errorbar(std::size_t i, const ErrorBar3D& err);

        Axes3D& set_line3d_errorbar(std::size_t i, const ErrorBar3D& err);

        // A surface's, mesh's, scatter3d's or line3d's options read back and
        // replaced, as Axes::line_options() and Axes::set_line_options(): the
        // color the call resolved, a scatter3d's `sizes` filled; checked as the
        // plotting call, an unset `color` and the `hint_labels` kept.
        SurfaceOptions surface_options(std::size_t i) const;

        IsosurfaceOptions isosurface_options(std::size_t i) const;
        IsosurfaceOptions isosurface_tet_options(std::size_t i) const;
        VolumeOptions volume_options(std::size_t i) const;
        SurfaceTriOptions surface_tri_options(std::size_t i) const;

        Scatter3DOptions scatter3d_options(std::size_t i) const;

        Line3DOptions line3d_options(std::size_t i) const;

        Axes3D& set_surface_options(std::size_t i, SurfaceOptions opts);

        Axes3D& set_isosurface_options(std::size_t i, IsosurfaceOptions opts);
        Axes3D& set_isosurface_tet_options(std::size_t i, IsosurfaceOptions opts);
        Axes3D& set_volume_options(std::size_t i, VolumeOptions opts);
        Axes3D& set_surface_tri_options(std::size_t i, SurfaceTriOptions opts);

        Axes3D& set_scatter3d_options(std::size_t i, Scatter3DOptions opts);

        Axes3D& set_line3d_options(std::size_t i, Line3DOptions opts);

        // A 3D quiver's arrows, validated as quiver3d(). The amp stays; `c`
        // follows Quiver3DData::c (the span overload keeps it while the count
        // holds).
        Axes3D& set_quiver3d_data(std::size_t i, const Quiver3DData& data);

        Axes3D& set_quiver3d_data(std::size_t i, std::span<const double> x,
                                  std::span<const double> y, std::span<const double> z,
                                  std::span<const double> u, std::span<const double> v,
                                  std::span<const double> w);

        // A text's string and placement, which may turn it into any of the
        // three (setting `arrow` on a text gives it default ArrowOptions).
        // Throws std::invalid_argument for a non-finite number, or `arrow` with
        // `in_frame`.
        Axes3D& set_text_data(std::size_t i, const Text3DData& data);

        // The string and (x, y, z) only, keeping the rest: a text2d() reads x, y
        // as fractions and ignores z; an annotate() keeps its offset.
        Axes3D& set_text_data(std::size_t i, std::string_view s, double x, double y, double z);

        // ----------------------------------------------------------------
        // Hiding plot objects
        // ----------------------------------------------------------------
        // Show or hide the axes' own object i, as Axes::set_line_visible() and
        // its siblings (a plane's objects through the Plane2D).
        Axes3D& set_bar3d_visible(std::size_t i, bool visible);
        bool bar3d_visible(std::size_t i) const;

        Axes3D& set_surface_visible(std::size_t i, bool visible);
        bool surface_visible(std::size_t i) const;

        Axes3D& set_isosurface_visible(std::size_t i, bool visible);
        bool isosurface_visible(std::size_t i) const;
        Axes3D& set_isosurface_tet_visible(std::size_t i, bool visible);
        bool isosurface_tet_visible(std::size_t i) const;
        Axes3D& set_volume_visible(std::size_t i, bool visible);
        bool volume_visible(std::size_t i) const;
        Axes3D& set_surface_tri_visible(std::size_t i, bool visible);
        bool surface_tri_visible(std::size_t i) const;

        Axes3D& set_scatter3d_visible(std::size_t i, bool visible);
        bool scatter3d_visible(std::size_t i) const;

        Axes3D& set_line3d_visible(std::size_t i, bool visible);
        bool line3d_visible(std::size_t i) const;

        Axes3D& set_quiver3d_visible(std::size_t i, bool visible);
        bool quiver3d_visible(std::size_t i) const;

        Axes3D& set_text_visible(std::size_t i, bool visible);
        bool text_visible(std::size_t i) const;

    private:
        struct Impl;
        std::unique_ptr<Impl> d;
        friend class Figure;
        friend struct detail::CellAccess;

        explicit Axes3D();
    };
} // namespace sextant
