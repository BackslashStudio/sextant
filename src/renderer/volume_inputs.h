#pragma once
#include "box3d.h"
#include <algorithm>
#include <optional>
#include <vector>

namespace sextant {

// Keep the old buffers alive: a write must detach, and an allocator cannot
// recycle their addresses while the picture still refers to them.
class VolumeInputs {
public:
    VolumeInputs(const RenderSnapshot3D& snap, const Projector3D& proj, const Box3DPlan& box)
        : snap_(snap), transform_(proj.transform()), panes_(box.panes), edges_(box.pane_edges),
          grid_(box.grid), minor_(box.minor_grid) {}

    bool same(const RenderSnapshot3D& snap, const Projector3D& proj, const Box3DPlan& box) const {
        // Frame is checked by the caller. The other projector inputs are the
        // resolved transform, camera and box margin (not a rounded GL matrix).
        return projection(transform_, proj.transform()) && camera(snap_.camera, snap.camera)
            && panes(snap_, snap) && polys(panes_, box.panes) && polys(edges_, box.pane_edges)
            && polys(grid_, box.grid) && polys(minor_, box.minor_grid)
            && plots(snap_.volumes, snap.volumes) && plots(snap_.lines3d, snap.lines3d)
            && plots(snap_.bars3d, snap.bars3d) && plots(snap_.scatter3d, snap.scatter3d)
            && plots(snap_.quivers3d, snap.quivers3d) && plots(snap_.surface_tri, snap.surface_tri)
            && plots(snap_.isosurfaces, snap.isosurfaces) && plots(snap_.isosurface_tets, snap.isosurface_tets)
            && plots(snap_.surfaces, snap.surfaces) && plots(snap_.planes, snap.planes);
    }

private:
    RenderSnapshot3D snap_;
    Transform3D transform_;
    using Polys = std::vector<Box3DPlan::Poly>;
    Polys panes_, edges_, grid_, minor_;

    static bool projection(const Transform3D& a, const Transform3D& b) {
        return a.xmin == b.xmin && a.xmax == b.xmax && a.ymin == b.ymin && a.ymax == b.ymax
            && a.zmin == b.zmin && a.zmax == b.zmax && a.xs == b.xs && a.ys == b.ys && a.zs == b.zs
            && a.aspect.x == b.aspect.x && a.aspect.y == b.aspect.y && a.aspect.z == b.aspect.z;
    }

    static bool camera(const Camera3D& a, const Camera3D& b) {
        return a.azimuth == b.azimuth && a.elevation == b.elevation && a.zoom == b.zoom
            && a.target.x == b.target.x && a.target.y == b.target.y && a.target.z == b.target.z
            && a.projection == b.projection && a.fov == b.fov;
    }

    static bool polys(const Polys& a, const Polys& b) {
        return std::equal(a.begin(), a.end(), b.begin(), b.end(),
                          [](const auto& x, const auto& y) { return x.xy == y.xy; });
    }

    // The saved pixels include the panes and their grid. Labels and the
    // foreground frame are drawn separately after the data pass.
    static bool panes(const RenderSnapshot3D& a, const RenderSnapshot3D& b) {
        const auto& x = a.box_style;
        const auto& y = b.box_style;
        const auto& g = a.grid_opts;
        const auto& h = b.grid_opts;
        return x.margin == y.margin && x.pane_xy == y.pane_xy && x.pane_yz == y.pane_yz && x.pane_zx == y.pane_zx
            && same_color(x.pane_color, y.pane_color) && same_color(x.pane_edge_color, y.pane_edge_color)
            && a.grid_enabled == b.grid_enabled && g.linestyle == h.linestyle && g.linewidth == h.linewidth
            && g.minor == h.minor && same_color(g.color, h.color) && same_color(g.minor_color, h.minor_color)
            && a.xaxis_on == b.xaxis_on && a.yaxis_on == b.yaxis_on && a.zaxis_on == b.zaxis_on;
    }

    static bool supported(const RenderSnapshot& s) {
        for (PlotKind kind : kPlotKinds2D) {
            if (kind == PlotKind::Heatmap || kind == PlotKind::Line) continue;
            if (!with_kind(s, kind, [](const auto& v) { return v.empty(); }, false)) return false;
        }
        return true;
    }

    template<class T>
    static bool buffer(const CowVec<T>& a, const CowVec<T>& b) {
        return &a.get() == &b.get();
    }

