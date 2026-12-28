#pragma once
#include "plot_rect.h"
#include "polar_renderer.h"
#include "../plot_objects.h"
#include "../coord_transform.h"
#include "../coord_transform3d.h"
#include "plane2d.h"
#include "volume.h"
#include "../contour.h"
#include "../isosurface.h"
#include "../shape_geometry.h"
#include <array>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace sextant {

class EventChannel;
struct Box3DPlan;

class DataRenderer {
public:
    // A smaller per-texture budget lets tests exercise volume reduction on tiny grids.
    explicit DataRenderer(std::uint64_t volume_bytes = 1ULL << 30);
    ~DataRenderer();

    DataRenderer(const DataRenderer&) = delete;
    DataRenderer& operator=(const DataRenderer&) = delete;

    // Borrowed for the window lifetime or a single headless export job.
    void set_window_events(EventChannel* events) { window_events_ = events; }
    void set_export_warnings(std::vector<std::string>* out) { export_warnings_ = out; }

    // Between unrelated headless jobs: keep programs, not the figure's data.
    void release_export_data();

    // Framebuffer pixels per logical pixel (the supersample factor), set per
    // frame. A separately rasterized cell fills its target exactly, even
    // when rounding the two dimensions gives slightly different scales.
    void set_pixel_ratio(float ratio, int target_w = 0, int target_h = 0, bool fill_target = false) {
        target_w_ = target_w;
        target_h_ = target_h;
        fill_target_ = fill_target;
        pixel_ratio_ = ratio > 0.0f ? ratio : 1.0f;
        polar_->set_pixel_ratio(pixel_ratio_, target_w, target_h);
    }

    // The snapshot/axes the following draws belong to: the cache key. Set per
    // axes per frame; generation 0 disables caching.
    void set_frame_key(unsigned long long data_generation, int axes_index) {
        data_generation_ = data_generation;
        axes_index_ = axes_index;
    }

    // A polar cell's objects (polar_renderer.h), on the same GL context.
    PolarRenderer& polar() { return *polar_; }

    // Retire unused data after a complete frame, not a partial export.
    void end_frame(bool live = false);

    void draw_live_scene(const RenderSnapshot3D& snap, const Projector3D& proj, const PlotRect& frame,
                         int w, int h, EventChannel& events, unsigned long long generation, int cells,
                         Color background, const Box3DPlan& box);
    bool volume_pending() const;
    static int volume_stride_for(double march_ms, int previous, int ss, int cells, bool timer, double fixed_ms = 0);
    void set_volume_supersample(int ss) { volume_ss_ = ss; }
    void set_volume_stride_override(int stride) { stride_override_ = stride; }
    void set_volume_redraw_on_publish(bool force) { redraw_on_publish_ = force; }
    int volume_stride() const { return last_stride_; }
    std::size_t kept_cells() const { return pictures_.size(); }
    void discard_pictures();

    // A 2D sheet's plot objects (an axes', or a plane's into its raster), each
    // with its error bars, in draw_order(): by zorder, a later call over an earlier
    // one whatever their kinds. A bar or line object's error bars go over it, a
    // scatter's under its markers.
    void draw_plots(const RenderSnapshot& snap, const CoordTransform& tr, const PlotRect& pr);

    // A twinned cell (Axes::twinx()): every layer's objects in one draw order
    // (layered_draw_order()), each drawn with its own layer's transform and
    // cache key (`keys[k]`, AxesSlot::key() of layer k).
    void draw_layers(std::span<const RenderSnapshot* const> snaps,
                     std::span<const CoordTransform* const> trs, std::span<const int> keys,
                     unsigned long long data_generation, const PlotRect& pr);

    // One depth clear and peel run per zorder group, in ascending order.
    // The fallback sorts translucent objects by distance within each group.
    // False if a plane or peel target was unavailable; SVG retries in vector mode.
    // A refused volume texture queues a live message or throws on export.
    bool draw_scene3d(const RenderSnapshot3D& snap, const Projector3D& proj,
                      const PlotRect& pr, float win_w, float win_h, EventChannel* live_events = nullptr,
                      float plane_extent = 0.0f);

    // Per-renderer override (0 = use default, negative = force whole objects).
    // Positive counts are scoped to a PNG export by PeelLayerScope.
    int  peel_layers_override() const { return peel_layers_override_; }
    void set_peel_layers_override(int n) { peel_layers_override_ = n; }

    // Traced heatmap contours held across frames, for NvgRenderer to draw
    // with: a per-view cache like the GL ones here (keyed by position, so a
    // renderer shared by two figures would trace every frame).
    ContourCache& contour_cache() { return contour_cache_; }
    // Levels acquired on this renderer's cache misses. Another view or a
    // vector export may already have computed the shared data-space mesh.
    std::size_t isosurface_extractions() const { return isosurface_extractions_; }
    // Fields sent to the GPU by volumes.
    std::size_t volume_uploads() const { return volume_uploads_; }

private:
    // Partial: a lone alpha-1 plane's partial texels. SortedOpaque uses
    // the same ray sampler as the sorted fallback's translucent pass.
    enum class ScenePass { Opaque, SortedOpaque, Translucent, Partial };
    struct SceneOrder;
    struct VolumeItem;
    void draw_scene_pass(const RenderSnapshot3D& snap, const Projector3D& proj,
                         const PlotRect& pr, float win_w, float win_h,
                         ScenePass pass, const SceneOrder& order);
    void draw_sorted3d(const RenderSnapshot3D& snap, const Projector3D& proj,
                       const PlotRect& pr, float win_w, float win_h, const SceneOrder& order,
                       std::span<const VolumeItem> volumes, int ox, int oy);

    // Per-kind draws take original object indices, already filtered to the
    // group and pass, sorted only for the fallback.

    // 3D bars, depth-tested. Buffers hold data-space corners minus an anchor;
    // the whole projection is one clip_matrix() uniform, so orbits and limit
    // changes invalidate nothing.
    void draw_bars3d(const std::vector<Bar3DPlot>& bars, const Projector3D& proj,
                     const PlotRect& pr, float win_w, float win_h, std::span<const std::size_t> order);

