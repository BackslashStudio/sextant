// Per-bar data, from ingestion through the three geometry and picking paths.
#include "layout_test.h"
#include "figure_impl.h"
#include "plot_data_view.h"
#include "polar_geometry.h"
#include "renderer/polar_renderer.h"

namespace lt {
    using namespace sextant;
    namespace {
        using V = std::vector<double>;
        constexpr Color red{1, 0, 0, 0.5f}, blue{0, 0, 1, 1};
        constexpr int side = 480;

        template<class F>
        bool rejected(F f) {
            try { f(); } catch (const std::invalid_argument&) { return true; }
            return false;
        }

        FigureSnapshot snapshot(Figure& f) { return detail::FigureAccess::impl(f).build_figure_snapshot(); }

        void data_checks() {
            auto f = Figure::create();
            auto a = f->add_subplot(1, 1, 1);
            const V x{1, 3}, h{2, 3};
            {
                auto wide = Figure::create();
                auto ax = wide->add_subplot(1, 1, 1);
                ax->bar(V{-1e308, 1e308}, h, {.width = 0.5f});
                const auto resize = [&](float width) {
                    auto opts = ax->bar_options(0);
                    opts.width = width;
                    ax->set_bar_options(0, opts);
                    return snapshot(*wide).axes[0].snap2d()->bars[0].bar_width;
                };
                check(resize(0.25f) == 5e307, "bar: resizing does not reconstruct overflowing unit spacing");
                check(resize(0.0f) == 0 && resize(0.5f) == 1e308, "bar: restore wide bars from zero width");
                resize(1.0f);
                check(resize(0.25f) == 5e307, "bar: recover a finite width after an unrepresentable one");
            }
            a->set_color_cycle({Color::Black, Color::White});
            check(rejected([&] { a->bar(x, h, {.widths = {1}}); }) &&
                  rejected([&] { a->bar(x, h, {.colors = {red}}); }) &&
                  rejected([&] { a->bar(x, h, {.widths = {-1, 1}}); }) &&
                  rejected([&] { a->bar(x, h, {.widths = {1, INFINITY}}); }) && a->bar_count() == 0,
                  "bar: no broadcasting, negative widths or infinity; no partial insert");
            a->bar(x, h, {.name = "pair", .widths = {0.5, 2}, .colors = {red, blue}});
            a->bar(x, h);
            check(a->bar_options(1).color->r == 0 && a->bar_options(1).color->b == 0,
                  "bar: per-bar colors leave the cycle alone");
            const auto style = f->style_yaml();
            auto fs = snapshot(*f);
            auto& s = *fs.axes[0].snap2d();
            const auto keys = collect_legend_entries(s);
            check(keys.size() == 1 && keys.front().color.r == 1, "bar: one legend key in the first color");
            const auto tables = collect_plot_data_tables(s);
            check(!tables[0].bar_width && tables[0].columns.back().edit_column == 3 && tables[1].bar_width,
                  "bar: width column instead of the uniform drag, even without bases");
            std::vector<PlotDataOp> undo;
            auto& p = s.bars.front();
            apply_plot_data_ops(s, {PlotCellEdit{PlotKind::Bar, 0, 3, 0, 0.25},
                                    PlotRowEdit{PlotRowEdit::Op::Insert, PlotKind::Bar, 0, 1, -1},
                                    PlotRowEdit{PlotRowEdit::Op::Remove, PlotKind::Bar, 0, 2, -1}}, &undo);
            check(p.widths.get() == V{0.25, 0.25} && p.colors.size() == 2 && p.colors[1].a == 0.5f,
                  "bar rows: width edit and both columns follow insert/remove");
            apply_plot_data_ops(s, undo);
            check(p.widths.get() == V{0.5, 2} && p.colors.size() == 2 && p.colors[1].b == 1,
                  "bar rows: undo restores the removed color and width");
            {
                // A removal undone after other rows came: the columns stay empty or full.
                auto one = Figure::create();
                one->add_subplot(1, 1, 1)->bar(V{1}, V{2}, {.widths = {0.5}, .colors = {red}});
                auto os = snapshot(*one);
                auto& t = *os.axes[0].snap2d();
                auto& q = t.bars.front();
                std::vector<PlotDataOp> back;
                apply_plot_data_ops(t, {PlotRowEdit{PlotRowEdit::Op::Remove, PlotKind::Bar, 0, 0, -1}}, &back);
                auto empty = t;
                apply_plot_data_ops(empty, back);
                check(empty.bars[0].widths.get() == V{0.5} && empty.bars[0].colors.size() == 1,
                      "bar rows: the last row comes back with its width and color");
                apply_plot_data_ops(t, {PlotRowEdit{PlotRowEdit::Op::Insert, PlotKind::Bar, 0, 0, -1}});
                apply_plot_data_ops(t, back);
                check(q.centers.size() == 2 && q.widths.empty() && q.colors.empty(),
                      "bar rows: a late undo leaves no column shorter than the bars");
            }
            a->set_bar_data(0, h, x);
            auto d = a->bar_data(0);
            check(d.widths == V{0.5, 2} && d.colors.size() == 2 && d.colors[0].a == 0.5f,
                  "bar: span setter keeps both columns when centers move");
            d.widths = {4};
            check(rejected([&] { a->set_bar_data(0, d); }) && a->bar_data(0).widths == V{0.5, 2},
                  "bar: bad replacement leaves the old widths");
            d.widths = {0, 1};
            d.colors = {blue, red};
            a->set_bar_data(0, d);
            auto o = a->bar_options(0);
            check(o.widths == d.widths && o.colors.size() == 2 && o.colors[0].b == 1,
                  "bar: BarData replaces both; options read them back");
            check(f->apply_style_yaml(style).empty() && a->bar_data(0).widths == d.widths
                  && a->bar_data(0).colors.size() == 2 && a->bar_data(0).colors.front().b == 1,
                  "bar: applying an earlier style preserves the current data columns");
            o.colors.pop_back();
            check(rejected([&] { a->set_bar_options(0, o); }) && a->bar_data(0).colors.size() == 2,
                  "bar: invalid options leave both columns intact");
            o = a->bar_options(0);
            o.bottom = {1, NAN};
            a->set_bar_options(0, o);
            const auto seen = snapshot(*f).axes[0].snap2d()->bars[0].data_stamp;
            o.alpha = 0.75f;
            a->set_bar_options(0, o);
            check(snapshot(*f).axes[0].snap2d()->bars[0].data_stamp == seen,
                  "bar: unchanged bottom with a gap keeps pending edits");
            o.bottom = {4};
            a->set_bar_options(0, o);
            auto current = snapshot(*f);
            apply_plot_data_ops(*current.axes[0].snap2d(), {PlotCellEdit{PlotKind::Bar, 0, 2, 0, 9, -1, seen}});
            const auto& updated = current.axes[0].snap2d()->bars[0];
            check(updated.bottom.get() == V{4, 4}, "bar: stale panel edit cannot overwrite a new base");
            a->set_bar_options(0, o);
            check(snapshot(*f).axes[0].snap2d()->bars[0].data_stamp == updated.data_stamp,
                  "bar: equivalent broadcast bases preserve the data stamp");
            a->set_bar_data(0, V{1}, V{2});
            check(a->bar_data(0).widths.empty() && a->bar_data(0).colors.empty(), "bar: count change clears both");
        }

