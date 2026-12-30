#pragma once
// Field-by-field description of the public option structs, for
// code that handles their fields by name: a project file, graph templates,
// keyword arguments, tests.
//
//     describe(v, opts);   // calls v("color", opts.color), v("linewidth", ...)
//
// One describe() per struct, taking the struct or its const, so one visitor
// can read and another write. Pass a second instance to visit corresponding
// fields together. Fields come in declaration order under their
// member names. A nested struct (`errorbar`, `margins`, `Camera3D::target`)
// is handed over as a field; a visitor that wants its fields recurses when
// `described<F>` holds, or uses for_each_leaf(), which does that for it.
//
// Leaf types: bool, int, float, double, std::size_t, std::string, Color,
// std::optional<Color>, std::optional<double>, std::optional<float>,
// std::optional<int>, std::optional<bool>, std::optional<Range>, std::vector<double>, std::vector<bool>,
// std::vector<std::string>, std::vector<Color>, std::vector<VolumeOpacity>,
// std::optional<std::vector<LegendEntry>> (live references, not persisted),
// std::vector<SvgExportOptions::Rule> (resolve axes against the host's figure), Colormap
// (named by its name() and from_name(), since registered maps make it
// open-ended), and the enums below, whose names enum_name() and
// enum_from_name() give.
//
// Every field of a struct must be listed: a field added to a public header
// is an edit here. layout_test checks each list against the struct's layout,
// which catches a missing field unless it fits in existing padding (a bool
// beside a bool).
#include "sextant/axes3d.h"
#include "sextant/derived.h"
#include "sextant/figure.h"
#include "sextant/style.h"

#include <concepts>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>

namespace sextant {

#define SEXTANT_DESCRIBE(T, ...)                                              \
    template <class V, class O, class... Other>                               \
        requires std::same_as<std::remove_const_t<O>, T>                      \
              && (std::same_as<std::remove_const_t<Other>, T> && ...)         \
    void describe(V& v, O& o, Other&... other) { __VA_ARGS__ }
#define F(f) v(#f, o.f, other.f...);

    SEXTANT_DESCRIBE(Vec3, F(x) F(y) F(z))
    SEXTANT_DESCRIBE(BoxAspect, F(x) F(y) F(z))

