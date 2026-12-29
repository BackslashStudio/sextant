// Figure titles and full-canvas text: placement, painting, edits and imports.
#include "layout_test.h"
#include "figure_impl.h"
#include "style_file.h"

namespace lt {
    static void shared_titles() {
        using namespace sextant;
        using Access = detail::CellAccess;
        auto f = Figure::create();
        auto ax = f->add_subplot(1, 1, 1);
        const std::vector<double> v{1, 2};
        ax->line(v, v, {.name = "key"});
        f->add_axes({.6, .6, .2, .2});
        auto& impl = detail::FigureAccess::impl(*f);
        auto fit = [&] { return compute_figure_layout(impl.build_figure_snapshot(), 720, 480); };
        const auto plain = fit();
        f->suptitle("Overview");
        f->supxtitle("Elapsed");
        f->supytitle("Signal");
        const auto both = fit();
        const auto grid = both.cells[0].cell;
        const auto free = both.cells[1].cell;
        auto near = [](float a, float b) { return std::abs(a - b) < .01f; };
        check(both.shared_titles.size() == 2 && both.shared_titles[0].fontsize == 16.5f
              && both.shared_titles[1].fontsize == 16.5f, "independent shared title defaults");
        const auto& x = both.shared_titles.at(0);
        const auto& y = both.shared_titles.at(1);
        check(near(x.ax, grid.x + grid.w / 2) && near(x.ay, grid.y + grid.h + x.box.h / 2)
              && near(y.ax, grid.x - y.box.h / 2) && near(y.ay, grid.y + grid.h / 2)
              && near(y.angle, -1.5708f), "shared titles centre on grid edges and y reads upwards");
        const auto orig = plain.cells[1].cell;
        check(free.x == orig.x && free.y == orig.y && free.w == orig.w && free.h == orig.h,
              "title bands do not move free cells");
        const auto svg = f->render_svg().svg;
        check(svg.find("rotate(-90") != std::string::npos && svg.find(">Signal<") != std::string::npos
              && svg.find(">Elapsed<") != std::string::npos, "SVG paints both titles with rotated y");
        f->supxtitle("");
        const auto no_x = fit().cells[0].cell;
        check(near(no_x.h, grid.h + x.box.h) && near(no_x.w, grid.w), "empty x frees only bottom band");
        f->supxtitle("Elapsed");
        f->supytitle("");
        const auto no_y = fit().cells[0].cell;
        check(near(no_y.w, grid.w + y.box.h) && near(no_y.h, grid.h), "empty y frees only left band");
        f->supytitle("Signal");
        f->suptitle("");
        check(near(fit().cells[0].cell.h, grid.h + both.suptitle_band), "empty suptitle frees only top band");
        f->suptitle("Overview");
        f->supxtitle("Elapsed\n$\\frac{a}{b}$");
        check(fit().cells[0].cell.h < grid.h, "multiline math increases measured title band");
        for (auto side : {LegendAnchor::OutsideLC, LegendAnchor::OutsideBC, LegendAnchor::OutsideTC}) {
            f->legend({.anchor = side});
            const auto layout = fit();
            const auto key = layout.figure_legend.legend;
            const auto& tx = layout.shared_titles[0];
            const auto& ty = layout.shared_titles[1];
            check(key.w > 0 && (side == LegendAnchor::OutsideLC ? key.x + key.w <= ty.ax - ty.box.h / 2
                              : side == LegendAnchor::OutsideBC ? key.y >= tx.ay + tx.box.h / 2
                              : key.y >= layout.suptitle_band && key.y + key.h <= layout.cells[0].cell.y),
                  "outside keys clear shared titles but stay below suptitle");
            const auto fs = impl.build_figure_snapshot();
            const auto size = figure_size_for_frame(fs, 1, 320, 200);
            const auto frame = compute_figure_layout(fs, static_cast<int>(std::lround(size.width)),
                                                     static_cast<int>(std::lround(size.height))).cells[0].frame;
            check(std::abs(frame.w - 320) <= 1 && std::abs(frame.h - 200) <= 1, "inverse includes all bands");
        }
        f->set_supxtitle_style({.fontsize = 24, .offset_x = 7});
        f->set_supytitle_style({.fontsize = 19, .align = HAlign::Right});
        Access::set_shared_title_text(*f, false, "Time");
        Access::set_shared_title_text(*f, true, "");
        check(fit().shared_titles.size() == 1 && Access::shared_title(*f, true).second.fontsize == 19,
              "text-only hide preserves shared title style");
        Access::set_shared_title_text(*f, true, "Power");
        auto dst = Figure::create();
        dst->supxtitle("local");
        dst->apply_style_yaml(f->style_yaml());
        auto [name, look] = Access::shared_title(*dst, false);
        check(name == "local" && look.fontsize == 24 && look.offset_x == 7
              && Access::shared_title(*dst, true).first.empty()
              && Access::shared_title(*dst, true).second.align == HAlign::Right, "Style transfers only looks");
        dst->apply_style_yaml(f->style_yaml(Figure::StyleDetail::State));
        check(Access::shared_title(*dst, false).first == "Time" && Access::shared_title(*dst, true).first == "Power",
              "State transfers both shared title strings");
        impl.apply_edits_and_publish();
        FigureEdits edits;
        edits.supxtitle = "panel";
        edits.supytitle_opts = SharedTitleOptions{.fontsize = 32};
        FigureEdits stale = edits;
        stale.fig_seen = {};
        stale.supxtitle = "stale";
        stale.supytitle_opts->fontsize = 10;
        merge_figure_edits(edits, stale);
        check(edits.supxtitle == "panel" && edits.supytitle_opts->fontsize == 32,
              "older queued title edits cannot displace a journaled undo");
        auto undo = impl.apply_edits(edits);
        auto titles = [&] { return impl.snapshot_box.load()->shared_titles; };
        check(titles().x == "panel" && titles().y_opts.fontsize == 32, "panel changes text and appearance");
        auto redo = impl.apply_edits(undo);
        check(titles().x == "Time" && titles().y_opts.fontsize == 19, "undo restores both fields");
        impl.apply_edits(redo);
        f->supxtitle("program");
        impl.apply_edits_and_publish();
        check(titles().x == "program" && titles().y_opts.fontsize == 32, "new setter defeats only its own edits");
        f->clear();
        check(fit().shared_titles.empty() && Access::shared_title(*f, true).second.fontsize == 16.5f,
              "clear removes shared titles and resets styles");
    }