    // 3D surfaces, two-sided sheets. Opaque: one unordered draw. Translucent:
    // sorted by the grid, and ordered as a whole object by draw_scene3d().
    void draw_surfaces3d(const std::vector<SurfacePlot>& surfaces, const Projector3D& proj,
                         const PlotRect& pr, float win_w, float win_h, std::span<const std::size_t> order);

    // 2D kinds on a plane. Buffers are in data space and the projection is one
    // matrix; the heatmap quad is rebuilt per frame but its texture is cached.
    // Within a plane, batches are drawn in 2D painter order (coplanar
    // primitives can't be depth-sorted).

    void draw_planes3d(const std::vector<PlaneSnapshot>& planes, const Projector3D& proj,
                       const PlotRect& pr, float win_w, float win_h, ScenePass pass,
                       std::span<const std::size_t> order);

    // 3D scatter: pixel-sized billboards at the point's depth, so the depth
    // buffer resolves them against geometry. Translucent unpeeled sorting is
    // exact (see scatter3d_draw_order()).
    void draw_scatter3d(const std::vector<Scatter3DPlot>& points, const Projector3D& proj,
                        const PlotRect& pr, float win_w, float win_h, std::span<const std::size_t> order);

    // Prepare once per group. A peeled segment starts at prev_z and ends at
    // next_z (0 for the opaque tail); the sorted fallback draws a whole field.
    static std::vector<VolumeItem> visible_volumes(const std::vector<VolumePlot>& volumes,
                                                   const Projector3D& proj, std::span<const std::size_t> order);
    void prepare_volume(VolumeItem& item, const Projector3D& proj, EventChannel* live_events);
    void draw_volumes(std::span<const VolumeItem> items, const Projector3D& proj,
                      const PlotRect& pr, float win_w, float win_h, int ox, int oy,
                      unsigned int prev_z, unsigned int next_z);
    EventChannel* window_events_ = nullptr;
    std::vector<std::string>* export_warnings_ = nullptr;
    // The bound framebuffer's depth over the peel rect, into peel_.opaque_tex.
    void copy_opaque_depth(int ox, int oy) const;
    void copy_sorted_depth(int ox, int oy, int w, int h);
    struct VolumeCache;
    void upload_volume(const VolumePlot& v, VolumeCache& c);

    struct IsosurfaceDraw;
    void draw_isosurfaces(std::span<const IsosurfaceDraw> levels, const Projector3D& proj,
                          const PlotRect& pr, float win_w, float win_h);
    // Triangulated meshes: color value per vertex, looked up per fragment.
    // Translucent unpeeled face order is a heuristic.
    void draw_surface_tri3d(const std::vector<SurfaceTriPlot>& meshes,
                            const Projector3D& proj, const PlotRect& pr,
                            float win_w, float win_h, std::span<const std::size_t> order);

    // Paths as world-space ribbons with mitered joins. Segment order within a
    // translucent path is a heuristic; peeling ignores it.
    void draw_lines3d(const std::vector<Line3DPlot>& lines, const Projector3D& proj,
                      const PlotRect& pr, float win_w, float win_h, std::span<const std::size_t> order);

    // scatter3d/line3d error bars as errorbar3d_pieces() triangles. `order`
    // indexes clouds first, then paths (`scatter3d.size() + i`). Opaque pass:
    // opaque pieces; translucent pass: the rest, sorted by piece when unpeeled.
    void draw_errorbars3d(const RenderSnapshot3D& snap, const Projector3D& proj,
                          const PlotRect& pr, float win_w, float win_h, ScenePass pass,
                          std::span<const std::size_t> order);

    // 3D quivers as quiver3d_arrows() triangles, through the error-bar
    // programs. Opaque pass: opaque fields; translucent pass: the rest, arrows
    // far to near when unpeeled.
    void draw_quivers3d(const std::vector<Quiver3DPlot>& quivers, const Projector3D& proj,
                        const PlotRect& pr, float win_w, float win_h, ScenePass pass,
                        std::span<const std::size_t> order);

    // Common per-draw GL state for the data pass (see begin_pass() in the .cpp).
    void begin_pass(const PlotRect& pr, float win_h) const;
    PixelRect scene_pixels(const PlotRect& pr, float win_w, float win_h) const;
    void end_pass() const;

    // Render one plane's contents into its own framebuffer via the 2D draw
    // calls, in 2D order. Restores framebuffer, viewport and scissor.
    struct PlaneRasterCache;   // defined with the other caches below
    void render_plane_raster(const PlaneSnapshot& pl, int plane_index,
                             const PlaneRaster& raster, PlaneRasterCache& c);

    // Composite one group of planes exactly, per pixel: for each
    // slot, far to near, the shader ray-casts all planes, sorts the hits and
    // emits the slot-th with gl_FragDepth, so opaque occlusion and blend order
    // are both right. Every plane in `group` needs a valid raster.
    void composite_planes3d(const std::vector<PlaneSnapshot>& planes,
                            const std::vector<PlaneRaster>& rasters,
                            const std::vector<std::size_t>& group,
                            const Projector3D& proj, const PlotRect& pr,
                            float win_w, float win_h, bool opaque);

    // Render all translucent plane rasters before peeling, so the occlusion
    // query in each pass counts only that pass's peel.
    void prepare_plane_rasters(const std::vector<PlaneSnapshot>& planes,
                               const Projector3D& proj, std::span<const std::size_t> order);

    // ---- Depth peeling ----------------------------------------------------
    // Pass 0 keeps the nearest translucent depth; pass n discards fragments at
    // or nearer than pass n-1's, so layers arrive front to back with no sorting
    // (exact even for cyclic overlap). 8 layers leave < ~1% transmittance at any
    // alpha; an occlusion query stops early when a pass peels nothing.
    // Targets are prepared before the opaque pass, at framebuffer origin (ox, oy).
    void peel_translucent3d(const RenderSnapshot3D& snap, const Projector3D& proj,
                            const PlotRect& pr, float win_w, float win_h, const SceneOrder& order,
                            int layers, int ox, int oy, std::span<const VolumeItem> volumes);

