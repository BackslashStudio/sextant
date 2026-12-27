// Statistics drawn through public plotting calls: bin membership,
// normalisation, empirical CDF and box plots, checked on the objects they add.
#include "layout_test.h"
#include "figure_impl.h"
#include "heatmap_tri_geometry.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>
#include <numeric>
#include <stdexcept>
#include <string>
#include <vector>

namespace lt {
    using namespace sextant;

    namespace {
        using V = std::vector<double>;
        constexpr double missing = std::numeric_limits<double>::quiet_NaN();
        constexpr double inf = std::numeric_limits<double>::infinity();

        bool close_to(const V& got, const V& expected) {
            return std::ranges::equal(got, expected, [](double a, double b) {
                return std::abs(a - b) < 1e-12;
            });
        }

        template<class F>
        bool rejected(F f) {
            try { f(); } catch (const std::invalid_argument&) { return true; }
            return false;
        }

        // matplotlib 3.11.2: plt.hist(x, bins, weights=w, density=d, cumulative=c)[0]
        void hist_numbers() {
            const V x{0, 1, 2, 2, 4, 5, 6}, edges{0, 1, 4, 6}, weights{1, 2, 3, 1, 2, 1, 2};
            struct Case {
                V edges, weights, counts, density, cumulative, cdf;
            };
            const Case cases[]{
                {{}, {}, {2, 2, 3}, {1./7, 1./7, 3./14}, {2, 4, 7}, {2./7, 4./7, 1}},
                {{}, weights, {3, 4, 5}, {.125, 1./6, 5./24}, {3, 7, 12}, {.25, 7./12, 1}},
                {edges, {}, {1, 3, 3}, {1./7, 1./7, 3./14}, {1, 4, 7}, {1./7, 4./7, 1}},
                {edges, weights, {1, 6, 5}, {1./12, 1./6, 5./24}, {1, 7, 12}, {1./12, 7./12, 1}},
            };
            for (const auto& c : cases) {
                auto ax = Figure::create()->add_subplot(1, 1, 1);
                HistOptions o{.edges = c.edges, .weights = c.weights};
                hist(*ax, x, 3, {.width = 0.5f}, o);
                o.density = true;
                hist(*ax, x, 3, {}, o);
                o.cumulative = true;
                hist(*ax, x, 3, {}, o);
                o.density = false;
                hist(*ax, x, 3, {}, o);
                const auto b = ax->bar_data(0);
                const auto d = ax->bar_data(1).height;
                const std::string label = std::string(c.edges.empty() ? "even" : "unequal") +
                                          (c.weights.empty() ? ": " : " weighted: ");
                check(close_to(b.height, c.counts), label + "interior edges go right and the last is included");
                check(close_to(d, c.density), label + "density per unit width");
                check(close_to(ax->bar_data(2).height, c.cdf), label + "accumulate mass, not density per unit width");
                check(close_to(ax->bar_data(3).height, c.cumulative), label + "cumulative counts");
                const V widths = c.edges.empty() ? V{2, 2, 2} : V{1, 3, 2};
                double area = 0;
                for (std::size_t i = 0; i < widths.size() && i < d.size(); ++i) area += widths[i] * d[i];
                check(std::abs(area - 1) < 1e-12, label + "density integrates to one regardless of bar gaps");
                if (!c.edges.empty())
                    check(close_to(b.x, {.5, 2.5, 5}) && close_to(b.widths, {.5, 1.5, 1}),
                          label + "width is a fraction of each bin, not the centre spacing");
            }
        }

        void membership() {
            auto a = Figure::create()->add_subplot(1, 1, 1);
            hist(*a, V{0, .3, .6, .7, 1}, 10);
            check(close_to(a->bar_data(0).height, {1, 0, 1, 0, 0, 1, 1, 0, 0, 1}),
                  "hist: decimal values just below numpy's rounded bin edges stay below");
            hist(*a, V{missing, -inf, 1, 2, 3, 100, inf}, 2, {},
                 {.density = true, .weights = {5, 6, 2, -1, 3, missing, 8}});
            check(close_to(a->bar_data(1).x, {1.5, 2.5}) && close_to(a->bar_data(1).height, {.5, .5}),
                  "hist: skip bad pairs for the extent and total; count negative weights");
            hist(*a, V{-1, 0, 1, 2, 3}, 2, {}, {.density = true, .range = Range{0, 2}});
            check(close_to(a->bar_data(2).height, {1./3, 2./3}), "hist: range excludes outliers from the total");
            hist(*a, V{0, 1}, 2, {}, {.density = true, .weights = {1, -1}});
            hist(*a, V{4}, 2, {}, {.density = true, .range = Range{0, 2}});
            check(close_to(a->bar_data(3).height, {0, 0}) && close_to(a->bar_data(4).height, {0, 0}),
                  "hist: cancelling weights and all outside yield zero density");
            hist(*a, V{5, 5}, 2);
            check(close_to(a->bar_data(5).x, {4.75, 5.25}) && close_to(a->bar_data(5).height, {0, 2}),
                  "hist: widen a constant sample by half a unit each way");
            hist(*a, V{-1, 1, 3, 7, 10}, 8, {.widths = {.25, .75}}, {.range = Range{1, 1}, .edges = {1, 3, 7}});
            check(close_to(a->bar_data(6).height, {1, 2}) && close_to(a->bar_data(6).widths, {.25, .75}),
                  "hist: edges replace range and bins; explicit absolute thicknesses win");
        }