    // style.h
    SEXTANT_DESCRIBE(ColorNorm, F(kind) F(center) F(bounds))
    SEXTANT_DESCRIBE(ErrorBarOptions,
                     F(color) F(linewidth) F(capsize) F(capstyle) F(boxwidth) F(box_alpha)
                     F(whisker_from_box) F(box_line) F(box_line_color))
    SEXTANT_DESCRIBE(LineOptions,
                     F(color) F(linewidth) F(linestyle) F(name) F(show_legend) F(visible) F(zorder) F(alpha) F(loop) F(marker)
                     F(markersize) F(drawstyle)
                     F(errorbar) F(hint_labels))
    SEXTANT_DESCRIBE(ScatterOptions,
                     F(color) F(size) F(sizes) F(marker) F(name) F(show_legend) F(visible) F(zorder) F(alpha) F(filled)
                     F(edgecolor) F(edge_linewidth) F(errorbar) F(hint_labels))
    SEXTANT_DESCRIBE(ScatterZOptions,
                     F(cmap) F(size) F(sizes) F(marker) F(alpha) F(filled) F(edgecolor)
                     F(edge_linewidth)
                     F(vmin) F(vmax) F(norm) F(colorbar) F(name)
                     F(show_legend) F(visible) F(zorder) F(errorbar) F(hint_labels))
    SEXTANT_DESCRIBE(BarOptions,
                     F(color) F(orientation) F(bottom) F(width) F(alpha) F(name) F(show_legend) F(visible) F(zorder) F(edgecolor) F(linewidth)
                     F(errorbar) F(hint_labels) F(widths) F(colors))
    SEXTANT_DESCRIBE(HistOptions, F(density) F(cumulative) F(range) F(edges) F(weights))
    SEXTANT_DESCRIBE(EcdfOptions, F(weights) F(complementary))
    SEXTANT_DESCRIBE(AxLineOptions,
                     F(orientation) F(color) F(linewidth) F(linestyle) F(alpha) F(from) F(to) F(name)
                     F(show_legend) F(visible) F(zorder))
    SEXTANT_DESCRIBE(AxSpanOptions,
                     F(orientation) F(color) F(alpha) F(edgecolor) F(linewidth) F(from) F(to) F(name)
                     F(show_legend) F(visible) F(zorder))
    SEXTANT_DESCRIBE(FillOptions,
                     F(orientation) F(color) F(alpha) F(edgecolor) F(linewidth) F(linestyle)
                     F(drawstyle) F(exclude) F(interpolate) F(name) F(show_legend) F(visible) F(zorder))
    SEXTANT_DESCRIBE(StackOptions,
                     F(orientation) F(baseline) F(colors) F(names) F(alpha) F(edgecolor) F(linewidth)
                     F(linestyle) F(drawstyle) F(name) F(show_legend) F(visible) F(zorder))
    SEXTANT_DESCRIBE(BarStackOptions,
                     F(orientation) F(bottom) F(colors) F(names) F(width) F(alpha) F(edgecolor)
                     F(linewidth) F(name) F(show_legend) F(visible) F(zorder) F(hint_labels))
    SEXTANT_DESCRIBE(PolyOptions,
                     F(color) F(alpha) F(edgecolor) F(linewidth) F(linestyle) F(space) F(name)
                     F(show_legend) F(visible) F(zorder))
    SEXTANT_DESCRIBE(CircleOptions,
                     F(color) F(alpha) F(edgecolor) F(linewidth) F(linestyle) F(name)
                     F(show_legend) F(visible) F(zorder))
    SEXTANT_DESCRIBE(WedgeOptions,
                     F(color) F(alpha) F(edgecolor) F(linewidth) F(linestyle) F(inner) F(name)
                     F(show_legend) F(visible) F(zorder))
    SEXTANT_DESCRIBE(PieOptions,
                     F(labels) F(explode) F(colors) F(autopct) F(pctdistance) F(labeldistance) F(startangle)
                     F(counterclock) F(radius) F(cx) F(cy) F(normalize) F(inner) F(edgecolor) F(linewidth)
                     F(alpha) F(fontsize) F(textcolor) F(name) F(show_legend) F(visible) F(zorder))
    SEXTANT_DESCRIBE(QuiverOptions,
                     F(color) F(alpha) F(cmap) F(vmin) F(vmax) F(norm) F(colorbar) F(amp) F(pivot) F(width) F(head_width) F(head_length) F(name)
                     F(show_legend) F(visible) F(zorder) F(hint_labels))
    SEXTANT_DESCRIBE(FigureImageOptions,
                     F(origin) F(layer) F(cmap) F(vmin) F(vmax) F(norm) F(alpha) F(visible) F(zorder))
    SEXTANT_DESCRIBE(HeatmapOptions,
                     F(cmap) F(vmin) F(vmax) F(norm) F(colorbar) F(name) F(visible) F(zorder) F(origin) F(contours)
                     F(contour_color) F(contour_linewidth) F(contour_labels) F(contour_fontsize)
                     F(hint_labels))
    SEXTANT_DESCRIBE(ImageOptions,
                     F(xrange) F(yrange) F(origin) F(visible) F(zorder) F(hint_labels))
    SEXTANT_DESCRIBE(HeatmapRecOptions,
                     F(cmap) F(vmin) F(vmax) F(norm) F(colorbar) F(name) F(visible) F(zorder) F(contours)
                     F(contour_color) F(contour_linewidth) F(contour_labels) F(contour_fontsize) F(hint_labels))
    SEXTANT_DESCRIBE(HeatmapTriOptions,
                     F(cmap) F(vmin) F(vmax) F(norm) F(colorbar) F(name) F(visible) F(zorder) F(hint_labels))
    SEXTANT_DESCRIBE(Hist2dOptions,
                     F(xbins) F(ybins) F(xrange) F(yrange) F(x_edges) F(y_edges) F(density) F(cmin) F(cmax)
                     F(cmap) F(norm) F(vmin) F(vmax) F(colorbar) F(name) F(visible) F(zorder))
    SEXTANT_DESCRIBE(HistHexOptions,
                     F(xbins) F(ybins) F(xrange) F(yrange) F(cmin)
                     F(cmap) F(norm) F(vmin) F(vmax) F(colorbar) F(name) F(visible) F(zorder))
    SEXTANT_DESCRIBE(BoxWhiskerOptions,
                     F(positions) F(widths) F(orientation) F(whis) F(whis_percentiles) F(capsize) F(outliers)
                     F(outlier_marker) F(outlier_size) F(outlier_color) F(means) F(mean_marker) F(mean_size)
                     F(mean_color) F(colors) F(median_color) F(median_linewidth) F(linewidth) F(box_alpha)
                     F(name) F(visible) F(zorder))
    SEXTANT_DESCRIBE(ViolinOptions,
                     F(positions) F(widths) F(orientation) F(points) F(bandwidth)
                     F(medians) F(median_marker) F(median_size) F(median_color)
                     F(lines) F(linewidth) F(line_color) F(capsize) F(body_alpha) F(edgecolor) F(edge_linewidth)
                     F(colors) F(name) F(visible) F(zorder))
    SEXTANT_DESCRIBE(ContourOptions,
                     F(levels) F(nlevels) F(filled) F(cmap) F(norm) F(vmin) F(vmax) F(line_color) F(linewidth)
                     F(labels) F(fontsize) F(colorbar) F(name) F(visible) F(zorder))
    SEXTANT_DESCRIBE(GridOptions, F(color) F(linestyle) F(linewidth) F(minor) F(minor_color))
    SEXTANT_DESCRIBE(Spine, F(on) F(color))
    SEXTANT_DESCRIBE(Spines, F(bottom) F(left) F(top) F(right))
    SEXTANT_DESCRIBE(SecondaryAxisStyle,
                     F(spine) F(spine_linewidth) F(show_ticks) F(show_tick_labels) F(minor_ticks)
                     F(tick_color) F(tick_length) F(tick_linewidth) F(minor_tick_length)
                     F(label_color) F(label_fontsize) F(tick_rotation) F(title_color) F(title_fontsize) F(font_path))
    SEXTANT_DESCRIBE(AxesStyle,
                     F(background) F(spine_color) F(spine_linewidth) F(spines)
                     F(xaxis_y) F(xaxis_z) F(yaxis_x) F(yaxis_z) F(zaxis_x)
                     F(zaxis_y) F(origin_x) F(origin_y) F(origin_z) F(frame_margin)
                     F(show_xticks) F(show_yticks) F(show_zticks) F(show_xtick_labels)
                     F(show_ytick_labels)
                     F(tick_color) F(tick_length) F(tick_linewidth) F(minor_xticks)
                     F(minor_yticks) F(minor_zticks) F(minor_tick_length) F(label_color) F(label_fontsize)
                     F(xtick_color) F(ytick_color) F(ztick_color) F(xtick_length) F(ytick_length)
                     F(ztick_length) F(xtick_linewidth) F(ytick_linewidth) F(ztick_linewidth)
                     F(minor_xtick_length) F(minor_ytick_length) F(minor_ztick_length) F(xlabel_color) F(ylabel_color)
                     F(zlabel_color) F(xlabel_fontsize) F(ylabel_fontsize) F(zlabel_fontsize)
                     F(xtick_rotation) F(ytick_rotation)
                     F(title_color) F(title_fontsize) F(xtitle_color) F(xtitle_fontsize)
                     F(ytitle_color) F(ytitle_fontsize) F(ztitle_color) F(ztitle_fontsize)
                     F(font_path))
    SEXTANT_DESCRIBE(LegendOptions,
                     F(anchor) F(margin) F(offset_x) F(offset_y) F(fontsize) F(frameon)
                     F(text_color) F(frame_color) F(border_color) F(border_linewidth)
                     F(font_path) F(ncols) F(title) F(title_fontsize) F(title_color) F(anchor_x) F(anchor_y) F(entries))
    SEXTANT_DESCRIBE(ColorbarOptions,
                     F(anchor) F(width) F(margin) F(offset_x) F(offset_y) F(fontsize)
                     F(text_color) F(border_color) F(border_linewidth) F(font_path))
    SEXTANT_DESCRIBE(SharedTitleOptions,
                     F(fontsize) F(color) F(font_path) F(align) F(offset_x) F(offset_y))
    SEXTANT_DESCRIBE(SuptitleOptions,
                     F(fontsize) F(color) F(font_path) F(align) F(offset_x) F(offset_y))
    SEXTANT_DESCRIBE(FigureMargins, F(left) F(right) F(top) F(bottom))
    SEXTANT_DESCRIBE(TextOptions,
                     F(fontsize) F(color) F(alpha) F(font_path) F(ha) F(va) F(rotation) F(dx) F(dy)
                     F(linespacing) F(background) F(edgecolor) F(edge_linewidth) F(pad)
                     F(clip_to_frame) F(parse_math) F(visible) F(zorder))
    SEXTANT_DESCRIBE(ArrowOptions,
                     F(head) F(tail) F(head_length) F(head_width) F(linewidth) F(color) F(linestyle)
                     F(gap_text) F(gap_point) F(arc))