    // A textured NDC quad for the peel composites; `flip_alpha` converts the
    // accumulated transmittance to coverage.
    void draw_peel_quad(unsigned int tex, bool flip_alpha,
                        float x0, float y0, float x1, float y1) const;

    // One object and its error bars, as draw_plots() sequences them.
    void draw_object(const RenderSnapshot& snap, const ObjectRef& r, const CoordTransform& tr,
                     const PlotRect& pr);

    // The per-kind 2D draws, sequenced only by draw_plots(): the objects of
    // `which` (indices into the vector), in that order.
    void draw_lines(const std::vector<LinePlot>& lines, std::span<const std::size_t> which,
                    const CoordTransform& tr, const PlotRect& pr);
    void draw_scatter(const std::vector<ScatterPlot>& scatters, std::span<const std::size_t> which,
                      const CoordTransform& tr, const PlotRect& pr);
    // Line i's markers (LineOptions::marker), after its stroke and error bars.
    void draw_line_markers(const std::vector<LinePlot>& lines, std::size_t i, const CoordTransform& tr,
                           const PlotRect& pr);
    // Continuous-color scatter: per-point colors from the colormap, computed on
    // the CPU and uploaded per instance (separate shader from draw_scatter).
    void draw_scatter_z(const std::vector<ScatterZPlot>& points, std::span<const std::size_t> which,
                        const CoordTransform& tr, const PlotRect& pr);
    // `stack`: the bar stack `bars` are the layers of (cached by
    // stack_fill_key()), else kNoStack (plain bars, cached by index).
    static constexpr std::size_t kNoStack = static_cast<std::size_t>(-1);
    void draw_bars(std::span<const BarPlot> bars, std::span<const std::size_t> which,
                   const CoordTransform& tr, const PlotRect& pr, std::size_t stack = kNoStack);
    void draw_heatmap(const std::vector<HeatmapPlot>& heatmaps, std::span<const std::size_t> which,
                      const CoordTransform& tr, const PlotRect& pr);
    // One object's error bars, any of the four kinds that have them.
    void draw_error_bars(const RenderSnapshot& snap, ObjectRef ref,
                         const CoordTransform& tr, const PlotRect& pr);
    // A reference line (the segment program, dashes included) or span (the
    // flat program), from reference_lines.h's pixel geometry; nothing cached.
    void draw_axline(const AxLinePlot& p, const CoordTransform& tr, const PlotRect& pr);
    void draw_axspan(const AxSpanPlot& p, const CoordTransform& tr, const PlotRect& pr);
    // A fill (fill_geometry.h): its triangles cached as bars' fills are, its
    // outline stroked per frame through the segment program.
    void draw_fill(const FillPlot& p, int index, const CoordTransform& tr, const PlotRect& pr);
    // The fill (or bar) cache's index for layer `layer` of stack (bar stack)
    // `stack`: below zero, so apart from the fills' (bars').
    static int stack_fill_key(std::size_t stack, std::size_t layer) {
        return -1 - static_cast<int>((stack << 16) + layer);
    }
    // A shape (shape_geometry.h): its triangles streamed per frame through the
    // flat program, its outline stroked as a fill's; nothing cached.
    void draw_shape(const ShapeGeom& g, const Color& color, float alpha, float linewidth,
                    LineStyle linestyle, const Color& edge, const CoordTransform& tr, const PlotRect& pr);
    // Pixel rings (or open paths) stroked through the segment program, one stroke each.
    void stroke_rings(const std::vector<std::vector<float>>& rings, const CoordTransform& tr,
                      const PlotRect& pr, float linewidth, LineStyle ls, const Color& ec,
                      bool closed = true);
    // A quiver (quiver_geometry.h): its arrows' ends cached as scatter centres
    // are, shaped in pixels by the instanced arrow program.
    void draw_quiver(const QuiverPlot& p, int index, const CoordTransform& tr, const PlotRect& pr);

    float pixel_ratio_ = 1.0f;
    int target_w_ = 0, target_h_ = 0;
    bool fill_target_ = false;
    int plane_cap_ = 0; // for the current scene, independent of a cropped target
    bool plane_failed_ = false;
    std::unique_ptr<PolarRenderer> polar_;

    // ---- Per-frame caches (per window thread) ----------------------------
    // Keyed on (data generation, axes, plot index) plus whatever else is baked
    // into the result.
    unsigned long long data_generation_ = 0;
    int                axes_index_ = -1;
    // The plane the 2D draws are currently targeting (-1 = the axes); part of
    // every 2D cache key.
    int                plane_index_ = -1;

    // One plot object across frames (indices are positional). `plane_index` is
    // -1 for the axes' own objects, else the plane's index.
    struct CacheKey {
        int axes_index  = -1;
        int plane_index = -1;
        int plot_index  = -1;
        bool operator==(const CacheKey& o) const {
            return axes_index == o.axes_index && plane_index == o.plane_index
                && plot_index == o.plot_index;
        }
    };
    struct CacheKeyHash {
        std::size_t operator()(const CacheKey& k) const {
            return (static_cast<std::size_t>(static_cast<unsigned>(k.axes_index)) << 40)
                 ^ (static_cast<std::size_t>(static_cast<unsigned>(k.plane_index)) << 20)
                 ^ static_cast<unsigned>(k.plot_index);
        }
    };

    // Stroke points (the shader expands segments), padded with duplicates of
    // the first and last point so each instance reads prev/p0/p1/next.
    struct LineCache {
        unsigned int       vbo        = 0;
        int                segments   = 0;   // instance count = the stroked path's segments
        unsigned long long data_generation = 0;
        // `loop` changes the pad points and `drawstyle` the vertices, so both are
        // part of the key.
        bool               loop       = false;
        DrawStyle          drawstyle  = DrawStyle::Default;
        double             anchor_x = 0.0, anchor_y = 0.0;
        double             span_x = 0.0, span_y = 0.0;
        bool               data_space = true;
        CoordTransform     tr{};             // only consulted when !data_space

