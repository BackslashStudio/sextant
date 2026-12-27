// The derived layer (sextant/derived.h): each function works out what to draw
// and hands it to a public plotting call; nothing here touches Axes::Impl.
#include "sextant/derived.h"
#include "color_norm.h"
#include "hist2d.h"
#include "image_grid.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <numbers>
#include <numeric>
#include <optional>
#include <span>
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
    return !std::isfinite(hi - lo);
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

namespace {

// Nearest integer, ties to even as in numpy, independent of the rounding mode.
int nearest_even(double x, int lower) {
    const double fraction = x - lower;
    return lower + (fraction > 0.5 || (fraction == 0.5 && lower % 2 != 0));
}

struct HexGrid {
    int nx, ny;
    double xmin, xmax, ymin, sx, sy;

    // Compare the nearest centre on each lattice before checking membership:
    // even a point just outside the range can belong to a boundary hexagon.
    void count(std::vector<double>& counts, double x, double y) const {
        const double u = (x - xmin) / sx, v = (y - ymin) / sy;
        // Also excludes non-finite and very distant points before conversion to int.
        if (!(u >= -1 && u <= nx + 1 && v >= -1 && v <= ny + 1)) return;
        int i = static_cast<int>(std::floor(u));
        const int j = static_cast<int>(std::floor(v));
        const int a = nearest_even(u, i), b = nearest_even(v, j);
        const auto distance = [](double dx, double dy) { return dx * dx + 3 * (dy * dy); };
        if (distance(u - a, v - b) < distance(u - i - 0.5, v - j - 0.5)) {
            if (a >= 0 && a <= nx && b >= 0 && b <= ny)
                ++counts[static_cast<std::size_t>(a * (ny + 1) + b)];
            return;
        }
        // The padding can round away far from zero, which puts the upper limit
        // on the last hexagon's edge.
        if (i == nx && x <= xmax) --i;
        if (i >= 0 && i < nx && j >= 0 && j < ny) {
            ++counts[static_cast<std::size_t>((nx + 1) * (ny + 1) + i * ny + j)];
        }
    }