        void extremes() {
            auto a = Figure::create()->add_subplot(1, 1, 1);
            hist(*a, V{-1e308, 0, 1e308}, 4, {}, {.density = true});
            const auto huge = a->bar_data(0);
            check(huge.x.size() == 4 && std::abs(huge.x.back() / 1e308 - .75) < 1e-12 &&
                      huge.height.size() == 4 && std::abs(huge.height.front() * 1e308 - 2./3) < 1e-12,
                  "hist: a wide span need not fit in a double when its bins do");
            const double next = std::nextafter(1., 2.);
            hist(*a, V{1, next}, 1);
            check(close_to(a->bar_data(1).height, {2}) && rejected([&] { hist(*a, V{1, next}, 2); }),
                  "hist: one ulp fits one bin; reject indistinguishable edges");
            hist(*a, V{1e308, 1.5e308}, 1);
            const auto single = a->bar_data(2);
            check(single.widths.size() == 1 && std::abs(single.widths.front() / 1e308 - .5) < 1e-12 &&
                      single.x.size() == 1 && std::abs(single.x.front() / 1e308 - 1.25) < 1e-12,
                  "hist: large single-bin midpoint and thickness stay finite");
            const auto rects = [](double top) {
                auto f = Figure::create();
                auto axes = f->add_subplot(1, 1, 1);
                if (top > 0) hist(*axes, V{0, top}, 2);
                const std::string svg = f->render_svg({}, 400, 400).svg;
                int count = 0;
                for (auto at = svg.find("<rect"); at != std::string::npos; at = svg.find("<rect", at + 1)) ++count;
                return count;
            };
            check(rects(1) == rects(0) + 2 && rects(1e40) == rects(0) + 2, "hist: bins wider than a float's range keep their bars in SVG");
            const double tiny = std::nextafter(0., 1.);
            check(rejected([&] { hist(*a, V{0, tiny}, 1, {}, {.density = true}); }) &&
                      rejected([&] { hist(*a, V{-1e308, 1e308}, 1); }) && a->bar_count() == 3,
                  "hist: reject an unrepresentable density or bin width before plotting");
            const double big = 0x1p53;
            const V cancel{1e100, -1e100, 1e-250};
            check(rejected([&] { hist(*a, V{big + 3}, 2, {}, {.range = Range{big + 2, big + 6}}); }) &&
                      rejected([&] { hist(*a, V{0, 1, 2}, 1, {}, {.density = true, .edges = {0, 1, 2, 3}, .weights = cancel}); }) &&
                      rejected([&] { ecdf(*a, V{0, 1, 2}, {}, {.weights = cancel}); }) && a->bar_count() == 3 && !a->line_count(),
                  "hist/ecdf: reject coincident bar centres and values that normalise to infinity");
            hist(*a, V{0}, 10, {}, {.range = Range{-1, 1}});
            check(a->bar_data(3).height[5] == 1, "hist: a value on an interior edge right of a negative start");
            const double far = 0x1p52;
            hist(*a, V{far, far + 4, far + 12}, 7);
            const V drawn = a->bar_data(4).widths;
            check(drawn.size() == 7 && std::ranges::min(drawn) >= 1 && std::ranges::max(drawn) == 2,
                  "hist: bins far from 0 keep their own widths when the centres round");
            hist(*a, V{0, 1e100, 2e100}, 1, {}, {.density = true, .edges = {0, 1e100, 2e100, 3e100}, .weights = cancel});
            check(std::abs(a->bar_data(5).height[0] / 1e250 - 1) < 1e-12, "hist: only an unrepresentable density is refused");
            hist(*a, V{0}, 1, {}, {.density = true, .edges = {0, 1e50}, .weights = {1e-300}});
            hist(*a, V{0}, 1, {}, {.density = true, .edges = {0, 3e23}, .weights = {1e-300}});
            check(std::abs(a->bar_data(7).height[0] * 3e23 - 1) < 1e-12, "hist: a density keeps its digits");
            ecdf(*a, V{0, missing}, {}, {.weights = {std::numeric_limits<double>::denorm_min(), 1e308}});
            check(std::abs(a->bar_data(6).height[0] / 1e-50 - 1) < 1e-12 && close_to(a->line_data(0).y, {0, 1}),
                  "hist/ecdf: tiny weights survive the normalisation, whatever the skipped ones are");
            hist(*a, V{0, 1, 2, 3, missing}, 1, {}, {.density = true, .edges = {0, 1, 2, 3, 4}, .weights = {1, 2, -3, 0, 1e308}});
            check(close_to(a->bar_data(8).height, {0, 0, 0, 0}), "hist: a skipped huge weight leaves an exact zero total");
            a->cla();
            hist(*a, V{0, 1}, 2, {}, {.density = true, .weights = {1e308, 1e308}});
            ecdf(*a, V{0, 1}, {}, {.weights = {1e308, 1e308}});
            check(close_to(a->bar_data(0).height, {1, 1}) && close_to(a->line_data(0).y, {0, .5, 1}),
                  "hist/ecdf: normalise even when the sum of finite weights would overflow");
        }

        void validation() {
            auto a = Figure::create()->add_subplot(1, 1, 1);
            check(rejected([&] { hist(*a, {}, 1, {}, {.edges = {1}}); }) &&
                      rejected([&] { hist(*a, {}, 1, {}, {.edges = {1, 1}}); }) &&
                      rejected([&] { hist(*a, {}, 1, {}, {.edges = {0, inf}}); }) &&
                      rejected([&] { hist(*a, V{missing}, 1, {}, {.range = Range{1, 0}}); }) &&
                      rejected([&] { hist(*a, {}, 1, {}, {.range = Range{0, missing}}); }),
                  "hist: validate edges and range even without samples");
            check(rejected([&] { hist(*a, V{1, 2}, 2, {}, {.weights = {1}}); }) &&
                      rejected([&] { hist(*a, V{missing}, 2, {}, {.weights = {inf}}); }) &&
                      rejected([&] { hist(*a, V{1}, 2, {.widths = {1}}, {.edges = {0, 1, 3}}); }) &&
                      rejected([&] { hist(*a, V{missing}, 2, {.widths = {1}}); }) &&
                      rejected([&] { hist(*a, V{missing}, 3, {.bottom = {1, 2}}); }) &&
                      rejected([&] { ecdf(*a, {}, {}, {.weights = {1}}); }) &&
                      rejected([&] { ecdf(*a, V{missing}, {}, {.weights = {-inf}}); }) &&
                      rejected([&] { ecdf(*a, V{1}, {}, {.weights = {0}}); }),
                  "hist/ecdf: reject mismatches, infinite weights and an undefined ECDF");
            hist(*a, V{1}, 0);
            hist(*a, {});
            hist(*a, V{missing, inf}, 2, {}, {.range = Range{1, 2}});
            ecdf(*a, V{1}, {}, {.weights = {missing}});
            ecdf(*a, {});
            check(a->last_object() == 0, "hist/ecdf: invalid or empty samples add nothing");
        }

