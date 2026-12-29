// Style files (Figure::style_yaml / apply_style_yaml / save_style / load_style):
// a figure's look as YAML and back, across 2D, 3D and polar axes. Part of
// sextant_layout_test; see layout_test.h.
#include "layout_test.h"
#include "figure_impl.h"
#include "edit_box.h"
#include "style_file.h"
#include <cerrno>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <system_error>

namespace lt {
    using namespace sextant;

    namespace {
        using V = std::vector<double>;

        // The same structure at any scale: a 2x2 of 2D axes, 3D bars, polar, and
        // a 2D axes with a twin. `k` changes the data only.
        std::shared_ptr<Figure> make(double k) {
            auto fig = Figure::create({.width = 480, .height = 360});
            auto a = fig->add_subplot(2, 2, 1);
            a->line(V{1, 2, 3, 4}, V{0, k, 1, 2 * k});
            a->scatter(V{1, 2, 3}, V{k, 1, 2});
            a->bar(V{1, 2, 3}, V{k, 2, 1});
            auto b = fig->add_subplot3d(2, 2, 2);
            const V u{0, 1, 2}, v{0, 1}, h{k, 1, 2, 1, k, 2};
            b->bar3d(PlaneOrientation::XY, u, v, h);
            auto c = fig->add_subplot_polar(2, 2, 3);
            c->plot(V{0, 1, 2}, V{0.5, k, 1.5});
            auto d = fig->add_subplot(2, 2, 4);
            d->line(V{1, 2, 3}, V{1, 2 * k, 3});
            auto t = d->twinx();
            t->line(V{1, 2, 3}, V{10, 20 * k, 5});
            return fig;
        }

        // The look, by hand through the setters.
        void restyle(Figure& fig) {
            fig.set_background({0.8f, 0.9f, 0.8f, 1.0f});
            fig.set_margins({20, 24, 18, 22});
            const auto cell = [&](int i) { return fig.add_subplot(2, 2, i); };
            auto a = cell(1);
            a->grid(true);
            a->legend();
            a->set_axes_style({.background = {0.95f, 0.95f, 0.8f, 1.0f},
                               .spines = {.bottom = {.on = false, .color = Color::Red},
                                          .left = {.color = Color::Blue},
                                          .top = {.on = false}, .right = {.color = Color::Purple}}});
            LineOptions lo = a->line_options(0);
            lo.color = Color{0.1f, 0.4f, 0.8f, 1.0f};
            lo.linewidth = 4.0f;
            lo.linestyle = LineStyle::Dashed;
            lo.name = "styled";
            a->set_line_options(0, lo);
            ScatterOptions so = a->scatter_options(0);
            so.color = Color{0.9f, 0.2f, 0.2f, 1.0f};
            a->set_scatter_options(0, so);
            a->set_xscale(Scale::Log);
            auto b = fig.add_subplot3d(2, 2, 2);
            b->set_camera({.azimuth = -20.0, .elevation = 50.0});
            b->grid(false);
            auto c = fig.add_subplot_polar(2, 2, 3);
            c->set_theta_direction(-1);
            c->set_rlabel_position(45.0);
            c->grid(false);
            auto d = fig.add_subplot(2, 2, 4);
            d->twinx()->set_axes_style({.spines = {.right = {.color = Color::Green}}});
            d->set_xtick_format("%.1f");
        }

        bool throws_invalid(const std::function<void()>& fn) {
            try { fn(); } catch (const std::invalid_argument&) { return true; } catch (...) {}
            return false;
        }

        bool throws_runtime(const std::function<void()>& fn) {
            try { fn(); } catch (const std::runtime_error&) { return true; } catch (...) {}
            return false;
        }

        std::string joined(const std::vector<std::string>& msgs) {
            std::string s;
            for (const auto& m : msgs) s += m + "\n";
            return s;
        }
    } // namespace