    // figure.h
    SEXTANT_DESCRIBE(FigureOptions,
                     F(width) F(height) F(title) F(resizable) F(dpi) F(subplot_col_gap)
                     F(subplot_row_gap) F(margins) F(background) F(pick_radius) F(mathtext) F(math_fontset) F(math_font_path)
                     F(panel_width) F(supersample) F(vsync) F(theme) F(navigate))
    SEXTANT_DESCRIBE(SvgExportOptions, F(max_splits) F(max_tests) F(plane_image) F(rules))
    SEXTANT_DESCRIBE(PngExportOptions, F(peel_layers) F(dpi))

    // axes3d.h
    SEXTANT_DESCRIBE(Camera3D,
                     F(azimuth) F(elevation) F(target) F(zoom) F(projection) F(fov))
    SEXTANT_DESCRIBE(Plane2DOptions, F(alpha) F(visible) F(zorder))
    SEXTANT_DESCRIBE(Bar3DOptions,
                     F(color) F(alpha) F(width) F(depth) F(bottom) F(shading) F(edges)
                     F(edgecolor) F(edge_linewidth) F(name) F(show_legend) F(visible)
                     F(hint_labels) F(zorder))
    SEXTANT_DESCRIBE(SurfaceOptions,
                     F(color) F(colormap) F(cmap) F(vmin) F(vmax) F(norm) F(colorbar) F(name)
                     F(show_legend) F(visible) F(alpha) F(shading) F(edges) F(edgecolor)
                     F(edge_linewidth) F(hint_labels) F(zorder))
    SEXTANT_DESCRIBE(IsosurfaceOptions,
                     F(color) F(colormap) F(cmap) F(vmin) F(vmax) F(norm) F(colorbar) F(name)
                     F(show_legend) F(visible) F(alpha) F(shading) F(zorder))
    SEXTANT_DESCRIBE(VolumeOptions,
                     F(cmap) F(vmin) F(vmax) F(norm) F(opacity) F(opacity_depth) F(alpha) F(colorbar) F(name)
                     F(visible) F(zorder))
    SEXTANT_DESCRIBE(SurfaceTriOptions,
                     F(color) F(cmap) F(vmin) F(vmax) F(norm) F(colorbar) F(name) F(show_legend) F(visible) F(alpha)
                     F(shading) F(edges) F(edgecolor) F(edge_linewidth)
                     F(hint_labels) F(zorder))
    SEXTANT_DESCRIBE(ErrorBar3DOptions,
                     F(color) F(linewidth) F(capsize) F(capstyle) F(boxwidth) F(box_alpha))
    SEXTANT_DESCRIBE(Scatter3DOptions,
                     F(color) F(size) F(sizes) F(marker) F(alpha) F(filled) F(edgecolor)
                     F(edge_linewidth)
                     F(depthshade) F(cmap) F(vmin) F(vmax) F(norm)
                     F(colorbar) F(name) F(show_legend) F(visible) F(errorbar) F(hint_labels) F(zorder))
    SEXTANT_DESCRIBE(Line3DOptions,
                     F(color) F(linewidth) F(alpha) F(loop) F(depthshade) F(cmap) F(vmin) F(vmax) F(norm)
                     F(colorbar) F(name) F(show_legend) F(visible) F(errorbar) F(hint_labels) F(zorder))
    SEXTANT_DESCRIBE(Quiver3DOptions,
                     F(color) F(alpha) F(cmap) F(vmin) F(vmax) F(norm) F(colorbar) F(amp) F(pivot) F(width)
                     F(head_width) F(head_length) F(depthshade) F(name) F(show_legend) F(visible)
                     F(hint_labels) F(zorder))
    SEXTANT_DESCRIBE(Box3DStyle, F(pane_xy) F(pane_yz) F(pane_zx) F(pane_color) F(pane_edge_color) F(margin))

#undef F
#undef SEXTANT_DESCRIBE