        void gap_checks() {
            {
                auto f = Figure::create();
                auto a = f->add_subplot_polar(1, 1, 1);
                a->bar(V{1, 2}, V{2, NAN}, {.bottom = {0, 100}});
                check(a->rlim().hi < 3, "polar: a missing bar does not contribute its bottom");
            }
            {
                auto f = Figure::create();
                auto a = f->add_subplot(1, 1, 1);
                a->bar(V{1, NAN}, V{NAN, 2});
                a->bar_stack(V{1, 2}, std::vector<V>{{NAN, NAN}, {NAN, NAN}});
                PlaneSnapshot p;
                p.orient = PlaneOrientation::XY;
                p.offset = 99;
                p.sheet = *snapshot(*f).axes[0].snap2d();
                const auto bounds = [&] { return auto_scale3d({}, {p}, {}, {}, {}, {}, 0.0); };
                check(!plane_has_data(p) && bounds().zmax == 1, "plane: missing bars and stacks add no offset");
                a->bar_stack(V{1, 2}, std::vector<V>{{NAN, 3}});
                p.sheet = *snapshot(*f).axes[0].snap2d();
                check(plane_has_data(p) && bounds().zmax > 99, "plane: one valid stacked bar restores the offset");
                p.sheet.bar_stacks.clear();
                auto& b = p.sheet.bars.front();
                b.centers = V{1};
                b.bottom = V{1e308};
                b.heights = V{2e307};
                b.opts.linewidth = 1;
                const auto g = plane_geometry(p);
                check(g.tris.size() == 2 && g.segs.size() == 4,
                      "plane: finite bar corners survive an overflowing sum");
            }
            for (const bool horizontal : {false, true}) {
                {
                    auto f = Figure::create();
                    auto a = f->add_subplot(1, 1, 1);
                    const V errors{0.1, 0.1, 1000, 1000, 1000, 1000};
                    a->bar(V{1, 2, 100, 200, NAN, 300}, V{2, 3, NAN, 2, 400, 1e308},
                           ErrorBar{.x_cap_hi = errors, .y_cap_hi = errors},
                           {.orientation = horizontal ? Orientation::Horizontal : Orientation::Vertical,
                            .bottom = {1, 1, 1000, NAN, 500, 1e308}});
                    auto ref = Figure::create();
                    auto valid = ref->add_subplot(1, 1, 1);
                    const V caps{0.1, 0.1};
                    valid->bar(V{1, 2}, V{2, 3}, ErrorBar{.x_cap_hi = caps, .y_cap_hi = caps},
                               {.orientation = horizontal ? Orientation::Horizontal : Orientation::Vertical,
                                .bottom = {1, 1}});
                    const auto fits = [&] {
                        const auto same = [](Range x, Range y) { return x.lo == y.lo && x.hi == y.hi; };
                        return same(a->xlim(), valid->xlim()) && same(a->ylim(), valid->ylim());
                    };
                    check(fits(), "bar: missing height, base, centre or overflowing tip excludes both axes and errors");
                    a->set_xscale(Scale::Log);
                    a->set_yscale(Scale::Log);
                    valid->set_xscale(Scale::Log);
                    valid->set_yscale(Scale::Log);
                    check(fits(), "bar: incomplete bars and errors excluded on log axes");
                }
                auto f = Figure::create();
                auto a = f->add_subplot(1, 1, 1);
                const V errors{0.1, 10};
                a->bar(V{1, 100}, V{1, 100}, ErrorBar{.x_cap_hi = errors, .y_cap_hi = errors},
                       {.orientation = horizontal ? Orientation::Horizontal : Orientation::Vertical,
                        .widths = {1, NAN}, .colors = {red, blue}});
                check(a->xlim().hi < 2 && a->ylim().hi < 2, "bar: skipped error anchors affect neither axis");
                const auto svg = f->render_svg({}, side, side).svg;
                check(!svg.empty() && svg.find("nan") == std::string::npos, "bar: no NaN error anchors in SVG");
                PlaneSnapshot plane;
                plane.orient = PlaneOrientation::XY;
                plane.sheet = *snapshot(*f).axes[0].snap2d();
                const auto g = plane_geometry(plane);
                check(g.segs.size() > 4 && std::ranges::all_of(g.segs, [](const auto& seg) {
                    return std::isfinite(seg.a.x) && std::isfinite(seg.a.y)
                           && std::isfinite(seg.b.x) && std::isfinite(seg.b.y);
                }), "plane: error segments only at finite anchors");
                const auto stamp = snapshot(*f).axes[0].snap2d()->bars[0].data_stamp;
                auto o = a->bar_options(0);
                o.alpha = 0.75f;
                a->set_bar_options(0, o);
                check(snapshot(*f).axes[0].snap2d()->bars[0].data_stamp == stamp,
                      "bar: style-only change preserves pending data edits across NaN gaps");
                o.colors[0] = blue;
                a->set_bar_options(0, o);
                check(snapshot(*f).axes[0].snap2d()->bars[0].data_stamp != stamp,
                      "bar: changed color column expires pending data edits");
            }
        }

