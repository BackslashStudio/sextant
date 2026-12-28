#include "layout_test.h"
#include "figure_impl.h"
#include "renderer/plane2d.h"

namespace lt {
void test_free_cells() {
    using namespace sextant;
    const AxesRect rect{0.125, 0.125, 0.625, 0.625};
    auto fig = Figure::create({.width = 480, .height = 360});
    auto a = fig->add_axes(rect);
    auto b = fig->add_axes(rect);
    auto& impl = detail::FigureAccess::impl(*fig);
    check(a->cell_id() != b->cell_id() && impl.grid_shape().rows == 0,
          "free cells: equal rectangles create distinct hosts without defining a grid");
    b->sharex(*a).set_xlim(0, 4);
    auto layout = compute_figure_layout(impl.build_figure_snapshot(), 480, 360);
    const float bare_width = layout.cells[1].frame.w;
    const std::vector<double> xy{0, 1, 2};
    a->line(xy, xy, {.name = "long legend key"}).set_title("Cell title").legend();
    a->set_ytitle("Vertical axis");
    a->set_xlim(0, 5);
    check(b->xlim().hi == 5, "free cells: sharing propagates limits");
    const auto baseline = impl.build_figure_snapshot();
    // Margins and suptitle affect only the subplot grid.
    fig->set_margins({40, 45, 50, 55});
    fig->suptitle("Figure title");
    auto snap = impl.build_figure_snapshot();
    const auto measure = measure_figure(snap);
    for (const auto& [w, h] : {std::pair{480, 360}, std::pair{760, 620}}) {
        fig->resize(w, h);
        const auto fresh = compute_figure_layout(snap, w, h);
        const auto frozen = compute_figure_layout(snap, measure, w, h);
        const auto& cell = frozen.cells[0];
        check(cell.cell.x == w * 0.125f && cell.cell.y == h * 0.25f &&
              cell.cell.w == w * 0.625f && cell.cell.h == h * 0.625f &&
              fresh.cells[0].frame.w == cell.frame.w && fresh.cells[0].frame.h == cell.frame.h,
              "free cells: fresh and frozen fit the requested outer rectangle on resize");
        check(cell.title_y >= cell.cell.y && cell.has_legend() &&
              cell.legend.x >= cell.cell.x - 0.01f &&
              cell.legend.x + cell.legend.w <= cell.cell.x + cell.cell.w + 0.01f &&
              cell.frame.w < frozen.cells[1].frame.w,
              "free cells: measured decorations fit and do not align the shared peer");
    }
    const auto before = compute_figure_layout(baseline, 480, 360);
    const auto after = compute_figure_layout(snap, 480, 360);
    check(before.cells[0].frame.x == after.cells[0].frame.x && before.cells[0].frame.y == after.cells[0].frame.y &&
          after.cells[1].frame.w == bare_width && after.cells[1].xlabels,
          "free cells: figure furniture and sharing don't move the peer or hide its ticks");
    check(fig->render_svg().svg.find("long legend key") != std::string::npos && !fig->render_png().empty(),
          "free cells: a free-only figure exports SVG and PNG");

    auto twin = a->twinx();
    const auto old = impl.host_frame();
    const AxesRect tiny{0.2, 0.3, 1e-12, 1e-12};
    impl.edit_box.update(b->cell_id(), [](AxesEdit& e) { e.title = "pending peer edit"; });
    twin->set_position(tiny);
    FigureEdits inverse;
    const auto moved = impl.host_frame(&inverse);
    check(moved->axes[1].snap2d()->title == "pending peer edit" && inverse.per_axes.size() == 1 &&
          inverse.per_axes.front().first == b->cell_id() && inverse.per_axes.front().second.title == "",
          "free cells: moving a host does not consume another cell's undo");
    const auto tiny_layout = compute_figure_layout(*moved, measure_figure(*old), 480, 360);
    check(a->position() == tiny && moved->axes[0].slot.rect == tiny &&
          tiny_layout.cells[0].frame.w == kMinFrameSize && tiny_layout.cells[0].frame.h == kMinFrameSize,
          "free cells: a move publishes to the host and keeps the small-cell fallback");
    a->cla();
    fig->remove_axes(twin);
    check(twin->position() == tiny && a->position() == tiny, "free cells: cla and detach preserve placement");

    auto grid = fig->add_subplot(2, 2, {1, 2});
    grid->sharex(*b);
    snap = impl.build_figure_snapshot();
    check(snap.grid_rows == 2 && snap.grid_cols == 2 && snap.axes[0].slot.index == -1 &&
          snap.axes.back().slot.index == 1 && fig->axes() == grid,
          "free cells: later grids work and Figure::axes still looks up grid axes");
    const auto rejects = [](const auto& f) {
        try { f(); } catch (const std::invalid_argument&) { return true; }
        return false;
    };
    const double inf = std::numeric_limits<double>::infinity();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    check(rejects([&] { grid->position(); }) && rejects([&] { grid->set_position(rect); }) &&
          rejects([&] { fig->add_axes({nan, 0, 1, 1}); }) &&
          rejects([&] { fig->add_axes3d({0, 0, 0, 1}); }) &&
          rejects([&] { fig->add_axes_polar({0, 0, 1, -1}); }) &&
          rejects([&] { a->set_position({0, inf, 1, 1}); }) && a->position() == tiny,
          "free cells: grid and invalid positions reject without mutation");

    // One partly off-figure cell of each projection. Check the unclipped
    // geometry, the two SVG representations, and the actual PNG pixels.
    const AxesRect clipped{-0.25, -0.25, 1, 1};
    for (int projection = 0; projection < 3; ++projection) {
        fig = Figure::create({.width = 320, .height = 240, .background = {0, 0, 0, 0}});
        if (projection == 0) {
            auto ax = fig->add_axes(clipped);
            ax->line(xy, xy).set_title("Clipped Cartesian");
        } else if (projection == 1) {
            auto ax = fig->add_axes_polar(clipped);
            ax->plot(xy, xy).set_title("Clipped polar");
        } else {
            auto ax = fig->add_axes3d(clipped);
            ax->set_projection(Projection::Perspective);
            ax->line3d(xy, xy, xy, {.color = Color{1, 0, 0, 0.5f}}).set_title("Clipped 3D");
        }
        snap = detail::FigureAccess::impl(*fig).build_figure_snapshot();
        const auto fitted = compute_figure_layout(snap, 320, 240);
        const auto& cell = fitted.cells[0];
        const auto svg = fig->render_svg().svg;
        const auto vector = fig->render_svg(SvgExportOptions{}.vectorize()).svg;
        const auto png = fig->render_rgba();
        const auto alpha = [&](int x, int y) { return png.pixels[(y * 320 + x) * 4 + 3]; };
        bool nonempty = false;
        for (std::size_t k = 3; k < png.pixels.size(); k += 4) nonempty |= png.pixels[k] != 0;
        check(cell.cell.x == -80 && cell.cell.y == 60 && cell.cell.w == 320 && cell.cell.h == 240 &&
              svg.find("url(#figureArea)") != std::string::npos && vector.find("Clipped ") != std::string::npos &&
              png.width == 320 && png.height == 240 && nonempty && alpha(315, 10) == 0,
              "free cells: clipped export keeps the uncropped fit for its projection");
        if (projection == 2) {
            check(svg.find("<image x=\"0\"") != std::string::npos && vector.find("<image ") == std::string::npos,
                  "free cells: SVG 3D raster is cropped, vectors use the figure clip");
            const auto& proj = cell.box3d->proj;
            const int nominal = plane_raster_cap(proj.frame());
            const auto plane = plane_raster(proj, PlaneOrientation::XY, 0);
            const auto sampled = plane_raster(proj.transform(), PlaneOrientation::XY, 0, nominal / 2, nominal);
            check(sampled.w < plane.w && sampled.h < plane.h &&
                  sampled.sample_ratio == static_cast<float>(nominal / 2) / nominal &&
                  sampled.box_per_px == plane.box_per_px && sampled.tr.pw == plane.tr.pw &&
                  sampled.tr.ph == plane.tr.ph,
                  "free cells: less plane storage keeps the same logical units for strokes and markers");
        }
    }

    // A title and a single legend entry that can't wrap still belong to their cell.
    fig = Figure::create({.width = 400, .height = 300, .background = {0, 0, 0, 0}});
    auto tight = fig->add_axes({0.25, 0.25, 0.5, 0.5});
    const std::string wide(150, 'W');
    tight->set_axis_visible(false).set_title(wide).line(xy, xy, {.name = wide}).legend();
    for (int w : {400, 500}) {
        fig->resize(w, 300);
        const auto decoration_rgba = fig->render_rgba();
        bool leaks = false, visible = false;
        for (int y = 0; y < 300; ++y) {
            for (int x = 0; x < w; ++x) {
                if (!decoration_rgba.pixels[(y * w + x) * 4 + 3]) continue;
                if (x < w / 4 - 1 || x > 3 * w / 4 + 1) leaks = true;
                else visible = true;
            }
        }
        const auto decoration_svg = fig->render_svg().svg;
        check(!leaks && visible && decoration_svg.find("url(#cellDecoration0)") != std::string::npos,
              "free cells: oversized titles and legends are clipped to both cell edges after resize");
    }

    // A large representable span is not shrunk to the viewport before mapping data.
    fig = Figure::create({.width = 320, .height = 240, .background = {0, 0, 0, 0}});
    auto far = fig->add_axes({0, 0, 10000, 1});
    const std::vector<double> x{0.0002}, y{0.5};
    far->set_axis_visible(false).set_xlim(0, 1).set_ylim(0, 1).scatter(x, y);
    const auto far_frame = fig->render_rgba();
    check(std::ranges::none_of(far_frame.pixels, [](std::uint8_t v) { return v != 0; }),
          "free cells: a marker far beyond the figure stays clipped in a wide cell");

    fig = Figure::create({.width = 320, .height = 240, .background = {0, 0, 0, 0}});
    auto strip = fig->add_axes({-10000, 0, 10000.0125, 1});
    const std::vector<double> near_right{3200002.0 / 3200004.0};
    strip->set_axis_visible(false).set_xlim(0, 1).set_ylim(0, 1).scatter(near_right, y);
    strip->heatmap(y, {0, 1}, {0, 1}, 1, 1);
    const auto strip_svg = fig->render_svg().svg;
    check(strip_svg.find("<image x=\"-3200000\" y=\"0\" width=\"3200004\" height=\"240\"") != std::string::npos,
          "free cells: SVG image edges preserve the four visible pixels of a distant heatmap");
    check(strip_svg.find("id=\"plotArea0\"><rect x=\"0\" y=\"0\" width=\"4\" height=\"240\"") != std::string::npos,
          "free cells: SVG emits the narrow visible strip without rounding its extent away");

    fig = Figure::create({.width = 320, .height = 240});
    auto wide_grid = fig->add_axes({0, 0, 1e7, 1});
    wide_grid->set_ylim(0, 1).grid(true, {.linestyle = LineStyle::Dotted, .linewidth = 1e9f});
    check(!fig->render_png().empty(), "free cells: a huge dotted width stays bounded by the effective stroke");

    fig = Figure::create({.width = 640, .height = 481, .background = {0, 0, 0, 0}, .supersample = 1});
    auto sheet = fig->add_axes3d({-959.5 / 640.0, 0, 4, 1});
    sheet->set_axis_visible(false).set_view(0, 90).set_xlim(0, 1).set_ylim(0, 1).set_zlim(0, 1);
    const std::vector<double> across{0, 1}, midline{0.5, 0.5};
    sheet->plane(PlaneOrientation::XY, 0.5)->line(across, midline, {.color = Color{1, 0, 0, 1}, .linewidth = 1.5f});
    for (int width : {2560, 8192}) {
        // At this view the midline projects to x = 320.5, a pixel centre. On the
        // capped 4096 sheet it straddles two texels with 0.375 coverage each.
        sheet->set_position({(320.5 - width / 2) / 640.0, 0, width / 640.0, 1});
        const auto sheet_rgba = fig->render_rgba();
        const auto i = (240 * 640 + 320) * 4;
        const int alpha = sheet_rgba.pixels[i + 3];
        check(sheet_rgba.pixels[i] >= alpha - 2 && sheet_rgba.pixels[i + 1] < 10 && sheet_rgba.pixels[i + 2] < 10 &&
              (width == 8192 ? alpha > 80 && alpha < 110 : alpha > 240),
              width == 8192 ? "free cells: capped plane retains fractional coverage of a thin stroke"
                            : "free cells: uncapped plane retains a thin stroke");
    }

    // An irregular mesh is sampled into the SVG's source image. Clipping
    // the destination must not undersample away the narrow stripe at x=.5.
    const auto stripe = [](int size, double span) {
        auto f = Figure::create({.width = size, .height = size});
        const double origin = (1 - span) / 2;
        auto ax = f->add_axes3d({origin, origin, span, span});
        ax->set_axis_visible(false).set_view(0, 90).set_xlim(0, 1).set_ylim(0, 1).set_zlim(0, 1);
        ax->plane(PlaneOrientation::XY, 0.5)->heatmap_rec(
            std::vector<double>{0, 1, 0}, std::vector<double>{0, 0.499, 0.501, 1}, std::vector<double>{0, 1});
        return svg_image(f->render_svg(SvgExportOptions{}.raster_res(96).vectorize()).svg);
    };
    const auto cropped = stripe(320, 6);
    const auto full = stripe(1920, 1);
    check(!full.pixels.empty() && cropped.pixels == full.pixels &&
          !std::equal(full.pixels.begin(), full.pixels.begin() + 4, full.pixels.begin() + 4 * (full.width / 2)),
          "free cells: vector SVG retains narrow plane cells at the uncropped resolution");

    auto volumes = Figure::create();
    volumes->add_axes3d(rect);
    auto density = volumes->add_axes3d(rect);
    const std::vector<double> u{0, 1};
    density->volume(u, u, u, std::vector<double>(8, 1));
    std::string diagnostic;
    try { volumes->render_svg(SvgExportOptions{}.vectorize()); }
    catch (const std::invalid_argument& e) { diagnostic = e.what(); }
    check(diagnostic.find("free cell " + std::to_string(density->cell_id())) != std::string::npos,
          "free cells: SVG volume errors name the offending cell by ID");

    // A huge yet finite rectangle can cross the viewport, or be wholly off it.
    const double max = std::numeric_limits<double>::max();
    fig = Figure::create({.width = 240, .height = 180});
    fig->add_axes({max, max, max, max})->line(xy, xy).grid(true, {.linestyle = LineStyle::Dotted});
    fig->add_axes({-max / 2, -max / 2, max, max})->line(xy, xy).grid(true, {.linestyle = LineStyle::Dotted});
    fig->add_axes_polar({-max / 2, -max / 2, max, max})->plot(xy, xy).grid(true, {.linestyle = LineStyle::Dotted});
    fig->add_axes3d({-max / 2, -max / 2, max, max})->line3d(xy, xy, xy);
    const auto extreme = fig->render_svg().svg;
    check(!fig->render_png().empty() && extreme.find("=\"nan") == std::string::npos &&
          extreme.find("=\"inf") == std::string::npos,
          "free cells: extreme finite coordinates export without unbounded raster sizes");
}
} // namespace lt