        void targets() {
            const double pi = std::numbers::pi;
            auto fig = Figure::create();
            auto p = fig->add_subplot_polar(1, 2, 1);
            auto plane = fig->add_subplot3d(1, 2, 2)->plane(PlaneOrientation::XY, 0);
            hist(*p, V{missing, -inf});
            hist(*plane, V{inf});
            ecdf(*plane, V{missing});
            check(!p->bar_count() && !plane->bar_count() && !plane->line_count(), "hist/ecdf: empty on all targets");
            const V angles{-pi/4, 0, pi/2, pi, 2*pi, 4*pi + .1, missing, inf};
            hist(*p, angles, 4);
            check(close_to(p->bar_data(0).height, {3, 1, 1, 1}) &&
                      close_to(p->bar_data(0).x, {pi/4, 3*pi/4, 5*pi/4, 7*pi/4}),
                  "polar hist: full turn in radians; negative and multi-turn angles wrap");
            hist(*p, angles, 2, {}, {.range = Range{1.5*pi, 2.5*pi}});
            hist(*p, angles, 4, {.width = 1}, {.edges = {1.5*pi, 2*pi, 2*pi + .2}});
            check(close_to(p->bar_data(1).height, {1, 4}) && close_to(p->bar_data(2).height, {1, 3}) &&
                      close_to(p->bar_data(2).widths, {pi/2, .2}),
                  "polar hist: wrap at the first edge, include the sector end and exclude other angles");
            hist(*p, V{.1, .1 + 2*pi, .1 - 2*pi, .1 + 20*pi, .1 + 2*pi - 1e-6}, 2, {}, {.range = Range{.1, .1 + 2*pi}});
            check(close_to(p->bar_data(3).height, {4, 1}), "polar hist: whole turns from a nonzero start land on it");
            hist(*p, V{0, 2*pi, -2*pi}, 1, {}, {.edges = {-.1, 0, .1}});
            hist(*p, V{-1e-15}, 4);
            check(close_to(p->bar_data(4).height, {0, 3}) && close_to(p->bar_data(5).height, {0, 0, 0, 1}),
                  "polar hist: whole turns stay on an interior edge; just below the start is the last bin");
            hist(*p, V{-1.75*pi, .25*pi, 6.25*pi}, 2, {}, {.range = Range{1.5*pi, 2.5*pi}});
            hist(*p, V{.1, .1 + 2*pi, .1 - 2*pi, .1 - 1e-12}, 1, {}, {.edges = {0, .1, 1}});
            hist(*p, V{1.75*pi, -.25*pi}, 2, {}, {.range = Range{-1.5*pi, .5*pi}});
            check(close_to(p->bar_data(6).height, {0, 3}) && close_to(p->bar_data(7).height, {1, 3}) &&
                      close_to(p->bar_data(8).height, {0, 2}),
                  "polar hist: a sector takes every equivalent angle, and an edge every whole turn from it");
            hist(*p, V{.2, .2 + 2*pi, .2 - 2*pi}, 1, {}, {.edges = {0, .2}});
            check(close_to(p->bar_data(9).height, {3}), "polar hist: the last edge takes whole turns from it");
            hist(*p, V{-1e308, 1e308}, 1);
            check(close_to(p->bar_data(10).height, {2}), "polar hist: huge finite angles wrap in either direction");
            hist(*plane, V{1, 2, 3}, 10, {.width = 1}, {.edges = {0, 2, 5}});
            ecdf(*plane, V{2, 1});
            check(close_to(plane->bar_data(0).widths, {2, 3}) && close_to(plane->bar_data(0).height, {1, 2}) &&
                      close_to(plane->line_data(0).y, {0, .5, 1}) && plane->line_options(0).drawstyle == DrawStyle::StepsPost,
                  "plane: unequal bars and an ordinary stepped line");
        }

        V hex_counts(const HeatmapTriData& d) {
            V counts;
            for (std::size_t i = 0; i < d.values.size(); i += 6) counts.push_back(d.values[i]);
            return counts;
        }