        // Reference: two single bars, where the scalar width is in units of 1.
        template<class Target>
        void plot(Target& a, bool reference) {
            if (reference) {
                a.bar(V{1}, V{2}, {.color = red, .width = 0.5f, .alpha = 0.5f});
                a.bar(V{3}, V{3}, {.color = blue, .width = 2, .alpha = 0.5f});
            } else {
                a.bar(V{1, 3}, V{2, 3}, {.color = Color::Black, .alpha = 0.5f,
                                         .widths = {0.5, 2}, .colors = {red, blue}});
            }
        }

        // Compare the actual colored elements (rectangles, polygons or sectors),
        // not ids, layout groups or the order of disjoint faces.
        std::vector<std::string> faces(const std::string& svg) {
            std::vector<std::string> out;
            for (auto pos = svg.find('<'); pos != std::string::npos; pos = svg.find('<', pos + 1)) {
                const auto el = svg.substr(pos, svg.find('>', pos) - pos);
                if (el.find("fill=\"rgb(255,0,0)\"") != std::string::npos ||
                    el.find("fill=\"rgb(0,0,255)\"") != std::string::npos) out.push_back(el);
            }
            std::sort(out.begin(), out.end());
            return out;
        }

        // A bar's own color reaches the GPU as a vertex attribute, an object's as
        // a uniform: on a plane, llvmpipe blends the two up to one level apart.
        bool within_one_level(const RgbaImage& a, const RgbaImage& b) {
            return a.width == b.width && a.pixels.size() == b.pixels.size()
                   && std::equal(a.pixels.begin(), a.pixels.end(), b.pixels.begin(),
                                 [](int x, int y) { return std::abs(x - y) <= 1; });
        }