    // Use the same arithmetic on either side of each edge, even far from zero.
    // Grid coordinates are half steps in x and sixths of a step in y.
    void append(HeatmapTriData& d, int col, int row, double value) const {
        const auto x = [&](int i) { return xmin + (i * 0.5) * sx; };
        const auto y = [&](int j) { return ymin + (j / 6.0) * sy; };
        const double left = x(col - 1), mid = x(col), right = x(col + 1);
        const double bottom = y(row - 2), low = y(row - 1), high = y(row + 1), top = y(row + 2);
        if (!(std::isfinite(left) && left < mid && mid < right && std::isfinite(right) &&
              std::isfinite(bottom) && bottom < low && low < high && high < top && std::isfinite(top)))
            throw std::invalid_argument("hist_hex: hexagon corners must be finite and distinct");
        const auto k = static_cast<std::uint32_t>(d.x.size());
        d.x.insert(d.x.end(), {right, right, mid, left, left, mid});
        d.y.insert(d.y.end(), {low, high, top, high, low, bottom});
        d.values.insert(d.values.end(), 6, value);
        // Two caps and a rectangle, also after a non-linear axis transform.
        d.tri.insert(d.tri.end(), {k + 1, k + 2, k + 3, k + 4, k + 5, k,
                                   k, k + 1, k + 3, k, k + 3, k + 4});
    }
};

template<class Sheet>
Sheet& hex_histogram(Sheet& ax, std::span<const double> x, std::span<const double> y, HistHexOptions& o) {
    if (x.size() != y.size()) throw std::invalid_argument("hist_hex: x and y must be the same length");
    const int nx = o.xbins, ny = o.ybins.value_or(std::max(1, static_cast<int>(nx / std::numbers::sqrt3)));
    if (nx < 1 || ny < 1) throw std::invalid_argument("hist_hex: bin counts must be at least 1");
    // 192 bytes per hexagon before heatmap_tri copies the mesh. Bound the
    // allocation and all subsequent grid and triangle indices before narrowing.
    const std::uint64_t cols = static_cast<std::uint64_t>(nx), rows = static_cast<std::uint64_t>(ny);
    const auto total = (cols + 1) * (rows + 1) + cols * rows;
    if (total > (1u << 22)) throw std::invalid_argument("hist_hex: too many hexagons");
    const Range xr = hist2d_impl::bin_range(x, y, o.xrange, "hist_hex: xrange");
    const Range yr = hist2d_impl::bin_range(y, x, o.yrange, "hist_hex: yrange");
    const double pad = (xr.hi - xr.lo) * 1e-9;
    const double x0 = xr.lo - pad, x1 = xr.hi + pad;
    const HexGrid grid{nx, ny, x0, x1, yr.lo, (x1 - x0) / nx, (yr.hi - yr.lo) / ny};
    // A subnormal step is rounded too coarsely to reach the end of the range.
    if (!(grid.sx > 0 && std::isnormal(grid.sx) && grid.sy > 0 && std::isnormal(grid.sy)))
        throw std::invalid_argument("hist_hex: grid spacing must be finite, positive and not subnormal");
    // The mesh and the margin around it have to have a width to be drawn.
    if (!std::isfinite((nx + 2.0) * grid.sx) || !std::isfinite((ny + 2.0) * grid.sy))
        throw std::invalid_argument("hist_hex: the hexagons span too wide a range");
    std::vector<double> counts(static_cast<std::size_t>(total));
    for (std::size_t i = 0; i < x.size(); ++i) grid.count(counts, x[i], y[i]);
    std::size_t kept = counts.size();
    if (o.cmin) {
        for (double& n : counts) {
            if (n < *o.cmin) {
                n = std::numeric_limits<double>::quiet_NaN();
                --kept;
            }
        }
    }
    const auto [lo, hi] = hist2d_impl::color_limits(counts, o);
    check_norm(o.norm, lo, hi, "hist_hex");
    if (!kept) return ax;

    HeatmapTriData d;
    d.x.reserve(6 * kept);
    d.y.reserve(6 * kept);
    d.values.reserve(6 * kept);
    d.tri.reserve(12 * kept);
    std::size_t k = 0;
    for (int offset : {0, 1}) {
        for (int i = 0; i <= nx - offset; ++i) {
            for (int j = 0; j <= ny - offset; ++j) {
                const double n = counts[k++];
                if (!std::isnan(n)) grid.append(d, 2 * i + offset, 6 * j + 3 * offset, n);
            }
        }
    }
    return ax.heatmap_tri(d.x, d.y, d.values, d.tri,
                          {.cmap = o.cmap, .vmin = lo, .vmax = hi, .norm = std::move(o.norm),
                           .colorbar = o.colorbar, .name = std::move(o.name), .visible = o.visible, .zorder = o.zorder});
}

} // namespace

Axes& hist_hex(Axes& ax, std::span<const double> x, std::span<const double> y, HistHexOptions opts) {
    return hex_histogram(ax, x, y, opts);
}

Plane2D& hist_hex(Plane2D& plane, std::span<const double> x, std::span<const double> y, HistHexOptions opts) {
    return hex_histogram(plane, x, y, opts);
}