        void hex_numbers() {
            // matplotlib 3.11.2: hexbin(x, y, gridsize=(3, 2), extent=(-3, 3, -2, 2)).get_array()
            const V x{-3, -2, -1.5, -1, -1, -.5, -.2, .2, .1, .9, 1, 1.1, 2, 2.5, 3, 3, 20, missing, 0};
            const V y{-2, -1, -.4, 0, 0, 1, 0, 0, .8, -1, 0, 1, 1, 1.8, 2, 2, -2, 2, inf};
            auto f = Figure::create();
            auto ax = f->add_subplot(1, 2, 1);
            HistHexOptions o{.xbins = 3, .ybins = 2, .xrange = Range{-3, 3}, .yrange = Range{-2, 2}};
            check(&hist_hex(*ax, x, y, o) == ax.get() && ax->heatmap_tri_count() == 1,
                  "hist_hex: one triangular heatmap on the target");
            const auto d = ax->heatmap_tri_data(0);
            const V counts = hex_counts(d);
            check(close_to(counts, {1, 0, 0, 0, 4, 0, 0, 2, 0, 0, 0, 3, 1, 0, 1, 2, 0, 2}) &&
                      std::abs(std::accumulate(counts.begin(), counts.end(), 0.) - 16) < 1e-12,
                  "hist_hex: matplotlib counts, x slowest on each lattice; every finite point in range once");
            bool flat = d.values.size() == 18 * 6 && d.tri.size() == 18 * 12;
            for (std::size_t i = 0; flat && i < d.values.size(); ++i)
                flat = std::abs(d.values[i] - counts[i / 6]) < 1e-12;
            check(flat && std::abs(d.x[2] + 3.000000006) < 1e-12 && std::abs(d.y[2] + 4./3) < 1e-12 &&
                      std::abs(d.x[72] + 1.000000002) < 1e-12 && std::abs(d.y[72] + 4./3) < 1e-12,
                  "hist_hex: six private vertices with the same count, x padding, top and lower right corners");
            auto pl = f->add_subplot3d(1, 2, 2)->plane(PlaneOrientation::XY, 0);
            o.cmin = 2;
            o.cmap = Colormap::Magma;
            o.colorbar = true;
            o.name = "counts";
            o.visible = false;
            o.zorder = -2;
            hist_hex(*pl, x, y, o);
            const auto style = pl->heatmap_tri_options(0);
            check(pl->heatmap_tri_count() == 1 && close_to(hex_counts(pl->heatmap_tri_data(0)), {4, 2, 3, 2, 2}) &&
                      near_px(style.vmin, 2) && near_px(style.vmax, 4) && style.cmap == o.cmap && style.colorbar &&
                      style.name == o.name && !style.visible && style.zorder == -2,
                  "plane hist_hex: omit below cmin before resolving limits; pass on the heatmap style");
            o.cmin = 5;
            hist_hex(*ax, x, y, o);
            check(ax->heatmap_tri_count() == 1, "hist_hex: nothing survives cmin, no empty mesh added");
            hist_hex(*ax, V{0, 0, 0, 0, 0}, V{0, .5, 1, 1.5, 2},
                     {.xbins = 1, .ybins = 2, .xrange = Range{-1, 1}, .norm = ColorNorm::log()});
            check(close_to(hex_counts(ax->heatmap_tri_data(1)), {1, 1, 1, 0, 0, 0, 1, 1}) &&
                      near_px(ax->heatmap_tri_options(1).vmin, 1), "hist_hex: round halves to even; log ignores zeros");
            hist_hex(*ax, V{-.49, -.49, -.51, .51, .49, 1.5, 2.49, 2.51, 1e300}, V(9, 0),
                     {.xbins = 2, .xrange = Range{0, 2}, .yrange = Range{0, 1}, .norm = ColorNorm::two_slope(5)});
            check(close_to(hex_counts(ax->heatmap_tri_data(2)), {3, 0, 2, 0, 1, 0, 0, 0}) &&
                      near_px(ax->heatmap_tri_options(2).vmax, 10),
                  "hist_hex: edge bins extend past the range; two-slope widens the far side");
            // (1/4, 1/4) in grid units, allowing for the x padding.
            hist_hex(*ax, V{-.500000001}, V{.25}, {.xbins = 1, .xrange = Range{-1, 1}, .yrange = Range{0, 1}});
            check(close_to(hex_counts(ax->heatmap_tri_data(3)), {0, 0, 0, 0, 1}),
                  "hist_hex: an exact distance tie goes to the offset lattice");
        }

        void hex_ranges() {
            auto ax = Figure::create()->add_subplot(1, 1, 1);
            hist_hex(*ax, V{3, 100, missing}, V{-1, inf, 40}, {.xbins = 4});
            const auto d = ax->heatmap_tri_data(0);
            check(d.values.size() == (5 * 3 + 4 * 2) * 6 && std::abs(d.x[2] - 2.499999999) < 1e-12 &&
                      std::abs(d.y[5] + 1.5 + 1./6) < 1e-12 && std::abs(d.values[42] - 1) < 1e-12,
                  "hist_hex: default ybins; widen a single finite pair, ignoring unpaired extremes");
            hist_hex(*ax, {}, {}, {.xbins = 1});
            const auto empty = ax->heatmap_tri_data(1);
            check(close_to(hex_counts(empty), {0, 0, 0, 0, 0}) && std::abs(empty.x[2] + 1e-9) < 1e-12 &&
                      std::abs(empty.y[2] - 1./3) < 1e-12, "hist_hex: no points gives zero counts over the unit square");
            constexpr int huge = std::numeric_limits<int>::max();
            check(rejected([&] { hist_hex(*ax, V{1}, {}); }) && rejected([&] { hist_hex(*ax, {}, {}, {.xbins = 0}); }) &&
                      rejected([&] { hist_hex(*ax, {}, {}, {.ybins = -1}); }) &&
                      rejected([&] { hist_hex(*ax, {}, {}, {.xbins = huge, .ybins = huge}); }) &&
                      rejected([&] { hist_hex(*ax, {}, {}, {.xbins = 2048, .ybins = 1024}); }) &&
                      rejected([&] { hist_hex(*ax, {}, {}, {.xrange = Range{1, 0}}); }) &&
                      rejected([&] { hist_hex(*ax, {}, {}, {.yrange = Range{0, inf}}); }) &&
                      rejected([&] { hist_hex(*ax, {}, {}, {.xbins = 2, .xrange = Range{1e16, 1e16 + 4}}); }) &&
                      rejected([&] { hist_hex(*ax, {}, {}, {.ybins = 1, .yrange = Range{1e16, 1e16 + 4}}); }) &&
                      rejected([&] { hist_hex(*ax, {}, {}, {.cmin = 1, .norm = ColorNorm::log(), .vmin = 0.0f}); }) &&
                      rejected([&] { hist_hex(*ax, V{0, 1}, V{0, 109 * std::numeric_limits<double>::denorm_min()},
                                              {.xbins = 1, .ybins = 20}); }) &&
                      ax->heatmap_tri_count() == 2, "hist_hex: reject bad lengths, grids, corners and norms before plotting");
        }