        // Dash phase: cumulative arc length in logical pixels per point, for
        // non-solid lines only. View-dependent; reused while the scale changes
        // uniformly (pan, symmetric zoom), rebuilt on aspect change.
        unsigned int       dist_vbo    = 0;
        bool               dist_valid  = false;
        float              dist_ref_sx = 0.0f, dist_ref_sy = 0.0f;
    };
    std::unordered_map<CacheKey, LineCache, CacheKeyHash> line_cache_;

    // Colormapped heatmap texture (the quad is rebuilt per frame).
    struct HeatCache {
        unsigned int       tex        = 0;
        unsigned long long data_generation = 0;
        Colormap           cmap       = Colormap::Viridis;
        float              vmin = 0.0f, vmax = 0.0f;
        ColorNorm          norm;
        bool               flip = false;
        int                rows = 0, cols = 0;
    };
    std::unordered_map<CacheKey, HeatCache, CacheKeyHash> heat_cache_;

    // Upload `hp`'s colormapped pixels unless cached; leaves the texture bound
    // on unit 0. Shared by 2D and plane quads.
    bool ensure_heatmap_texture(HeatCache& hc, const HeatmapPlot& hp);
    // draw_heatmap() for a mesh or a non-linear axis.
    void draw_heatmap_grid(const HeatmapPlot& hp, const CoordTransform& tr);
    void draw_heatmap_tri(const HeatmapTriPlot& p, const CoordTransform& tr, const PlotRect& pr);
    // contour() / contourf(): see contour_plot.h.
    void draw_contour(const ContourPlot& p, const std::string& font_path, const CoordTransform& tr,
                      const PlotRect& pr);

    // Scatter/scatter_z instances in data space minus `anchor` (transform is a
    // uniform, so pan/zoom reuses them). `data_space == false` is the deep-zoom
    // precision fallback with pixel-space centres, hence `tr` in the key.
    struct InstanceCache {
        unsigned int       vbo        = 0;
        int                instances  = 0;
        unsigned long long data_generation = 0;
        double             anchor_x = 0.0, anchor_y = 0.0;
        double             span_x = 0.0, span_y = 0.0;   // for the precision test
        float              size = 0.0f;                  // marker size is baked in
        bool               data_space = true;
        // scatter_z only: the colormap is baked in.
        Colormap           cmap = Colormap::Viridis;
        float              vmin = 0.0f, vmax = 0.0f, alpha = -1.0f;
        ColorNorm          norm;
        CoordTransform     tr{};                         // only when !data_space
    };
    std::unordered_map<CacheKey, InstanceCache, CacheKeyHash> scatter_cache_;
    std::unordered_map<CacheKey, InstanceCache, CacheKeyHash> line_marker_cache_;   // by line index
    // draw_scatter() and draw_line_markers(): each series cached in `cache` under (this axes, plane, keys[n]).
    void draw_marker_series(std::span<const ScatterPlot* const> series, std::span<const std::size_t> keys,
                            std::unordered_map<CacheKey, InstanceCache, CacheKeyHash>& cache,
                            const CoordTransform& tr, const PlotRect& pr);
    std::unordered_map<CacheKey, InstanceCache, CacheKeyHash> scatterz_cache_;

    // Bars: data-space fills survive pan/zoom; outlines are inset in pixel
    // space, so they carry the transform in their key.
    struct BarCache {
        unsigned int       fill_vbo = 0;   int fill_verts = 0;
        unsigned int       edge_vbo = 0;   int edge_verts = 0;
        unsigned long long fill_generation = 0;
        unsigned long long edge_generation = 0;
        double             bar_width = -1.0;
        unsigned long long data_stamp = 0, edit_stamp = 0; // per-bar columns, including uploaded colors
        bool               horizontal = false; // BarOptions::orientation, an option edit
        double             anchor_x = 0.0, anchor_y = 0.0;
        double             span_x = 0.0, span_y = 0.0;
        bool               data_space = true;
        CoordTransform     fill_tr{};      // only consulted when !data_space
        CoordTransform     edge_tr{};
        float              linewidth = -1.0f;
        float              pixel_ratio = 0.0f;
    };
    std::unordered_map<CacheKey, BarCache, CacheKeyHash> bar_cache_;

    // Fills: triangles in scale space around an anchor (pan/zoom reuse them)
    // or, when float cannot resolve the view there, in pixels with the view in
    // the key. The options that move the regions are in the key too.
    struct FillCache {
        unsigned int       vbo = 0;   int verts = 0;
        unsigned long long generation = 0;
        Orientation        orientation = Orientation::Horizontal;
        DrawStyle          drawstyle = DrawStyle::Default;
        bool               interpolate = false;
        double             anchor_x = 0.0, anchor_y = 0.0;
        double             span_x = 0.0, span_y = 0.0;
        bool               data_space = true;
        CoordTransform     tr{};
    };
    std::unordered_map<CacheKey, FillCache, CacheKeyHash> fill_cache_;

    // Quivers: each arrow's tail and tip (4 floats) in scale space around an
    // anchor, or in pixels with the view in the key, as fills. The options that
    // move the ends are in the key; the shape is uniforms.
    struct QuiverCache {
        unsigned int       vbo = 0;   int instances = 0;
        unsigned long long generation = 0;
        double             amp = 0.0;
        QuiverPivot        pivot = QuiverPivot::Tail;
        // Colormapped: 8 floats per arrow (ends, then RGBA), the map in the key.
        bool               mapped = false;
        Colormap           cmap = Colormap::Viridis;
        float              vmin = 0.0f, vmax = 1.0f;
        ColorNorm          norm;
        double             anchor_x = 0.0, anchor_y = 0.0;
        double             span_x = 0.0, span_y = 0.0;
        bool               data_space = true;
        CoordTransform     tr{};
    };
    std::unordered_map<CacheKey, QuiverCache, CacheKeyHash> quiver_cache_;

