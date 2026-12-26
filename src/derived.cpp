// The derived layer (sextant/derived.h): each function works out what to draw
// and hands it to a public plotting call; nothing here touches Axes::Impl.
#include "sextant/derived.h"
#include "hist2d.h"
#include "image_grid.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <limits>
#include <numbers>
#include <numeric>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace sextant {

namespace {

// A common factor cancels in a distribution. Scale only if summing the
// supplied weights could overflow, never for an unnormalised count.
void prepare_weights(std::vector<double>& weights, std::span<const double> data, bool normalise, const char* who) {
    if (weights.empty()) return;
    const std::size_t n = data.size();
    if (weights.size() != n)
        throw std::invalid_argument(std::string(who) + ": weights must be empty or one per sample");
    double largest = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const double w = weights[i];
        if (std::isinf(w)) throw std::invalid_argument(std::string(who) + ": infinite weight");
        if (std::isfinite(data[i])) largest = std::max(largest, std::abs(w)); // a NaN weight leaves it
    }
    // A power of two, so that weights which cancel still do.
    const double scale = std::exp2(std::ceil(std::log2(static_cast<double>(n) * 2)));
    if (normalise && largest > std::numeric_limits<double>::max() / scale)
        for (double& w : weights) w /= scale;
}

template<class F>
void for_samples(std::span<const double> data, std::span<const double> weights, F visit) {
    for (std::size_t i = 0; i < data.size(); ++i) {
        const double w = weights.empty() ? 1.0 : weights[i];
        if (std::isfinite(data[i]) && std::isfinite(w)) visit(data[i], w);
    }
}

bool span_overflows(double lo, double hi) {
    return lo < 0 && hi > std::numeric_limits<double>::max() + lo;
}

// Match numpy's linspace rounding (multiply by the already rounded step).
// When the span itself is too large, interpolate between the ends instead.
std::vector<double> even_edges(Range r, int bins) {
    const bool wide = span_overflows(r.lo, r.hi);
    const double step = wide ? 0 : (r.hi - r.lo) / bins;
    std::vector<double> edges(static_cast<std::size_t>(bins) + 1);
    for (int i = 0; i < bins; ++i) {
        const double offset = i * step;
        edges[static_cast<std::size_t>(i)] = wide ? std::lerp(r.lo, r.hi, static_cast<double>(i) / bins)
                                                  : r.lo + offset;
    }
    edges.back() = r.hi;
    hist2d_impl::check_edges(edges, "hist: computed edges");
    return edges;
}

constexpr double turn = 2 * std::numbers::pi;

double wrap_angle(double v, const std::vector<double>& edges) {
    // Leave in-turn values alone, particularly those exactly on a bin edge.
    const double start = edges.front();
    if (v >= start && v < start + turn) return v;
    // A whole turn away from an edge is on it, up to the rounding of v and the edge.
    const auto rounding = [v](double edge) {
        return std::min(1e-9, 4 * std::numeric_limits<double>::epsilon() * (std::abs(v) + std::abs(edge)));
    };
    // fmod is exact; both lie within one turn of 0.
    const double angle = std::fmod(v, turn), first = std::fmod(start, turn);
    double wrapped = start + turn; // just below the start
    for (const double shift : {-2 * turn, -turn, 0.0, turn, 2 * turn}) {
        const double at = angle + shift;
        if (std::abs(at - first) <= rounding(start)) return start;
        if (at >= first && at < first + turn) wrapped = start - first + at;
    }
    const auto next = std::ranges::lower_bound(edges, wrapped);
    if (next != edges.end() && *next - wrapped <= rounding(*next)) return *next;
    if (next != edges.begin() && wrapped - *std::prev(next) <= rounding(*std::prev(next))) return *std::prev(next);
    return wrapped;
}