        void hex_extremes() {
            auto ax = Figure::create()->add_subplot(1, 1, 1);
            hist_hex(*ax, V{1e9, 1e9, 1e9 + 1}, V{0, 1, .5}, {.xbins = 1, .ybins = 1});
            const V far = hex_counts(ax->heatmap_tri_data(0));
            check(std::accumulate(far.begin(), far.end(), 0.) == 3, "hist_hex: far from zero, a point at the upper x limit counts");
            const V x{0, 0, 1}, y{0, 0, 1};
            hist_hex(*ax, x, y, {.xbins = 1, .ybins = 1, .norm = ColorNorm::two_slope(5), .vmin = 0.0f});
            hist2d(*ax, x, y, {.xbins = 2, .ybins = 2, .norm = ColorNorm::two_slope(-5), .vmax = 3.0f});
            check(near_px(ax->heatmap_tri_options(1).vmin, 0) && near_px(ax->heatmap_tri_options(1).vmax, 10) &&
                      near_px(ax->heatmap_options(0).vmin, -13) && near_px(ax->heatmap_options(0).vmax, 3),
                  "hist_hex, hist2d: two-slope widens the unset side when the other is given");
            hist2d(*ax, x, y, {.xbins = 2, .ybins = 2, .norm = ColorNorm::two_slope(5), .vmin = 6.0f});
            check(near_px(ax->heatmap_options(1).vmin, 6) && near_px(ax->heatmap_options(1).vmax, 2),
                  "hist2d: two-slope limits around the centre stay, in reverse order too");
            check(rejected([&] { hist_hex(*ax, x, y, {.norm = ColorNorm::two_slope(5), .vmin = 5.0f}); }),
                  "hist_hex: a given limit on the centre still throws");
            hist_hex(*Figure::create()->add_subplot(1, 1, 1), V{0}, V{0},
                     {.xbins = 1, .ybins = 1, .norm = ColorNorm::two_slope(1), .vmin = 2.0f});
            hist2d(*ax, x, y, {.xbins = 2, .ybins = 2, .norm = ColorNorm::two_slope(2), .vmin = 3.0f});
            check(near_px(ax->heatmap_options(2).vmin, 3) && near_px(ax->heatmap_options(2).vmax, 1),
                  "hist_hex, hist2d: a given limit above the centre mirrors to a reversed range");
            hist2d(*ax, V{9e307}, V{0}, {.xbins = 4, .ybins = 1, .xrange = Range{0, 1e308}});
            check(close_to(ax->heatmap_data(3).data, {0, 0, 0, 1}), "hist2d: even edges over a huge range don't overflow");
            check(rejected([&] { hist_hex(*ax, {}, {}, {.xbins = 1, .ybins = 1, .xrange = Range{-5e307, 5e307}}); }),
                  "hist_hex: hexagons spanning more than a double holds throw");
            hist_hex(*ax, V{1e16 - 4, 1e16 + 4}, V{0, 1}, {.xbins = 1, .ybins = 1, .xrange = Range{1e16, 1e16 + 4}, .yrange = Range{0, 1}});
            const V edge = hex_counts(ax->heatmap_tri_data(2));
            check(std::accumulate(edge.begin(), edge.end(), 0.) == 1, "hist_hex: far from zero, the grid spans no more than the range");
            hist_hex(*ax, V{0}, V{0}, {.xbins = 1, .ybins = 1, .xrange = Range{0, 1e-200}, .yrange = Range{0, 1e-200}});
            const auto d = ax->heatmap_tri_data(3);
            HeatmapTriPlot tiny;
            tiny.x = d.x;
            tiny.y = d.y;
            tiny.values = d.values;
            tiny.tri = d.tri;
            const auto hit = heatmap_tri_at(tiny, AxisScale{}, AxisScale{}, 1e-202, 1e-202);
            const auto box = heatmap_tri_bounds(tiny, AxisScale{}, AxisScale{}, nullptr);
            check(hit && hit->value == 1 && box && box->xmax > 1e-200, "hist_hex: a tiny grid hovers and has bounds on a plane");
            HeatmapTriPlot sliver;
            sliver.x = V{1e-300, 1e30, 0};
            sliver.y = V{0, 1e30, 0};
            sliver.values = V{1, 1, 1};
            sliver.tri = std::vector<std::uint32_t>{0, 1, 2};
            check(heatmap_tri_at(sliver, AxisScale{}, AxisScale{}, 0, 0) &&
                      heatmap_tri_bounds(sliver, AxisScale{}, AxisScale{}, nullptr),
                  "heatmap_tri: a side far shorter than the others keeps the triangle");
            check(!heatmap_tri_at(tiny, AxisScale{}, AxisScale{}, 1e150, 1e150) &&
                      !heatmap_tri_at(tiny, AxisScale{}, AxisScale{}, 1e-199, 1e-199), "hist_hex: and only over its hexagons");
        }

        void hex_pixels() {
            auto f = Figure::create();
            auto ax = f->add_subplot(1, 1, 1);
            ax->set_axis_visible(false).grid(false).set_xscale(Scale::Log);
            const HistHexOptions o{.xbins = 2, .ybins = 2, .xrange = Range{3, 7}, .yrange = Range{3, 7},
                                   .cmap = Colormap::Gray, .vmin = 0.0f, .vmax = 4.0f};
            const auto solid = [](const RgbaImage& im, int gray) {
                if (im.width < 100 || im.height < 100) return false;
                for (int j = im.height / 4; j < 3 * im.height / 4; ++j)
                    for (int i = im.width / 4; i < 3 * im.width / 4; ++i) {
                        const auto* p = &im.pixels[(static_cast<std::size_t>(j) * im.width + i) * 4];
                        if (p[3] < 250 || svg_probe::max_diff(p, gray, gray, gray) > 3) return false;
                    }
                return true;
            };
            const auto both = [&](int gray) {
                return solid(f->render_rgba({}, 400, 400), gray) && solid(svg_image(f->render_svg({}, 400, 400).svg), gray);
            };
            auto populated = o;
            populated.cmin = 1;
            hist_hex(*ax, V{4, 4, 5}, V{4, 4, 5}, populated);
            ax->set_xlim(4.7, 3.3).set_ylim(3.1, 4.9);
            check(both(128), "hist_hex: one flat grey across triangle edges on reversed log x in PNG and SVG");
            const auto fs = detail::FigureAccess::impl(*f).build_figure_snapshot();
            const auto tr = compute_figure_layout(fs, 400, 400).cells[0].tr;
            const auto& s = *fs.axes[0].snap2d();
            const auto hit = find_pick(s, tr, tr.to_px(4), tr.to_py(4));
            check(hit && format_pick(s, *hit).find("value=2") != std::string::npos,
                  "hist_hex: hover gives the hexagon's count");
            check(!find_pick(s, tr, tr.to_px(3.35), tr.to_py(3.2)), "hist_hex: hover finds nothing over an omitted hexagon");
            ax->remove(ax->last_object());
            hist_hex(*ax, {}, {}, o);
            ax->set_xlim(7, 3).set_ylim(3, 7);
            check(both(0), "hist_hex: no seams between adjacent zero bins in PNG and SVG");
        }