        void compare(Figure& actual, Figure& ref, const std::string& label, bool one_level = false) {
            SvgExportOptions options;
            options.vectorize(); // 3D groups otherwise default to raster images.
            const auto got = faces(actual.render_svg(options, side, side).svg);
            check(got.size() >= 2 && got == faces(ref.render_svg(options, side, side).svg),
                  label + ": SVG faces have the two absolute widths, colors and opacities");
            const auto a = actual.render_rgba({}, side, side), b = ref.render_rgba({}, side, side);
            check(one_level ? within_one_level(a, b) : same_render(a, b),
                  label + ": GL fills and outlines match the two scalar bars");
        }

        bool limits(Range r) { return std::abs(r.lo - 0.5875) < 1e-9 && std::abs(r.hi - 4.1625) < 1e-9; }

        // Keep both the renderer and the frame key: a changed column must
        // invalidate the upload even with the same count, centers and view.
        template<class Target>
        void cache_checks(Figure& f, Target& a, const std::string& label) {
            GLContext ctx({.width = side, .height = side, .title = "bars", .visible = false});
            RenderDevice dev;
            DataRenderer held;
            auto render = [&](DataRenderer& renderer) {
                auto fs = snapshot(f);
                fs.data_generation = 1;
                return render_figure_rgba(dev, renderer, fs, side, side);
            };
            auto before = render(held);
            if constexpr (std::is_same_v<Target, PolarAxes>) {
                const auto uploads = PolarRenderer::uploads();
                render(held);
                check(uploads == PolarRenderer::uploads(), "polar: unused NaN scalar width does not defeat caching");
            }
            auto d = a.bar_data(0);
            auto update = [&](const std::string& field) {
                a.set_bar_data(0, d);
                DataRenderer fresh;
                auto current = render(held);
                check(render_differs(before, current) && same_render(current, render(fresh)),
                      label + ": held renderer refreshes " + field);
                before = std::move(current);
            };
            d.colors = {blue, red};
            update("colors");
            d.widths[0] = 1.5;
            update("widths");
            d.colors.clear();
            update("uniform fill");
        }

        void negative_scalar_checks() {
            auto f = Figure::create(), ref = Figure::create();
            auto a = f->add_subplot(1, 1, 1), b = ref->add_subplot(1, 1, 1);
            a->bar(V{3}, V{2}, {.width = -0.8f});
            b->bar(V{3}, V{2}, {.width = 0.8f});
            check(a->xlim().lo == b->xlim().lo && a->xlim().hi == b->xlim().hi,
                  "bar: a negative scalar width has the positive one's limits");
            auto pf = Figure::create(), pref = Figure::create();
            pf->add_subplot_polar(1, 1, 1)->bar(V{1}, V{2}, {.color = blue, .width = -1});
            pref->add_subplot_polar(1, 1, 1)->bar(V{1}, V{2}, {.color = blue, .width = 1});
            const auto got = faces(pf->render_svg({}, side, side).svg);
            check(!got.empty() && got == faces(pref->render_svg({}, side, side).svg),
                  "polar: a negative scalar width draws the same SVG sector");
        }

        void polar_overlap_checks() {
            // Two overlapping sectors cut at rmin, separated by a skipped row.
            // Independent plots give each sector its own stencil pass.
            auto render = [](bool separate, std::vector<Color> colors) {
                auto f = Figure::create();
                auto a = f->add_subplot_polar(1, 1, 1);
                a->set_rlim(1, 4);
                if (separate) {
                    a->bar(V{1}, V{3}, {.color = red, .width = 2, .linewidth = 0});
                    a->bar(V{2}, V{3}, {.color = colors.back(), .width = 2, .linewidth = 0});
                } else {
                    a->bar(V{1, 1.5, 2}, V{3, 3, 3}, {.color = red, .linewidth = 0,
                                                      .widths = {2, NAN, 2}, .colors = std::move(colors)});
                }
                return f->render_rgba({}, side, side);
            };
            const auto ref = render(true, {red, blue, red});
            check(same_render(render(false, {red, blue, red}), ref), "polar: bars with their own colors composite one by one");
            constexpr Color faint_blue{0, 0, 1, 0.5f};
            check(same_render(render(false, {red, blue, faint_blue}), render(true, {red, blue, faint_blue})),
                  "polar: per-bar alpha composites in row order across a gap");
        }