    // 2D error bars: pixel-space geometry (transform in key). Separate buffers for
    // fill, stroke and cross lines; one map per kind, since CacheKey
    // doesn't include the kind.
    struct ErrCache {
        unsigned int       fill_vbo   = 0;   int fill_verts   = 0;
        unsigned int       stroke_vbo = 0;   int stroke_verts = 0;
        unsigned int       line_vbo   = 0;   int line_verts   = 0;
        unsigned long long generation = 0;
        CoordTransform     tr{};
        float              linewidth = -1.0f;
        float              capsize   = -1.0f;
        int                capstyle  = -1;
        float              boxwidth  = -1.0f;
        float              box_alpha = -1.0f;
        bool               whisker_from_box = false;
        float              box_line = -1.0f;
        float              pixel_ratio = 0.0f;
        bool               horizontal = false; // a bar's orientation (anchors move)
    };
    std::unordered_map<CacheKey, ErrCache, CacheKeyHash> line_err_cache_;
    std::unordered_map<CacheKey, ErrCache, CacheKeyHash> bar_err_cache_;
    std::unordered_map<CacheKey, ErrCache, CacheKeyHash> scatter_err_cache_;
    std::unordered_map<CacheKey, ErrCache, CacheKeyHash> scatterz_err_cache_;

    // 3D bars: 36 vertices per bar (corner - anchor, shade). No camera in the
    // key; it holds what's baked: generation, footprints, base, shading, axis
    // signs.
    struct Bar3DCache {
        unsigned int       vbo   = 0;
        int                verts = 0;
        unsigned long long data_generation = 0;
        Vec3               anchor{};
        double             u_width = -1.0, v_width = -1.0, bottom = 0.0;
        float              shading = -1.0f;
        int                axis_signs = 0;
        std::array<AxisScale, 3> scales{};
        std::array<double, 3>    floors{}; // each log axis' low end (Transform3D::placed())
        // Edge ribbons (box-space endpoints expanded in the shader). `edges`
        // records what the buffer was built for, so edges can be turned back
        // on.
        bool               edges      = false;
        unsigned int       edge_vbo   = 0;
        int                edge_segs  = 0;
        // Translucent only: camera-dependent draw order, rebuilt per frame.
        unsigned int       index_ebo  = 0;
        int                indices    = 0;
    };
    std::unordered_map<CacheKey, Bar3DCache, CacheKeyHash> bar3d_cache_;

    // A cell, face or segment with a value a log axis can't place has no place in
    // its buffer: kNoSlot in the cache's `slot`.
    static constexpr std::uint32_t kNoSlot = std::numeric_limits<std::uint32_t>::max();

    // 3D surfaces: 6 vertices per cell (corner - anchor, RGBA), color constant
    // per cell (matching the SVG's per-cell fill). No camera in the key.
    struct SurfaceCache {
        unsigned int       vbo   = 0;
        int                verts = 0;
        unsigned long long data_generation = 0;
        Vec3               anchor{};
        // The axes' scales the buffer's scale-space values were made with.
        std::array<AxisScale, 3> scales{};
        float              shading = -1.0f;
        float              alpha   = -1.0f;
        Color              color{ 0, 0, 0, 0 };
        bool               colormap = false;
        Colormap           cmap = Colormap::Viridis;
        double             vmin = 0.0, vmax = 0.0;
        ColorNorm          norm; // the norm the colours were made under
        std::array<double, 3> box_scales{}; // signed factors used for baked normals
        // What the buffer was built for (see Bar3DCache::edges).
        bool               edges     = false;
        unsigned int       edge_vbo  = 0;
        int                edge_segs = 0;
        unsigned int       index_ebo = 0;
        int                indices   = 0;
        // Cell -> its place in `vbo`; empty when every cell is there (see kNoSlot).
        std::vector<std::uint32_t> slot;
    };
    std::unordered_map<CacheKey, SurfaceCache, CacheKeyHash> surface_cache_;

    // 3D meshes: 3 vertices per face (corner - anchor, RGBA, color value,
    // shade), expanded since per-face normals can't share vertices. The
    // colormap lookup is per fragment (see k_surface_tri_frag). No camera in
    // the key.
    struct SurfaceTriCache {
        unsigned int       vbo   = 0;
        int                verts = 0;
        unsigned long long data_generation = 0;
        Vec3               anchor{};
        // The axes' scales the buffer's scale-space values were made with.
        std::array<AxisScale, 3> scales{};
        float              shading = -1.0f;
        float              alpha   = -1.0f;
        Color              color{ 0, 0, 0, 0 };
        bool               colormapped = false;
        Colormap           cmap = Colormap::Viridis;
        double             vmin = 0.0, vmax = 0.0;
        ColorNorm          norm; // the norm the colours were made under
        std::array<double, 3> box_scales{}; // signed factors used for baked normals
        // What the buffer was built for (see Bar3DCache::edges).
        bool               edges     = false;
        unsigned int       edge_vbo  = 0;
        int                edge_segs = 0;
        unsigned int       index_ebo = 0;
        int                indices   = 0;
        // Face -> its place in `vbo` (see SurfaceCache::slot).
        std::vector<std::uint32_t> slot;
    };
    std::unordered_map<CacheKey, SurfaceTriCache, CacheKeyHash> surface_tri_cache_;

    // Data-space mesh per field stamp and level. Only the GPU copy depends
    // on scales and lighting.
    struct IsosurfaceCache {
        std::shared_ptr<const IsosurfaceMesh> mesh;
        int slot = 0;
        bool used = false, sorted = false;
        unsigned int vbo = 0, ebo = 0;
        int indices = 0;
        Vec3 anchor{};
        std::array<AxisScale, 3> scales{};
        std::array<double, 3> box_scales{};
        float shading = 0;
    };
    std::map<std::pair<unsigned long long, double>, IsosurfaceCache> isosurface_cache_;
    std::size_t isosurface_extractions_ = 0;

