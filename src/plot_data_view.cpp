#include "plot_data_view.h"
#include <algorithm>
#include <cstdio>
#include <deque>
#include <mutex>
#include <string>

namespace sextant {

namespace {

// "line 0" / "heatmap 2", for objects without a name. hist() output is a "bar".
std::string synth_label(const char* kind_name, int index) {
    return std::string(kind_name) + " " + std::to_string(index);
}

// Heatmap, scatter_z, bar3d and surface tabs always use the synthesized name.
std::string pick_label(const std::string& user_label, const char* kind_name, int index) {
    return user_label.empty() ? synth_label(kind_name, index) : user_label;
}

// "y0", "y1", ...: an unnamed stack layer's column. The strings live for the
// program, as a DataColumn's name must outlive the frame.
const char* layer_column_name(std::size_t k) {
    static std::mutex m;
    static std::deque<std::string> names;
    std::lock_guard lock(m);
    while (names.size() <= k) names.push_back("y" + std::to_string(names.size()));
    return names[k].c_str();
}

// A text's tab: no columns, the form reads `text`.
void push_text_tables(std::vector<PlotDataTable>& out, const std::vector<TextPlot>& texts) {
    for (std::size_t i = 0; i < texts.size(); ++i) {
        PlotDataTable t;
        t.kind = PlotKind::Text;
        t.plot_index = static_cast<int>(i);
        t.data_stamp = texts[i].data_stamp;
        t.id = texts[i].id;
        t.label = synth_label(texts[i].content.arrow ? "annotation" : "text", static_cast<int>(i));
        t.text = &texts[i];
        out.push_back(std::move(t));
    }
}

} // namespace

namespace {
// collect_plot_data_tables(); `polar`: a polar axes' objects, θ and r columns.
std::vector<PlotDataTable> tables_of(const RenderSnapshot& snap, bool polar) {
    std::vector<PlotDataTable> out;
    out.reserve(snap.lines.size() + snap.scatters.size() + snap.bars.size()
                + snap.heatmaps.size() + snap.scatter_z.size());

    for (std::size_t i = 0; i < snap.lines.size(); ++i) {
        const auto& lp = snap.lines[i];
        PlotDataTable t;
        t.kind = PlotKind::Line;
        t.plot_index = static_cast<int>(i);
        t.data_stamp = snap.lines[i].data_stamp;
        t.id = snap.lines[i].id;
        t.label = pick_label(lp.opts.name, "line", static_cast<int>(i));
        // A polar axes' objects: θ in radians, r (as their bars' centres and
        // heights).
        t.columns.push_back({polar ? "theta" : "x", lp.x.data(), lp.x.size()});
        t.columns.push_back({polar ? "r" : "y", lp.y.data(), lp.y.size()});
        out.push_back(std::move(t));
    }

    for (std::size_t i = 0; i < snap.scatters.size(); ++i) {
        const auto& sp = snap.scatters[i];
        PlotDataTable t;
        t.kind = PlotKind::Scatter;
        t.plot_index = static_cast<int>(i);
        t.data_stamp = snap.scatters[i].data_stamp;
        t.id = snap.scatters[i].id;
        t.label = pick_label(sp.opts.name, "scatter", static_cast<int>(i));
        t.columns.push_back({polar ? "theta" : "x", sp.x.data(), sp.x.size()});
        t.columns.push_back({polar ? "r" : "y", sp.y.data(), sp.y.size()});
        if (!sp.sizes.empty())
            t.columns.push_back({"size", sp.sizes.data(), sp.sizes.size()});
        out.push_back(std::move(t));
    }

    for (std::size_t i = 0; i < snap.bars.size(); ++i) {
        const auto& bp = snap.bars[i];
        PlotDataTable t;
        t.kind = PlotKind::Bar;
        t.plot_index = static_cast<int>(i);
        t.data_stamp = snap.bars[i].data_stamp;
        t.id = snap.bars[i].id;
        t.label = pick_label(bp.opts.name, "bar", static_cast<int>(i));
        // Named for the orientation, as barh(y, width, left) for a lying bar.
        const bool lying = bp.horizontal();
        t.columns.push_back({polar ? "theta" : "center", bp.centers.data(), bp.centers.size()});
        t.columns.push_back({lying ? "width" : "height", bp.heights.data(), bp.heights.size()});
        if (!bp.bottom.empty())
            t.columns.push_back({lying ? "left" : "bottom", bp.bottom.data(), bp.bottom.size()});
        if (bp.widths.empty()) t.bar_width = &bp.bar_width;
        else t.columns.push_back({lying ? "height" : "width", bp.widths.data(), bp.widths.size(), 3});
        out.push_back(std::move(t));
    }

    for (std::size_t i = 0; i < snap.heatmaps.size(); ++i) {
        PlotDataTable t;
        t.kind = PlotKind::Heatmap;
        t.plot_index = static_cast<int>(i);
        t.data_stamp = snap.heatmaps[i].data_stamp;
        t.id = snap.heatmaps[i].id;
        // An image keeps its heatmap index (heatmap_data(i) reads it).
        t.label = synth_label(snap.heatmaps[i].colormapped() ? "heatmap" : "image", static_cast<int>(i));
        t.heatmap = &snap.heatmaps[i];
        out.push_back(std::move(t));
    }

    for (std::size_t i = 0; i < snap.scatter_z.size(); ++i) {
        const auto& sp = snap.scatter_z[i];
        PlotDataTable t;
        t.kind = PlotKind::ScatterZ;
        t.plot_index = static_cast<int>(i);
        t.data_stamp = snap.scatter_z[i].data_stamp;
        t.id = snap.scatter_z[i].id;
        t.label = synth_label("scatter_z", static_cast<int>(i));
        t.columns.push_back({polar ? "theta" : "x", sp.x.data(), sp.x.size()});
        t.columns.push_back({polar ? "r" : "y", sp.y.data(), sp.y.size()});
        t.columns.push_back({"z", sp.z.data(), sp.z.size()});
        if (!sp.sizes.empty())
            t.columns.push_back({"size", sp.sizes.data(), sp.sizes.size()});
        out.push_back(std::move(t));
    }

    // Fills: the run coordinate and the two curves, named for the orientation,
    // then the mask (1 = excluded) when there is one.
    for (std::size_t i = 0; i < snap.fills.size(); ++i) {
        const auto& fp = snap.fills[i];
        PlotDataTable t;
        t.kind = PlotKind::Fill;
        t.plot_index = static_cast<int>(i);
        t.data_stamp = fp.data_stamp;
        t.id = fp.id;
        t.label = pick_label(fp.opts.name, "fill", static_cast<int>(i));
        // On a polar axes θ runs along it and r across (swapped if Vertical).
        const bool v = fp.vertical();
        const bool p = polar;
        t.columns.push_back({v ? (p ? "r" : "y") : (p ? "theta" : "x"), fp.x.data(), fp.x.size()});
        t.columns.push_back({v ? (p ? "theta1" : "x1") : (p ? "r1" : "y1"), fp.y1.data(), fp.y1.size()});
        t.columns.push_back({v ? (p ? "theta2" : "x2") : (p ? "r2" : "y2"), fp.y2.data(), fp.y2.size()});
        if (!fp.exclude.empty())
            t.columns.push_back({"exclude", fp.exclude.data(), fp.exclude.size()});
        out.push_back(std::move(t));
    }

    // Stacks: the run coordinate, then one column per layer (its own values,
    // not the stacked curves), headed by the layer's name or y0, y1, ...
    for (std::size_t i = 0; i < snap.stacks.size(); ++i) {
        const auto& sp = snap.stacks[i];
        PlotDataTable t;
        t.kind = PlotKind::Stack;
        t.plot_index = static_cast<int>(i);
        t.data_stamp = sp.data_stamp;
        t.id = sp.id;
        t.label = pick_label(sp.opts.name, "stack", static_cast<int>(i));
        t.columns.push_back({sp.vertical() ? "y" : "x", sp.x.data(), sp.x.size()});
        for (std::size_t k = 0; k < sp.ys.size(); ++k) {
            const bool named = k < sp.opts.names.size() && !sp.opts.names[k].empty();
            t.columns.push_back({named ? sp.opts.names[k].c_str() : layer_column_name(k),
                                 sp.ys[k].data(), sp.ys[k].size()});
        }
        out.push_back(std::move(t));
    }

    // Bar stacks: the centers, one column per layer (its heights) headed as a
    // stack's, then the bottom (left, lying) when there is one. The width is a
    // style option here, not a table's bar_width.
    for (std::size_t i = 0; i < snap.bar_stacks.size(); ++i) {
        const auto& sp = snap.bar_stacks[i];
        PlotDataTable t;
        t.kind = PlotKind::BarStack;
        t.plot_index = static_cast<int>(i);
        t.data_stamp = sp.data_stamp;
        t.id = sp.id;
        t.label = pick_label(sp.opts.name, "bar_stack", static_cast<int>(i));
        t.columns.push_back({"center", sp.x.data(), sp.x.size()});
        for (std::size_t k = 0; k < sp.heights.size(); ++k) {
            const bool named = k < sp.opts.names.size() && !sp.opts.names[k].empty();
            t.columns.push_back({named ? sp.opts.names[k].c_str() : layer_column_name(k),
                                 sp.heights[k].data(), sp.heights[k].size()});
        }
        if (!sp.bottom.empty())
            t.columns.push_back({sp.horizontal() ? "left" : "bottom", sp.bottom.data(), sp.bottom.size()});
        out.push_back(std::move(t));
    }

    // Quivers: each arrow's position and vector, then its color value when
    // colormapped.
    for (std::size_t i = 0; i < snap.quivers.size(); ++i) {
        const auto& qp = snap.quivers[i];
        PlotDataTable t;
        t.kind = PlotKind::Quiver;
        t.plot_index = static_cast<int>(i);
        t.data_stamp = qp.data_stamp;
        t.id = qp.id;
        t.label = pick_label(qp.opts.name, "quiver", static_cast<int>(i));
        t.columns.push_back({"x", qp.x.data(), qp.x.size()});
        t.columns.push_back({"y", qp.y.data(), qp.y.size()});
        t.columns.push_back({"u", qp.u.data(), qp.u.size()});
        t.columns.push_back({"v", qp.v.data(), qp.v.size()});
        if (qp.colormapped()) t.columns.push_back({"c", qp.c.data(), qp.c.size()});
        out.push_back(std::move(t));
    }

    // Reference lines and spans: one fixed row, named for the axis they sit on.
    for (std::size_t i = 0; i < snap.axlines.size(); ++i) {
        const auto& ap = snap.axlines[i];
        PlotDataTable t;
        t.kind = PlotKind::AxLine;
        t.plot_index = static_cast<int>(i);
        t.data_stamp = ap.data_stamp;
        t.id = ap.id;
        t.label = pick_label(ap.opts.name, "axline", static_cast<int>(i));
        if (ap.sloped()) {
            t.sloped_axline = &ap;
            out.push_back(std::move(t));
            continue;
        }
        t.columns.push_back({ap.on_x() ? "x" : "y", &ap.value, 1});
        t.rows_fixed = true;
        out.push_back(std::move(t));
    }

    for (std::size_t i = 0; i < snap.axspans.size(); ++i) {
        const auto& sp = snap.axspans[i];
        PlotDataTable t;
        t.kind = PlotKind::AxSpan;
        t.plot_index = static_cast<int>(i);
        t.data_stamp = sp.data_stamp;
        t.id = sp.id;
        t.label = pick_label(sp.opts.name, "axspan", static_cast<int>(i));
        t.columns.push_back({sp.on_x() ? "xmin" : "ymin", &sp.lo, 1});
        t.columns.push_back({sp.on_x() ? "xmax" : "ymax", &sp.hi, 1});
        t.rows_fixed = true;
        out.push_back(std::move(t));
    }

    // Shapes: a polygon is a table of its vertices; a circle and a wedge are
    // forms over their numbers.
    for (std::size_t i = 0; i < snap.polys.size(); ++i) {
        const auto& pp = snap.polys[i];
        PlotDataTable t;
        t.kind = PlotKind::Poly;
        t.plot_index = static_cast<int>(i);
        t.data_stamp = pp.data_stamp;
        t.id = pp.id;
        t.label = pick_label(pp.opts.name, "poly", static_cast<int>(i));
        t.columns.push_back({polar ? "theta" : "x", pp.x.data(), pp.x.size()});
        t.columns.push_back({polar ? "r" : "y", pp.y.data(), pp.y.size()});
        out.push_back(std::move(t));
    }
    for (std::size_t i = 0; i < snap.circles.size(); ++i) {
        const auto& cp = snap.circles[i];
        PlotDataTable t;
        t.kind = PlotKind::Circle;
        t.plot_index = static_cast<int>(i);
        t.data_stamp = cp.data_stamp;
        t.id = cp.id;
        t.label = pick_label(cp.opts.name, "circle", static_cast<int>(i));
        t.circle = &cp;
        out.push_back(std::move(t));
    }
    for (std::size_t i = 0; i < snap.wedges.size(); ++i) {
        const auto& wp = snap.wedges[i];
        PlotDataTable t;
        t.kind = PlotKind::Wedge;
        t.plot_index = static_cast<int>(i);
        t.data_stamp = wp.data_stamp;
        t.id = wp.id;
        t.label = pick_label(wp.opts.name, "wedge", static_cast<int>(i));
        t.wedge = &wp;
        out.push_back(std::move(t));
    }
    for (std::size_t i = 0; i < snap.pies.size(); ++i) {
        const auto& pp = snap.pies[i];
        PlotDataTable t;
        t.kind = PlotKind::Pie;
        t.plot_index = static_cast<int>(i);
        t.data_stamp = pp.data_stamp;
        t.id = pp.id;
        t.label = pick_label(pp.opts.name, "pie", static_cast<int>(i));
        t.pie = &pp;
        out.push_back(std::move(t));
    }

    // heatmap_tri: one row per vertex, the triangles read only beside them. As a
    // heatmap, its name labels the colorbar, so the tab is always synthesized.
    for (std::size_t i = 0; i < snap.heatmap_tris.size(); ++i) {
        const auto& hp = snap.heatmap_tris[i];
        PlotDataTable t;
        t.kind = PlotKind::HeatmapTri;
        t.plot_index = static_cast<int>(i);
        t.data_stamp = hp.data_stamp;
        t.id = hp.id;
        t.label = synth_label("heatmap_tri", static_cast<int>(i));
        t.columns.push_back({"x", hp.x.data(), hp.x.size()});
        t.columns.push_back({"y", hp.y.data(), hp.y.size()});
        t.columns.push_back({"value", hp.values.data(), hp.values.size()});
        t.heatmap_tri = &hp;
        t.rows_fixed = true;
        out.push_back(std::move(t));
    }

    // contour / contourf: z, one row per grid point (x slowest), values only:
    // the grid's x and y are set through set_contour_data(). Always a tab, as
    // a heatmap's.
    for (std::size_t i = 0; i < snap.contours.size(); ++i) {
        const auto& cp = snap.contours[i];
        PlotDataTable t;
        t.kind = PlotKind::Contour;
        t.plot_index = static_cast<int>(i);
        t.data_stamp = cp.data_stamp;
        t.id = cp.id;
        t.label = pick_label(cp.opts.name, cp.opts.filled ? "contourf" : "contour", static_cast<int>(i));
        t.columns.push_back({"z", cp.z.data(), cp.z.size()});
        t.rows_fixed = true;
        out.push_back(std::move(t));
    }

    push_text_tables(out, snap.texts);
    if (polar)
        for (PlotDataTable& t : out) t.polar = true;
    return out;
}
} // namespace

std::vector<PlotDataTable> collect_plot_data_tables(const RenderSnapshot& snap) {
    return tables_of(snap, false);
}
std::vector<PlotDataTable> collect_plot_data_tables(const RenderSnapshotPolar& snap) {
    return tables_of(snap.objects, true);
}

std::string plane_group_label(const PlaneSnapshot& p, int index) {
    const char* o = "XY";
    switch (p.orient) {
        case PlaneOrientation::YZ: o = "YZ"; break;
        case PlaneOrientation::ZX: o = "ZX"; break;
        case PlaneOrientation::XY: break;
    }
    char buf[64];
    std::snprintf(buf, sizeof(buf), "plane %d (%s @ %.4g)", index, o, p.offset);
    return buf;
}

std::vector<PlotDataTable> collect_plot_data_tables(const RenderSnapshot3D& snap) {
    std::vector<PlotDataTable> out;

    // The axes' own objects first (plane_index -1).
    for (std::size_t i = 0; i < snap.bars3d.size(); ++i) {
        PlotDataTable t;
        t.kind = PlotKind::Bar3D;
        t.plot_index = static_cast<int>(i);
        t.data_stamp = snap.bars3d[i].data_stamp;
        t.id = snap.bars3d[i].id;
        t.label = synth_label("bar3d", static_cast<int>(i));
        t.bars3d = &snap.bars3d[i];
        out.push_back(std::move(t));
    }

    // Surfaces: grid table shape, plane -1.
    for (std::size_t i = 0; i < snap.surfaces.size(); ++i) {
        PlotDataTable t;
        t.kind = PlotKind::Surface;
        t.plot_index = static_cast<int>(i);
        t.data_stamp = snap.surfaces[i].data_stamp;
        t.id = snap.surfaces[i].id;
        t.label = synth_label("surface", static_cast<int>(i));
        t.surface = &snap.surfaces[i];
        out.push_back(std::move(t));
    }

    // Clouds: x/y/z columns, plus colors when present.
    for (std::size_t i = 0; i < snap.scatter3d.size(); ++i) {
        const auto& sp = snap.scatter3d[i];
        PlotDataTable t;
        t.kind = PlotKind::Scatter3D;
        t.plot_index = static_cast<int>(i);
        t.data_stamp = snap.scatter3d[i].data_stamp;
        t.id = snap.scatter3d[i].id;
        t.label = pick_label(sp.opts.name, "scatter3d", static_cast<int>(i));
        t.columns.push_back({"x", sp.x.data(), sp.x.size()});
        t.columns.push_back({"y", sp.y.data(), sp.y.size()});
        t.columns.push_back({"z", sp.z.data(), sp.z.size()});
        if (sp.colormapped())
            t.columns.push_back({"c", sp.colors.data(), sp.colors.size()});
        if (!sp.sizes.empty())
            t.columns.push_back({"size", sp.sizes.data(), sp.sizes.size(), 4});
        out.push_back(std::move(t));
    }

    // Paths: one row per point, as clouds.
    for (std::size_t i = 0; i < snap.lines3d.size(); ++i) {
        const auto& lp = snap.lines3d[i];
        PlotDataTable t;
        t.kind = PlotKind::Line3D;
        t.plot_index = static_cast<int>(i);
        t.data_stamp = snap.lines3d[i].data_stamp;
        t.id = snap.lines3d[i].id;
        t.label = pick_label(lp.opts.name, "line3d", static_cast<int>(i));
        t.columns.push_back({"x", lp.x.data(), lp.x.size()});
        t.columns.push_back({"y", lp.y.data(), lp.y.size()});
        t.columns.push_back({"z", lp.z.data(), lp.z.size()});
        if (lp.colormapped())
            t.columns.push_back({"c", lp.colors.data(), lp.colors.size()});
        out.push_back(std::move(t));
    }

    // 3D quivers: each arrow's anchor and vector, then its colour value when
    // colormapped (one row per arrow).
    for (std::size_t i = 0; i < snap.quivers3d.size(); ++i) {
        const auto& qp = snap.quivers3d[i];
        PlotDataTable t;
        t.kind = PlotKind::Quiver3D;
        t.plot_index = static_cast<int>(i);
        t.data_stamp = qp.data_stamp;
        t.id = qp.id;
        t.label = pick_label(qp.opts.name, "quiver3d", static_cast<int>(i));
        t.columns.push_back({"x", qp.x.data(), qp.x.size()});
        t.columns.push_back({"y", qp.y.data(), qp.y.size()});
        t.columns.push_back({"z", qp.z.data(), qp.z.size()});
        t.columns.push_back({"u", qp.u.data(), qp.u.size()});
        t.columns.push_back({"v", qp.v.data(), qp.v.size()});
        t.columns.push_back({"w", qp.w.data(), qp.w.size()});
        if (qp.colormapped()) t.columns.push_back({"c", qp.c.data(), qp.c.size()});
        out.push_back(std::move(t));
    }

    // Meshes: one row per vertex, as clouds; topology rides along in `mesh`.
    for (std::size_t i = 0; i < snap.surface_tri.size(); ++i) {
        const auto& sm = snap.surface_tri[i];
        PlotDataTable t;
        t.kind = PlotKind::SurfaceTri;
        t.plot_index = static_cast<int>(i);
        t.data_stamp = snap.surface_tri[i].data_stamp;
        t.id = snap.surface_tri[i].id;
        t.label = pick_label(sm.opts.name, "surface_tri", static_cast<int>(i));
        t.columns.push_back({"x", sm.x.data(), sm.x.size()});
        t.columns.push_back({"y", sm.y.data(), sm.y.size()});
        t.columns.push_back({"z", sm.z.data(), sm.z.size()});
        if (sm.colormapped())
            t.columns.push_back({"c", sm.colors.data(), sm.colors.size()});
        t.mesh = &snap.surface_tri[i];
        t.rows_fixed = true;
        out.push_back(std::move(t));
    }

    // A tab with a read-only grid summary and level controls, no cell columns.
    for (std::size_t i = 0; i < snap.isosurfaces.size(); ++i) {
        const auto& p = snap.isosurfaces[i];
        PlotDataTable t;
        t.kind = PlotKind::Isosurface;
        t.plot_index = static_cast<int>(i);
        t.data_stamp = p.levels_revision();
        t.id = p.id;
        t.label = pick_label(p.opts.name, "isosurface", t.plot_index);
        t.rows_fixed = true;
        out.push_back(std::move(t));
    }

    for (std::size_t i = 0; i < snap.volumes.size(); ++i) {
        const auto& p = snap.volumes[i];
        PlotDataTable t;
        t.kind = PlotKind::Volume;
        t.plot_index = static_cast<int>(i);
        t.data_stamp = p.data_stamp;
        t.id = p.id;
        t.label = pick_label(p.opts.name, "volume", t.plot_index);
        t.rows_fixed = true;
        out.push_back(std::move(t));
    }

    // Tetrahedra index the points, so only the individual cells can change.
    for (std::size_t i = 0; i < snap.isosurface_tets.size(); ++i) {
        const auto& p = snap.isosurface_tets[i];
        PlotDataTable t;
        t.kind = PlotKind::IsosurfaceTet;
        t.plot_index = static_cast<int>(i);
        t.data_stamp = p.data_stamp;
        t.id = p.id;
        t.label = pick_label(p.opts.name, "isosurface_tet", t.plot_index);
        t.columns.push_back({"x", p.x.data(), p.x.size()});
        t.columns.push_back({"y", p.y.data(), p.y.size()});
        t.columns.push_back({"z", p.z.data(), p.z.size()});
        t.columns.push_back({"value", p.values.data(), p.values.size()});
        t.rows_fixed = true;
        out.push_back(std::move(t));
    }

    push_text_tables(out, snap.texts);

    for (std::size_t i = 0; i < snap.planes.size(); ++i) {
        const PlaneSnapshot& p = snap.planes[i];
        // A plane's sheet is a RenderSnapshot; reuse the 2D overload.
        std::vector<PlotDataTable> sheet = collect_plot_data_tables(p.sheet);
        const std::string group = plane_group_label(p, static_cast<int>(i));
        for (PlotDataTable& t : sheet) {
            t.plane_index = static_cast<int>(i);
            t.group       = group;
            out.push_back(std::move(t));
        }
    }
    return out;
}

const char* format_spec(const ValueFormat& vf, char* buf, std::size_t n) {
    const int prec = std::clamp(vf.precision, 0, 17);
    char conv = 'g';
    switch (vf.notation) {
        case ValueFormat::Notation::Fixed:      conv = 'f'; break;
        case ValueFormat::Notation::Scientific: conv = 'e'; break;
        case ValueFormat::Notation::General:    conv = 'g'; break;
    }
    std::snprintf(buf, n, "%%.%d%c", prec, conv);
    return buf;
}

} // namespace sextant