    namespace describe_detail {
        struct NoVisit {
            template <class X>
            void operator()(std::string_view, X&) const {}
        };
    } // namespace describe_detail

    // A struct with a describe() (const or not).
    template <class T>
    concept described = requires(T& t, describe_detail::NoVisit& v) { describe(v, t); };

    namespace describe_detail {
        template <class Fn>
        struct LeafWalk {
            Fn& fn;
            std::string prefix;

            template <class X>
            void operator()(std::string_view name, X& x) {
                std::string path = prefix;
                path += name;
                if constexpr (described<X>) {
                    LeafWalk inner{fn, path + "."};
                    describe(inner, x);
                } else {
                    fn(std::string_view(path), x);
                }
            }
        };
    } // namespace describe_detail

    // Calls fn(path, field) for every leaf of `o`, nested structs flattened to
    // dotted paths ("errorbar.capsize"), in declaration order.
    template <described O, class Fn>
    void for_each_leaf(O& o, Fn&& fn) {
        describe_detail::LeafWalk<std::remove_reference_t<Fn>> walk{fn, {}};
        describe(walk, o);
    }

    // ---------------------------------------------------------------------------
    // Enum names: one spelling per value, the Python binding's canonical one.
    // ---------------------------------------------------------------------------

    template <class E>
    struct EnumName {
        std::string_view name;
        E value;
    };