        template<class Sheet>
        void remove_parts(Sheet& sheet, const BoxWhiskerParts& parts) {
            for (const auto* ids : {&parts.boxes, &parts.outliers, &parts.means})
                for (ObjectId id : *ids) check(sheet.remove(id), "box_whisker: each id removes its object");
            check(!sheet.scatter_count(), "box_whisker: no unreported objects");
        }

        void box_numbers() {
            auto f = Figure::create();
            auto a = f->add_subplot(1, 1, 1);
            a->set_color_cycle({Color::Black, Color::White, Color::Red, Color::Green});
            // matplotlib 3.11.2 cbook.boxplot_stats on each finite sample.
            const std::vector<V> groups{{9, 1, missing, 4, 2}, {20, 1, 3, 2, 2, 4, -10, inf}, {},
                                        {2, 2, 2, 2, 7}, {5, -inf}, {-3, -3, -3}};
            const auto parts = box_whisker(*a, groups, {.means = true, .name = "samples"});
            check(parts.boxes.size() == 1 && parts.outliers.size() == 1 && parts.means.size() == 1,
                  "box_whisker: one scatter each for boxes, outliers and means");
            const auto d = a->scatter_data(0);
            const auto e = a->scatter_errorbar(0);
            check(d.y.size() == 6 && std::isnan(d.y[2]) && close_to(e.x_box_lo, V(6, .25)) &&
                      close_to(e.x_box_hi, V(6, .25)) && e.x_cap_lo.empty() && e.x_cap_hi.empty(),
                  "box_whisker: empty row kept, automatic width capped at 0.5");
            V pos, lo, q1, med, q3, hi;
            for (std::size_t i = 0; i < d.y.size(); ++i) {
                if (i == 2) continue;
                pos.push_back(d.x[i]);
                lo.push_back(d.y[i] - e.y_cap_lo.at(i));
                q1.push_back(d.y[i] - e.y_box_lo.at(i));
                med.push_back(d.y[i]);
                q3.push_back(d.y[i] + e.y_box_hi.at(i));
                hi.push_back(d.y[i] + e.y_cap_hi.at(i));
            }
            check(close_to(pos, {1, 2, 4, 5, 6}) && close_to(lo, {1, 1, 2, 5, -3}) &&
                      close_to(q1, {1.75, 1.5, 2, 5, -3}) && close_to(med, {3, 2, 2, 5, -3}) &&
                      close_to(q3, {5.25, 3.5, 2, 5, -3}) && close_to(hi, {9, 4, 2, 5, -3}),
                  "box_whisker: even and odd samples, ties, singleton, all equal and non-finite values");
            check(close_to(a->scatter_data(1).x, {2, 2, 4}) && close_to(a->scatter_data(1).y, {-10, 20, 7}) &&
                      close_to(a->scatter_data(2).x, pos) && close_to(a->scatter_data(2).y, {4, 22./7, 3, 5, -3}),
                  "box_whisker: both tails, zero IQR and means including outliers");
            const auto style = a->scatter_options(0);
            const auto snap = detail::FigureAccess::impl(*f).build_figure_snapshot();
            check(style.marker == MarkerStyle::None && style.errorbar.whisker_from_box && style.errorbar.box_line > 0 &&
                      style.hint_labels.at(0).find("Q1=1.75") != std::string::npos &&
                      style.hint_labels.at(0).find("Q3=5.25") != std::string::npos && style.name == "samples" &&
                      collect_legend_entries(*snap.axes[0].snap2d()).size() == 1,
                  "box_whisker: markerless median, quartile hints and one key");
            a->line(V{1, 2}, V{1, 2});
            check(style.color->r < .01f && a->scatter_options(1).color->r < .01f &&
                      a->scatter_options(2).color->r < .01f && a->line_options(0).color->r > .99f,
                  "box_whisker: all parts share one cycle step");
            remove_parts(*a, parts);
        }

        void box_groups() {
            auto f = Figure::create();
            auto a = f->add_subplot(1, 2, 1);
            a->set_color_cycle({Color::Red, Color::Black, Color::White, Color::Green});
            const auto parts = box_whisker(*a, {{}, {1, 2, 3, 4, 5, 6, 7, 8, 9, 10}, {9, 1, 4, 2}},
                {.positions = {-50, 4, 7}, .widths = {1, 2, 4}, .orientation = Orientation::Horizontal,
                 .whis_percentiles = Range{10, 90}, .capsize = 9, .means = true, .mean_marker = MarkerStyle::Square,
                 .colors = {Color::White, Color::Black, Color::White}, .median_color = Color::Red,
                 .median_linewidth = 3, .linewidth = 2, .box_alpha = .5f, .name = "rows", .zorder = -3});
            check(parts.boxes.size() == 3 && parts.outliers.size() == 2 && parts.means.size() == 2 &&
                      std::isnan(a->scatter_data(0).x.at(0)) && close_to(a->scatter_data(1).y, {4}) &&
                      close_to(a->scatter_data(1).x, {5.5}), "box_whisker: grouped braces, empty first group and horizontal median");
            const auto e = a->scatter_errorbar(1), last = a->scatter_errorbar(2);
            check(close_to(e.y_box_lo, {1}) && close_to(e.y_box_hi, {1}) && close_to(e.x_cap_lo, {3.5}) &&
                      close_to(e.x_cap_hi, {3.5}) && close_to(e.x_box_lo, {2.25}) && close_to(e.x_box_hi, {2.25}) &&
                      close_to(last.y_box_hi, {2}) && close_to(last.x_cap_lo, {1.25}) && close_to(last.x_cap_hi, {2.25}),
                  "box_whisker: percentiles snap to observations but not inside the quartiles");
            const auto s = a->scatter_options(0);
            const auto snap = detail::FigureAccess::impl(*f).build_figure_snapshot();
            check(s.name == "rows" && s.color->r > .99f && near_px(s.errorbar.capsize, 9) &&
                      near_px(s.errorbar.box_line, 3) && near_px(s.errorbar.linewidth, 2) && near_px(s.errorbar.box_alpha, .5) &&
                      s.errorbar.box_line_color && near_px(s.errorbar.box_line_color->r, Color::Red.r) &&
                      collect_legend_entries(*snap.axes[0].snap2d()).size() == 1,
                  "box_whisker: style and a single key even for a leading gap");
            for (std::size_t i = 1; i < a->scatter_count(); ++i) {
                const auto o = a->scatter_options(i);
                check(o.name.empty() && o.zorder == -3 && near_px(o.color->r, a->scatter_data(i).y[0] < 5 ? 0.f : 1.f),
                      "box_whisker: all parts follow their group color and order");
            }
            a->set_xscale(Scale::Log).set_yscale(Scale::Log).set_xmargin(0).set_ymargin(0);
            check(close_to({a->xlim().lo, a->xlim().hi, a->ylim().lo, a->ylim().hi}, {1, 10, 3, 9}),
                  "box_whisker: log limits include outliers and unequal widths");
            remove_parts(*a, parts);
            a->scatter(V{1}, V{2});
            check(a->scatter_options(0).color->r < .01f, "box_whisker: custom colors still consume one cycle step");
            auto p = f->add_subplot3d(1, 2, 2)->plane(PlaneOrientation::XY, 0);
            const auto plane = box_whisker(*p, {9, 1, 4, 2}, {.whis = 0., .outlier_marker = MarkerStyle::Plus,
                .outlier_color = Color::White, .means = true, .mean_color = Color::Black, .visible = false});
            check(close_to(p->scatter_errorbar(0).x_box_lo, {.075}) && close_to(p->scatter_data(1).y, {1, 9}) &&
                      p->scatter_options(1).marker == MarkerStyle::Plus && p->scatter_options(1).color->r > .99f &&
                      p->scatter_options(2).color->r < .01f && !p->scatter_options(0).visible &&
                      !p->scatter_options(1).visible && !p->scatter_options(2).visible,
                  "plane box_whisker: flat braces, zero factor, marker overrides and visibility");
            remove_parts(*p, plane);
            box_whisker(*p, {{1}, {2}});
            check(close_to(p->scatter_data(0).y, {1, 2}), "box_whisker: braced singleton groups are not one sample");
        }