    void test_style_file() {
        std::printf("\n[style files: figure look as YAML]\n");

        {
            auto f = Figure::create();
            auto ax = f->add_subplot3d(1, 1, 1);
            const V u{0, 1};
            VolumeOptions opts;
            opts.opacity = {{-1.25, 0}, {0.123456789012, 0.4f}, {2, 1}};
            opts.opacity_depth = 0.35f;
            opts.vmin = -2;
            opts.vmax = 2;
            opts.name = "mist";
            ax->volume(u, u, u, V(8, 1), opts);
            const auto styled = f->style_yaml();
            ax->set_volume_options(0, {});
            const auto ramp = f->style_yaml();
            const std::string head = "sextant_style: 1\naxes:\n  - cell: 1\n    kind: axes3d\n";
            check(f->apply_style_yaml(styled).empty()
                  && ax->volume_options(0).opacity == opts.opacity
                  && ax->volume_options(0).opacity_depth == opts.opacity_depth
                  && ax->volume_options(0).name == opts.name,
                  "volume: style restores the exact curve, depth and name");
            check(f->apply_style_yaml(head + "    title: old\n").empty() && ax->title() == "old"
                  && ax->volume_options(0).opacity == opts.opacity,
                  "volume: an older file with no volume list changes the title but keeps the curve");
            ax->set_volume_options(0, opts);
            check(f->apply_style_yaml(ramp).empty() && ax->volume_options(0).opacity.empty()
                  && ax->volume_options(0).opacity_depth == VolumeOptions{}.opacity_depth,
                  "volume: the default style clears a curve and resets depth");

            ax->set_volume_options(0, opts);
            const auto limits = f->apply_style_yaml(head + "    volume:\n      - vmin: .nan\n        vmax: .inf\n");
            check(limits.size() == 2 && ax->volume_options(0).vmin == -2 && ax->volume_options(0).vmax == 2,
                  "volume: reject nonfinite ramp endpoints and keep the current limits");
            const auto bad = [&](const std::string& key, const std::string& value, const std::string& label) {
                ax->set_volume_options(0, opts);
                const auto issues = f->apply_style_yaml(head + "    volume:\n      - name: fog\n        "
                                                       + key + ": " + value + "\n");
                const auto got = ax->volume_options(0);
                check(issues.size() == 1 && issues[0].starts_with("axes[0].volume[0]." + key)
                      && got.name == "fog" && (key == "opacity" ? got.opacity == opts.opacity
                                                               : got.opacity_depth == opts.opacity_depth),
                      "volume: report and keep only the bad " + key + " (" + label + ")");
            };
            for (const char* curve : {"null", "1", "[1, 2]", "[[0, 0], [1]]", "[[1, 0, 1]]", "[[x, 1]]",
                                      "[[1, '0']]", "[[.nan, 1]]", "[[.inf, 0]]", "[[0, .nan]]", "[[0, .inf]]",
                                      "[[1, -0.1]]", "[[0, 1.1]]", "[[1, 0], [1, 1]]", "[[1, 0], [0, 1]]"})
                bad("opacity", curve, curve);
            std::string many = "[";
            for (int i = 0; i < 16384; ++i) many += "[" + std::to_string(i) + ", 0], ";
            bad("opacity", many + "[16384, 1]]", "too many points");
            for (const char* depth : {"null", "bad", "0", "-1", ".nan", ".inf", "-.inf"})
                bad("opacity_depth", depth, depth);
        }

        {
            auto f = Figure::create();
            auto ax = f->add_subplot3d(1, 1, 1);
            const V grid{0, 1};
            const auto norm = ColorNorm::two_slope(0.5f);
            ax->volume(grid, grid, grid, V{0, 1, 0, 1, 0, 1, 0, 1}, {.norm = norm});
            const std::string head = "sextant_style: 1\naxes:\n  - cell: 1\n    kind: axes3d\n";
            for (const char* bounds : {"[]", "[0, 0]", "[0, .inf]", "[0, bad]"}) {
                ax->set_volume_options(0, {.norm = norm});
                const auto issues = f->apply_style_yaml(head + "    volume:\n      - name: mist\n        norm: "
                                                         "{kind: boundaries, bounds: " + bounds + "}\n");
                const auto got = ax->volume_options(0);
                check(issues.size() == 1 && issues.front().starts_with("axes[0].volume[0].norm.bounds:") &&
                      got.norm == norm && got.name == "mist",
                      std::string("volume: one bounds issue keeps the entire current norm: ") + bounds);
            }
            const auto missing = f->apply_style_yaml(head + "    volume: [{norm: {kind: boundaries}}]\n");
            const auto kept = ax->volume_options(0).norm;
            const auto log = f->apply_style_yaml(head + "    volume: [{vmin: -1, vmax: 1, norm: {kind: log}}]\n");
            check(missing.size() == 1 && missing.front().starts_with("axes[0].volume[0].norm.bounds:") &&
                  kept == norm && log.empty() && ax->volume_options(0).norm == ColorNorm::log() &&
                  volume_coloring(detail::FigureAccess::impl(*f).host_frame()->axes[0].snap3d()->volumes[0]).kind ==
                      ColorNorm::Kind::Linear,
                  "volume: missing boundaries are invalid, a well-formed norm need not fit the field");

            ax->text("label", 0, 0, 0, {.zorder = 3});
            const auto label = ax->last_object();
            for (const char* entry : {"null", "~", "'null'", "42", "[1, 2]"}) {
                const std::string item = entry;
                const bool null = item == "null" || item == "~";
                ax->set_volume_options(0, {.name = "fog"});
                ax->set_zorder(label, 3);
                const auto issues = f->apply_style_yaml(head + "    volume: [" + item + "]\n    text: [" + item + "]\n");
                const bool reported = null ? issues.empty() : issues.size() == 2 &&
                    issues[0].starts_with("axes[0].volume[0]: expected a mapping") &&
                    issues[1].starts_with("axes[0].text[0]: expected a mapping");
                const bool unchanged = ax->volume_options(0).name == "fog" && ax->zorder(label) == 3;
                const auto reset = f->apply_style_yaml(head + "    volume: [{}]\n    text: [{}]\n");
                check(reported && unchanged && reset.empty() && ax->volume_options(0).name.empty() &&
                      ax->zorder(label) == 0, "3D styles: skip " + item + " but reset on an empty mapping");
            }
        }

        // Style from a restyled figure A onto B (other data): B renders as A's
        // structure restyled by hand.
        {
            auto a = make(1.0);
            restyle(*a);
            const std::string text = a->style_yaml();
            check(text.rfind("sextant_style: 1", 0) == 0, "style_yaml: starts with the format version");
            check(text.find("detail: style") != std::string::npos, "style_yaml: names its detail");
            check(text.find("title:") == std::string::npos, "style level: no titles");
            check(text.find("xlim") == std::string::npos, "style level: no limits");

            auto b = make(2.0);
            const auto msgs = b->apply_style_yaml(text);
            check(msgs.empty(), "apply_style_yaml: a file made by this library applies clean");
            if (!msgs.empty()) std::printf("%s", joined(msgs).c_str());

            auto ref = make(2.0);
            restyle(*ref);
            check(same_render(b->render_rgba(), ref->render_rgba()),
                  "style of A onto B renders as B restyled by hand");
            check(b->style_yaml() == text, "style_yaml: applying a file then writing gives it back");
        }

        // State: titles, limits and ticks travel too.
        {
            auto a = make(1.0);
            restyle(*a);
            auto ax = a->add_subplot(2, 2, 1);
            ax->set_title("hello");
            ax->legend({.anchor = LegendAnchor::OutsideTC, .ncols = 2, .title = "Series", .title_fontsize = 15.0f});
            const auto style = a->style_yaml();
            check(style.find("Series") == std::string::npos && style.find("ncols: 2") != std::string::npos,
                  "legend style includes columns but not the title");
            ax->set_xtitle("time");
            ax->set_ylim(-1, 5);
            ax->set_xticks(V{1, 2, 3}, {"one", "two", "three"});
            a->suptitle("super");
            a->add_subplot_polar(2, 2, 3)->set_rmax(4.0);
            a->add_subplot3d(2, 2, 2)->set_title("three d");
            const std::string text = a->style_yaml(Figure::StyleDetail::State);
            check(text.find("detail: state") != std::string::npos, "state: names its detail");
            check(text.find("hello") != std::string::npos && text.find("three") != std::string::npos
                  && text.find("Series") != std::string::npos,
                  "state: titles and tick labels are written");

            auto b = make(1.0);
            const auto msgs = b->apply_style_yaml(text);
            check(msgs.empty(), "state: applies clean");
            if (!msgs.empty()) std::printf("%s", joined(msgs).c_str());
            check(same_render(a->render_rgba(), b->render_rgba()), "state: round-trips onto a fresh figure of the same data");
            check(b->style_yaml(Figure::StyleDetail::State) == text, "state: writes back identically");
            auto invalid = text;
            const auto pos = invalid.find("title_fontsize: 15", invalid.find("legend_options:"));
            if (pos != std::string::npos) invalid.replace(pos, 18, "title_fontsize: .nan");
            const auto count = invalid.find("ncols: 2");
            if (count != std::string::npos) invalid.replace(count, 8, "ncols: bad\n      margin: .inf");
            check(b->apply_style_yaml(invalid).size() == 3 && b->style_yaml(Figure::StyleDetail::State) == text,
                  "bad legend fields are reported and previous settings kept");
        }

        // Files.
        {
            auto a = make(1.0);
            restyle(*a);
            const auto dir = std::filesystem::temp_directory_path();
            const std::string path = (dir / "sextant_style_test.yaml").string();
            a->save_style(path);
            auto b = make(1.0);
            const auto msgs = b->load_style(path);
            check(msgs.empty(), "load_style: applies clean");
            check(same_render(a->render_rgba(), b->render_rgba()), "save_style / load_style round trip");
            std::filesystem::remove(path);
            check(throws_runtime([&] { b->load_style(path); }), "load_style: a missing file throws runtime_error");
            try { b->load_style(path); } catch (const std::system_error& e) { check(e.code().value() == ENOENT, "load_style: a missing file carries ENOENT"); } catch (...) { check(false, "load_style: a missing file throws system_error"); }
            check(throws_runtime([&] { b->save_style((dir / "no_such_dir_x" / "s.yaml").string()); }),
                  "save_style: an unwritable path throws runtime_error");
        }

        // A differently shaped figure: skipped with messages, never a throw.
        {
            auto a = make(1.0);
            restyle(*a);
            const std::string text = a->style_yaml();

            auto f = Figure::create({.width = 320, .height = 240});
            auto ax = f->add_subplot(1, 2, 1);
            ax->line(V{0, 1}, V{0, 1});
            auto three = f->add_subplot3d(1, 2, 2);
            three->bar3d(PlaneOrientation::XY, V{0, 1}, V{0, 1}, V{1, 2, 3, 4});
            std::vector<std::string> msgs;
            check(!throws_invalid([&] { msgs = f->apply_style_yaml(text); }) , "other shape: does not throw");
            const std::string all = joined(msgs);
            check(!msgs.empty(), "other shape: says what it skipped");
            check(all.find("grid: the file is for 2x2 cells, this figure has 1x2") != std::string::npos,
                  "other shape: names the grid mismatch");
            check(all.find("axes[2]: this figure has no axes at cell 3") != std::string::npos,
                  "other shape: names the missing cell");
            check(all.find("axes[0].plots.scatter: the file has 1 but this figure has 0") != std::string::npos,
                  "other shape: names the plots it lacks");
            // The cell-1 2D axes still took its style.
            check(f->add_subplot(1, 2, 1)->line_options(0).linewidth == 4.0f,
                  "other shape: what does match still applies");
        }

        // Absent = unchanged; a section is applied whole.
        {
            auto f = make(1.0);
            f->set_background({0.2f, 0.3f, 0.4f, 1.0f});
            const auto bg_line = [](const std::string& t) {
                const auto p = t.find("  background:");
                return p == std::string::npos ? std::string() : t.substr(p, t.find('\n', p) - p);
            };
            const std::string bg = bg_line(f->style_yaml());
            check(!bg.empty(), "partial file: the background is written");
            const std::string only = "sextant_style: 1\nfigure:\n  margins:\n    left: 33\n";
            const auto msgs = f->apply_style_yaml(only);
            check(msgs.empty(), "partial file: applies clean");
            check(bg_line(f->style_yaml()) == bg, "partial file: the background is untouched");
            check(f->style_yaml().find("left: 33") != std::string::npos, "partial file: margins.left set");
            check(f->style_yaml().find("top:") == std::string::npos, "partial file: the rest of the margins reset to default");
        }

        // Bad input: messages for values, a throw for the document.
        {
            auto f = make(1.0);
            const auto msgs = f->apply_style_yaml(
                "sextant_style: 1\nfigure:\n  pick_radius: -4\n  col_gap: lots\n  mystery: 1\naxes:\n"
                "  - cell: 1\n    kind: axes\n    grid: maybe\n    plots:\n      line:\n        - linestyle: wiggly\n");
            const std::string all = joined(msgs);
            check(all.find("figure.pick_radius") != std::string::npos, "bad value: pick_radius named");
            check(all.find("figure.col_gap") != std::string::npos, "bad value: col_gap named");
            check(all.find("mystery") != std::string::npos, "bad value: unknown key named");
            check(all.find("axes[0].grid") != std::string::npos, "bad value: nested path named");
            check(all.find("linestyle") != std::string::npos && all.find("wiggly") != std::string::npos,
                  "bad value: enum value named");

            check(throws_invalid([&] { f->apply_style_yaml("a: [unclosed"); }), "document: bad YAML throws");
            check(throws_invalid([&] { f->apply_style_yaml("hello: world\n"); }), "document: not a style file throws");
            check(throws_invalid([&] { f->apply_style_yaml("sextant_style: 2\n"); }), "document: a newer format throws");
            check(throws_invalid([&] { f->apply_style_yaml("sextant_style: abc\n"); }), "document: a bad version throws");
        }

        // A heatmap's origin from a file: dropped on a heatmap_rec(), checked elsewhere.
        {
            auto f = Figure::create();
            auto ax = f->add_subplot(1, 1, 1);
            ax->heatmap_rec(V{0, 1, 2, 3, 4, 5}, V{0, 1, 3, 7}, V{10, 5, 0});
            ax->heatmap(V{0, 1, 2, 3, 4, 5}, {0, 3}, {0, 2}, 3, 2, {.origin = "upper"});
            const auto apply = [&](const std::string& mesh, const std::string& even) {
                return f->apply_style_yaml("sextant_style: 1\naxes:\n  - cell: 1\n    kind: axes\n    plots:\n"
                                           "      heatmap:\n        - origin: " + mesh + "\n          cmap: magma\n"
                                           "        - origin: " + even + "\n");
            };
            auto msgs = apply("upper", "sideways");
            std::string all = joined(msgs);
            check(ax->heatmap_options(0).origin == "lower" && ax->heatmap_options(0).cmap == Colormap::Magma,
                  "heatmap origin: a heatmap_rec keeps \"lower\", the rest of its entry applies");
            check(msgs.size() == 1 && all.find("heatmap[1].origin") != std::string::npos
                      && all.find("sideways") != std::string::npos,
                  "heatmap origin: only an unknown value is a message");
            check(ax->heatmap_options(1).origin == "upper", "heatmap origin: and it keeps the current one");
            if (msgs.size() != 1) std::printf("%s", all.c_str());

            msgs = apply("[upper]", "[lower]");
            all = joined(msgs);
            check(msgs.size() == 1 && all.find("heatmap[1].origin") != std::string::npos
                      && ax->heatmap_options(0).origin == "lower" && ax->heatmap_options(1).origin == "upper",
                  "heatmap origin: a malformed one is dropped on a heatmap_rec, reported and kept elsewhere");
            if (msgs.size() != 1) std::printf("%s", all.c_str());
        }

        {
            auto f = Figure::create();
            auto ax = f->axes();
            ax->line(V{1, 2}, V{3, 4}, {.errorbar = {.whisker_from_box = true, .box_line = 3,
                                                    .box_line_color = Color::Black}});
            const auto yaml = f->style_yaml();
            const std::string prefix = "sextant_style: 1\naxes:\n  - cell: 1\n    kind: axes\n    plots:\n"
                                       "      line:\n        - errorbar:\n            ";
            check(f->apply_style_yaml(prefix + "boxwidth: 14\n").empty(), "error bars: an older style loads");
            auto eb = ax->line_options(0).errorbar;
            check(!eb.whisker_from_box && eb.box_line == 0 && !eb.box_line_color && eb.boxwidth == 14,
                  "error bars: omitted box fields take their defaults");
            check(f->apply_style_yaml(yaml).empty(), "error bars: the written style loads");
            eb = ax->line_options(0).errorbar;
            check(eb.whisker_from_box && eb.box_line == 3 && eb.box_line_color && eb.box_line_color->r == 0,
                  "error bars: box fields survive a style round trip");
            for (const char* bad : {"-1", ".inf", ".nan", "bad"}) {
                const auto issues = f->apply_style_yaml(prefix + "box_line: " + bad + "\n");
                check(issues.size() == 1 && issues[0].find("errorbar.box_line") != std::string::npos &&
                      ax->line_options(0).errorbar.box_line == 3, "error bars: report and skip a bad box_line");
            }
            check(f->apply_style_yaml(yaml).empty() &&
                  f->apply_style_yaml(prefix + "whisker_from_box: bad\n            box_line_color: bad\n").size() == 2,
                  "error bars: both bad box fields are reported");
            eb = ax->line_options(0).errorbar;
            check(eb.whisker_from_box && eb.box_line_color && eb.box_line_color->r == 0,
                  "error bars: a bad whisker_from_box or box_line_color leaves the field");
            check(f->apply_style_yaml(prefix + "box_line_color: null\n").empty() &&
                  !ax->line_options(0).errorbar.box_line_color, "error bars: a null box_line_color unsets it");
        }

        // Older files wrote zorder as a double. Skip a bad value, not the rest of the plot.
        {
            auto f = Figure::create();
            auto ax = f->add_subplot(1, 1, 1);
            ax->line(V{0, 1}, V{0, 1});
            const ObjectId id = ax->last_object();
            const auto apply = [&](const std::string& z) {
                return f->apply_style_yaml("sextant_style: 1\naxes:\n  - cell: 1\n    kind: axes\n    plots:\n"
                                           "      line:\n        - zorder: " + z + "\n          linewidth: 7\n");
            };
            check(apply("2.0").empty() && ax->zorder(id) == 2,
                  "zorder: an integral value in an old style file still loads");
            check(apply("-3.5e+1").empty() && ax->zorder(id) == -35,
                  "zorder: integral scientific notation still loads");
            for (const char* bad : {"2.5", ".nan", ".inf", "2147483648.0", "-2147483649", "\"2\"",
                                    "2.0000000000000001", "2147483647.00000001", "+-2", "++2", "-+2"}) {
                ax->set_line_options(0, {.linewidth = 3, .zorder = -4});
                const auto issues = apply(bad);
                check(issues.size() == 1 && issues[0].find("axes[0].plots.line[0].zorder") != std::string::npos
                          && ax->zorder(id) == -4 && ax->line_options(0).linewidth == 7,
                      (std::string("zorder: reported by path and only its field skipped: ") + bad).c_str());
            }
            check(apply("-2147483648.0").empty() && ax->zorder(id) == std::numeric_limits<int>::min()
                      && apply("2147483647").empty() && ax->zorder(id) == std::numeric_limits<int>::max(),
                  "zorder: both endpoints of the int range load");
            const auto yaml = f->style_yaml();
            ax->set_zorder(id, 0);
            check(f->apply_style_yaml(yaml).empty() && ax->zorder(id) == std::numeric_limits<int>::max(),
                  "zorder: a written integer round-trips");
            check(f->apply_style_yaml("sextant_style: 1\naxes:\n  - cell: 1\n    kind: axes\n    plots:\n"
                                      "      line:\n        - linewidth: 2\n").empty() && ax->zorder(id) == 0,
                  "zorder: an omitted field in a present plot resets to zero");
        }

        // Retired style keys are skipped like any other unknown keys.
        {
            auto f = Figure::create();
            auto host = f->add_subplot(1, 1, 1);
            auto tx = host->twinx();
            auto ty = host->twiny();
            const std::string before = f->render_svg().svg;
            const auto issues = f->apply_style_yaml(
                "sextant_style: 1\naxes:\n  - cell: 1\n    kind: axes\n    axes_style:\n"
                "      spine_bottom: false\n      spine_left: false\n      spine_top: false\n      spine_right: false\n"
                "      xaxis_color: red\n      yaxis_color: blue\n");
            const std::string msg = joined(issues);
            bool named = issues.size() == 1 && msg.find("axes_style: unknown keys skipped:") != std::string::npos;
            for (const char* key : {"spine_bottom", "spine_left", "spine_top", "spine_right", "xaxis_color", "yaxis_color"})
                named = named && msg.find(key) != std::string::npos;
            check(named, "spine YAML: the unknown-keys issue names every retired key");
            check(f->render_svg().svg == before, "spine YAML: none of the retired keys is applied");

            const AxesStyle st{.spines = {.bottom = {.on = false, .color = Color::Red},
                                         .left = {.color = Color::Blue}, .top = {.on = false},
                                         .right = {.color = Color::Purple}}};
            host->set_axes_style(st);
            tx->set_axes_style({.spines = {.right = {.on = false, .color = Color::Black}}});
            ty->set_axes_style({.spines = {.top = {.on = false, .color = Color::White}}});
            const auto yaml = f->style_yaml();
            auto dst = Figure::create();
            auto dh = dst->add_subplot(1, 1, 1);
            dh->twinx();
            dh->twiny();
            const auto round_trip = dst->apply_style_yaml(yaml);
            check(round_trip.empty() && yaml.find("spines:") != std::string::npos && dst->style_yaml() == yaml,
                  "spine YAML: nested visibility and color round-trip");
            const auto snap = detail::FigureAccess::impl(*dst).build_figure_snapshot();
            const Spines& h = snap.find2d(1)->axes_style.spines;
            const Spine& r = snap.find2d(snap.axes[0].slot.twin_x)->axes_style.spines.right;
            const Spine& t = snap.find2d(snap.axes[0].slot.twin_y)->axes_style.spines.top;
            check(h.right.on && h.right.color && !h.top.on && !h.top.color
                      && !r.on && r.color && same_color(*r.color, Color::Black)
                      && !t.on && t.color && same_color(*t.color, Color::White),
                  "spine YAML: host, twinx and twiny keep their own spine values");
            check(dst->render_svg().svg == f->render_svg().svg && same_render(dst->render_rgba(), f->render_rgba()),
                  "spine YAML: the restored style draws the same frame");
        }

        // A file from before 1.4.1: box_style's `panes` is all three panes,
        // each unless the file names it; the new keys round-trip.
        {
            auto f = Figure::create();
            auto ax = f->add_subplot3d(1, 1, 1);
            const std::string head = "sextant_style: 1\naxes:\n  - cell: 1\n    kind: axes3d\n    box_style:\n";
            auto msgs = f->apply_style_yaml(head + "      panes: false\n");
            check(msgs.empty(), "legacy panes: applies clean");
            check(!ax->box_visible(PlaneOrientation::XY) && !ax->box_visible(PlaneOrientation::YZ)
                      && !ax->box_visible(PlaneOrientation::ZX),
                  "legacy panes: false hides all three panes");
            msgs = f->apply_style_yaml(head + "      panes: false\n      pane_zx: true\n");
            check(msgs.empty() && !ax->box_visible(PlaneOrientation::XY) && ax->box_visible(PlaneOrientation::ZX),
                  "legacy panes: a pane the file names wins");
            msgs = f->apply_style_yaml(head + "      panes: maybe\n");
            check(joined(msgs).find("box_style.panes") != std::string::npos, "legacy panes: a bad value is named");

            auto g = Figure::create();
            auto bx = g->add_subplot3d(1, 1, 1);
            bx->set_box_visible(PlaneOrientation::YZ, false).set_zaxis_visible(false).set_aspect(Aspect3D::EqualXZ);
            const std::string text = g->style_yaml();
            check(text.find("panes:") == std::string::npos, "new files: no legacy panes key");
            auto h = Figure::create();
            auto hx = h->add_subplot3d(1, 1, 1);
            check(h->apply_style_yaml(text).empty() && !hx->box_visible(PlaneOrientation::YZ)
                      && hx->box_visible(PlaneOrientation::XY) && !hx->zaxis_visible() && hx->xaxis_visible()
                      && hx->aspect() == Aspect3D::EqualXZ,
                  "3D panes, axes and aspect round-trip");

            auto p = Figure::create();
            auto px = p->add_subplot(1, 1, 1);
            px->set_yaxis_visible(false);
            auto q = Figure::create();
            auto qx = q->add_subplot(1, 1, 1);
            check(q->apply_style_yaml(p->style_yaml()).empty() && !qx->yaxis_visible() && qx->xaxis_visible(),
                  "2D per-axis visibility round-trips");

            // A twin: whole off (the host's spine stays) and its own axis off
            // (it goes) are different, and each round-trips as itself.
            auto twin_pair = [](bool whole) {
                auto tf = Figure::create();
                auto host = tf->add_subplot(1, 1, 1);
                host->line(V{1, 2, 3}, V{1, 2, 3});
                auto t = host->twinx();
                t->line(V{1, 2, 3}, V{10, 30, 20});
                if (whole) t->set_axis_visible(false);
                else t->set_yaxis_visible(false);
                return std::pair{tf, t};
            };
            for (bool whole : {true, false}) {
                auto [src, st] = twin_pair(whole);
                auto [dst, dt] = twin_pair(false);
                dt->set_yaxis_visible(true);
                check(dst->apply_style_yaml(src->style_yaml()).empty()
                          && dt->axis_visible() == st->axis_visible() && dt->yaxis_visible() == st->yaxis_visible()
                          && dst->render_svg().svg == src->render_svg().svg,
                      whole ? "twin whole-off round-trips as whole-off" : "twin y-off round-trips as y-off");
            }
        }

        // The window's side: the same files from a published snapshot, edits
        // through the edit box (File > Export Style / Import Style).
        {
            auto a = make(1.0);
            restyle(*a);
            const FigureSnapshot sa = detail::FigureAccess::impl(*a).build_figure_snapshot();
            const std::vector<StyleCell> cells = snapshot_style_cells(sa);
            check(cells.size() == 4, "window: four cells offered");
            check(cells.size() == 4 && std::string(cells[0].kind) == "2D" && std::string(cells[1].kind) == "3D"
                      && std::string(cells[2].kind) == "polar",
                  "window: cells name their kind");

            // The whole figure, from the snapshot, is the live figure's file but
            // for what only the live figure knows.
            const std::string whole = snapshot_style_text(sa, false);
            check(whole.rfind("sextant_style: 1", 0) == 0 && whole.find("detail: style") != std::string::npos,
                  "window: whole-figure export is a style file");
            check(whole.find("cell: ") != std::string::npos, "window: whole-figure export lists the cells");

            // One axes: no grid, no figure section, one entry.
            const std::string one = snapshot_style_text(sa, false, cells[0].cell_id);
            check(one.find("figure:") == std::string::npos, "window: one-axes export has no figure section");
            std::size_t entries = 0;
            for (std::size_t p = one.find("cell: "); p != std::string::npos; p = one.find("cell: ", p + 1)) ++entries;
            check(entries == 1, "window: one-axes export holds one entry");

            // Import the whole file onto a figure of other data.
            auto b = make(2.0);
            {
                auto& fi = detail::FigureAccess::impl(*b);
                const FigureSnapshot sb = fi.build_figure_snapshot();
                StyleRead r = snapshot_style_edits(whole, sb);
                check(r.issues.empty(), "window: import of a file this library wrote is clean");
                if (!r.issues.empty()) std::printf("%s", joined(r.issues).c_str());
                FigureEditBox box;
                box.push(std::move(r.edits));
                auto drained = box.load_and_clear();
                check(drained.has_value(), "window: the import leaves edits to drain");
                check(drained && drained->background && drained->margins, "window: the import carries the figure-level edits");
                if (drained) fi.apply_edits(std::move(*drained));
                fi.apply_edits_and_publish();   // the caller's replay, as in a host's frame
            }
            auto ref = make(2.0);
            restyle(*ref);
            check(b->style_yaml() == ref->style_yaml(),
                  "window: whole-file import leaves the style the hand-restyled figure has");
            if (b->style_yaml() != ref->style_yaml())
                std::printf("--- imported\n%s--- by hand\n%s", b->style_yaml().c_str(), ref->style_yaml().c_str());
            check(same_render(b->render_rgba(), ref->render_rgba()),
                  "window: whole-file import renders as the figure restyled by hand");

            // One entry onto another axes of the same kind (cell 0's file onto
            // the 4th, also 2D), the rest of the figure untouched.
            auto c = make(1.0);
            {
                auto& fi = detail::FigureAccess::impl(*c);
                const FigureSnapshot sc = fi.build_figure_snapshot();
                StyleRead r = snapshot_style_edits(one, sc, cells[3].cell_id);
                // Cell 4 has one line, the file's axes also a scatter and a bar:
                // those are messages, the line is styled.
                const std::string all = joined(r.issues);
                check(all.find("plots.scatter") != std::string::npos && all.find("plots.bar") != std::string::npos
                          && all.find("plots.line") == std::string::npos,
                      "window: one entry into another 2D axes reports the plots it has no match for");
                check(r.edits.per_axes.size() == 1 && r.edits.per_axes3d.empty()
                          && !r.edits.margins && !r.edits.background,
                      "window: one entry touches that axes only");
                FigureEditBox box;
                box.push(std::move(r.edits));
                if (auto drained = box.load_and_clear()) fi.apply_edits(std::move(*drained));
                fi.apply_edits_and_publish();
            }
            check(render_differs(c->render_rgba(), make(1.0)->render_rgba()),
                  "window: one entry changed the figure");

            // Mismatches are messages, bad documents throw.
            {
                auto d = make(1.0);
                const FigureSnapshot sd = detail::FigureAccess::impl(*d).build_figure_snapshot();
                const StyleRead r = snapshot_style_edits(one, sd, 99);
                check(joined(r.issues).find("no axes at cell 99") != std::string::npos,
                      "window: a target the file does not have is a message");
                const StyleRead k = snapshot_style_edits(one, sd, cells[1].cell_id);
                check(joined(k.issues).find("3D") != std::string::npos || joined(k.issues).find("axes3d") != std::string::npos,
                      "window: an entry onto another kind is a message");
                check(throws_invalid([&] { snapshot_style_edits("a: [unclosed", sd); }),
                      "window: bad YAML throws");
                check(throws_invalid([&] { snapshot_style_edits("hello: world\n", sd); }),
                      "window: not a style file throws");
            }
        }
    }
}