namespace {

void check_groups(const auto& o, std::size_t n, const char* who) {
    const auto fail = [who](const char* why) { throw std::invalid_argument(std::string(who) + ": " + why); };
    if (!o.positions.empty() && o.positions.size() != n) fail("expected one position per group");
    for (double p : o.positions)
        if (!std::isfinite(p)) fail("positions must be finite");
    if (!o.widths.empty() && o.widths.size() != 1 && o.widths.size() != n) fail("expected one width or one per group");
    for (double w : o.widths)
        if (!std::isfinite(w) || w <= 0) fail("widths must be finite and positive");
    if (!o.colors.empty() && o.colors.size() != n) fail("expected one color per group");
}

double group_position(const auto& o, std::size_t i) {
    return o.positions.empty() ? static_cast<double>(i + 1) : o.positions[i];
}

double group_width(const auto& o, std::size_t i, double fallback) {
    return o.widths.empty() ? fallback : o.widths[o.widths.size() == 1 ? 0 : i];
}

std::vector<double> sorted_sample(std::span<const double> sample) {
    std::vector<double> sorted;
    sorted.reserve(sample.size());
    for (double v : sample) if (std::isfinite(v)) sorted.push_back(v);
    std::sort(sorted.begin(), sorted.end());
    return sorted;
}

void check_boxes(const BoxWhiskerOptions& o, std::size_t n) {
    check_groups(o, n, "box_whisker");
    if (const auto& p = o.whis_percentiles; p && !(0 <= p->lo && p->lo <= p->hi && p->hi <= 100))
        throw std::invalid_argument("box_whisker: expected ordered percentiles in [0, 100]");
    if (!(o.whis >= 0)) throw std::invalid_argument("box_whisker: whis must be nonnegative");
    for (float px : {o.capsize, o.linewidth, o.median_linewidth, o.outlier_size, o.mean_size})
        if (!std::isfinite(px) || px < 0)
            throw std::invalid_argument("box_whisker: pixel lengths must be finite and nonnegative");
    if (!(0 <= o.box_alpha && o.box_alpha <= 1)) throw std::invalid_argument("box_whisker: box_alpha outside [0, 1]");
}

double quantile(const std::vector<double>& sorted, double p) {
    const double index = p * static_cast<double>(sorted.size() - 1);
    const auto i = static_cast<std::size_t>(index);
    const double t = index - static_cast<double>(i);
    if (t == 0) return sorted[i];
    // Interpolate from the nearer end, as numpy does. Across a very wide
    // interval use lerp, which need not form the difference at all.
    const double a = sorted[i], b = sorted[i + 1], step = b - a;
    if (!std::isfinite(step)) return std::lerp(a, b, t);
    if (t == .5) return std::midpoint(a, b); // the difference may round away the middle
    return t < .5 ? a + step * t : b - step * (1 - t);
}

Range whiskers(const std::vector<double>& sorted, double q1, double q3, const BoxWhiskerOptions& o) {
    Range fence;
    if (const auto& p = o.whis_percentiles) {
        fence = {quantile(sorted, p->lo / 100), quantile(sorted, p->hi / 100)};
    } else {
        // A zero IQR stays zero even with an unlimited multiplier. When the
        // reach overflows, a fence can still be finite: work at 1/8 scale.
        const double reach = q1 == q3 ? 0 : (q3 - q1) * o.whis;
        if (std::isfinite(reach)) {
            fence = {q1 - reach, q3 + reach};
        } else {
            const double r = (q3 / 8 - q1 / 8) * o.whis;
            fence = {(q1 / 8 - r) * 8, (q3 / 8 + r) * 8};
        }
    }
    const auto first = std::lower_bound(sorted.begin(), sorted.end(), fence.lo);
    const auto last = std::upper_bound(sorted.begin(), sorted.end(), fence.hi);
    return {first == sorted.end() ? q1 : std::min(q1, *first),
            last == sorted.begin() ? q3 : std::max(q3, *std::prev(last))};
}

double sample_mean(const std::vector<double>& sorted) {
    // Leave headroom for the sum, and keep small terms across cancellation,
    // also when the lost parts cancel among themselves.
    const double n = static_cast<double>(sorted.size());
    const double largest = std::max(std::abs(sorted.front()), std::abs(sorted.back()));
    const double scale = largest > std::numeric_limits<double>::max() / (2 * n)
                             ? std::exp2(std::ceil(std::log2(2 * n))) : 1;
    const auto add = [](double& sum, double x) { // returns what rounding lost
        const double old = std::exchange(sum, sum + x);
        return std::abs(old) >= std::abs(x) ? (old - sum) + x : (x - sum) + old;
    };
    double sum = 0, lost = 0, rest = 0;
    for (double v : sorted) rest += add(lost, add(sum, v / scale));
    return std::clamp((sum + (lost + rest)) / n * scale, sorted.front(), sorted.back());
}

// The distance from the median down to `end`. Rounded, a positive end far
// below the median would come back as 0 and drop off a log axis.
double below(double med, double end) {
    const double d = med - end;
    return end > 0 && d >= med ? std::nextafter(med, 0.0) : d;
}

struct BoxPoints {
    std::vector<double> x, y;

