#include "layout_test.h"
#include "figure_impl.h"
#include "plot_events.h"
#include "style_file.h"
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
    twin->set_position(tiny).set_cell_zorder(-4);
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
    check(moved->axes[0].slot.cell_zorder == -4 && twin->cell_zorder() == -4 && a->cell_zorder() == -4,
          "free cells: twins share stacking through host publication, clear and detach");

    {
        auto scene = Figure::create();
        auto host = scene->axes();
        auto child = host->inset_axes3d(rect);
        auto& fi = detail::FigureAccess::impl(*scene);
        fi.host_frame();
        FigureEdits fields, undo;
        fields.cell_edit(child->cell_id()).rect = tiny;
        fields.cell_edit(host->cell_id()).zorder = 7;
        fi.edit_box.push(fields);
        auto edited = fi.host_frame(&undo);
        check(edited->axes[1].slot.rect == tiny && edited->axes[0].slot.cell_zorder == 7 &&
              fi.host_frame()->axes[1].slot.rect == tiny && undo.cells.size() == 2,
              "cell fields: numeric edits survive the next host frame before replay");
        FigureEdits more, undo_more;
        more.cell_edit(child->cell_id()).rect = AxesRect{-1, 0, 1, 2};
        more.cell_edit(child->cell_id()).zorder = -5;
        fi.edit_box.push(more);
        fi.host_frame(&undo_more);
        compose_inverse(undo, undo_more);
        auto redo = fi.apply_edits(undo);
        auto reverted = fi.host_frame();
        check(reverted->axes[0].slot.cell_zorder == 0 && reverted->axes[1].slot.rect == rect &&
              reverted->axes[1].slot.cell_zorder == 0, "cell fields: undo restores each field's oldest value");
        fi.apply_edits(redo);
        fi.apply_edits_and_publish();
        check(host->cell_zorder() == 7 && child->position() == AxesRect{-1, 0, 1, 2} && child->cell_zorder() == -5,
              "cell fields: redo replays grid and inset fields onto live axes");
        fi.host_frame();
        fields.cell_edit(child->cell_id()).zorder = 2;
        fi.edit_box.push(fields);
        fi.host_frame();
        child->set_position(rect);
        auto current = fi.host_frame();
        fi.apply_edits_and_publish();
        check(current->axes[1].slot.rect == rect && current->axes[1].slot.cell_zorder == 2 &&
              child->position() == rect && child->cell_zorder() == 2,
              "cell fields: later setter overrides just its own journal field");

        fi.host_frame();
        fi.edit_box.push(fields);
        child->set_position(tiny);
        host->set_cell_zorder(5);
        fi.apply_edits(undo);
        auto drained = fi.host_frame();
        fi.apply_edits_and_publish();
        check(drained->axes[0].slot.cell_zorder == 0 && drained->axes[1].slot.rect == rect &&
              host->cell_zorder() == 0 && child->position() == rect,
              "cell fields: stale pending fields cannot displace a newer undo in replay");
    }
    {
        auto src = Figure::create();
        auto gone = src->add_axes(rect);
        auto root = src->add_axes_polar(rect);
        auto retired = root->inset_axes(rect);
        auto second = src->add_axes(rect);
        auto inset = root->inset_axes3d(tiny);
        auto leaf = inset->inset_axes(rect);
        auto base = src->axes();
        base->inset_axes(rect)->set_cell_zorder(13);
        src->remove_axes(gone);
        src->remove_axes(retired);
        root->set_cell_zorder(4);
        second->set_cell_zorder(-8).set_title("second root");
        inset->set_cell_zorder(-1);
        leaf->set_cell_zorder(11);
        base->set_cell_zorder(6);
        const auto state = src->style_yaml(Figure::StyleDetail::State);
        const auto style = src->style_yaml();
        auto dst = Figure::create();
        auto dst_base = dst->axes();
        auto dst_root = dst->add_axes_polar(tiny);
        auto dst_inset = dst_root->inset_axes3d(rect);
        auto dst_grid_inset = dst_base->inset_axes(tiny);
        auto dst_leaf = dst_inset->inset_axes(tiny);
        auto dst_second = dst->add_axes(tiny);
        check(style.find("free_path:") != std::string::npos && style.find("cell_zorder:") == std::string::npos &&
              style.find("rect:") == std::string::npos && dst->apply_style_yaml(style).empty() &&
              dst_root->position() == tiny && dst_base->cell_zorder() == 0,
              "cell YAML: Style includes free axes but leaves placement alone");
        check(second->cell_id() != dst_second->cell_id() && dst->apply_style_yaml(state).empty() &&
              dst_root->position() == rect && dst_root->cell_zorder() == 4 && dst_inset->position() == tiny &&
              dst_inset->cell_zorder() == -1 && dst_leaf->cell_zorder() == 11 && dst_leaf->position() == rect &&
              dst_second->title() == "second root" && dst_second->cell_zorder() == -8 &&
              dst_base->cell_zorder() == 6 && dst_grid_inset->cell_zorder() == 13,
              "cell YAML: surviving sibling order and parent paths match across IDs and interleaved creation");
        auto wrong = Figure::create();
        auto other = wrong->add_axes(tiny);
        auto other_child = other->inset_axes3d(rect);
        auto match = wrong->add_axes(tiny);
        auto& wi = detail::FigureAccess::impl(*wrong);
        check(!wrong->apply_style_yaml(state).empty() && wi.slots.size() == 3 && other->position() == tiny &&
              other_child->position() == rect && match->cell_zorder() == -8,
              "cell YAML: missing grid, wrong parent kind and its descendants skipped; no cells created or removed");
        check(dst->apply_style_yaml("sextant_style: 1\naxes:\n  - cell: 1\n    kind: axes\n    title: old\n").empty() &&
              dst_base->title() == "old" && dst_base->cell_zorder() == 6,
              "cell YAML: old grid documents leave cell order alone");
        check(dst->apply_style_yaml("sextant_style: 1\naxes:\n  - free_path: figure/2\n    kind: axes\n"
                                    "    rect: [0, 0, 0, 1]\n    cell_zorder: 0\n").size() == 1 &&
              dst_second->position() == rect && dst_second->cell_zorder() == 0,
              "cell YAML: invalid rectangle leaves other fields applicable");
        auto& di = detail::FigureAccess::impl(*dst);
        auto target = di.host_frame();
        auto source = detail::FigureAccess::impl(*src).build_figure_snapshot();
        const auto one = snapshot_style_text(source, true, second->cell_id());
        auto imported = snapshot_style_edits(snapshot_style_text(source, true), *target, dst_second->cell_id());
        check(imported.issues.empty() && imported.edits.cells.size() == 1 &&
              imported.edits.find_cell_edit(dst_second->cell_id()) && one.find("figure/2") != std::string::npos &&
              one.find("figure/1") == std::string::npos, "cell YAML: window scope selects one free path by ID");
        di.edit_box.push(std::move(imported.edits));
        FigureEdits back;
        di.host_frame(&back);
        di.apply_edits_and_publish();
        check(dst_second->cell_zorder() == -8 && back.cell_edit(dst_second->cell_id()).zorder == 0,
              "cell YAML: window import journals layout and captures its inverse");
    }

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
    {
        auto scene = Figure::create();
        auto root = scene->axes();
        const AxesRect box{0.0625, 0.25, 0.75, 0.625};
        auto middle = root->inset_axes_polar(box);
        auto view = middle->inset_axes3d(box);
        auto leaf = view->inset_axes(box);
        auto sibling = root->inset_axes(box);
        sibling->set_position({0, 0, 0.1, 0.1});
        root->set_cell_zorder(12).set_xlim(0, 4).set_ylim(0, 4);
        middle->set_cell_zorder(-2);
        leaf->sharex(*root);
        auto& state = detail::FigureAccess::impl(*scene);
        const auto frozen = measure_figure(state.build_figure_snapshot());
        const auto place = [&](int w, int h) {
            const auto fs = state.build_figure_snapshot();
            const auto fit = compute_figure_layout(fs, frozen, w, h);
            for (int i = 1; i <= 3; ++i) {
                const auto& p = fit.cells[i - 1].frame;
                const auto& c = fit.cells[i].cell;
                check(std::abs(c.x - (p.x + p.w * 0.0625f)) < 0.001f &&
                      std::abs(c.y - (p.y + p.h * 0.125f)) < 0.001f &&
                      c.w == p.w * 0.75f && c.h == p.h * 0.625f,
                      "insets: each mixed projection uses its parent's actual data frame");
            }
            const auto hits = axes_layouts(fit);
            const auto& f = fit.cells[3].frame;
            check(find_cell_at(hits, f.x + f.w / 2, f.y + f.h / 2) == &hits[3],
                  "insets: descendants receive input above a raised parent");
            return fit.cells[3].cell;
        };
        const auto initial = place(1200, 900);
        root->set_xlim(1, 5);
        const auto pan = place(1200, 900);
        const auto resized = place(1600, 1100);
        root->set_aspect(1);
        const auto square = place(1600, 1100);
        check(initial.x == pan.x && initial.y == pan.y && initial.w == pan.w && initial.h == pan.h &&
              resized.w != pan.w && square.x != resized.x,
              "insets: nested placement follows resize and aspect, not pan");
        middle->cla();
        view->cla();
        auto extra = leaf->twinx()->inset_axes(box);
        scene->remove_axes(middle);
        leaf->set_xlim(20, 30);
        check(state.slots.size() == 2 && root->xlim().lo == 1 && sibling->inset_axes(box) &&
              rejects([&] { scene->remove_axes(extra); }) && rejects([&] { view->inset_axes(box); }) &&
              rejects([&] { middle->inset_axes(box); }) && rejects([&] { leaf->inset_axes(box); }),
              "insets: middle removal detaches only its subtree and unlinks shares after cla");
        auto deep = sibling;
        for (int i = 0; i < 64; ++i) deep = deep->inset_axes({0, 0, 1, 1});
        const auto nested = compute_figure_layout(state.build_figure_snapshot(), 800, 600);
        check(nested.cells.back().slot.cell_id == deep->cell_id() &&
              nested.cells.back().cell.w == nested.cells[nested.cells.size() - 2].frame.w,
              "insets: deep placement uses the immediate parent even at the small-cell fallback");
        scene->remove_axes(sibling);
        check(state.slots.size() == 1 && rejects([&] { deep->inset_axes(box); }),
              "insets: deep removal leaves the root attached");
        scene.reset();
        check(rejects([&] { root->inset_axes(box); }) && rejects([&] { extra->inset_axes(box); }) &&
              leaf->position() == box, "insets: retained handles cannot reach a destroyed figure");
    }
    const double inf = std::numeric_limits<double>::infinity();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    check(rejects([&] { grid->position(); }) && rejects([&] { grid->set_position(rect); }) &&
          rejects([&] { fig->add_axes({nan, 0, 1, 1}); }) &&
          rejects([&] { fig->add_axes3d({0, 0, 0, 1}); }) &&
          rejects([&] { fig->add_axes_polar({0, 0, 1, -1}); }) &&
          rejects([&] { a->set_position({0, inf, 1, 1}); }) && a->position() == tiny,
          "free cells: grid and invalid positions reject without mutation");

    {
        auto scene = Figure::create({.width = 640, .height = 480});
        auto root = scene->axes();
        auto zoom = root->inset_axes({.55, .55, .45, .45});
        auto& state = detail::FigureAccess::impl(*scene);
        root->line(xy, xy).legend();
        const auto limits = root->xlim();
        zoom->set_xlim(1, 3).set_ylim(1, 3);
        root->indicate_inset({2, 2, 2, 2}, *zoom, {.linestyle = LineStyle::Dashed});
        const auto fixed = root->last_object();
        root->indicate_inset_zoom(*zoom, {.color = {1, 0, 0, 1}, .linewidth = 4, .alpha = 1});
        const auto live = root->last_object();
        check(fixed && live != fixed && root->xlim().lo == limits.lo && root->xlim().hi == limits.hi &&
              zoom->xlim().hi == 3 && root->inset_indicator_count() == 2 &&
              rejects([&] { root->indicate_inset_zoom(*a); }) &&
              rejects([&] { zoom->indicate_inset_zoom(*root); }) &&
              rejects([&] { root->indicate_inset({0, 0, 0, 1}, *zoom); }) && root->last_object() == live,
              "indicators: one parent id each, no autoscale, validate before mutation");
        root->set_xlim(0, 10).set_ylim(0, 10);
        const auto frozen = measure_figure(state.build_figure_snapshot());
        const auto verify = [&](int w, int h, double x) {
            const auto fit = compute_figure_layout(state.build_figure_snapshot(), frozen, w, h);
            const auto& c = fit.cells[0];
            const auto& f = fit.cells[1].frame;
            const auto& paths = c.indicator_paths;
            check(paths.size() == 6 && paths[0].x[0] == c.tr.to_px(2) && paths[0].y[0] == c.tr.to_py(4) &&
                  paths[3].x[0] == c.tr.to_px(x) && paths[3].y[0] == c.tr.to_py(3) &&
                  paths[4].x[0] == c.tr.to_px(x) && paths[4].y[0] == c.tr.to_py(3) &&
                  paths[4].x[1] == f.x && paths[4].y[1] == f.y &&
                  paths[5].x[0] == c.tr.to_px(x + 2) && paths[5].y[0] == c.tr.to_py(1) &&
                  paths[5].x[1] == f.x + f.w && paths[5].y[1] == f.y + f.h && !c.has_legend(),
                  "indicators: fixed and live corners and tangent endpoints follow navigation and resize");
        };
        verify(640, 480, 1);
        zoom->set_xlim(2, 4);
        verify(640, 480, 2);
        root->set_xlim(-1, 12);
        verify(800, 520, 2);
        const auto shown = scene->render_rgba();
        const auto svg = scene->render_svg().svg;
        root->set_inset_indicator_visible(1, false);
        check(!root->inset_indicator_visible(1) && shown.pixels != scene->render_rgba().pixels &&
              svg != scene->render_svg().svg && svg.find("stroke-dasharray") != std::string::npos,
              "indicators: visibility affects both raster and SVG");
        check(root->remove(fixed) && !root->inset_indicator_visible(0), "indicators: removal shifts indices");
        root->set_inset_indicator_visible(0, true);
        scene->remove_axes(zoom);
        check(root->inset_indicator_count() == 0 && rejects([&] { root->indicate_inset_zoom(*zoom); }),
              "indicators: inset removal drops references");
    }

    {
        auto stack = Figure::create({.width = 480, .height = 360});
        const AxesRect full{0, 0, 1, 1};
        auto red = stack->add_axes(full);
        auto blue = stack->add_axes(full);
        auto left = stack->add_subplot(1, 2, 1);
        stack->add_subplot(1, 2, 2);
        red->line(xy, xy, {.color = Color{1, 0, 0, 1}, .linewidth = 16, .zorder = 100000});
        blue->set_axes_style({.background = {0, 0, 1, 1}});
        auto& state = detail::FigureAccess::impl(*stack);
        const auto initial = state.build_figure_snapshot();
        const auto fit = compute_figure_layout(initial, 480, 360);
        const float x = fit.cells[0].tr.to_px(1), y = fit.cells[0].tr.to_py(1);
        const auto pixel = (static_cast<int>(y) * 480 + static_cast<int>(x)) * 4;
        const auto verify = [&](bool raised, bool transparent) {
            const auto fs = state.build_figure_snapshot();
            const auto hits = axes_layouts(compute_figure_layout(fs, 480, 360));
            const auto id = raised ? red->cell_id() : blue->cell_id();
            const auto image = stack->render_rgba();
            const auto svg = stack->render_svg().svg;
            const auto r = svg.find("url(#plotArea0)"), bpos = svg.find("url(#plotArea1)");
            const auto g = svg.find("url(#plotArea2)");
            check(g < std::min(r, bpos) && std::max(r, bpos) != std::string::npos && (r > bpos) == raised &&
                  image.pixels[pixel + (raised || transparent ? 0 : 2)] > 245 &&
                  image.pixels[pixel + (raised || transparent ? 2 : 0)] < 10,
                  "free cells: SVG and pixels stack whole cells, not plot zorders, above later grid cells");
            PlotEventTracker tracker;
            PlotInputFrame input{.x = x, .y = y, .hovered = true};
            input.down[0] = true;
            std::vector<Event> events;
            collect_plot_events(tracker, input, {}, fs, hits, event_bit(EventKind::MouseDown) | event_bit(EventKind::Pick), events);
            check(events.size() == (raised ? 2u : 1u) && events.front().cell_id == id && events.back().cell_id == id &&
                  find_cell_at(hits, x, y) == &hits[raised ? 0 : 1],
                  "free cells: only the upper frame receives selection, clicks and picks, even when transparent");
        };
        verify(false, false);
        red->set_cell_zorder(1);
        verify(true, false);
        red->set_cell_zorder(0);
        blue->set_axes_style({.background = {0, 0, 0, 0}});
        verify(false, true);

        const auto fs = state.build_figure_snapshot();
        const auto hits = axes_layouts(fit);
        const auto tracks = grid_tracks(fs, fit.suptitle_band, 480, 360);
        PlotPointer p;
        p.x = (tracks.col_x[0] + tracks.col_w[0] + tracks.col_x[1]) * 0.5f;
        p.y = y;
        p.hovered = p.active = p.pressed = true;
        FigureWindowState win;
        win.plot.resize_grid = true;
        win.selection.select(left->cell_id());
        check(find_grid_boundary(fs, tracks, p.x, p.y, 4).found &&
              !update_grid_drag(win.plot, fs, fit, 480, 360, p, 4).owns &&
              !update_plot_selection(win.selection, win.plot, fs, hits, p).drag,
              "free cells: a covered grid boundary cannot steal a press or navigate the lower cell");
        p.active = p.pressed = false;
        p.released = true;
        update_plot_selection(win.selection, win.plot, fs, hits, p);
        p.released = false;
        check(win.selection.slot == blue->cell_id() && update_plot_selection(win.selection, win.plot, fs, hits, p).wheel,
              "free cells: the covering frame selects and navigates over the boundary");

        // The lower scene's nearer, wider line must not occlude the upper one.
        const auto line_scene = [&](double depth, Color color, float width) {
            auto ax = stack->add_axes3d(full);
            ax->set_axis_visible(false).set_view(0, 90).set_xlim(0, 2).set_ylim(0, 2).set_zlim(0, 2);
            ax->line3d(xy, xy, std::vector<double>(xy.size(), depth), {.color = color, .linewidth = width});
            return ax;
        };
        line_scene(1.5, {1, 0, 0, 1}, 20);
        auto scene = line_scene(0.5, {0, 1, 0, 1}, 12);
        const auto green = [&] {
            const auto image = stack->render_rgba();
            int count = 0;
            for (std::size_t i = 0; i < image.pixels.size(); i += 4)
                if (image.pixels[i] < 40 && image.pixels[i + 1] > 200 && image.pixels[i + 2] < 40) ++count;
            return count;
        };
        const auto mixed = state.build_figure_snapshot();
        const auto mixed_hits = axes_layouts(compute_figure_layout(mixed, 480, 360));
        check(green() > 200 && locate_point(mixed, mixed_hits, x, y).cell_id == scene->cell_id(),
              "free cells: top 3D scene has independent depth and owns the frame");
        blue->set_axes_style({.background = {0, 0, 1, 1}}).set_cell_zorder(2);
        check(green() == 0, "free cells: raising 2D covers 3D data");
    }

    {
        auto pair = Figure::create({.width = 480, .height = 360});
        auto left = pair->add_subplot(1, 2, 1);
        auto right = pair->add_subplot(1, 2, 2);
        right->set_axes_style({.background = {0, 0, 1, 1}});
        left->text("HH", Pos::pixels(260), Pos::fraction(0.5), {.fontsize = 22, .color = {1, 0, 0, 1}});
        const auto spill = [&] {
            const auto image = pair->render_rgba();
            int count = 0;
            for (std::size_t i = 0; i < image.pixels.size(); i += 4)
                if (image.pixels[i] > 200 && image.pixels[i + 2] < 40) ++count;
            return count;
        };
        const int covered = spill();
        left->set_cell_zorder(1);
        check(covered == 0 && spill() > 20, "grid cells: overhanging text belongs to its own cell's paint order");
    }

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