        std::array<int, 3> rgb_at(const RgbaImage& im, float px, float py) {
            const auto at = (static_cast<std::size_t>(py) * im.width + static_cast<std::size_t>(px)) * 4;
            return {im.pixels[at], im.pixels[at + 1], im.pixels[at + 2]};
        }
        bool reddish(const std::array<int, 3>& c) { return c[0] > c[1] + 50 && c[0] > c[2] + 50; }

        void uniform_polar_overlap_checks() {
            for (const V& widths : {V{}, V{2, 2}}) {
                auto f = Figure::create();
                auto a = f->add_subplot_polar(1, 1, 1);
                a->set_rlim(0, 4);
                a->bar(V{1, 2}, V{3, 3}, {.color = red, .width = 2, .linewidth = 0, .widths = widths});
                const auto fs = snapshot(*f);
                const auto m = polar_map(*fs.axes[0].snappolar());
                const auto tr = compute_figure_layout(fs, side, side).cells[0].tr;
                const auto im = f->render_rgba({}, side, side);
                const auto at = [&](double t) {
                    return rgb_at(im, tr.to_px(m.unit_x(t, 2.3)), tr.to_py(m.unit_y(t, 2.3)));
                };
                check(reddish(at(0.5)) && at(0.5) == at(1.3), "polar: one color blends once where bars overlap");
            }
        }

        void reversed_zoom_checks() {
            for (const bool reversed : {false, true}) {
                auto f = Figure::create();
                auto a = f->add_subplot(1, 1, 1);
                a->bar(V{0, 1e9}, V{2, 2}, {.color = Color::Red, .linewidth = 0, .widths = {0.5, 2}});
                a->set_xlim(reversed ? 1 : -1, reversed ? -1 : 1);
                const auto tr = compute_figure_layout(snapshot(*f), side, side).cells[0].tr;
                const auto im = f->render_rgba({}, side, side);
                check(reddish(rgb_at(im, tr.to_px(0.13), tr.to_py(0.9))) && !reddish(rgb_at(im, tr.to_px(0.4), tr.to_py(0.9))),
                      reversed ? "bar: a narrow bar far from the others survives a reversed deep zoom"
                               : "bar: a narrow bar far from the others survives a deep zoom");
            }
        }

        void nan_base_checks() {
            const double nan = std::numeric_limits<double>::quiet_NaN();
            for (const auto lying : {Orientation::Vertical, Orientation::Horizontal}) {
                const auto count = [&](auto add) {
                    auto f = Figure::create();
                    add(*f, BarOptions{.color = red, .orientation = lying, .bottom = {1, nan}});
                    SvgExportOptions options;
                    options.vectorize();
                    const auto svg = f->render_svg(options, side, side).svg;
                    return svg.find("nan") == std::string::npos ? faces(svg).size() : std::size_t{0};
                };
                const auto flat = count([](Figure& f, const BarOptions& o) {
                    f.add_subplot(1, 1, 1)->bar(V{1, 3}, V{2, 3}, o);
                });
                const auto plane = count([](Figure& f, const BarOptions& o) {
                    f.add_subplot3d(1, 1, 1)->plane(PlaneOrientation::XY, 0)->bar(V{1, 3}, V{2, 3}, o);
                });
                check(flat == 1, "bar: a NaN base leaves no rectangle in SVG");
                check(plane > 0, "plane: a NaN base writes no NaN into SVG");
            }
        }