    // A field's 3D texture, keyed by the field stamp and VolumeStore::half.
    // Colors, norm limits and opacities are uniforms and small tables, so
    // editing them uploads no field.
    const std::uint64_t volume_bytes_;
    struct VolumeCache {
        int slot = 0;
        VolumeGrid grid;
        VolumeStore store;
        // Keep a live refusal across hidden frames and norm switches, without
        // keeping a replaced field alive or preventing an export from retrying.
        std::weak_ptr<VolumeField> live_failure;
        unsigned int tex = 0;
        bool used = false;
    };
    std::map<std::pair<unsigned long long, bool>, VolumeCache> volume_cache_;
    std::size_t volume_uploads_ = 0;
    struct Picture;
    Picture* measuring_ = nullptr;
    void next_volume_phase();
    void retire_pictures();
    std::map<int, std::shared_ptr<Picture>> pictures_;
    struct Strip { int y, w, h; } strip_{};
    int volume_ss_ = 1, stride_override_ = 0, last_stride_ = 1;
    bool redraw_on_publish_ = false;
    struct RayGrid {
        unsigned int fbo = 0, tex = 0;
        int w = 0, h = 0, x = 0, y = 0, stride = 1;
        bool prepare(int width, int height, int n);
        void clear();
    } rays_;
    bool strip_drawn_ = false, check_tables_ = false, table_failed_ = false;
    struct VolumeUniforms {
        int box_lo = -1, box_hi = -1, pieces_n = -1,
            size = -1, exact = -1, gaps = -1, norm = -1, n = -1, curve_n = -1, bands_n = -1, step = -1,
            min_len = -1, depth_len = -1, alpha = -1, cyclic = -1;
    };
    static constexpr int max_volumes = 8;
    struct VolumeProgram {
        unsigned int id = 0;
        int clip = -1, near = -1, depth_org = -1, segment = -1, count = -1, grid = -1, perspective = -1;
        VolumeUniforms field[max_volumes];
    };
    VolumeProgram volume_single_, volume_multi_;
    bool live_volume_failed_ = false;
    void init_volume_program(VolumeProgram& program, int capacity);
    unsigned int volume_cmap_tex_ = 0, volume_pieces_tex_ = 0, volume_curve_tex_ = 0;

    // 3D scatter: one instance per point (centre - anchor, size, RGBA). No
    // camera in the key; `depthshade` and `marker` are uniforms.
    struct Scatter3DCache {
        unsigned int       vbo    = 0;
        int                points = 0;
        unsigned long long data_generation = 0;
        Vec3               anchor{};
        // The axes' scales the buffer's scale-space values were made with.
        std::array<AxisScale, 3> scales{};
        float              size  = -1.0f;
        float              alpha = -1.0f;
        Color              color{ 0, 0, 0, 0 };
        bool               colormapped = false;
        Colormap           cmap = Colormap::Viridis;
        double             vmin = 0.0, vmax = 0.0;
        ColorNorm          norm;
        // Translucent only, rebuilt per frame: a reordered copy of the
        // instances (instanced draws have no index path). `host` keeps the data
        // CPU-side to avoid a readback.
        unsigned int       order_vbo = 0;
        std::vector<float> host;
    };
    std::unordered_map<CacheKey, Scatter3DCache, CacheKeyHash> scatter3d_cache_;

    // 3D paths: one instance per segment (prev, a, b, next, color at a and b);
    // neighbours are stored for the miter join. No camera in the key; width
    // and depth shade are uniforms.
    struct Line3DCache {
        unsigned int       vbo  = 0;
        int                segs = 0;
        unsigned long long data_generation = 0;
        Vec3               anchor{};
        // The axes' scales the buffer's scale-space values were made with.
        std::array<AxisScale, 3> scales{};
        float              alpha = -1.0f;
        Color              color{ 0, 0, 0, 0 };
        bool               colormapped = false;
        bool               loop = false;
        Colormap           cmap = Colormap::Viridis;
        double             vmin = 0.0, vmax = 0.0;
        ColorNorm          norm;
        // Translucent only, rebuilt per frame (see Scatter3DCache::order_vbo).
        unsigned int       order_vbo = 0;
        std::vector<float> host;
        // Segment -> its place in `vbo` (see SurfaceCache::slot).
        std::vector<std::uint32_t> slot;
    };
    std::unordered_map<CacheKey, Line3DCache, CacheKeyHash> line3d_cache_;

    // One series' 3D error bars as box-space triangles; `plane_index` names the
    // owner kind (0 scatter3d, 1 line3d). Keyed on the view (clip matrix and
    // eye), since whiskers face the eye: rebuilt once per changed frame.
    struct ErrorBar3DCache {
        unsigned int       opaque_vbo = 0, trans_vbo = 0;
        int                opaque_verts = 0, trans_verts = 0;
        unsigned long long data_generation = 0;
        std::vector<double> view;
    };
    std::unordered_map<CacheKey, ErrorBar3DCache, CacheKeyHash> errbar3d_cache_;

    // One 3D quiver's arrows as box-space triangles (pos, colour), keyed on
    // the view as ErrorBar3DCache (arrows face the eye); the translucent
    // buffer is sorted far to near when built.
    struct Quiver3DCache {
        unsigned int        vbo = 0;
        int                 verts = 0;
        unsigned long long  data_generation = 0;
        std::vector<double> view;
    };
    std::unordered_map<CacheKey, Quiver3DCache, CacheKeyHash> quiver3d_cache_;

    // Traced contours (see contour.h); CPU only.
    ContourCache contour_cache_;

    struct ErrorBar3DUniforms { int clip = -1, depth = -1, shade = -1; };
    ErrorBar3DUniforms errbar3d_u_{};
    ErrorBar3DUniforms peel_errbar3d_u_{};
    unsigned int errbar3d_program_ = 0;
    unsigned int peel_errbar3d_program_ = 0;
    unsigned int errbar3d_vao_ = 0;