    void add(double pos, double value) {
        x.push_back(pos);
        y.push_back(value);
    }

    void transpose() { x.swap(y); }
};

// Prepare every group before the first scatter call. Each series holds either
// one group (explicit colors) or the whole plot, initially vertical.
struct BoxSeries {
    BoxPoints boxes, outliers, means;
    ErrorBarData err;
    std::vector<std::string> labels, mean_labels;

    void append(double pos, double width, std::span<const double> sample, const BoxWhiskerOptions& o) {
        const auto sorted = sorted_sample(sample);
        const double half = width / 2;
        err.x_box_lo.push_back(half);
        err.x_box_hi.push_back(half);
        if (sorted.empty()) {
            // Mask both coordinates: automatic limits consider them independently.
            const double nan = std::numeric_limits<double>::quiet_NaN();
            boxes.add(nan, nan);
            err.y_box_lo.push_back(0);
            err.y_box_hi.push_back(0);
            err.y_cap_lo.push_back(0);
            err.y_cap_hi.push_back(0);
            labels.emplace_back();
            return;
        }
        const double q1 = quantile(sorted, .25), med = quantile(sorted, .5), q3 = quantile(sorted, .75);
        const Range ends = whiskers(sorted, q1, q3, o);
        // The scatter stores offsets, not endpoints. Check the coordinates
        // the renderer will reconstruct from those rounded differences.
        const double lower = below(med, ends.lo), upper = ends.hi - med;
        if (!std::isfinite(pos - half) || !std::isfinite(pos + half) ||
            !std::isfinite(med - lower) || !std::isfinite(med + upper))
            throw std::invalid_argument("box_whisker: box or whisker outside the representable range");
        boxes.add(pos, med);
        err.y_box_lo.push_back(below(med, q1));
        err.y_box_hi.push_back(q3 - med);
        err.y_cap_lo.push_back(lower);
        err.y_cap_hi.push_back(upper);
        char label[128];
        std::snprintf(label, sizeof(label), "Q1=%.4g, Q3=%.4g, whiskers=%.4g..%.4g", q1, q3, ends.lo, ends.hi);
        labels.emplace_back(label);
        if (o.means) {
            // Drawn above the box, a mean on its median takes the hover: it says the same.
            means.add(pos, sample_mean(sorted));
            mean_labels.emplace_back(label);
        }
        if (o.outliers) {
            // Lower tail first, preserving input order within each tail.
            for (double v : sample) if (std::isfinite(v) && v < ends.lo) outliers.add(pos, v);
            for (double v : sample) if (std::isfinite(v) && v > ends.hi) outliers.add(pos, v);
        }
    }

