// Full-canvas text: identity, placement, painting and appearance-only imports.
#include "layout_test.h"
#include "figure_impl.h"
#include "style_file.h"

namespace lt {
    void test_figure_decorations() {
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