    void test_figure_decorations() {
        shared_titles();
        using namespace sextant;
        auto f = Figure::create();
        check(!f->last_object() && !f->text_count(), "figure starts without objects");
        f->text(.25, .25, "first");
        const auto first = f->last_object();
        f->text(.5, .5, "second");
        const auto second = f->last_object();
        auto data = f->text_data(1);
        data.text = "updated";
        data.x = .75;
        f->set_text_data(1, data);
        check(first && second != first && f->last_object() == second && f->text_index(second) == 1
              && f->text_data(1).x == .75 && f->text_data(1).y == .5, "updates retain id and plain fractions");
        auto svg = f->render_svg().svg;
        check(svg.find(">first<") < svg.find(">updated<") && svg.find(">updated<") != std::string::npos,
              "ties paint in creation order");
        check(f->set_zorder(second, -1) && f->zorder(second) == -1, "change figure text order by id");
        svg = f->render_svg().svg;
        check(svg.find(">updated<") < svg.find(">first<") && svg.find(">first<") != std::string::npos,
              "lower zorder goes behind earlier text");
        f->set_text_visible(1, false);
        check(!f->text_visible(1) && f->render_svg().svg.find("updated") == std::string::npos,
              "hidden text emits no ink");
        check(f->remove(first) && !f->text_index(first) && f->text_index(second) == 0 && !f->text_visible(0),
              "removal shifts only the index");
        f->set_text_data(0, "edge label\n$x^2$", 0, .25);
        f->set_text_options(0, {.fontsize = 16, .alpha = .75f, .ha = HAlign::Center, .va = VAlign::Center,
                                .rotation = 90, .background = {1, 0, 0, 1}, .pad = 6});
        for (const int h : {240, 400}) {
            f->resize(2 * h, h);
            const auto image = f->render_rgba();
            int top = h, bottom = -1, right = -1, left = image.width;
            for (int y = 0; y < image.height; ++y) for (int x = 0; x < image.width; ++x) {
                const auto* p = &image.pixels[4 * (y * image.width + x)];
                if (p[0] < 210 || p[1] > 100 || p[1] < 30) continue;
                top = std::min(top, y);
                bottom = std::max(bottom, y);
                left = std::min(left, x);
                right = std::max(right, x);
            }
            check(left == 0 && right < 40 && bottom - top > 45 && std::abs(top + bottom - 3 * h / 2) < 8,
                  "rotated translucent box clips at left edge and tracks quarter height from bottom");
            svg = f->render_svg().svg;
            check(svg.find("translate(0," + std::to_string(3 * h / 4) + ") rotate(-90") != std::string::npos
                  && svg.find("url(#figureArea)") != std::string::npos && svg.find("<tspan") != std::string::npos
                  && svg.find("edge label") != std::string::npos, "SVG uses same canvas, rotation, lines and math");
        }
        auto dst = Figure::create();
        auto ax = dst->add_subplot(1, 1, 1);
        const std::vector<double> v{1, 2};
        ax->line(v, v, {.name = "signal"});
        dst->legend();
        const auto before = dst->render_svg().svg;
        dst->text(-10, 100, "note");
        auto& graph = detail::FigureAccess::impl(*dst);
        check(collect_legend_entries(graph.build_figure_snapshot()).size() == 1,
              "figure text contributes no key");
        dst->set_text_visible(0, false);
        check(dst->render_svg().svg == before, "hidden text leaves cell and legend unchanged");
        for (auto detail : {Figure::StyleDetail::Style, Figure::StyleDetail::State}) {
            const auto yaml = f->style_yaml(detail);
            dst = Figure::create();
            dst->apply_style_yaml(yaml);
            check(!dst->text_count() && yaml.find("edge label") == std::string::npos, "no content recreated");
            dst->text(.1, .2, "destination");
            const auto issues = dst->apply_style_yaml(yaml);
            check(issues.empty(), issues.empty() ? "figure-only document imports cleanly" : issues.front());
            check(dst->text_data(0).text == "destination"
                  && dst->text_data(0).x == .1 && dst->render_svg().svg.find("rotate(-90") != std::string::npos,
                  "import changes only existing text cosmetics");
        }
        auto& impl = detail::FigureAccess::impl(*dst);
        dst->set_text_options(0, {});
        impl.apply_edits_and_publish();
        auto edit = snapshot_style_edits(f->style_yaml(), *impl.snapshot_box.load()).edits;
        stamp_figure_edits(edit, *impl.snapshot_box.load());
        auto undo = impl.apply_edits(edit);
        auto rotation = [&] { return impl.snapshot_box.load()->texts.at(0).opts.rotation; };
        check(rotation() == 90, "snapshot imports cosmetics");
        auto redo = impl.apply_edits(undo);
        check(rotation() == 0, "undo text cosmetics");
        impl.apply_edits(redo);
        dst->set_text_visible(0, false);
        impl.apply_edits_and_publish();
        check(rotation() == 90 && !dst->text_visible(0), "redo survives refresh without undoing program visibility");
        dst->set_text_options(0, {.rotation = 17});
        impl.apply_figure_level(edit);
        check(impl.build_figure_snapshot().texts.at(0).opts.rotation == 17,
              "new program options reject an older import");
        impl.host_frame();
        impl.edit_box.push(edit);
        dst->set_text_options(0, {.rotation = 23});
        impl.apply_edits(undo);
        auto drained = impl.host_frame();
        impl.apply_edits_and_publish();
        check(drained->texts.at(0).opts.rotation == 0 && dst->text_options(0).rotation == 0,
              "stale pending text import cannot displace a newer undo on refresh");
        auto accepted = snapshot_style_edits(f->style_yaml(), *impl.host_frame()).edits;
        impl.edit_box.push(accepted);
        const auto imported = impl.host_frame()->texts.at(0).order_import;
        auto rejected = snapshot_style_edits(f->style_yaml(), *impl.host_frame()).edits;
        rejected.texts.at(0).revision.rejected_order = true;
        impl.edit_box.push(rejected);
        impl.host_frame();
        impl.apply_edits_and_publish();
        check(imported && impl.snapshot_box.load()->texts.at(0).order_import == imported,
              "a rejected order retains the prior import revision across journal replay");
        f->clear();
        check(!f->last_object() && !f->text_count() && !f->text_index(second), "clear retires figure objects");
    }
} // namespace lt
