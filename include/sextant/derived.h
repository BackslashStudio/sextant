#pragma once
// The derived layer: plots that work something out from the data (bins, an
// extent) and then draw it through the target's public plotting calls.
// Each is a free function taking the target first; what it adds is an
// ordinary object of the core kind it called (a bar, a line, a heatmap) and reads
// back, picks and is removed as one. Nothing here reaches past the public API.
#include "axes.h"
#include "axes3d.h"
#include "export.h"
#include "polar_axes.h"
#include "style.h"
#include <concepts>
#include <initializer_list>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace sextant {
    // Binning options for hist(); bar drawing is BarOptions.
    struct HistOptions {
        // Divide by the total weight in range and the bin width (unit area).
        // With cumulative, sum the mass instead: the last bin is 1. A zero
        // total gives zero heights in either density mode.
        bool density = false;
        bool cumulative = false; // running totals, from the lowest bin
        std::optional<Range> range; // finite lo < hi; unset = data extent
        // Replaces bins and range. At least two finite, strictly increasing
        // edges; bins include the left edge, and only the last includes both.
        std::vector<double> edges;
        // Empty = unit weights, else one per sample (negative allowed).
        // A NaN weight skips that sample; infinite weights are invalid.
        std::vector<double> weights;
    };

    struct EcdfOptions {
        std::vector<double> weights; // as HistOptions; total must be nonzero
        bool complementary = false; // draw 1 - CDF instead
    };

    // A 2D histogram (hist2d()), as matplotlib's hist2d.
    struct Hist2dOptions {
        // Even bins: `xbins` x `ybins` over `xrange` x `yrange` (unset = the
        // extent of the points, widened by 0.5 each way when it is one value).
        int xbins = 10, ybins = 10;
        std::optional<Range> xrange, yrange;

        // Bin edges for an axis (at least two, finite, strictly increasing):
        // they replace its bins and range, e.g. log-spaced edges for a log axis.
        // With either set the histogram is a heatmap_rec(), else a heatmap().
        std::vector<double> x_edges, y_edges;

        // Each bin's count / (points inside the edges * bin area) rather than its count.
        bool density = false;

        // A bin whose value (count, or density) is below cmin or above cmax is
        // empty (NaN): cmin = 1 hides the empty bins.
        std::optional<double> cmin, cmax;

        Colormap cmap = Colormap::Viridis;
        ColorNorm norm;            // see ColorNorm
        // Unset = the bins' smallest and largest value (under log(), the smallest
        // above 0; under two_slope(), widened to keep the centre between them).
        std::optional<float> vmin, vmax;
        bool colorbar = false;
        std::string name;    // see HeatmapOptions::name
        bool visible = true; // see LineOptions::visible
        int zorder = 0; // see LineOptions::zorder
    };

    // Hexagonal counts (hist_hex()), as matplotlib's hexbin without weights.
    struct HistHexOptions {
        int xbins = 100;
        // Unset = max(1, floor(xbins / sqrt(3))) for approximately regular
        // hexagons in a square frame. Both bin counts must be positive.
        std::optional<int> ybins;
        // Centre ranges in data units, finite with lo < hi. Unset = extent of
        // the finite pairs, widened by 0.5 each way for a single value, or
        // [0, 1] without any. Both x ends expand by 1e-9 times the span.
        std::optional<Range> xrange, yrange;
        std::optional<double> cmin; // omit counts below this; unset keeps zeros

        Colormap cmap = Colormap::Viridis;
        ColorNorm norm;
        std::optional<float> vmin, vmax; // as Hist2dOptions, over retained counts
        bool colorbar = false;
        std::string name;    // colorbar label
        bool visible = true;
        int zorder = 0;
    };

    struct BoxWhiskerOptions {
        // One finite position per group, or empty for 1, 2, ... .
        std::vector<double> positions;
        // Full widths in data units, one positive finite value or one per group.
        // Empty = 0.15 times the span of the positions, clamped to [0.15, 0.5].
        std::vector<double> widths;
        Orientation orientation = Orientation::Vertical; // Horizontal puts positions along y
        // Whisker reach beyond each quartile, a nonnegative multiple of the
        // interquartile range. Infinity reaches both extremes unless the quartiles coincide.
        double whis = 1.5;
        // Set: the whiskers reach these percentiles instead, e.g. Range{5, 95}, 0 <= lo <= hi <= 100.
        std::optional<Range> whis_percentiles;
        float capsize = 6.0f; // total cap length in pixels; 0 omits caps
        bool outliers = true;
        MarkerStyle outlier_marker = MarkerStyle::Circle;
        float outlier_size = 6.0f; // diameter in pixels
        std::optional<Color> outlier_color; // unset = the group's color
        bool means = false;
        MarkerStyle mean_marker = MarkerStyle::Triangle;
        float mean_size = 8.0f; // diameter in pixels
        std::optional<Color> mean_color; // unset = the group's color
        std::vector<Color> colors; // one per group, or empty for one cycle color
        std::optional<Color> median_color; // unset = the group's color
        float median_linewidth = 2.0f; // pixels; 0 hides the median
        float linewidth = 1.0f; // box outline and whiskers in pixels; 0 hides both and the fill
        float box_alpha = 0.25f; // fill opacity multiplier in [0, 1]; 0 = outline only
        std::string name; // legend label on the first box only; empty = no key
        bool visible = true; // all parts, as LineOptions::visible
        int zorder = 0; // all parts, as LineOptions::zorder
    };

    // Ordinary scatter objects, removable individually. With colors, boxes[k]
    // is group k (even if empty); otherwise one object holds all the boxes.
    // Each enabled marker series has one object, or one per group with colors,
    // in group order, omitting objects with no points. No finite observations
    // across all groups gives three empty lists and takes no cycle color.
    struct BoxWhiskerParts {
        std::vector<ObjectId> boxes, outliers, means;
    };

    struct ViolinOptions {
        std::vector<double> positions; // one finite position per group; empty = 1, 2, ...
        // Full peak widths in data units: one positive finite value or one per group. Empty = 0.5.
        std::vector<double> widths;
        Orientation orientation = Orientation::Vertical; // Horizontal puts positions along y
        int points = 100; // equally spaced density samples including both ends, 2 to 65536
        // Positive finite multiplier of the sample standard deviation (divisor n-1).
        // Unset = Scott's factor n^(-1/5), n the group's finite sample count.
        std::optional<double> bandwidth;
        bool medians = true; // show a dot at each median
        MarkerStyle median_marker = MarkerStyle::Circle;
        float median_size = 6.0f; // diameter in pixels; 0 hides the dot
        std::optional<Color> median_color; // unset = the group's color
        bool lines = true; // join the minimum and maximum, independent of the dot
        float linewidth = 1.0f; // range line and caps in pixels; 0 hides both
        std::optional<Color> line_color; // unset = the group's color
        float capsize = 6.0f; // total cap length in pixels; 0 omits caps
        float body_alpha = 0.3f; // opacity multiplier in [0, 1], including the outline
        std::optional<Color> edgecolor; // outline color; unset = the group's color
        float edge_linewidth = 0.0f; // outline width in pixels; 0 omits the outline
        std::vector<Color> colors; // one per group, or empty for one cycle color
        std::string name; // legend label on the first drawn body, else the first drawn scatter; empty = no key
        bool visible = true; // all parts, as LineOptions::visible
        int zorder = 0; // all parts, as LineOptions::zorder
    };

    // Removable fills and scatters. bodies[k] is group k, an empty fill for
    // an empty or constant sample. One scatter holds the ranges and medians,
    // or one per group with colors (including gaps); none with both off.
    struct ViolinParts {
        std::vector<ObjectId> bodies, lines;
    };

    // A histogram of `data` in `bins` even bins over its extent (widened by 0.5
    // each way when it is one value), drawn as bar() at the bin centres: the
    // result is a bar for read-back (bar_count(), bar_data() with the counts),
    // picking and removal. BarOptions::width is a fraction of the bin width;
    // the default argument sets it to 1.0 (bins touch), and passing your own
    // BarOptions restores 0.8. BarOptions::orientation Horizontal lays the bins
    // along y, and BarOptions::bottom takes one value or one per bin. Explicit
    // BarOptions::widths override the fraction with absolute thicknesses, even
    // for unequal bins; neither option changes the density calculation.
    // Skip non-finite samples and samples outside the bins. No finite samples
    // or bins < 1 (without edges) adds nothing; finite samples all outside
    // give zero counts. Invalid edges, range or weights, indistinguishable
    // edges or unrepresentable bin widths or densities throw
    // std::invalid_argument before adding anything.
    SEXTANT_API Axes& hist(Axes& ax, std::span<const double> data, int bins = 10,
                           BarOptions bar_opts = {.width = 1.0f}, HistOptions hist_opts = {});
    SEXTANT_API Plane2D& hist(Plane2D& plane, std::span<const double> data, int bins = 10,
                              BarOptions bar_opts = {.width = 1.0f}, HistOptions hist_opts = {});

    // Angles in radians, wrapped into one turn starting at the first edge
    // (default [0, 2*pi)). Give increasing bounds across the seam, e.g.
    // [3*pi/2, 5*pi/2] for the half turn centred on zero. As in PolarAxes::bar,
    // only Orientation::Vertical is valid.
    SEXTANT_API PolarAxes& hist(PolarAxes& ax, std::span<const double> data, int bins = 10,
                                BarOptions bar_opts = {.width = 1.0f}, HistOptions hist_opts = {});

    // Empirical cumulative distribution as one line, sorted by value. Starts
    // at 0 (StepsPost) or, for the complement, 1 (StepsPre); overrides drawstyle.
    // Skip non-finite samples and NaN weights; no samples left adds nothing.
    // Invalid weights or a zero total throw std::invalid_argument.
    SEXTANT_API Axes& ecdf(Axes& ax, std::span<const double> data,
                           LineOptions line_opts = {}, EcdfOptions opts = {});
    SEXTANT_API Plane2D& ecdf(Plane2D& plane, std::span<const double> data,
                              LineOptions line_opts = {}, EcdfOptions opts = {});

    // A 2D histogram of the points (x[i], y[i]), as matplotlib's hist2d: the
    // count (or density) of each bin, drawn as a heatmap() over even bins, or
    // as a heatmap_rec() when Hist2dOptions gives edges for either axis. The
    // result counts in heatmap_count(), and its values read back through
    // heatmap_data() (x slowest, y index 0 the lowest y bin). A point outside the bins or with
    // a NaN coordinate is not counted. Throws std::invalid_argument if x and y
    // differ in length, a bin count is < 1, a range is non-finite or empty,
    // edges are too few, non-finite or not increasing, or the norm doesn't fit
    // vmin/vmax; nothing is added then.
    SEXTANT_API Axes& hist2d(Axes& ax, std::span<const double> x, std::span<const double> y,
                             Hist2dOptions opts = {});

    // Count finite pairs in hexagons in data units. Edge hexagons extend
    // beyond the ranges; points outside all hexagons are ignored. Adds one
    // heatmap_tri(), or nothing if cmin removes every hexagon.
    // heatmap_tri_data() lists the (xbins+1) x (ybins+1) grid first, then
    // the xbins x ybins grid offset by half a step on both axes, x slowest
    // in each, omitted bins skipped. Each hexagon has six consecutive vertices
    // with its count, counter-clockwise from lower right: lower right, upper
    // right, top, upper left, lower left, bottom. The centre is midway between
    // the top and bottom. Hover reports the count as the triangle's value.
    // Throws std::invalid_argument before plotting for unequal lengths, bad
    // ranges or bin counts, more than 2^22 hexagons before filtering, a grid
    // spacing or extent that is zero, subnormal or not finite, corners that coincide or
    // overflow, or a norm that doesn't fit the colour limits.
    SEXTANT_API Axes& hist_hex(Axes& ax, std::span<const double> x, std::span<const double> y,
                               HistHexOptions opts = {});
    SEXTANT_API Plane2D& hist_hex(Plane2D& plane, std::span<const double> x, std::span<const double> y,
                                  HistHexOptions opts = {});

    // Linear quartiles of the finite observations. Whiskers reach the last
    // observations within whis, but stop no nearer than the box edges. Points
    // beyond are outliers. Empty groups keep their slot as a NaN point.
    // One color-cycle step per plot, even with explicit colors. Invalid option
    // values or lengths, non-finite or negative pixel lengths, or box edges or
    // whisker offsets outside the double range throw std::invalid_argument
    // before anything is drawn. Box edges and whisker ends are stored as
    // distances from the median, so they are exact only to its rounding: on a
    // log axis an end over 15 decades below its median is drawn too high.
    SEXTANT_API BoxWhiskerParts box_whisker(Axes& ax, std::span<const std::vector<double>> groups,
                                            const BoxWhiskerOptions& opts = {});
    SEXTANT_API BoxWhiskerParts box_whisker(Plane2D& plane, std::span<const std::vector<double>> groups,
                                            const BoxWhiskerOptions& opts = {});
    SEXTANT_API BoxWhiskerParts box_whisker(Axes& ax, std::span<const double> data,
                                            const BoxWhiskerOptions& opts = {});
    SEXTANT_API BoxWhiskerParts box_whisker(Plane2D& plane, std::span<const double> data,
                                            const BoxWhiskerOptions& opts = {});

    // C++20 spans don't take braced lists. Use a vector for the flat list
    // so the grouped overload wins for {} and for singletons {{1}, {2}}.
    template<class Sheet> requires (std::same_as<Sheet, Axes> || std::same_as<Sheet, Plane2D>)
    BoxWhiskerParts box_whisker(Sheet& sheet, std::initializer_list<std::vector<double>> groups,
                                const BoxWhiskerOptions& opts = {}) {
        return box_whisker(sheet, std::span(groups), opts);
    }
    template<class Sheet> requires (std::same_as<Sheet, Axes> || std::same_as<Sheet, Plane2D>)
    BoxWhiskerParts box_whisker(Sheet& sheet, const std::vector<double>& data,
                                const BoxWhiskerOptions& opts = {}) {
        return box_whisker(sheet, std::span(data), opts);
    }

    // Mirror each group's Gaussian kernel density from minimum to maximum,
    // scaling each peak to its own width. Skip non-finite values. A group
    // without spread retains its median; a group without data draws nothing.
    // One color-cycle step even with explicit colors; no groups takes none.
    // Invalid option values or lengths, negative or non-finite pixel lengths,
    // or body edges or range offsets outside the double range throw
    // std::invalid_argument before drawing. Range ends have the same rounding
    // limits as box_whisker()'s whiskers.
    SEXTANT_API ViolinParts violin(Axes& ax, std::span<const std::vector<double>> groups,
                                   const ViolinOptions& opts = {});
    SEXTANT_API ViolinParts violin(Plane2D& plane, std::span<const std::vector<double>> groups,
                                   const ViolinOptions& opts = {});
    SEXTANT_API ViolinParts violin(Axes& ax, std::span<const double> data, const ViolinOptions& opts = {});
    SEXTANT_API ViolinParts violin(Plane2D& plane, std::span<const double> data, const ViolinOptions& opts = {});

    template<class Sheet> requires (std::same_as<Sheet, Axes> || std::same_as<Sheet, Plane2D>)
    ViolinParts violin(Sheet& sheet, std::initializer_list<std::vector<double>> groups,
                       const ViolinOptions& opts = {}) {
        return violin(sheet, std::span(groups), opts);
    }
    template<class Sheet> requires (std::same_as<Sheet, Axes> || std::same_as<Sheet, Plane2D>)
    ViolinParts violin(Sheet& sheet, const std::vector<double>& data, const ViolinOptions& opts = {}) {
        return violin(sheet, std::span(data), opts);
    }

    // heatmap() of row-major rows x cols values over x in [0, cols], y in
    // [0, rows]: unit cells, so tick 3 is the boundary between columns 2 and 3.
    // Values and hint_labels use row*cols + col on input only. Read-back,
    // replacement and picking are x slowest, as for heatmap().
    SEXTANT_API Axes& imshow(Axes& ax, std::span<const double> data, int rows, int cols,
                             HeatmapOptions opts = {});

    // The same on a 3D plane, over its (u, v).
    SEXTANT_API Plane2D& imshow(Plane2D& plane, std::span<const double> data, int rows, int cols,
                                HeatmapOptions opts = {});
} // namespace sextant