    void transpose() {
        boxes.transpose();
        outliers.transpose();
        means.transpose();
        err.x_box_lo.swap(err.y_box_lo);
        err.x_box_hi.swap(err.y_box_hi);
        err.x_cap_lo.swap(err.y_cap_lo);
        err.x_cap_hi.swap(err.y_cap_hi);
    }
};

// Options by value: a message handler called while plotting may change the caller's.
template<class Sheet, class Groups>
BoxWhiskerParts draw_boxes(Sheet& ax, const Groups& groups, const BoxWhiskerOptions o) {
    check_boxes(o, groups.size());
    if (groups.empty()) return {};
    double span = static_cast<double>(groups.size() - 1);
    if (!o.positions.empty()) {
        const auto [lo, hi] = std::minmax_element(o.positions.begin(), o.positions.end());
        span = *hi - *lo;
    }
    const double width = std::clamp(.15 * span, .15, .5);
    std::vector<BoxSeries> series(o.colors.empty() ? 1 : groups.size());
    bool any = false;
    for (std::size_t i = 0; i < groups.size(); ++i) {
        auto& s = series[o.colors.empty() ? 0 : i];
        s.append(group_position(o, i), group_width(o, i, width), groups[i], o);
        any = any || std::isfinite(s.boxes.y.back());
    }
    if (!any) return {};

    BoxWhiskerParts parts;
    Color cycle;
    for (std::size_t k = 0; k < series.size(); ++k) {
        auto& s = series[k];
        if (o.orientation == Orientation::Horizontal) s.transpose();
        ScatterOptions style;
        style.marker = MarkerStyle::None;
        style.alpha = 1;
        style.visible = o.visible;
        style.zorder = o.zorder;
        style.errorbar = {.linewidth = o.linewidth, .capsize = o.capsize, .box_alpha = o.box_alpha,
                          .whisker_from_box = true, .box_line = o.median_linewidth, .box_line_color = o.median_color};
        style.hint_labels = std::move(s.labels);
        // With colors the name waits for the call below: each call checks its math.
        if (k == 0) style.name = o.colors.empty() ? o.name : "";
        else style.color = o.colors[k];
        ax.scatter(s.boxes.x, s.boxes.y, s.err, std::move(style));
        parts.boxes.push_back(ax.last_object());
        // Only the first scatter takes a cycle color. Explicit colors replace
        // that first color after the call rather than skipping the step.
        if (k == 0) {
            const auto index = ax.scatter_count() - 1;
            auto first = ax.scatter_options(index);
            cycle = *first.color;
            if (!o.colors.empty()) {
                first.color = o.colors.front();
                first.name = o.name;
                ax.set_scatter_options(index, std::move(first));
            }
        }
    }
    const auto markers = [&](BoxPoints BoxSeries::*points, MarkerStyle marker, float size,
                             std::optional<Color> color, std::vector<ObjectId>& ids) {
        for (std::size_t k = 0; k < series.size(); ++k) {
            const auto& p = series[k].*points;
            if (p.x.empty()) continue;
            const Color c = color.value_or(o.colors.empty() ? cycle : o.colors[k]);
            ax.scatter(p.x, p.y, {.color = c, .size = size, .marker = marker,
                                  .visible = o.visible, .zorder = o.zorder, .alpha = 1,
                                  .hint_labels = points == &BoxSeries::means ? series[k].mean_labels : std::vector<std::string>{}});
            ids.push_back(ax.last_object());
        }
    };
    markers(&BoxSeries::outliers, o.outlier_marker, o.outlier_size, o.outlier_color, parts.outliers);
    markers(&BoxSeries::means, o.mean_marker, o.mean_size, o.mean_color, parts.means);
    return parts;
}

} // namespace

BoxWhiskerParts box_whisker(Axes& ax, std::span<const std::vector<double>> groups, const BoxWhiskerOptions& opts) {
    return draw_boxes(ax, groups, opts);
}

BoxWhiskerParts box_whisker(Plane2D& plane, std::span<const std::vector<double>> groups, const BoxWhiskerOptions& opts) {
    return draw_boxes(plane, groups, opts);
}

BoxWhiskerParts box_whisker(Axes& ax, std::span<const double> data, const BoxWhiskerOptions& opts) {
    return draw_boxes(ax, std::array{data}, opts);
}

BoxWhiskerParts box_whisker(Plane2D& plane, std::span<const double> data, const BoxWhiskerOptions& opts) {
    return draw_boxes(plane, std::array{data}, opts);
}