    // k_value_rgb's norm uniforms (surface_tri, line3d).
    struct ValueNormUniforms { int norm = -1, n = -1, bands = -1, nb = -1; };
    struct Line3DUniforms { int clip = -1, box_scale = -1, box_offset = -1,
                                eye = -1, persp = -1, half_width = -1,
                                depth = -1, shade = -1, cmap = -1, colormapped = -1;
                            ValueNormUniforms vn; };
    Line3DUniforms line3d_u_{};
    Line3DUniforms peel_line3d_u_{};
    unsigned int line3d_program_ = 0;
    unsigned int peel_line3d_program_ = 0;
    unsigned int line3d_vao_ = 0;
    unsigned int line3d_corner_vbo_ = 0;   // static 4-vertex unit quad
    // 256x1 colormap texture for paths, re-uploaded only when the map changes.
    unsigned int line3d_cmap_tex_ = 0;
    std::optional<Colormap> line3d_cmap_in_tex_;

    struct Scatter3DUniforms { int clip = -1, box_scale = -1, box_offset = -1,
                                   resolution = -1, marker = -1, depth = -1, shade = -1,
                                   edge = -1, edge_w = -1, edge_face = -1; };
    Scatter3DUniforms scatter3d_u_{};
    Scatter3DUniforms peel_scatter3d_u_{};
    unsigned int scatter3d_program_ = 0;
    unsigned int peel_scatter3d_program_ = 0;
    unsigned int scatter3d_vao_     = 0;
    unsigned int scatter3d_corner_vbo_ = 0;
    struct Surface3DUniforms { int clip = -1, box_scale = -1, box_offset = -1; };
    Surface3DUniforms surface_u_{};
    unsigned int surface_program_ = 0;
    unsigned int surface_vao_     = 0;

    // Mesh program uniforms, including the colormap lookup and its flag.
    struct SurfaceTriUniforms { int clip = -1, box_scale = -1, box_offset = -1,
                                   cmap = -1, colormapped = -1;
                                ValueNormUniforms vn; };
    SurfaceTriUniforms surface_tri_u_{};
    SurfaceTriUniforms peel_surface_tri_u_{};
    unsigned int surface_tri_program_ = 0;
    unsigned int peel_surface_tri_program_ = 0;
    unsigned int surface_tri_vao_     = 0;
    // Colormap texture for meshes, re-uploaded only when the map changes.
    unsigned int surface_tri_cmap_tex_ = 0;
    std::optional<Colormap> surface_tri_cmap_in_tex_;

    struct Plane3DUniforms { int clip = -1, tex = -1, alpha = -1,
                                 box_scale = -1, box_offset = -1, partial = -1; };
    Plane3DUniforms plane3d_u_{};
    unsigned int plane3d_program_ = 0;
    unsigned int plane3d_vao_     = 0;
    unsigned int plane3d_vbo_     = 0;   // 6 vertices, rewritten per plane

    // ---- The translucent-plane composite ---------------------------------
    // Planes per exact group, bounded by the shader's unrolled loop (cost is
    // quadratic). Larger sets are split into groups composited in object order.
    static constexpr int kMaxCompositePlanes = 8;

    struct PlaneCompositeUniforms {
        int clip = -1, count = -1, slot = -1;
        int origin = -1, du = -1, dv = -1, axis = -1, alpha = -1, opaque = -1;
    };
    PlaneCompositeUniforms plane_comp_u_{};
    unsigned int plane_comp_program_ = 0;
    unsigned int plane_comp_vao_     = 0;
    unsigned int plane_comp_vbo_     = 0;   // 6 vertices, the plot rect

    // One plane's rendered contents. Keyed on the plane's data, its contents'
    // style (PlaneSnapshot::style_generation) and the parent limits, not the
    // camera, so orbits re-render nothing. Plane alpha is a uniform, so it isn't
    // in the key.
    struct PlaneRasterCache {
        unsigned int       fbo = 0, tex = 0;
        int                w = 0, h = 0;       // real framebuffer pixels
        unsigned long long data_generation = 0;
        unsigned long long style_generation = 0;
        CoordTransform     tr{};
        bool               valid = false;
    };
    std::unordered_map<CacheKey, PlaneRasterCache, CacheKeyHash> plane_raster_cache_;

    struct Bar3DUniforms { int clip = -1, color = -1, box_scale = -1, box_offset = -1; };
    struct Bar3DEdgeUniforms { int clip = -1, color = -1, box_scale = -1, box_offset = -1,
                                   eye = -1, persp = -1, half_width = -1; };
    Bar3DUniforms     bar3d_u_{};
    Bar3DEdgeUniforms bar3d_edge_u_{};

    unsigned int bar3d_program_ = 0;
    unsigned int bar3d_vao_     = 0;

    unsigned int bar3d_edge_program_ = 0;
    unsigned int bar3d_edge_vao_     = 0;
    unsigned int bar3d_edge_corner_vbo_ = 0;   // static 4-vertex unit quad

    // ---- Depth peeling: the programs --------------------------------------
    // The in-scene 3D programs with the peel test and premultiply added.
    // Separate programs keep the original shaders unchanged.
    unsigned int peel_bar3d_program_   = 0;   Bar3DUniforms     peel_bar3d_u_{};
    unsigned int peel_surface_program_ = 0;   Surface3DUniforms peel_surface_u_{};
    unsigned int peel_plane3d_program_ = 0;   Plane3DUniforms   peel_plane3d_u_{};
    unsigned int peel_edge_program_    = 0;   Bar3DEdgeUniforms peel_edge_u_{};

    // The peel composite quad (layer under accumulation, then over the scene).
    struct PeelCompUniforms { int tex = -1, flip = -1; };
    PeelCompUniforms peel_comp_u_{};
    unsigned int peel_comp_program_ = 0;
    unsigned int peel_comp_vao_     = 0;
    unsigned int peel_comp_vbo_     = 0;   // 6 vertices, rewritten per composite