        void box_picture() {
            auto f = Figure::create();
            auto a = f->add_subplot(1, 1, 1);
            a->set_xscale(Scale::Log).set_xlim(20, 1).set_ylim(0, -4);
            f->savefig_png("box_control.png", {}, 400, 300);
            const auto control = f->render_svg({}, 400, 300).svg;
            const auto parts = box_whisker(*a, {{1, 2, 4, missing, 8, 16}, {}},
                {.positions = {-2, 0}, .orientation = Orientation::Horizontal, .colors = {Color::Black, Color::Red}});
            f->savefig_png("box_groups.png", {}, 400, 300);
            const auto svg = f->render_svg({}, 400, 300).svg;
            check(!same_picture("box_groups.png", "box_control.png") && svg != control, "box_whisker: the boxes draw something");
            // Q1, median, Q3 = 2, 4, 8; whiskers at 1 and 16. The empty
            // group counts in the position span (width .3) but leaves no ink.
            remove_parts(*a, parts);
            a->scatter(V{4}, V{-2}, {.x_cap_lo = V{3}, .x_cap_hi = V{12}, .x_box_lo = V{2}, .x_box_hi = V{4},
                                     .y_box_lo = V{.15}, .y_box_hi = V{.15}},
                       {.color = Color::Black, .marker = MarkerStyle::None, .alpha = 1,
                        .errorbar = {.whisker_from_box = true, .box_line = 2}});
            f->savefig_png("box_reference.png", {}, 400, 300);
            check(same_picture("box_groups.png", "box_reference.png") && svg == f->render_svg({}, 400, 300).svg,
                  "box_whisker: horizontal boxes on reversed log x match the reference scatter in PNG and SVG");
        }