namespace {

void check_violins(const ViolinOptions& o, std::size_t n) {
    check_groups(o, n, "violin");
    if (o.points < 2 || o.points > 65536) throw std::invalid_argument("violin: points outside [2, 65536]");
    if (o.bandwidth && (!std::isfinite(*o.bandwidth) || *o.bandwidth <= 0))
        throw std::invalid_argument("violin: bandwidth must be finite and positive");
    for (float px : {o.median_size, o.linewidth, o.capsize, o.edge_linewidth})
        if (!std::isfinite(px) || px < 0) throw std::invalid_argument("violin: pixel lengths must be finite and nonnegative");
    if (!(0 <= o.body_alpha && o.body_alpha <= 1)) throw std::invalid_argument("violin: body_alpha outside [0, 1]");
}

// The normalizing constant cancels when the peak is scaled to the requested
// width. Beyond 39 standard deviations even a single term rounds to zero.
// Sum in sample order after sorting, independent of the input permutation.
double kernel_sum(const std::vector<double>& sorted, double x, double h) {
    auto first = sorted.begin(), last = sorted.end();
    if (h < 1.0 / 39) {
        first = std::lower_bound(first, last, x - 39 * h);
        last = std::upper_bound(first, last, x + 39 * h);
    }
    if (h == 0) return static_cast<double>(last - first); // a subnormal factor: only exact matches
    double sum = 0;
    for (; first != last; ++first) {
        const double z = (*first - x) / h;
        sum += std::exp(-.5 * z * z);
    }
    return sum;
}

FillData violin_body(std::vector<double> sorted, double pos, double width, const ViolinOptions& o) {
    const double lo = sorted.front(), hi = sorted.back(), half = width / 2;
    if (!std::isfinite(pos - half) || !std::isfinite(pos + half))
        throw std::invalid_argument("violin: body outside the representable range");

    // Scale by a power of two before taking differences or squaring them.
    // |v| < 1/2 also keeps sd * factor finite for every finite factor.
    // Center the variance calculation at the minimum: a narrow distribution
    // far from zero need not have a representable mean in the original units.
    int exponent = 0;
    std::frexp(std::max(std::abs(lo), std::abs(hi)), &exponent);
    const int shift = -1 - exponent;
    for (double& v : sorted) v = std::ldexp(v, shift);
    const double n = static_cast<double>(sorted.size()), base = sorted.front();
    double mean = 0;
    for (double v : sorted) mean += v - base;
    mean /= n;
    double squares = 0;
    for (double v : sorted) {
        const double d = (v - base) - mean;
        squares += d * d;
    }
    const double h = std::sqrt(squares / (n - 1)) * o.bandwidth.value_or(std::pow(n, -.2));
    FillData body;
    const auto count = static_cast<std::size_t>(o.points);
    body.x.resize(count);
    body.y1.resize(count);
    body.y2.resize(count);
    // As even_edges(): a sample on the grid must be hit exactly, or a narrow kernel misses it.
    // A step too large or too small for a normal double interpolates between the scaled ends instead.
    const double step = span_overflows(lo, hi) ? 0 : (hi - lo) / (o.points - 1);
    const bool lerp = step < std::numeric_limits<double>::min();
    double peak = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const double k = static_cast<double>(i);
        const double v = lerp ? std::ldexp(std::lerp(sorted.front(), sorted.back(), k / (o.points - 1)), -shift) : lo + k * step;
        body.x[i] = i + 1 == count ? hi : std::min(v, hi);
        body.y1[i] = kernel_sum(sorted, std::ldexp(body.x[i], shift), h);
        peak = std::max(peak, body.y1[i]); // at least one: the endpoints are samples
    }
    for (std::size_t i = 0; i < count; ++i) {
        const double radius = half * (body.y1[i] / peak);
        body.y1[i] = pos - radius;
        body.y2[i] = pos + radius;
    }
    return body;
}

struct ViolinSeries {
    BoxPoints points;
    ErrorBarData err;
    std::vector<std::string> labels;
    bool any = false, spread = false;

    void append(double pos, const std::vector<double>& sorted, bool lines) {
        const double nan = std::numeric_limits<double>::quiet_NaN();
        double lower = 0, upper = 0;
        if (sorted.empty()) {
            points.add(nan, nan);
            labels.emplace_back();
        } else {
            const double med = quantile(sorted, .5), lo = sorted.front(), hi = sorted.back();
            any = true;
            spread = spread || lo < hi;
            points.add(pos, med);
            if (lines) {
                lower = below(med, lo);
                upper = hi - med;
                if (!std::isfinite(med - lower) || !std::isfinite(med + upper))
                    throw std::invalid_argument("violin: range outside the representable range");
            }
            char label[128];
            std::snprintf(label, sizeof(label), "median=%.4g, min=%.4g, max=%.4g", med, lo, hi);
            labels.emplace_back(label);
        }
        if (lines) {
            err.y_cap_lo.push_back(lower);
            err.y_cap_hi.push_back(upper);
        }
    }
};