    template <class E>
    struct EnumTable; // specialised per enum: `list`

#define SEXTANT_ENUM_NAMES(E, ...)                                            \
    template <>                                                               \
    struct EnumTable<E> {                                                     \
        static constexpr EnumName<E> list[] = {__VA_ARGS__};                  \
    };

    SEXTANT_ENUM_NAMES(LineStyle,
                       {"solid", LineStyle::Solid}, {"dashed", LineStyle::Dashed},
                       {"dotted", LineStyle::Dotted}, {"dashdot", LineStyle::DashDot},
                       {"none", LineStyle::None})
    SEXTANT_ENUM_NAMES(DrawStyle,
                       {"default", DrawStyle::Default}, {"steps_pre", DrawStyle::StepsPre},
                       {"steps_mid", DrawStyle::StepsMid}, {"steps_post", DrawStyle::StepsPost})
    SEXTANT_ENUM_NAMES(Orientation,
                       {"vertical", Orientation::Vertical}, {"horizontal", Orientation::Horizontal})
    SEXTANT_ENUM_NAMES(StackBaseline,
                       {"zero", StackBaseline::Zero}, {"sym", StackBaseline::Sym},
                       {"wiggle", StackBaseline::Wiggle}, {"weighted_wiggle", StackBaseline::WeightedWiggle})
    SEXTANT_ENUM_NAMES(QuiverPivot,
                       {"tail", QuiverPivot::Tail}, {"middle", QuiverPivot::Middle},
                       {"tip", QuiverPivot::Tip})
    SEXTANT_ENUM_NAMES(MarkerStyle,
                       {"none", MarkerStyle::None}, {"circle", MarkerStyle::Circle},
                       {"square", MarkerStyle::Square}, {"triangle", MarkerStyle::Triangle},
                       {"cross", MarkerStyle::Cross}, {"plus", MarkerStyle::Plus},
                       {"diamond", MarkerStyle::Diamond}, {"triangle_down", MarkerStyle::TriangleDown},
                       {"triangle_left", MarkerStyle::TriangleLeft},
                       {"triangle_right", MarkerStyle::TriangleRight}, {"star", MarkerStyle::Star},
                       {"pentagon", MarkerStyle::Pentagon}, {"hexagon", MarkerStyle::Hexagon},
                       {"thin_cross", MarkerStyle::ThinCross}, {"thin_plus", MarkerStyle::ThinPlus},
                       {"vline", MarkerStyle::VLine}, {"hline", MarkerStyle::HLine})
    SEXTANT_ENUM_NAMES(CapStyle, {"flat", CapStyle::Flat}, {"arrow", CapStyle::Arrow})
    SEXTANT_ENUM_NAMES(ColorNorm::Kind,
                       {"linear", ColorNorm::Kind::Linear}, {"log", ColorNorm::Kind::Log},
                       {"two_slope", ColorNorm::Kind::TwoSlope}, {"boundaries", ColorNorm::Kind::Boundaries})
    SEXTANT_ENUM_NAMES(Scale, {"linear", Scale::Linear}, {"log", Scale::Log}, {"symlog", Scale::Symlog})
    SEXTANT_ENUM_NAMES(AxisPosition,
                       {"auto", AxisPosition::Auto}, {"low", AxisPosition::Low},
                       {"mid", AxisPosition::Mid}, {"high", AxisPosition::High})
    SEXTANT_ENUM_NAMES(LegendAnchor,
                       {"inside_tl", LegendAnchor::InsideTL}, {"inside_tr", LegendAnchor::InsideTR},
                       {"inside_bl", LegendAnchor::InsideBL}, {"inside_br", LegendAnchor::InsideBR},
                       {"outside_tl", LegendAnchor::OutsideTL},
                       {"outside_tr", LegendAnchor::OutsideTR},
                       {"outside_bl", LegendAnchor::OutsideBL},
                       {"outside_br", LegendAnchor::OutsideBR},
                       {"outside_lt", LegendAnchor::OutsideLT},
                       {"outside_lb", LegendAnchor::OutsideLB},
                       {"outside_rt", LegendAnchor::OutsideRT},
                       {"outside_rb", LegendAnchor::OutsideRB},
                       {"inside_tc", LegendAnchor::InsideTC}, {"inside_bc", LegendAnchor::InsideBC},
                       {"inside_cl", LegendAnchor::InsideCL}, {"inside_cr", LegendAnchor::InsideCR},
                       {"inside_c", LegendAnchor::InsideC},
                       {"outside_tc", LegendAnchor::OutsideTC}, {"outside_bc", LegendAnchor::OutsideBC},
                       {"outside_lc", LegendAnchor::OutsideLC}, {"outside_rc", LegendAnchor::OutsideRC})
    SEXTANT_ENUM_NAMES(ColorbarAnchor,
                       {"left", ColorbarAnchor::Left}, {"right", ColorbarAnchor::Right},
                       {"top", ColorbarAnchor::Top}, {"bottom", ColorbarAnchor::Bottom})
    SEXTANT_ENUM_NAMES(FigureImageLayer,
                       {"background", FigureImageLayer::Background}, {"foreground", FigureImageLayer::Foreground})
    SEXTANT_ENUM_NAMES(HAlign,
                       {"left", HAlign::Left}, {"center", HAlign::Center},
                       {"right", HAlign::Right})
    SEXTANT_ENUM_NAMES(VAlign,
                       {"top", VAlign::Top}, {"center", VAlign::Center},
                       {"baseline", VAlign::Baseline}, {"bottom", VAlign::Bottom})
    SEXTANT_ENUM_NAMES(Coords, {"data", Coords::Data}, {"fraction", Coords::Fraction},
                       {"pixels", Coords::Pixels})
    SEXTANT_ENUM_NAMES(ArrowHead,
                       {"none", ArrowHead::None}, {"open", ArrowHead::Open},
                       {"filled", ArrowHead::Filled}, {"bar", ArrowHead::Bar})
    SEXTANT_ENUM_NAMES(PanelTheme,
                       {"dark", PanelTheme::Dark}, {"light", PanelTheme::Light},
                       {"classic", PanelTheme::Classic})
    SEXTANT_ENUM_NAMES(MathFontset,
                       {"text", MathFontset::Text}, {"stix", MathFontset::Stix}, {"cm", MathFontset::Cm},
                       {"custom", MathFontset::Custom})
    SEXTANT_ENUM_NAMES(Projection,
                       {"orthographic", Projection::Orthographic},
                       {"perspective", Projection::Perspective})
    SEXTANT_ENUM_NAMES(SvgExportOptions::PlaneImage,
                       {"warped", SvgExportOptions::PlaneImage::Warped},
                       {"affine", SvgExportOptions::PlaneImage::Affine})
    SEXTANT_ENUM_NAMES(PlaneOrientation,
                       {"xy", PlaneOrientation::XY}, {"yz", PlaneOrientation::YZ},
                       {"zx", PlaneOrientation::ZX})
    SEXTANT_ENUM_NAMES(Aspect3D,
                       {"auto", Aspect3D::Auto}, {"equal", Aspect3D::Equal},
                       {"equalxy", Aspect3D::EqualXY}, {"equalxz", Aspect3D::EqualXZ},
                       {"equalyz", Aspect3D::EqualYZ})

#undef SEXTANT_ENUM_NAMES

    template <class E>
    concept named_enum = requires { EnumTable<E>::list; };

    template <named_enum E>
    constexpr std::span<const EnumName<E>> enum_names() { return EnumTable<E>::list; }

    // Empty for a value outside the table.
    template <named_enum E>
    constexpr std::string_view enum_name(E e) {
        for (const auto& n : enum_names<E>())
            if (n.value == e) return n.name;
        return {};
    }

    // Exact spelling only.
    template <named_enum E>
    constexpr std::optional<E> enum_from_name(std::string_view s) {
        for (const auto& n : enum_names<E>())
            if (n.name == s) return n.value;
        return std::nullopt;
    }

} // namespace sextant