        void box_edges() {
            auto a = Figure::create()->add_subplot(1, 1, 1);
            const auto none = box_whisker(*a, {});
            const auto empty = box_whisker(*a, {{missing, inf}, {}}, {.means = true, .colors = {Color::Red, Color::Blue}});
            check(!a->last_object() && none.boxes.empty() && none.outliers.empty() && none.means.empty() &&
                      empty.boxes.empty() && empty.outliers.empty() && empty.means.empty(), "box_whisker: no finite data adds nothing");
            const std::vector<V> groups{{1, 2}, {3, 4}};
            const auto invalid = [&](BoxWhiskerOptions o) {
                try { box_whisker(*a, groups, o); }
                catch (const std::invalid_argument& ex) { return std::string(ex.what()).starts_with("box_whisker: "); }
                return false;
            };
            check(invalid({.positions = {1}}) && invalid({.positions = {1, inf}}) && invalid({.widths = {1, 2, 3}}) &&
                      invalid({.widths = {1, -1}}) && invalid({.widths = {missing}}) && invalid({.colors = {Color::Red}}) &&
                      invalid({.whis = -1.}) && invalid({.whis = missing}) && invalid({.whis_percentiles = Range{10, 5}}) &&
                      invalid({.whis_percentiles = Range{0, 101}}) && invalid({.median_linewidth = -1}) && invalid({.capsize = -1}) &&
                      invalid({.box_alpha = 2}) && !a->last_object(), "box_whisker: reject bad dimensions, lengths and whiskers up front");
            const double big = std::numeric_limits<double>::max();
            check(rejected([&] { box_whisker(*a, {{1, 2}, {-big, big, big}},
                                               {.colors = {Color::Red, Color::Blue}}); }) && !a->last_object(),
                  "box_whisker: an unrepresentable median offset leaves even earlier groups unplotted");
            const auto huge = box_whisker(*a, {{-1e308, 1e308}, {-1e308, -1e308, 0, 1e308, 1e308}, {big, big}},
                                          {.whis = big, .means = true});
            const auto scaled = [](V v) {
                for (double& value : v) value /= 1e308;
                return v;
            };
            check(huge.outliers.empty() && close_to(scaled(a->scatter_errorbar(0).y_box_lo), {.5, 1, 0}) &&
                      close_to(scaled(a->scatter_errorbar(0).y_cap_hi), {1, 1, 0}) &&
                      close_to(scaled(a->scatter_data(1).y), {0, 0, big / 1e308}),
                  "box_whisker: finite interpolation, offsets and means even when the IQR, fence or sum overflows");
            remove_parts(*a, huge);
            a->set_xmargin(0).set_ymargin(0);
            const auto one = box_whisker(*a, V{1, 2, 3, 4, 5, 6, 7, 8, 9, 10},
                                         {.widths = {.5}, .whis_percentiles = Range{10, 90}, .outliers = false});
            a->set_yscale(Scale::Log);
            check(one.outliers.empty() && one.means.empty() && close_to({a->xlim().lo, a->xlim().hi, a->ylim().lo, a->ylim().hi},
                      {.75, 1.25, 2, 9}), "box_whisker: log limits stop at the whiskers when outliers are off");
            remove_parts(*a, one);
            const auto deep = box_whisker(*a, {{1e-20, 1e-19, 1, 2, 3}});
            check(a->ylim().lo > 0 && a->ylim().lo < 1e-15 && close_to({a->ylim().hi}, {3}),
                  "box_whisker: a whisker end lost in the median's rounding stays on a log axis");
            remove_parts(*a, deep);

            // Differences that round to infinity though the values are finite.
            const auto edge = box_whisker(*a, {{-0x1.8p+971, std::nextafter(big, 0.0)}});
            check(std::isfinite(a->scatter_data(a->scatter_count() - 1).y[0]) &&
                      std::isfinite(a->scatter_errorbar(a->scatter_count() - 1).y_box_lo[0]),
                  "box_whisker: quartiles stay finite when a difference only rounds past the largest double");
            remove_parts(*a, edge);
            const auto wide = box_whisker(*a, V{-9007199254740991., 9007199254740992.});
            check(a->scatter_data(a->scatter_count() - 1).y == V{.5}, "box_whisker: a median between wide endpoints is not rounded away");
            remove_parts(*a, wide);
            const auto nested = box_whisker(*a, V{-0x1p120, 0x1p120, -0x1p60, 0x1p60, 1}, {.means = true});
            check(close_to(a->scatter_data(a->scatter_count() - 1).y, {.2}), "box_whisker: the mean keeps a small term across cancellation at two scales");
            remove_parts(*a, nested);
            const auto fence = box_whisker(*a, {{-1.5e308, 5e307, 6e307, 1.75e308, 1.76e308}});
            check(fence.outliers.size() == 1 && close_to(scaled(a->scatter_data(a->scatter_count() - 1).y), {-1.5}),
                  "box_whisker: a finite fence counts though the whisker reach overflows");
            remove_parts(*a, fence);

            auto hf = Figure::create();
            auto ha = hf->add_subplot(1, 1, 1);
            box_whisker(*ha, {{1, 2, 3}}, {.means = true});
            const auto hs = detail::FigureAccess::impl(*hf).build_figure_snapshot();
            const auto ht = compute_figure_layout(hs, 400, 400).cells[0].tr;
            const auto hint = find_hint(*hs.axes[0].snap2d(), ht, static_cast<float>(ht.to_px(1)), static_cast<float>(ht.to_py(2)));
            check(hint && hint->text.find("Q1=1.5, Q3=2.5") != std::string::npos,
                  "box_whisker: a mean on its median still shows the quartiles on hover");

            int warnings = 0;
            BoxWhiskerOptions kept{.colors = {Color::Red, Color::Blue}, .name = "$x^$"};
            const MessageHandler old = Figure::set_message_handler([&](std::string_view) { ++warnings; kept = {}; });
            const auto named = box_whisker(*a, {{1, 2}, {3}}, kept);
            Figure::set_message_handler(old);
            check(warnings == 1 && a->scatter_options(0).name == "$x^$" && a->scatter_options(1).name.empty() &&
                      named.boxes.size() == 2, "box_whisker: a bad name is reported once, colors or not");
            check(a->scatter_options(1).color->r == Color(Color::Blue).r && a->scatter_options(1).color->b == Color(Color::Blue).b, "box_whisker: a message handler may reset the caller's options");
        }

        void empirical() {
            auto f = Figure::create();
            auto a = f->add_subplot(1, 1, 1);
            a->set_color_cycle({Color::Black, Color::White});
            const V x{3, 1, 3, 2};
            hist(*a, x, 2, {.name = "counts"});
            ecdf(*a, x, {.name = "cdf"});
            const auto fs = detail::FigureAccess::impl(*f).build_figure_snapshot();
            const auto keys = collect_legend_entries(*fs.axes[0].snap2d());
            check(keys.size() == 2 && keys[0].color.r < .01f && keys[1].color.r > .99f &&
                      a->bar_count() == 1 && a->line_count() == 1,
                  "hist/ecdf: one ordinary object, legend entry and cycle step apiece");
            // matplotlib 3.11.2: plt.ecdf(x, weights=w, complementary=c).get_data()
            check(close_to(a->line_data(0).x, {1, 1, 2, 3, 3}) && close_to(a->line_data(0).y, {0, .25, .5, .75, 1}) &&
                      a->line_options(0).drawstyle == DrawStyle::StepsPost, "ecdf: start at zero, step after each point");
            const V values{3, missing, 1, inf, 3, 2, -inf, 0}, weights{2, 8, 1, 2, 3, 2, 1, missing};
            ecdf(*a, values, {}, {.weights = weights});
            ecdf(*a, values, {}, {.weights = weights, .complementary = true});
            check(close_to(a->line_data(1).x, {1, 1, 2, 3, 3}) && close_to(a->line_data(1).y, {0, .125, .375, .625, 1}),
                  "ecdf: skip bad pairs, sorting weights with values and preserving ties");
            check(close_to(a->line_data(2).x, {1, 2, 3, 3, 3}) && close_to(a->line_data(2).y, {1, .875, .625, .375, 0}) &&
                      a->line_options(2).drawstyle == DrawStyle::StepsPre, "complementary ecdf: step before, end at zero");
        }
    } // namespace

    void test_derived() {
        hist_numbers();
        membership();
        extremes();
        validation();
        targets();
        empirical();
        hex_numbers();
        hex_ranges();
        hex_extremes();
        hex_pixels();
        box_numbers();
        box_groups();
        box_picture();
        box_edges();
    }
} // namespace lt