template<class Sheet, class Groups>
ViolinParts draw_violins(Sheet& ax, const Groups& groups, const ViolinOptions o) {
    check_violins(o, groups.size());
    if (groups.empty()) return {};
    const bool dots = o.medians && o.median_marker != MarkerStyle::None && o.median_size > 0;
    const bool ranges = o.lines && o.linewidth > 0;
    std::vector<ViolinSeries> series;
    if (dots || ranges) series.resize(o.colors.empty() ? 1 : groups.size());
    std::vector<FillData> bodies(groups.size());
    for (std::size_t i = 0; i < groups.size(); ++i) {
        auto sorted = sorted_sample(groups[i]);
        const double pos = group_position(o, i);
        if (!series.empty()) series[o.colors.empty() ? 0 : i].append(pos, sorted, ranges);
        if (!sorted.empty() && sorted.front() < sorted.back())
            bodies[i] = violin_body(std::move(sorted), pos, group_width(o, i, .5), o);
    }

    ViolinParts parts;
    parts.bodies.reserve(bodies.size());
    parts.lines.reserve(series.size());
    // A fill has no public color getter. Resolve the cycle once through an
    // empty scatter and remove it before drawing the bodies under the lines.
    ax.scatter({}, {}, ScatterOptions{.visible = false});
    const Color cycle = *ax.scatter_options(ax.scatter_count() - 1).color;
    ax.remove(ax.last_object());
    const auto color = [&](std::size_t i) { return o.colors.empty() ? cycle : o.colors[i]; };
    std::string name = o.name;
    for (std::size_t i = 0; i < bodies.size(); ++i) {
        const auto& b = bodies[i];
        // An empty fill has no limit points. Hide it too: otherwise even an
        // empty plane would contribute its offset to the parent axes' limits.
        FillOptions style{.orientation = o.orientation, .color = color(i), .alpha = o.body_alpha,
                          .edgecolor = o.edgecolor, .linewidth = o.edge_linewidth,
                          .visible = o.visible && !b.x.empty(), .zorder = o.zorder};
        const bool outline = o.edge_linewidth > 0 && o.edgecolor && o.edgecolor->a > 0;
        if (!b.x.empty() && o.body_alpha > 0 && (color(i).a > 0 || outline)) style.name.swap(name);
        ax.fill(b.x, b.y1, b.y2, std::move(style));
        parts.bodies.push_back(ax.last_object());
    }
    for (std::size_t i = 0; i < series.size(); ++i) {
        auto& s = series[i];
        if (o.orientation == Orientation::Horizontal) {
            s.points.transpose();
            s.err.x_cap_lo.swap(s.err.y_cap_lo);
            s.err.x_cap_hi.swap(s.err.y_cap_hi);
        }
        const Color dot = o.median_color.value_or(color(i)), line = o.line_color.value_or(color(i));
        // A transparent dot must not replace a visible range in the legend.
        const bool marker = dots && dot.a > 0;
        ScatterOptions style{.color = dot, .size = o.median_size, .marker = marker ? o.median_marker : MarkerStyle::None,
                             .visible = o.visible && s.any, .zorder = o.zorder, .alpha = 1,
                             .errorbar = {.color = line, .linewidth = o.linewidth, .capsize = o.capsize},
                             .hint_labels = std::move(s.labels)};
        if ((marker && s.any) || (ranges && s.spread && line.a > 0)) style.name.swap(name);
        ax.scatter(s.points.x, s.points.y, s.err, std::move(style));
        parts.lines.push_back(ax.last_object());
    }
    return parts;
}

} // namespace

ViolinParts violin(Axes& ax, std::span<const std::vector<double>> groups, const ViolinOptions& opts) {
    return draw_violins(ax, groups, opts);
}

ViolinParts violin(Plane2D& plane, std::span<const std::vector<double>> groups, const ViolinOptions& opts) {
    return draw_violins(plane, groups, opts);
}

ViolinParts violin(Axes& ax, std::span<const double> data, const ViolinOptions& opts) {
    return draw_violins(ax, std::array{data}, opts);
}

ViolinParts violin(Plane2D& plane, std::span<const double> data, const ViolinOptions& opts) {
    return draw_violins(plane, std::array{data}, opts);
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
