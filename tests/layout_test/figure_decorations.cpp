// Figure titles, text and images: placement, painting, edits and imports.
#include "layout_test.h"
#include "figure_impl.h"
#include "style_file.h"
#include <backends/imgui_impl_opengl3.h>
#include <glad/glad.h>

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

    static void live_image_alpha() {
        using namespace sextant;
        auto f = Figure::create({.background = {0, 0, 0, 0}});
        const std::vector<double> red{1, 0, 0, .5};
        f->figimage(red, 1, 1, 4, {.xo = 32, .yo = 32});
        const auto snap = detail::FigureAccess::impl(*f).build_figure_snapshot();
        GLContext gl({.width = 64, .height = 64, .title = "layout_test", .visible = false});
        RenderDevice dev;
        PlotView view;
        PlotFbo target;
        target.ensure_size(64, 64);
        FigureEditBox box;
        FigureWindowState st;
        auto ctx = panel_ctx(snap, box, st);
        auto* ui = ImGui::CreateContext();
        ImGui::SetCurrentContext(ui);
        ImGui::GetIO().IniFilename = nullptr;
        ImGui::GetIO().DisplaySize = ImVec2(64, 64);
        ImGui_ImplOpenGL3_Init("#version 410");
        for (int ss : {1, 2}) {
            ImGui_ImplOpenGL3_NewFrame();
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(0, 0));
            ImGui::SetNextWindowSize(ImVec2(64, 64));
            ImGui::Begin("Plot", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground);
            ImGui::SetCursorScreenPos(ImVec2(0, 0));
            view.draw(ctx, dev, st.plot, {.size = ImVec2(64, 64), .supersample = ss});
            ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(36, 36), ImVec2(42, 42), IM_COL32(0, 255, 0, 128));
            ImGui::End();
            ImGui::Render();
            const PlotFbo::Bound bound(target);
            glClearColor(0, 0, 0, 1);
            glClear(GL_COLOR_BUFFER_BIT);
            ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
            unsigned char pixel[4]{};
            glReadPixels(32, 32, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
            check(std::abs(pixel[0] - 128) <= 2, "live plot blends image alpha once");
            glReadPixels(38, 25, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
            check(std::abs(pixel[1] - 128) <= 2, "ordinary ImGui blending restored after plot");
        }
        ImGui_ImplOpenGL3_Shutdown();
        ImGui::DestroyContext(ui);
    }

    static void figure_images() {
        using namespace sextant;
        using Layer = FigureImageLayer;
        auto f = Figure::create();
        f->axes()->set_axes_style({.background = {0, 0, 1, 1}}).grid(false);
        const unsigned char rgb[] = {255, 255, 255};
        f->figimage(rgb, 1, 1, 3, {.xo = 150, .yo = 120, .zorder = 500});
        const auto back = f->last_object();
        const unsigned char rgba[] = {255, 0, 0, 255, 0, 255, 0, 128};
        f->figimage(rgba, 2, 1, 4, {.xo = 150, .yo = 120, .layer = Layer::Foreground, .alpha = .5f});
        const auto front = f->last_object();
        check(f->image_count() == 2 && f->object_kind(front) == FigureObjectKind::Image
              && f->image_data(1).data.back() == 128 / 255.0 && f->set_zorder(front, -20)
              && f->zorder(front) == -20, "byte images have stable ids and normalized read-back");
        const auto matches = [](const RgbaImage& im, int x, int y, int r, int g, int b) {
            const auto* p = &im.pixels.at(4 * ((im.height - y - 1) * im.width + x));
            return std::abs(p[0] - r) <= 2 && std::abs(p[1] - g) <= 2 && std::abs(p[2] - b) <= 2;
        };
        for (int h : {240, 400}) {
            f->resize(2 * h, h);
            for (bool upper : {true, false}) {
                auto opts = f->image_options(1);
                opts.origin = upper ? "upper" : "lower";
                f->set_image_options(1, opts);
                const auto im = f->render_rgba();
                check(matches(im, 150, upper ? 121 : 120, 128, 0, 127)
                      && matches(im, 150, upper ? 120 : 121, 0, 64, 191)
                      && matches(im, 151, 120, 0, 0, 255) && matches(im, 150, 122, 0, 0, 255),
                      "one logical pixel per sample, row order and multiplicative alpha above opaque cell");
            }
            const auto svg = f->render_svg().svg;
            const auto bg = svg.find("<image x=\"150\" y=\"" + std::to_string(h - 121));
            const auto fg = svg.find("<image x=\"150\" y=\"" + std::to_string(h - 122));
            check(bg < fg && fg != std::string::npos && svg.find("data:image/png;base64,iVBOR", fg) != std::string::npos,
                  "SVG embeds both layers at lower-left offsets independently of zorder");
        }
        f->set_image_visible(1, false);
        check(!f->image_visible(1) && matches(f->render_rgba(), 150, 120, 0, 0, 255),
              "cell covers background image");
        check(f->remove(back) && !f->image_index(back) && f->image_index(front) == 0,
              "removal shifts image indices but not ids");
        f->set_image_data(0, {{1, 10, 100, -1}, 1, 4, 1});
        f->set_image_options(0, {.xo = 150, .yo = 120, .layer = Layer::Foreground,
                                 .cmap = Colormap::Gray, .norm = ColorNorm::log()});
        const auto im = f->render_rgba();
        check(matches(im, 150, 120, 0, 0, 0) && matches(im, 151, 120, 128, 128, 128)
              && matches(im, 152, 120, 255, 255, 255) && matches(im, 153, 120, 0, 0, 255),
              "log autoscale ignores masked values and maps scalar pixels in row order");
        f->figimage(rgb, 1, 1, 3, {.xo = 150, .yo = 120, .layer = Layer::Foreground});
        const auto overlay = f->last_object();
        check(matches(f->render_rgba(), 150, 120, 255, 255, 255), "later image wins a tie within the layer");
        f->set_zorder(overlay, -1);
        check(matches(f->render_rgba(), 150, 120, 0, 0, 0), "lower image order goes behind earlier image");
        f->text(.5, .5, "caption", {.zorder = -100});
        const auto layered = f->render_svg().svg;
        check(layered.rfind("<image ") < layered.find(">caption<") && layered.find(">caption<") != std::string::npos,
              "text remains above foreground images even with lower order");
        bool threw = false;
        try { f->set_image_data(0, {{1}, 2, 3, 4}); } catch (const std::invalid_argument&) { threw = true; }
        check(threw && f->image_data(0).cols == 4, "invalid replacement leaves the image intact");
        f->clear();
        check(!f->last_object() && !f->image_count() && !f->object_kind(front), "clear retires image ids");

        const double scalar[] = {123.4567};
        f->figimage(scalar, 1, 1, 1, {.xo = 30, .yo = 40, .origin = "lower", .layer = Layer::Foreground,
                                      .cmap = Colormap::Gray, .vmin = 0, .vmax = 200, .alpha = .25f, .zorder = 7});
        auto dst = Figure::create();
        for (auto level : {Figure::StyleDetail::Style, Figure::StyleDetail::State}) {
            const auto yaml = f->style_yaml(level);
            dst->clear();
            dst->apply_style_yaml(yaml);
            check(!dst->image_count() && yaml.find("123.4567") == std::string::npos, "image pixels never saved or recreated");
            dst->figimage(rgb, 1, 1, 3, {.xo = 5, .yo = 6});
            const auto issues = dst->apply_style_yaml(yaml);
            const auto o = dst->image_options(0);
            check(issues.empty() && o.xo == 5 && o.yo == 6 && o.origin == "lower" && o.layer == Layer::Foreground
                  && o.cmap == Colormap::Gray && o.vmax == 200 && o.alpha == .25f && o.zorder == 7
                  && dst->image_data(0).channels == 3, "image imports preserve destination pixels and anchor");
        }
        auto& impl = detail::FigureAccess::impl(*dst);
        dst->set_image_options(0, {});
        impl.apply_edits_and_publish();
        auto edit = snapshot_style_edits(f->style_yaml(), *impl.snapshot_box.load()).edits;
        stamp_figure_edits(edit, *impl.snapshot_box.load());
        auto undo = impl.apply_edits(edit);
        auto redo = impl.apply_edits(undo);
        check(impl.snapshot_box.load()->images.at(0).opts.alpha == 1, "undo image appearance");
        impl.apply_edits(redo);
        dst->set_image_visible(0, false);
        impl.apply_edits_and_publish();
        check(!dst->image_visible(0) && dst->image_options(0).alpha == .25f
              && std::get<2>(detail::CellAccess::image_orders(*dst).at(0)), "image redo and order revision survive refresh");
        dst->set_image_options(0, {.alpha = .8f});
        impl.apply_figure_level(edit);
        check(dst->image_options(0).alpha == .8f, "stale import cannot replace newer image options");
        dst->set_image_options(0, {.xo = 30, .yo = 40});
        impl.apply_edits_and_publish();
        stamp_figure_edits(undo, *impl.snapshot_box.load());
        impl.apply_edits(undo);
        const auto moved = impl.snapshot_box.load()->images.at(0).opts;
        check(moved.xo == 30 && moved.yo == 40, "appearance undo after a move keeps the current anchor");
        dst->set_image_data(0, {{-1, 1}, 1, 2, 1});
        dst->set_image_options(0, {});
        impl.apply_edits_and_publish();
        f->set_image_data(0, {{-1, 1}, 1, 2, 1});
        f->set_image_options(0, {.norm = ColorNorm::two_slope(0), .alpha = .75f});
        auto pending = snapshot_style_edits(f->style_yaml(), *impl.snapshot_box.load()).edits;
        stamp_figure_edits(pending, *impl.snapshot_box.load());
        impl.apply_edits(pending);
        dst->set_image_data(0, {{1, 2}, 1, 2, 1});
        const auto hosted = impl.host_frame()->images.at(0).opts;
        check(hosted.norm == ColorNorm::linear() && hosted.alpha == .75f,
              "host snapshot reconciles imported norm against replacement data");
        impl.apply_edits_and_publish();
        const auto replayed = dst->image_options(0);
        check(replayed.norm == ColorNorm::linear() && replayed.alpha == .75f,
              "image replay keeps valid bounds and norm after data replacement, but applies unrelated fields");
    }

    void test_figure_decorations() {
        shared_titles();
        figure_images();
        live_image_alpha();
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
        // An older import can drain after an undo. Scratch follows the
        // highest revision, but draw order belongs to the last import.
        auto pending = accepted;
        const auto order = next_snapshot_generation();
        const auto refresh = next_snapshot_generation();
        pending.texts.at(0).revision = {order, true};
        accepted.texts.at(0).revision = {refresh, true};
        merge_figure_edits(accepted, pending);
        impl.apply_figure_level(accepted);
        const auto replayed = impl.build_figure_snapshot();
        check(replayed.texts.at(0).refresh_stamp == refresh && replayed.texts.at(0).order_import == order,
              "a late import keeps its order identity separately from the scratch refresh");
        f->clear();
        check(!f->last_object() && !f->text_count() && !f->text_index(second), "clear retires figure objects");
    }
} // namespace lt