    template<class T>
    static bool plots(const std::vector<T>& a, const std::vector<T>& b) {
        return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](const T& x, const T& y) {
            return x.id == y.id && x.opts.visible == y.opts.visible && x.opts.zorder == y.opts.zorder
                && content(x, y);
        });
    }

    // Panel edits need not change the caller's stamps. Compare drawing
    // options themselves as well as checking for replaced data and styles.
    template<class T>
    static bool stamps(const T& a, const T& b) {
        return a.data_stamp == b.data_stamp && a.opts_stamp == b.opts_stamp && a.refresh_stamp == b.refresh_stamp;
    }

    template<class T>
    static bool coloring(const T& a, const T& b) {
        return a.cmap == b.cmap && a.vmin == b.vmin && a.vmax == b.vmax && a.norm == b.norm;
    }

    static bool color(const std::optional<Color>& a, const std::optional<Color>& b) {
        return a && b ? same_color(*a, *b) : !a && !b;
    }

    static bool content(const VolumePlot& a, const VolumePlot& b) {
        return stamps(a, b) && a.field == b.field && a.warnings == b.warnings && buffer(a.values, b.values)
            && buffer(a.x, b.x) && buffer(a.y, b.y) && buffer(a.z, b.z) && coloring(a.opts, b.opts)
            && a.opts.alpha == b.opts.alpha && a.opts.opacity_depth == b.opts.opacity_depth
            && a.opts.opacity == b.opts.opacity;
    }

    template<class T>
    static bool shaded(const T& x, const T& y) {
        return color(x.color, y.color) && x.alpha == y.alpha && x.shading == y.shading && x.edges == y.edges
            && same_color(x.edgecolor, y.edgecolor) && x.edge_linewidth == y.edge_linewidth;
    }

    static bool content(const SurfacePlot& a, const SurfacePlot& b) {
        return stamps(a, b) && a.orient == b.orient && buffer(a.u, b.u) && buffer(a.v, b.v)
            && buffer(a.heights, b.heights) && coloring(a.opts, b.opts) && a.opts.colormap == b.opts.colormap
            && shaded(a.opts, b.opts);
    }

    static bool content(const Bar3DPlot& a, const Bar3DPlot& b) {
        return stamps(a, b) && a.orient == b.orient && buffer(a.u, b.u) && buffer(a.v, b.v)
            && buffer(a.heights, b.heights) && buffer(a.bottoms, b.bottoms) && a.opts.bottom == b.opts.bottom
            && a.u_width == b.u_width && a.v_width == b.v_width && a.opts.width == b.opts.width
            && a.opts.depth == b.opts.depth && shaded(a.opts, b.opts);
    }

    template<class T>
    static bool xyz(const T& a, const T& b) {
        return stamps(a, b) && buffer(a.x, b.x) && buffer(a.y, b.y) && buffer(a.z, b.z)
            && coloring(a.opts, b.opts) && color(a.opts.color, b.opts.color) && a.opts.alpha == b.opts.alpha;
    }

    static bool content(const SurfaceTriPlot& a, const SurfaceTriPlot& b) {
        return xyz(a, b) && buffer(a.tri, b.tri) && buffer(a.colors, b.colors) && shaded(a.opts, b.opts);
    }

    static bool content(const IsosurfacePlot& a, const IsosurfacePlot& b) {
        return xyz(a, b) && buffer(a.values, b.values) && buffer(a.levels, b.levels) && a.meshes == b.meshes
            && a.opts.colormap == b.opts.colormap && a.opts.shading == b.opts.shading;
    }

    static bool content(const IsosurfaceTetPlot& a, const IsosurfaceTetPlot& b) {
        return buffer(a.tets, b.tets) && content(static_cast<const IsosurfacePlot&>(a), b);
    }

    static bool content(const Scatter3DPlot& a, const Scatter3DPlot& b) {
        const auto& x = a.opts;
        const auto& y = b.opts;
        return xyz(a, b) && a.err.empty() && b.err.empty() && buffer(a.colors, b.colors) && buffer(a.sizes, b.sizes)
            && x.size == y.size && x.marker == y.marker && x.filled == y.filled && x.depthshade == y.depthshade
            && color(x.edgecolor, y.edgecolor) && x.edge_linewidth == y.edge_linewidth;
    }

    static bool content(const Quiver3DPlot& a, const Quiver3DPlot& b) {
        const auto& x = a.opts;
        const auto& y = b.opts;
        return xyz(a, b) && buffer(a.u, b.u) && buffer(a.v, b.v) && buffer(a.w, b.w) && buffer(a.c, b.c)
            && x.amp == y.amp && x.pivot == y.pivot && x.width == y.width && x.head_width == y.head_width
            && x.head_length == y.head_length && x.depthshade == y.depthshade;
    }

    template<class T>
    static bool line(const T& a, const T& b) {
        return stamps(a, b) && a.err.empty() && b.err.empty() && buffer(a.x, b.x) && buffer(a.y, b.y)
            && color(a.opts.color, b.opts.color) && a.opts.alpha == b.opts.alpha
            && a.opts.linewidth == b.opts.linewidth && a.opts.loop == b.opts.loop;
    }

    static bool content(const Line3DPlot& a, const Line3DPlot& b) {
        return line(a, b) && buffer(a.z, b.z) && buffer(a.colors, b.colors)
            && coloring(a.opts, b.opts) && a.opts.depthshade == b.opts.depthshade;
    }

    static bool content(const LinePlot& a, const LinePlot& b) {
        return line(a, b) && a.opts.linestyle == b.opts.linestyle && a.opts.drawstyle == b.opts.drawstyle
            && a.opts.marker == b.opts.marker && a.opts.markersize == b.opts.markersize;
    }

    static bool content(const HeatmapPlot& a, const HeatmapPlot& b) {
        const auto& x = a.opts;
        const auto& y = b.opts;
        return stamps(a, b) && buffer(a.data, b.data) && buffer(a.x_edges, b.x_edges) && buffer(a.y_edges, b.y_edges)
            && a.rows == b.rows && a.cols == b.cols && a.channels == b.channels
            && a.xrange.lo == b.xrange.lo && a.xrange.hi == b.xrange.hi
            && a.yrange.lo == b.yrange.lo && a.yrange.hi == b.yrange.hi
            && coloring(x, y) && x.origin == y.origin && x.contours == y.contours
            && same_color(x.contour_color, y.contour_color) && x.contour_linewidth == y.contour_linewidth
            && x.contour_labels == y.contour_labels && x.contour_fontsize == y.contour_fontsize;
    }

    static bool content(const PlaneSnapshot& a, const PlaneSnapshot& b) {
        return a.orient == b.orient && a.offset == b.offset && a.opts.alpha == b.opts.alpha
            && a.placement_stamp == b.placement_stamp && a.style_generation == b.style_generation
            && supported(a.sheet) && supported(b.sheet) && plots(a.sheet.heatmaps, b.sheet.heatmaps)
            && plots(a.sheet.lines, b.sheet.lines);
    }
};

} // namespace sextant