        void geometry_checks() {
            {
                auto f = Figure::create(), ref = Figure::create();
                auto a = f->add_subplot(1, 1, 1);
                plot(*a, false);
                plot(*ref->add_subplot(1, 1, 1), true);
                check(limits(a->xlim()), "bar: category extent 0.75..4 plus 5% padding");
                compare(*f, *ref, "bar");
                auto fs = snapshot(*f);
                const auto tr = compute_figure_layout(fs, side, side).cells[0].tr;
                auto& s = *fs.axes[0].snap2d();
                auto hit = [&](double x) { return find_pick(s, tr, tr.to_px(x), tr.to_py(1)); };
                check(hit(3.9) && !hit(1.4), "bar: hover inside wide and outside narrow bar");
                s.bars[0].widths = V{5, 2};
                const auto overlap = hit(2.5);
                check(overlap && overlap->element == 1, "bar: last overlapping bar wins");
                a->set_bar_data(0, BarData{{100, 1, 3}, {100, 2, 3}, {}, {NAN, 0.5, 2}, {blue, red, blue}});
                check(limits(a->xlim()) && a->ylim().hi < 4, "bar: a NaN width is a gap on both axes");
                compare(*f, *ref, "bar after leading NaN width");
                a->set_bar_data(0, BarData{{100, 1, 3}, {NAN, 2, 3}, {1000, 0, 0}, {1, 0.5, 2}, {blue, red, blue}});
                check(limits(a->xlim()) && a->ylim().hi < 4, "bar: a NaN height is a gap on both axes");
                compare(*f, *ref, "bar after leading NaN height");
            }
            {
                auto f = Figure::create();
                auto a = f->add_subplot(1, 1, 1);
                a->set_xlim(0, 5);
                plot(*a, false);
                cache_checks(*f, *a, "bar");
            }
            {
                auto f = Figure::create(), ref = Figure::create();
                auto a = f->add_subplot(1, 1, 1), b = ref->add_subplot(1, 1, 1);
                constexpr auto across = Orientation::Horizontal;
                a->bar(V{1, 3}, V{2, -3}, {.orientation = across, .bottom = {1}, .widths = {0.5, 2},
                                           .colors = {red, blue}});
                b->bar(V{1}, V{2}, {.color = red, .orientation = across, .bottom = {1}, .width = 0.5f});
                b->bar(V{3}, V{-3}, {.color = blue, .orientation = across, .bottom = {1}, .width = 2});
                check(limits(a->ylim()), "horizontal bar: unequal edges along y");
                compare(*f, *ref, "horizontal bar with left and negative length");
            }
            {
                auto f = Figure::create(), ref = Figure::create();
                auto a = f->add_subplot3d(1, 1, 1);
                plot(*a->plane(PlaneOrientation::XY, 0), false);
                plot(*ref->add_subplot3d(1, 1, 1)->plane(PlaneOrientation::XY, 0), true);
                check(limits(a->xlim()), "plane: category limits include the unequal edges");
                compare(*f, *ref, "plane", true);
                const auto fs = snapshot(*f);
                const auto fl = compute_figure_layout(fs, side, side);
                const auto& proj = fl.cells[0].box3d->proj;
                const auto hit = [&](double x) {
                    const auto pt = proj.project(x, 1, 0);
                    return find_pick3d(*fs.axes[0].snap3d(), proj, pt.x, pt.y);
                };
                check(hit(3.9) && !hit(1.4), "plane: hover respects both widths through projection");
            }
            {
                auto f = Figure::create(), ref = Figure::create();
                auto a = f->add_subplot_polar(1, 1, 1);
                a->bar(V{1, 3}, V{2, 3}, {.color = Color::Black, .width = NAN, .alpha = 0.5f,
                                          .widths = {0.5, 2}, .colors = {red, blue}});
                plot(*ref->add_subplot_polar(1, 1, 1), true);
                compare(*f, *ref, "polar");
                cache_checks(*f, *a, "polar");
                a->set_bar_data(0, BarData{{1, 3, 4}, {2, 3, 100}, {}, {0.5, 2, NAN}, {}});
                check(a->rlim().hi >= 3 && a->rlim().hi < 4, "polar: r limits ignore gaps");
                const auto fs = snapshot(*f);
                const auto& s = *fs.axes[0].snappolar();
                const auto m = polar_map(s);
                const auto tr = compute_figure_layout(fs, side, side).cells[0].tr;
                const auto hit = [&](double t) {
                    return find_pick(s, tr, tr.to_px(m.unit_x(t, 1)), tr.to_py(m.unit_y(t, 1)));
                };
                check(hit(3.9) && !hit(1.4), "polar: hover uses radians and skips the gap");
            }
        }
    }

    void test_bar_widths() {
        std::printf("\n[per-bar widths and colors]\n");
        data_checks();
        gap_checks();
        negative_scalar_checks();
        polar_overlap_checks();
        uniform_polar_overlap_checks();
        reversed_zoom_checks();
        nan_base_checks();
        geometry_checks();
    }
}
