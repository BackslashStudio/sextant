// Heatmaps on every axis scale, and heatmap_rec() (cells of any size): GL
// pixels where the layout's transform puts the cell edges, clipping at <= 0 on
// a log axis, the SVG's per-cell rects and raster, limits, picks, read-back
// and the refusals. Part of sextant_layout_test; see layout_test.h.
#include "layout_test.h"
#include "heatmap_pixels.h"
#include "figure_edits.h"
#include "figure_impl.h"

namespace lt {
    using namespace sextant;

    namespace {
        constexpr int W = 400, H = 300;

        AxisScale log10s() { return make_axis_scale(Scale::Log, {}); }
        AxisScale symlog() { return make_axis_scale(Scale::Symlog, {}); }

        FigureSnapshot one_axes(RenderSnapshot s) {
            FigureSnapshot fs;
            FigureAxesSnapshot fa;
            fa.slot = AxesSlot{1, 1, 1};
            fa.snap = std::move(s);
            fs.axes.push_back(std::move(fa));
            return fs;
        }

        // Fixed limits and scales, a grey plot area (so a transparent cell shows).
        RenderSnapshot limits(double x0, double x1, double y0, double y1, AxisScale xs, AxisScale ys) {
            RenderSnapshot s;
            s.xmin = x0;
            s.xmax = x1;
            s.ymin = y0;
            s.ymax = y1;
            s.xlim_auto = s.ylim_auto = false;
            s.xscale = xs;
            s.yscale = ys;
            s.axes_style.background = {0.5f, 0.5f, 0.5f, 1.0f};
            return s;
        }

        // One row of values 0, 0.5, 1, ... through viridis, so each cell has its own colour.
        HeatmapPlot row_of(std::vector<float> v, Range xr, Range yr) {
            const int n = static_cast<int>(v.size());
            return make_heatmap(1, n, [v](int, int c) { return v[static_cast<std::size_t>(c)]; }, {}, xr, yr);
        }

        HeatmapPlot with_edges(HeatmapPlot hp, std::vector<double> xe, std::vector<double> ye) {
            hp.xrange = {xe.front(), xe.back()};
            hp.yrange = {ye.front(), ye.back()};
            hp.x_edges = std::move(xe);
            hp.y_edges = std::move(ye);
            return hp;
        }

        struct Probe {
            RgbaImage im;
            CoordTransform tr;
            const std::uint8_t* at(float x, float y) const {
                static const std::uint8_t none[4] = {0, 0, 0, 0};
                const int ix = static_cast<int>(x), iy = static_cast<int>(y);
                if (ix < 0 || iy < 0 || ix >= im.width || iy >= im.height) return none;
                return &im.pixels[(static_cast<std::size_t>(iy) * im.width + ix) * 4];
            }
        };

        bool is(const std::uint8_t* p, const std::uint8_t* c) {
            return std::abs(p[0] - c[0]) <= 2 && std::abs(p[1] - c[1]) <= 2 && std::abs(p[2] - c[2]) <= 2;
        }

        bool throws(const auto& f) {
            try {
                f();
            } catch (const std::invalid_argument&) {
                return true;
            }
            return false;
        }

        std::size_t count(const std::string& hay, const std::string& needle) {
            std::size_t n = 0;
            for (std::size_t at = hay.find(needle); at != std::string::npos; at = hay.find(needle, at + 1)) ++n;
            return n;
        }
    } // namespace