template<class Sheet>
Sheet& histogram(Sheet& ax, std::span<const double> data, int bins, BarOptions bar, HistOptions& o) {
    constexpr bool polar = std::is_same_v<Sheet, PolarAxes>;
    prepare_weights(o.weights, data, o.density, "hist");
    const bool given = !o.edges.empty();
    if (given) hist2d_impl::check_edges(o.edges, "hist: edges");
    else if (o.range) hist2d_impl::check_range(*o.range, "hist: range");
    if (!given && bins < 1) return ax;
    const std::size_t n = given ? o.edges.size() - 1 : static_cast<std::size_t>(bins);
    const auto fits = [n](std::size_t size) { return size == 0 || size == n; };
    if (!fits(bar.widths.size()) || !fits(bar.colors.size()) || (!fits(bar.bottom.size()) && bar.bottom.size() != 1))
        throw std::invalid_argument("hist: widths, colors and bottom must have one value per bin");

    Range extent{std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity()};
    for_samples(data, o.weights, [&](double v, double) {
        extent.lo = std::min(extent.lo, v);
        extent.hi = std::max(extent.hi, v);
    });
    if (extent.lo > extent.hi) return ax;
    if (extent.lo == extent.hi) { extent.lo -= 0.5; extent.hi += 0.5; }
    if (!given) o.edges = even_edges(o.range.value_or(polar ? Range{0, turn} : extent), bins);

    const auto& edges = o.edges;
    std::vector<double> counts(n, 0.0), centers(n);
    for_samples(data, o.weights, [&](double v, double w) {
        if constexpr (polar) v = wrap_angle(v, edges);
        const int bin = hist2d_impl::bin_of(edges, v);
        if (bin >= 0) counts[static_cast<std::size_t>(bin)] += w;
    });

    // Sum masses, not densities. Only the non-cumulative density divides by
    // the bin width, and the drawing width never enters that calculation.
    if (o.cumulative) std::partial_sum(counts.begin(), counts.end(), counts.begin());
    double total = 0;
    if (o.density) total = o.cumulative ? counts.back() : std::accumulate(counts.begin(), counts.end(), 0.0);
    const bool automatic_width = bar.widths.empty();
    if (automatic_width && given) bar.widths.resize(n);
    for (std::size_t i = 0; i < n; ++i) {
        if (span_overflows(edges[i], edges[i + 1]))
            throw std::invalid_argument("hist: bin width is too large");
        const double width = edges[i + 1] - edges[i];
        centers[i] = std::midpoint(edges[i], edges[i + 1]);
        if (i > 0 && !(centers[i] > centers[i - 1]))
            throw std::invalid_argument("hist: bins are too narrow to tell apart at this magnitude");
        if (o.density) {
            if (total == 0) counts[i] = 0;
            else if (o.cumulative) counts[i] /= total;
            else if (counts[i] != 0) {
                // One order of the two divisions can overflow or lose digits where the other holds.
                const double by_width = counts[i] / width;
                counts[i] = std::isnormal(by_width) ? by_width / total : counts[i] / total / width;
            }
            if (!std::isfinite(counts[i])) throw std::invalid_argument("hist: density is too large");
        }
        if (automatic_width && given) bar.widths[i] = width * bar.width;
        // bar() uses spacing 1 for one bar. Keep the uniform-width control
        // where its float can represent the thickness, else use a data width.
        if (automatic_width && !given && n == 1) {
            const double thickness = width * bar.width;
            if (std::abs(thickness) > std::numeric_limits<float>::max() ||
                std::abs(thickness) < std::numeric_limits<float>::min()) bar.widths = {thickness};
            else bar.width = static_cast<float>(thickness);
        }
    }
    // bar() reads one thickness off the first two centres. Far from 0 they are
    // rounded, so give the widths themselves.
    if (automatic_width && !given && n > 1) {
        const double width = edges[1] - edges[0];
        if (std::abs(centers[1] - centers[0] - width) > 1e-6 * width) {
            bar.widths.resize(n);
            for (std::size_t i = 0; i < n; ++i) bar.widths[i] = (edges[i + 1] - edges[i]) * bar.width;
        }
    }
    return ax.bar(centers, counts, std::move(bar));
}