    // Peel render targets, sized to the plot rect in framebuffer pixels.
    // `opaque_tex` is a blit of the scene depth after the opaque phase (same
    // GL_DEPTH24_STENCIL8 format, required for the blit). Colour targets are
    // RGBA16F: premultiplied low-alpha layers and multiplied transmittance
    // need the precision.
    // `z_tex` (R32F) holds each pass's winning gl_FragCoord.z exactly; the next
    // pass tests against it rather than reading the depth buffer back.
    struct PeelTargets {
        unsigned int fbo = 0;         // colour = layer + z_tex[cur], depth = depth_tex[cur]
        unsigned int accum_fbo = 0;   // colour = accum
        unsigned int copy_fbo = 0;    // depth = opaque_tex; the blit's target
        unsigned int layer_tex = 0, accum_tex = 0, opaque_tex = 0;
        unsigned int depth_tex[2]{ 0, 0 };
        unsigned int z_tex[2]{ 0, 0 };
        unsigned int query = 0;       // GL_ANY_SAMPLES_PASSED, the early-out
        int  w = 0, h = 0;
        // True while drawing a peel pass: scissor to the peel target, no
        // blending, depth writes on, no back-to-front index buffers.
        bool active = false;
    };
    PeelTargets peel_{};
    void release_plot_caches(bool keep_vaos);
    void release_peel_targets();
    bool ensure_peel_targets(int w, int h, bool preflight = false);

    // Peel layers: this renderer's override, else SEXTANT_PEEL_LAYERS (read
    // once), else 8. 0 from the environment disables peeling.
    int        peel_layer_count() const;
    static int peel_layer_default();
    int peel_layers_override_ = 0;

    // Uniform locations, resolved once at construction.
    struct LineUniforms   { int resolution = -1, color = -1, scale = -1, offset = -1; };
    struct SegUniforms    { int resolution = -1, color = -1, scale = -1, offset = -1,
                                half_width = -1, dash = -1, dash_period = -1,
                                dist_scale = -1, texel = -1; };
    SegUniforms    lineseg_u_{};
    struct QuiverUniforms { int resolution = -1, alpha = -1, scale = -1, offset = -1,
                                width = -1, head_width = -1, head_length = -1; };
    QuiverUniforms quiver_u_{};
    struct MarkerUniforms { int resolution = -1, color = -1, marker = -1,
                                scale = -1, offset = -1,
                                edge = -1, edge_w = -1, edge_face = -1; };
    struct HeatUniforms   { int resolution = -1, tex = -1; };
    LineUniforms   line_u_{};       // shared by draw_lines and draw_bars
    LineUniforms   bar_color_u_{};
    MarkerUniforms scatter_u_{};
    MarkerUniforms scatterz_u_{};   // .color unused: colour is per-instance
    HeatUniforms   heatmap_u_{};
    struct HeatTriUniforms { int resolution = -1, cmap = -1, cyclic = -1, norm = -1, n = -1, bands = -1, nb = -1; };
    HeatTriUniforms heattri_u_{};

    // Shared line/bar program: aPos(vec2) -> uColor(vec4), for bar fills and
    // outlines.
    unsigned int line_program_ = 0, bar_color_program_ = 0;
    unsigned int line_vao_     = 0;
    unsigned int line_vbo_     = 0;

    // Instanced line-segment program
    unsigned int lineseg_program_   = 0;
    unsigned int lineseg_vao_       = 0;
    unsigned int lineseg_corner_vbo_ = 0;   // static k_lineseg_corners
    unsigned int ref_vbo_ = 0;              // a reference line's padded ends, per draw
    unsigned int fill_edge_vbo_ = 0;        // a fill outline's padded ring, per draw
    unsigned int fill_dist_vbo_ = 0;        // and its arc lengths (dashes)

    // Quiver instanced program (k_quiver_vert)
    unsigned int quiver_program_    = 0;
    unsigned int quiver_vao_        = 0;
    unsigned int quiver_corner_vbo_ = 0;   // static: the nine corner indices

    // Scatter instanced program
    unsigned int scatter_program_ = 0;
    unsigned int scatter_vao_     = 0;
    unsigned int scatter_quad_vbo_ = 0;   // unit quad (shared geometry)
    unsigned int scatter_inst_vbo_ = 0;   // per-instance data

    // scatter_z instanced program (per-point color in the instance layout).
    unsigned int scatterz_program_  = 0;
    unsigned int scatterz_vao_      = 0;
    unsigned int scatterz_quad_vbo_ = 0;
    unsigned int scatterz_inst_vbo_ = 0;

    // Heatmap textured-quad program
    unsigned int heatmap_program_ = 0;
    unsigned int heatmap_vao_     = 0;
    unsigned int heatmap_vbo_     = 0;
    // The grid path (draw_heatmap()): indices for a rows x cols grid, kept
    // while the shape repeats, and the vertex scratch.
    unsigned int heatmap_ebo_     = 0;
    int heatmap_ebo_rows_ = 0, heatmap_ebo_cols_ = 0;
    std::vector<float> heatmap_grid_;

    // heatmap_tri program: (px, py, t) triangles, the colormap per fragment from
    // a 256x1 texture re-uploaded only when the map changes.
    unsigned int heattri_program_ = 0;
    unsigned int heattri_vao_     = 0;
    unsigned int heattri_vbo_     = 0;
    unsigned int heattri_cmap_tex_ = 0;
    unsigned int heattri_bands_tex_ = 0; // a boundary norm's bands (RG32F, one row)
    // A 3D mesh's or path's boundary bands (see bind_value_norm()), on unit 4.
    unsigned int value_bands_tex_ = 0;
    // Sets k_value_rgb's norm uniforms for `vc` (the bands on unit 4: 0 is the plane
    // raster, 1 and 2 the peel depths, 3 the path colormap).
    void bind_value_norm(const ValueNormUniforms& u, const ValueColoring& vc, bool cyclic);
    std::optional<Colormap> heattri_cmap_in_tex_;
    std::vector<float> heattri_verts_;
};

} // namespace sextant