    void test_heatmap_scale() {
        std::printf("\n[heatmaps on every scale; heatmap_rec]\n");

        // ---- The mesh accessors.
        {
            const HeatmapPlot up = with_edges(row_of({0, 0, 0}, {0, 1}, {0, 1}), {1, 10, 100, 1000}, {0, 1});
            check(up.mesh() && up.x_edge(2) == 100.0 && up.x_at(1.5) == 55.0 && up.x_at(3.0) == 1000.0,
                  "mesh: x_at() is linear within a cell, x_edge() exact");
            check(up.col_at(55.0) == 1.5 && up.col_at(1000.0) == 3.0 && up.col_at(0.0) < 0.0,
                  "mesh: col_at() is its inverse, past either end too");
            const HeatmapPlot down = with_edges(row_of({0, 0, 0}, {0, 1}, {0, 1}), {1000, 100, 10, 1}, {0, 1});
            check(down.col_at(55.0) == 1.5 && down.col_at(1000.0) == 0.0 && down.col_at(0.5) > 3.0,
                  "mesh: and for decreasing edges");
            const HeatmapPlot even = row_of({0, 0, 0}, {0, 3}, {0, 1});
            check(!even.mesh() && even.x_edge(3) == 3.0 && even.x_edge(1) == 1.0, "mesh: an even grid's edges");
        }

        // ---- GL: cell edges where the transform puts them.
        const std::vector<float> three{0.0f, 0.5f, 1.0f};
        RenderSnapshot log_even = limits(1.0, 1000.0, 0.0, 1.0, log10s(), AxisScale{});
        log_even.heatmaps.push_back(row_of(three, {1.0, 1000.0}, {0.0, 1.0}));
        RenderSnapshot log_rec = limits(1.0, 1000.0, 0.0, 1.0, log10s(), AxisScale{});
        log_rec.heatmaps.push_back(with_edges(row_of(three, {0, 1}, {0, 1}), {1, 10, 100, 1000}, {0, 1}));
        RenderSnapshot lin_rec = limits(0.0, 1.0, 0.0, 1.0, AxisScale{}, AxisScale{});
        lin_rec.heatmaps.push_back(with_edges(make_heatmap(2, 1, [](int r, int) { return r == 0 ? 0.0f : 1.0f; }, {}),
                                              {0, 1}, {0, 0.2, 1}));
        RenderSnapshot clip = limits(0.5, 10.0, 0.0, 1.0, log10s(), AxisScale{});
        {
            std::vector<float> v(11, 1.0f);
            v[0] = 0.0f;
            v[1] = 0.5f;
            clip.heatmaps.push_back(row_of(v, {-1.0, 10.0}, {0.0, 1.0}));
        }
        RenderSnapshot sym = limits(-100.0, 100.0, -100.0, 100.0, symlog(), symlog());
        sym.heatmaps.push_back(make_heatmap(2, 2, [](int r, int c) { return 0.25f + 0.5f * static_cast<float>(r * 2 + c) / 3.0f; },
                                            {}, Range{-100.0, 100.0}, Range{-100.0, 100.0}));

        std::vector<Probe> probes;
        {
            GLContext ctx({.width = W, .height = H, .title = "layout_test", .visible = false});
            RenderDevice dev;
            DataRenderer data;
            unsigned long long gen = 0;
            for (const RenderSnapshot* s : {&log_even, &log_rec, &lin_rec, &clip, &sym}) {
                FigureSnapshot fs = one_axes(*s);
                fs.generation = fs.data_generation = ++gen;
                probes.push_back({render_figure_rgba(dev, data, fs, W, H),
                                  compute_figure_layout(fs, W, H).cells[0].tr});
            }
            FigureSnapshot fs = one_axes(log_rec);
            fs.generation = fs.data_generation = ++gen;
            export_figure_png(dev, data, fs, "heatmap_scale_rec.png", W, H, 1);
            export_figure_svg(fs, "heatmap_scale_rec.svg", W, H);
        }

        {
            const Probe& p = probes[0];
            const HeatmapPixels px(log_even.heatmaps[0]);
            std::uint8_t c[3][4];
            for (int k = 0; k < 3; ++k) px.rgba(static_cast<std::size_t>(k), c[k]);
            const float y = p.tr.to_py(0.5);
            const float e1 = p.tr.to_px(334.0), e2 = p.tr.to_px(667.0);
            check(is(p.at(e1 - 2.0f, y), c[0]) && is(p.at(e1 + 2.0f, y), c[1])
                      && is(p.at(e2 - 2.0f, y), c[1]) && is(p.at(e2 + 2.0f, y), c[2]),
                  "GL: an even heatmap on a log axis has its edges where the scale puts them");
            check(is(p.at(p.tr.to_px(10.0), y), c[0]) && e2 - e1 < 0.15f * p.tr.pw,
                  "GL: so its first cell fills most of the frame");
        }
        {
            const Probe& p = probes[1];
            const HeatmapPixels px(log_rec.heatmaps[0]);
            std::uint8_t c[3][4];
            for (int k = 0; k < 3; ++k) px.rgba(static_cast<std::size_t>(k), c[k]);
            const float y = p.tr.to_py(0.5);
            bool ok = true;
            for (int k = 0; k < 3; ++k) {
                const double lo = std::pow(10.0, k), hi = std::pow(10.0, k + 1);
                ok = ok && is(p.at(p.tr.to_px(lo) + 2.0f, y), c[k]) && is(p.at(p.tr.to_px(hi) - 2.0f, y), c[k]);
            }
            check(ok, "GL: heatmap_rec with log-spaced edges: each cell between its edges");
            check(std::abs((p.tr.to_px(10.0) - p.tr.to_px(1.0)) - (p.tr.to_px(1000.0) - p.tr.to_px(100.0))) < 0.5f,
                  "GL: and the cells are even on the log axis");
        }
        {
            const Probe& p = probes[2];
            const HeatmapPixels px(lin_rec.heatmaps[0]);
            std::uint8_t lo[4], hi[4];
            px.rgba(0, lo);
            px.rgba(1, hi);
            const float x = p.tr.to_px(0.5), e = p.tr.to_py(0.2);
            check(is(p.at(x, e + 2.0f), lo) && is(p.at(x, e - 2.0f), hi),
                  "GL: heatmap_rec on linear axes: row 0 from the first y edge to the second");
        }
        {
            const Probe& p = probes[3];
            const HeatmapPixels px(clip.heatmaps[0]);
            std::uint8_t c0[4], c1[4];
            px.rgba(0, c0);
            px.rgba(1, c1);
            const float y = p.tr.to_py(0.5);
            bool none = true;
            for (int x = static_cast<int>(p.tr.px); x < static_cast<int>(p.tr.px + p.tr.pw); ++x)
                none = none && !is(p.at(static_cast<float>(x), y), c0);
            check(none, "GL: on a log axis a cell at or below 0 is not drawn");
            check(is(p.at(p.tr.px + 2.0f, y), c1) && is(p.at(p.tr.to_px(1.0) - 2.0f, y), c1),
                  "GL: and a cell from 0 draws its part above 0, from the frame's edge");
        }
        {
            const Probe& p = probes[4];
            const HeatmapPlot& hp = sym.heatmaps[0];
            const HeatmapPixels px(hp);
            bool ok = true;
            for (int r = 0; r < 2; ++r)
                for (int col = 0; col < 2; ++col) {
                    std::uint8_t c[4];
                    px.rgba(static_cast<std::size_t>(col * 2 + r), c);
                    const double x = col == 0 ? -0.5 : 0.5, y = r == 0 ? -0.5 : 0.5;
                    ok = ok && is(p.at(p.tr.to_px(x), p.tr.to_py(y)), c)
                         && is(p.at(p.tr.to_px(x * 150.0), p.tr.to_py(y * 150.0)), c);
                }
            check(ok, "GL: symlog on both axes: each cell meets 0 where the scale puts it");
        }

        // ---- SVG.
        {
            const CoordTransform tr = probes[0].tr;
            const std::string svg = render_figure_svg(one_axes(log_even), W, H);
            char buf[64];
            std::snprintf(buf, sizeof(buf), "<rect x=\"%g\"", std::min(tr.to_px(334.0), tr.to_px(667.0)));
            check(count(svg, "shape-rendering=\"crispEdges\"") == 1 && svg.find(buf) != std::string::npos
                      && count(svg, "<image") == 0,
                  "SVG: a small heatmap on a log axis is one rect per cell, at the transform's edges");

            RenderSnapshot big = limits(1.0, 1000.0, 0.0, 1.0, log10s(), AxisScale{});
            big.heatmaps.push_back(make_heatmap(50, 100, [](int r, int c) { return static_cast<float>((r + c) % 7) / 6.0f; },
                                                {}, Range{1.0, 1000.0}, Range{0.0, 1.0}));
            const std::string bs = render_figure_svg(one_axes(big), W, H);
            std::snprintf(buf, sizeof(buf), "width=\"%d\"", static_cast<int>(std::ceil(tr.px + tr.pw)) - static_cast<int>(std::floor(tr.px)));
            check(count(bs, "<image") == 1 && count(bs, "crispEdges") == 0 && bs.find(buf) != std::string::npos,
                  "SVG: over the cell cap, one <image> at the plot area's pixel size");

            RenderSnapshot lin = limits(0.0, 3.0, 0.0, 1.0, AxisScale{}, AxisScale{});
            lin.heatmaps.push_back(row_of(three, {0.0, 3.0}, {0.0, 1.0}));
            const std::string ls = render_figure_svg(one_axes(lin), W, H);
            check(count(ls, "<image") == 1 && count(ls, "crispEdges") == 0,
                  "SVG: an even heatmap on linear axes is still one affine <image>");

            RenderSnapshot nan = log_rec;
            nan.heatmaps[0].data.mut()[1] = std::numeric_limits<float>::quiet_NaN();
            const std::string ns = render_figure_svg(one_axes(nan), W, H);
            const std::size_t g = ns.find("crispEdges");
            check(g != std::string::npos && count(ns.substr(g, ns.find("</g>", g) - g), "<rect") == 2,
                  "SVG: a NaN cell has no rect");
        }

        // ---- Limits, through the public API.
        {
            auto fig = Figure::create();
            auto ax = fig->add_subplot(1, 1, 1);
            ax->set_xscale(Scale::Log);
            ax->heatmap(std::vector<double>(10, 0.5), {0.0, 10.0}, {0.0, 1.0}, 10, 1);
            const Range x = ax->xlim();
            check(x.lo == 1.0 && x.hi == 10.0, "limits: on a log axis, the cells it can place, unpadded");

            auto ax2 = Figure::create()->add_subplot(1, 1, 1);
            const std::vector<double> xe{1, 10, 100}, ye{-1, 0, 5};
            ax2->heatmap_rec(std::vector<double>{0, 2, 1, 3}, xe, ye);
            check(ax2->xlim().lo == 1.0 && ax2->xlim().hi == 100.0 && ax2->ylim().lo == -1.0 && ax2->ylim().hi == 5.0,
                  "limits: a heatmap_rec's extent, first edge to last");
        }

        // ---- Picks.
        {
            RenderSnapshot s = log_rec;
            const CoordTransform tr{1.0, 1000.0, 0.0, 1.0, 0.0f, 0.0f, 300.0f, 100.0f, 300.0f, 100.0f, log10s(), AxisScale{}};
            const auto mid = find_pick(s, tr, tr.to_px(50.0), tr.to_py(0.5));
            const auto end = find_pick(s, tr, tr.to_px(900.0), tr.to_py(0.5));
            check(mid && mid->kind == PickKind::Heatmap && mid->row == 1 && mid->col == 0
                      && end && end->row == 2,
                  "pick: a heatmap_rec's cell by its edges, on a log axis");
            check(mid && format_pick(s, *mid).rfind("x=55, y=0.5,", 0) == 0, "pick: hover names the cell centre");
        }

        // ---- API: read-back, set data, refusals.
        {
            auto fig = Figure::create();
            auto ax = fig->add_subplot(1, 1, 1);
            const std::vector<double> v{0, 1, 2, 3, 4, 5};
            const std::vector<double> xe{0, 1, 3, 7}, ye{10, 5, 0};
            ax->heatmap_rec(v, xe, ye, {.cmap = Colormap::Magma, .vmax = 5.0f});
            ax->heatmap(v, {0, 3}, {0, 2}, 3, 2);
            check(ax->heatmap_count() == 2, "api: a heatmap_rec counts as a heatmap");
            const HeatmapData d = ax->heatmap_data(0);
            check(d.x_edges == xe && d.y_edges == ye && d.xrange.lo == 0.0 && d.xrange.hi == 7.0
                      && d.yrange.lo == 10.0 && d.yrange.hi == 0.0 && d.nx == 3 && d.ny == 2 && d.data == v,
                  "api: read-back has the edges, and the ranges are the first and last");
            check(ax->heatmap_data(1).x_edges.empty() && ax->heatmap_data(1).y_edges.empty(),
                  "api: an even grid reads back no edges");

            check(!throws([&] { ax->set_heatmap_data(0, d); }), "set data: a read-back round-trips");
            HeatmapData wider = d;
            wider.nx = 4;
            wider.data.assign(8, 1.0);
            wider.x_edges = {0, 1, 2, 3, 4};
            wider.xrange = {99, 100};
            ax->set_heatmap_data(0, wider);
            const HeatmapData w2 = ax->heatmap_data(0);
            check(w2.nx == 4 && w2.x_edges.size() == 5 && w2.xrange.hi == 4.0,
                  "set data: new edges reshape it; xrange is not read");
            check(throws([&] { ax->set_heatmap_data(0, v, {0, 3}, {0, 2}, 3, 2); }),
                  "set data: the span form is refused on a heatmap_rec");
            HeatmapData no_edges = w2;
            no_edges.x_edges.clear();
            no_edges.y_edges.clear();
            check(throws([&] { ax->set_heatmap_data(0, no_edges); }), "set data: and edges are required");
            HeatmapData even = ax->heatmap_data(1);
            even.x_edges = {0, 1, 2, 3};
            even.y_edges = {0, 1, 2};
            check(throws([&] { ax->set_heatmap_data(1, even); }), "set data: an even grid takes no edges");
            HeatmapData bad = w2;
            bad.x_edges = {0, 1, 1, 3, 4};
            check(throws([&] { ax->set_heatmap_data(0, bad); }) && ax->heatmap_data(0).x_edges == w2.x_edges,
                  "set data: bad edges throw and change nothing");

            // Every field of a refused mesh update is left alone, not only x_edges.
            HeatmapData short_y = w2;
            short_y.nx = 5;
            short_y.data.assign(10, 2.0);
            short_y.x_edges = {0, 1, 2, 3, 4, 5};
            short_y.y_edges = {0, 1};
            check(throws([&] { ax->set_heatmap_data(0, short_y); }), "set data: a wrong y edge count throws");
            const HeatmapData kept = ax->heatmap_data(0);
            check(kept.nx == w2.nx && kept.ny == w2.ny && kept.data == w2.data && kept.x_edges == w2.x_edges
                      && kept.y_edges == w2.y_edges && kept.xrange.lo == w2.xrange.lo
                      && kept.xrange.hi == w2.xrange.hi && kept.yrange.lo == w2.yrange.lo
                      && kept.yrange.hi == w2.yrange.hi,
                  "set data: and sizes, data, ranges and both edge lists are as they were");

            // A heatmap_rec()'s y index 0 is at its first y edge: origin stays "lower".
            HeatmapOptions up = ax->heatmap_options(0);
            up.origin = "upper";
            check(throws([&] { ax->set_heatmap_options(0, up); }) && ax->heatmap_options(0).origin == "lower",
                  "options: origin \"upper\" on a heatmap_rec throws and changes nothing");
            up.origin = "lower";
            up.cmap = Colormap::Viridis;
            check(!throws([&] { ax->set_heatmap_options(0, up); }) && ax->heatmap_options(0).cmap == Colormap::Viridis,
                  "options: \"lower\" is accepted");
            HeatmapOptions even_up = ax->heatmap_options(1);
            even_up.origin = "upper";
            check(!throws([&] { ax->set_heatmap_options(1, even_up); }) && ax->heatmap_options(1).origin == "upper",
                  "options: an even grid still takes \"upper\"");
            {
                auto fig3 = Figure::create();
                auto ax3 = fig3->add_subplot3d(1, 1, 1);
                auto pl = ax3->plane(PlaneOrientation::XY, 0.0);
                pl->heatmap_rec(v, xe, ye);
                HeatmapOptions po = pl->heatmap_options(0);
                po.origin = "upper";
                check(throws([&] { pl->set_heatmap_options(0, po); }) && pl->heatmap_options(0).origin == "lower",
                      "options: and on a plane's heatmap_rec");
            }
            {
                // An appearance edit carrying "upper" (made for an even grid, say) that lands on a
                // heatmap_rec(): the rest applies, the origin stays "lower".
                const FigureSnapshot fs = detail::FigureAccess::impl(*fig).build_figure_snapshot();
                RenderSnapshot s = std::get<RenderSnapshot>(fs.axes[0].snap);
                for (const int k : {0, 1}) {
                    HeatmapOptions o = s.heatmaps[static_cast<std::size_t>(k)].opts;
                    o.origin = "upper";
                    o.cmap = Colormap::Inferno;
                    PlotStyleEdit e;
                    e.plot_index = k;
                    e.opts = o;
                    apply_plot_style_edit(s, e);
                }
                check(s.heatmaps[0].opts.origin == "lower" && s.heatmaps[0].opts.cmap == Colormap::Inferno,
                      "edit: an appearance edit keeps a heatmap_rec's origin \"lower\", the rest applies");
                check(s.heatmaps[1].opts.origin == "upper", "edit: and an even grid takes the edit's origin");
            }

            const std::vector<double> nan_edges{0, std::nan(""), 2, 3};
            check(throws([&] { ax->heatmap_rec(v, std::vector<double>{0}, ye); }),
                  "heatmap_rec: a wrong x edge count throws");
            check(throws([&] { ax->heatmap_rec(v, xe, std::vector<double>{}); }),
                  "heatmap_rec: a wrong y edge count throws");
            check(throws([&] { ax->heatmap_rec(v, std::vector<double>{0, 2, 1, 3}, ye); }),
                  "heatmap_rec: edges out of order throw");
            check(throws([&] { ax->heatmap_rec(v, nan_edges, ye); }), "heatmap_rec: a NaN edge throws");
            check(throws([&] { ax->heatmap_rec(std::vector<double>(5, 0.0), xe, ye); }),
                  "heatmap_rec: too little data throws");
            check(throws([&] { ax->heatmap(v, {0, 3}, {0, 2}, 3, 0); }), "heatmap: ny must be positive");
            check(ax->heatmap_count() == 2, "heatmap_rec: and a refused call adds nothing");

            ax->heatmap_rec(v, xe, ye, {.colorbar = true});
            const ObjectId id = ax->last_object();
            check(ax->remove(id) && ax->heatmap_count() == 2, "heatmap_rec: removed by its id");
        }

        // ---- Contours on a mesh: crossings between cell centres.
        {
            auto ramp_x = [](std::vector<double> xe, double level) {
                HeatmapOptions o;
                o.contours = {level};
                const int n = static_cast<int>(xe.size()) - 1;
                return trace_contours(with_edges(make_heatmap(2, n, [](int, int c) { return static_cast<float>(c); }, o),
                                                 std::move(xe), {0, 1, 2}));
            };
            auto at_x = [](const ContourSet& set, double want) {
                bool ok = set.size() == 1 && set[0].x.size() == 2;
                for (std::size_t i = 0; ok && i < set[0].x.size(); ++i)
                    ok = std::fabs(set[0].x[i] - want) < 1e-4 * std::max(1.0, std::fabs(want));
                return ok;
            };
            // Centres 0.5, 2, 5: level 1.5 halfway from 2 to 5 (x_at() would give the edge, 3).
            const ContourSet uneven = ramp_x({0, 1, 3, 7}, 1.5);
            check(at_x(uneven, 3.5), "mesh contour: uneven edges cross halfway between the centres (3.5)");
            check(uneven.size() == 1 && std::fabs(uneven[0].y[0] - 0.5f) < 1e-6f
                      && std::fabs(uneven[0].y[1] - 1.5f) < 1e-6f,
                  "mesh contour: and runs from row centre to row centre");
            // Centres 5.5, 55, 550: level 0.5 at 30.25.
            check(at_x(ramp_x({1, 10, 100, 1000}, 0.5), 30.25), "mesh contour: log-spaced edges, linear between centres");
            // Descending edges: centres 5, 2, 0.5; level 1.5 at 1.25.
            check(at_x(ramp_x({7, 3, 1, 0}, 1.5), 1.25), "mesh contour: descending edges");

            HeatmapOptions o;
            o.contours = {1.0};
            const ContourSet ys = trace_contours(with_edges(
                make_heatmap(3, 2, [](int r, int) { return static_cast<float>(r); }, o), {0, 1, 2}, {0, 2, 3, 10}));
            check(ys.size() == 1 && std::fabs(ys[0].y[0] - 2.5f) < 1e-5f && std::fabs(ys[0].y[1] - 2.5f) < 1e-5f,
                  "mesh contour: along y, the level at row 1's centre (2.5)");

            // Drawn on a log axis: SVG polylines, the points placed through the scale.
            RenderSnapshot s = limits(1.0, 1000.0, 0.0, 2.0, log10s(), AxisScale{});
            HeatmapOptions so;
            so.contours = {0.5};
            s.heatmaps.push_back(with_edges(make_heatmap(2, 3, [](int, int c) { return static_cast<float>(c); }, so),
                                            {1, 10, 100, 1000}, {0, 1, 2}));
            const std::string svg = render_figure_svg(one_axes(s), W, H);
            const std::size_t pl = svg.find("<polyline");
            const std::size_t pts = svg.find("points=\"", pl);
            float x0 = -1.0f;
            if (pl != std::string::npos && pts != std::string::npos)
                x0 = std::strtof(svg.c_str() + pts + 8, nullptr);
            const float want = compute_figure_layout(one_axes(s), W, H).cells[0].tr.to_px(30.25);
            std::printf("  mesh contour on a log axis: SVG x %.2f, the scale's %.2f\n", x0, want);
            check(count(svg, "<polyline") == 1 && std::fabs(x0 - want) < 0.6f,
                  "mesh contour: SVG on a log axis, one polyline at the scale's pixel");

            // Through the public API: levels sorted, a non-finite one refused.
            auto fig = Figure::create();
            auto ax = fig->add_subplot(1, 1, 1);
            const std::vector<double> v = {0, 1, 2, 3, 4, 5}, xe = {0, 1, 3, 7}, ye = {0, 1, 2};
            ax->heatmap_rec(v, xe, ye, {.contours = {3.0, 1.0, 3.0}, .contour_labels = true});
            check(throws([&] { ax->heatmap_rec(v, xe, ye, {.contours = {1.0, std::nan("")}}); })
                      && ax->heatmap_count() == 1,
                  "heatmap_rec: a non-finite contour level throws and adds nothing");
            const FigureSnapshot fs = detail::FigureAccess::impl(*fig).build_figure_snapshot();
            const HeatmapOptions& got = std::get<RenderSnapshot>(fs.axes[0].snap).heatmaps[0].opts;
            check(got.contours == std::vector<double>{1.0, 3.0} && got.contour_labels,
                  "heatmap_rec: contour levels sorted and de-duplicated, the style copied");
        }

        // A 3 x 2 ramp along x: one vertical line through both y centres.
        {
            auto fig = Figure::create();
            fig->axes()->heatmap(std::vector<double>{0, 0, 1, 1, 2, 2}, {10, 40}, {-2, 2}, 3, 2,
                                 {.contours = {0.5}});
            const auto fs = detail::FigureAccess::impl(*fig).build_figure_snapshot();
            const auto lines = trace_contours(std::get<RenderSnapshot>(fs.axes[0].snap).heatmaps[0]);
            check(lines.size() == 1 && lines[0].x.size() == 2 && lines[0].x[0] == 20 && lines[0].x[1] == 20
                      && std::abs(lines[0].y[0] - lines[0].y[1]) == 2,
                  "heatmap: contours follow a non-square x-slowest field");
        }

        // ---- What a mesh does not take: origin, line edits.
        {
            HeatmapPlot hp = with_edges(make_heatmap(2, 2, [](int r, int c) { return static_cast<float>(r + c); }, {}),
                                        {0, 1, 3}, {0, 1, 2});
            RenderSnapshot t;
            t.heatmaps.push_back(hp);
            MatrixLineEdit e{MatrixLineEdit::Op::Insert, MatrixLineEdit::Axis::Col, 0, 1};
            check(!apply_plot_data_op(t, e) && t.heatmaps[0].cols == 2, "mesh: takes no row/column insert");
            PlotCellEdit ce;
            ce.kind = PlotKind::Heatmap;
            ce.plot_index = 0;
            ce.column = 0;
            ce.element = 3;
            ce.value = 9.0;
            check(apply_plot_data_op(t, ce) && t.heatmaps[0].data[3] == 9.0f, "mesh: but its cells edit");

            RenderSnapshot s;
            s.heatmaps.push_back(hp);
            s.heatmaps[0].opts.colorbar = true;
            check(find_colorbar_requests(s).size() == 1, "mesh: has a colorbar when asked");
        }

        // ---- Plane2D.
        {
            auto fig = Figure::create({.width = 400, .height = 400});
            auto ax3 = fig->add_subplot3d(1, 1, 1);
            auto pl = ax3->plane(PlaneOrientation::XY, 0.5);
            pl->heatmap_rec(std::vector<double>{0, 2, 1, 3}, std::vector<double>{0, 0.2, 1},
                            std::vector<double>{0, 0.7, 1});
            check(pl->heatmap_count() == 1 && pl->heatmap_data(0).x_edges.size() == 3,
                  "plane: heatmap_rec is a heatmap there too");

            FigureSnapshot fs = make_snapshot3d(1, 1, 1);
            RenderSnapshot3D* s = fs.axes[0].snap3d();
            PlaneSnapshot p = make_plane(PlaneOrientation::XY, 0.5, {0.0f, 0.5f, 0.5f, 1.0f}, 2, 2, {0, 1}, {0, 1});
            p.sheet.heatmaps[0] = with_edges(p.sheet.heatmaps[0], {0, 0.2, 1}, {0, 0.7, 1});
            s->planes.push_back(p);
            check(plane_image_matches(fs, 400, 400), "plane SVG: the affine image preserves a mesh's uneven edges");
            s->camera.projection = Projection::Perspective;
            check(plane_image_matches(fs, 400, 400), "plane SVG: the warped image preserves a mesh's uneven edges");
        }
    }
} // namespace lt