template<class Sheet>
Sheet& empirical_cdf(Sheet& ax, std::span<const double> data, LineOptions line, EcdfOptions& o) {
    prepare_weights(o.weights, data, true, "ecdf");
    struct Sample { double value, weight; };
    std::vector<Sample> samples;
    samples.reserve(data.size());
    for_samples(data, o.weights, [&](double v, double w) { samples.push_back({v, w}); });
    if (samples.empty()) return ax;
    std::stable_sort(samples.begin(), samples.end(), [](const Sample& a, const Sample& b) {
        return a.value < b.value;
    });

    // Duplicate the first abscissa for steps-post, the last for steps-pre.
    std::vector<double> x(samples.size() + 1), y(samples.size() + 1);
    if (o.complementary) x.back() = samples.back().value;
    else x.front() = samples.front().value;
    for (std::size_t i = 0; i < samples.size(); ++i) {
        x[o.complementary ? i : i + 1] = samples[i].value;
        y[i + 1] = y[i] + samples[i].weight;
    }
    const double total = y.back();
    if (total == 0) throw std::invalid_argument("ecdf: weights must have nonzero total");
    for (double& p : y) {
        p = o.complementary ? 1 - p / total : p / total;
        if (!std::isfinite(p)) throw std::invalid_argument("ecdf: weights nearly cancel: values are too large");
    }
    line.drawstyle = o.complementary ? DrawStyle::StepsPre : DrawStyle::StepsPost;
    return ax.line(x, y, std::move(line));
}

} // namespace

Axes& hist(Axes& ax, std::span<const double> data, int bins, BarOptions bar_opts, HistOptions hist_opts) {
    return histogram(ax, data, bins, std::move(bar_opts), hist_opts);
}

Plane2D& hist(Plane2D& plane, std::span<const double> data, int bins, BarOptions bar_opts, HistOptions hist_opts) {
    return histogram(plane, data, bins, std::move(bar_opts), hist_opts);
}

PolarAxes& hist(PolarAxes& ax, std::span<const double> data, int bins, BarOptions bar_opts, HistOptions hist_opts) {
    return histogram(ax, data, bins, std::move(bar_opts), hist_opts);
}

Axes& ecdf(Axes& ax, std::span<const double> data, LineOptions line_opts, EcdfOptions opts) {
    return empirical_cdf(ax, data, std::move(line_opts), opts);
}

Plane2D& ecdf(Plane2D& plane, std::span<const double> data, LineOptions line_opts, EcdfOptions opts) {
    return empirical_cdf(plane, data, std::move(line_opts), opts);
}

// Binned here; the result is an ordinary heatmap (even bins) or mesh, which
// does the drawing checks (the norm against the resolved limits among them).
Axes& hist2d(Axes& ax, std::span<const double> x, std::span<const double> y, Hist2dOptions opts) {
    const Hist2dBins b = hist2d_bins(x, y, opts, "hist2d");
    if (b.even) {
        HeatmapOptions ho;
        ho.cmap = opts.cmap;
        ho.vmin = b.vmin;
        ho.vmax = b.vmax;
        ho.norm = opts.norm;
        ho.colorbar = opts.colorbar;
        ho.name = std::move(opts.name);
        ho.visible = opts.visible;
        ho.zorder = opts.zorder;
        return ax.heatmap(b.values, Range{ b.x_edges.front(), b.x_edges.back() },
                          Range{ b.y_edges.front(), b.y_edges.back() }, b.nx(), b.ny(), std::move(ho));
    }
    HeatmapRecOptions ro;
    ro.cmap = opts.cmap;
    ro.vmin = b.vmin;
    ro.vmax = b.vmax;
    ro.norm = opts.norm;
    ro.colorbar = opts.colorbar;
    ro.name = std::move(opts.name);
    ro.visible = opts.visible;
    ro.zorder = opts.zorder;
    return ax.heatmap_rec(b.values, b.x_edges, b.y_edges, std::move(ro));
}

// heatmap() over the index extent: one unit per cell, origin at (0,0).
template<class Sheet>
static Sheet& show_image(Sheet& ax, std::span<const double> data, int rows, int cols, HeatmapOptions opts) {
    const auto grid = image_grid<double>(data, rows, cols, 1, "imshow");
    image_grid_labels(opts.hint_labels, rows, cols);
    return ax.heatmap(grid, {0.0, static_cast<double>(cols)}, {0.0, static_cast<double>(rows)},
                      cols, rows, std::move(opts));
}

Axes& imshow(Axes& ax, std::span<const double> data, int rows, int cols, HeatmapOptions opts) {
    return show_image(ax, data, rows, cols, std::move(opts));
}

Plane2D& imshow(Plane2D& plane, std::span<const double> data, int rows, int cols,
                HeatmapOptions opts) {
    return show_image(plane, data, rows, cols, std::move(opts));
}

} // namespace sextant
