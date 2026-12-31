# Option reference

Every option struct, enum and data struct in the public API, with its defaults.
Write option structs with designated initializers, naming only the fields you
set, in the order they appear here. Sizes are logical pixels (1/96 inch) unless
a row says otherwise; colours are `Color`.

For how these are used, see the [API guide](api.md) and [3D plots](3d.md).

- [Figure and output](#figure-and-output): [FigureOptions](#figureoptions) ·
  [FigureMargins](#figuremargins) · [SuptitleOptions](#suptitleoptions) · [SharedTitleOptions](#sharedtitleoptions) ·
  [SubplotSpan](#subplotspan) · [FigureSize](#figuresize) ·
  [PngExportOptions](#pngexportoptions) · [SvgExportOptions](#svgexportoptions) ·
  [SvgSaveReport](#svgsavereport) · [SvgRender](#svgrender) · [RgbaImage](#rgbaimage) ·
  [FrameStats](#framestats)
- [2D plot options](#2d-plot-options): [LineOptions](#lineoptions) ·
  [ScatterOptions](#scatteroptions) · [ScatterZOptions](#scatterzoptions) ·
  [BarOptions](#baroptions) · [HistOptions](#histoptions) · [EcdfOptions](#ecdfoptions) ·
  [BoxWhiskerOptions](#boxwhiskeroptions) · [BoxWhiskerParts](#boxwhiskerparts) ·
  [ViolinOptions](#violinoptions) · [ViolinParts](#violinparts) ·
  [HeatmapOptions](#heatmapoptions) · [ImageOptions](#imageoptions) ·
  [HeatmapRecOptions](#heatmaprecoptions) · [HeatmapTriOptions](#heatmaptrioptions) ·
  [ContourOptions](#contouroptions) · [Hist2dOptions](#hist2doptions) ·
  [HistHexOptions](#histhexoptions) · [ColorNorm](#colornorm) ·
  [FillOptions](#filloptions) · [StackOptions](#stackoptions) · [BarStackOptions](#barstackoptions) ·
  [QuiverOptions](#quiveroptions) ·
  [AxLineOptions](#axlineoptions) · [AxSpanOptions](#axspanoptions) ·
  [PolyOptions](#polyoptions) · [CircleOptions](#circleoptions) · [WedgeOptions](#wedgeoptions) ·
  [PieOptions](#pieoptions) ·
  [Range](#range) · [ErrorBar](#errorbar) · [ErrorBarOptions](#errorbaroptions)
- [Decoration and style](#decoration-and-style): [Color](#color) · [Colormap](#colormap) ·
  [AxesStyle](#axesstyle) · [Spine](#spine) · [ScaleOptions](#scaleoptions) · [GridOptions](#gridoptions) ·
  [SecondaryAxisStyle](#secondaryaxisstyle) · [InsetIndicatorOptions](#insetindicatoroptions) ·
  [LegendOptions](#legendoptions) · [ColorbarOptions](#colorbaroptions)
- [Text](#text): [Pos](#pos) · [TextOptions](#textoptions) · [ArrowOptions](#arrowoptions)
- [Events](#events): [Event](#event) · [ObjectLocation](#objectlocation)
- [3D options](#3d-options): [Camera3D](#camera3d) · [Vec3](#vec3) ·
  [BoxAspect](#boxaspect) · [Aspect3D](#aspect3d) · [Box3DStyle](#box3dstyle) ·
  [Plane2DOptions](#plane2doptions) · [Bar3DOptions](#bar3doptions) ·
  [SurfaceOptions](#surfaceoptions) · [SurfaceTriOptions](#surfacetrioptions) ·
  [IsosurfaceOptions](#isosurfaceoptions) · [VolumeOptions](#volumeoptions) · [VolumeOpacity](#volumeopacity) ·
  [Scatter3DOptions](#scatter3doptions) · [Line3DOptions](#line3doptions) ·
  [Quiver3DOptions](#quiver3doptions) · [ErrorBar3D](#errorbar3d) · [ErrorBar3DOptions](#errorbar3doptions)
- [Enums](#enums)
- [Data structs](#data-structs)

---

## Figure and output

### FigureOptions

Passed to `Figure::create()`.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `width`, `height` | `int` | `800`, `600` | Size of the plot area, which is what `savefig()` writes. A window grows by its menu bar and panels |
| `title` | `std::string` | `"sextant"` | Window title bar |
| `resizable` | `bool` | `true` | Whether the window can be resized |
| `dpi` | `float` | `96` | PNG resolution: `dpi / 96` output pixels per logical pixel. Finite and positive |
| `subplot_col_gap`, `subplot_row_gap` | `float` | `0` | Space between subplot cells (a cell includes its decorations) |
| `margins` | `FigureMargins` | 10 each | Figure edge to subplot grid; also `set_margins()` |
| `background` | `Color` | `{0.93, 0.93, 0.93, 1}` | Fill behind everything (margins, gaps, suptitle); alpha 0 is transparent in PNG and SVG. Also `set_background()` |
| `mathtext` | `bool` | `true` | Draw `$...$` spans in every string as math; `false` draws every string as written |
| `math_fontset` | `MathFontset` | `Text` | The font math draws in, from the fonts installed: `Text` the text's own, `Stix` (STIX Two Math, STIX Two Text, STIXGeneral), `Cm` (Latin Modern Math, CMU Serif, Latin Modern Roman), `Custom` the file at `math_font_path`. None installed: the text font, and one message. Fixed at `create()` |
| `math_font_path` | `std::string` | empty | The font file for `MathFontset::Custom` |
| `pick_radius` | `float` | `12` | How near, in pixels, the cursor must come to a point, marker, arrow or path vertex for hover and picks; bars, fills and heatmaps answer inside them. Finite and >= 0; also `set_pick_radius()` |
| `panel_width` | `float` | `240` | Initial width of the window's side panels. Never exported |
| `supersample` | `int` | `2` | Supersampling for window, PNG and the images of an SVG's 3D scenes, 1..4; 1 disables. Cost is quadratic. No effect on vector output |
| `vsync` | `bool` | `true` | Cap the render loop at the display refresh rate. Turn off only to measure |
| `theme` | `PanelTheme` | `Light` | Look of the window's panels (not the plot) |
| `navigate` | `bool` | `true` | Mouse navigation starts on; `false` starts the window with Edit → Navigate off. No effect on exports |

### FigureMargins

| Field | Type | Default | Meaning |
|---|---|---|---|
| `left`, `right`, `top`, `bottom` | `float` | `10` each | Space between the figure edge and the subplot grid |

### SuptitleOptions

Passed to `Figure::set_suptitle_style()`. The text is `Figure::suptitle()`.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `fontsize` | `float` | `21` | Also set by `suptitle(text, fontsize)` |
| `color` | `Color` | `{0.1, 0.1, 0.1, 1}` | |
| `font_path` | `std::string` | empty | Absolute font file path; empty = default font |
| `align` | `HAlign` | `Center` | `Left`/`Right` anchor to the figure edge |
| `offset_x`, `offset_y` | `float` | `0` | Nudge as drawn; does not enlarge the title band |

### SharedTitleOptions

`Figure::set_supxtitle_style()` and `Figure::set_supytitle_style()` take independent
settings with the same fields as [SuptitleOptions](#suptitleoptions). `fontsize` defaults
to `16.5` px, also set by `supxtitle(text, fontsize)` or `supytitle(text, fontsize)`.
`align` refers to the grid edge: `Left`/`Right` mean bottom/top on the rotated y title.
Positive offsets move right and down on screen without changing the reserved space.

### SubplotSpan

`add_subplot(rows, cols, {first, last})`. Write it braced.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `first` | `int` | `1` | Top-left cell, 1-based, row-major |
| `last` | `int` | `1` | Bottom-right cell |

### FigureSize

Returned by `size_for_frame()`.

| Field | Type | Meaning |
|---|---|---|
| `width`, `height` | `int` | Figure size; `{0, 0}` when there are no axes to size against |

### PngExportOptions

Passed to `Figure::savefig_png()`.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `peel_layers` | `int` | `0` (= 8) | Depth-peeling layers for translucent 3D, 1..64 |
| `dpi` | `float` | `0` (= `FigureOptions::dpi`) | Resolution of this file; same layout at any dpi |

### SvgExportOptions

Passed to `Figure::savefig_svg()` and `render_svg()`; only 3D scenes read it. Each zorder
group of a scene is written as one transparent image by default, at twice the figure's dpi,
while the box, ticks, labels, legend, colorbars and text stay vector. A vector group is
ordered per piece (interpenetrating geometry is split) within the two bounds below.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `max_splits` | `std::size_t` | `0` (= `8 × polygons + 64`) | Vector groups: polygon splits allowed; the bound that binds in practice |
| `max_tests` | `std::size_t` | `0` (= 20,000,000) | Vector groups: pairwise comparisons allowed; the wall-clock bound |
| `plane_image` | `PlaneImage` | `Warped` | A plane's heatmap in a vector group is one image: `Warped` samples the perspective view at the group's image dpi, clipped to the plane; `Affine` writes it unwarped under one transform, easier to edit but approximate under perspective (reported in `SvgSaveReport::warning`; where the near plane cuts it, `Warped` is used). Under orthographic projection both place it with one affine transform |
| `rules` | `std::vector<Rule>` | empty | What the calls below add: `axes` (`std::optional<std::weak_ptr<Axes3D>>`, unset = every axes), `zorder` (`std::optional<int>`, unset = every group), `dpi` (`float`, 0 = vector) |

| Member | Meaning |
|---|---|
| `vectorize()` | Every group vector: the all-vector file |
| `vectorize(ax)`, `vectorize(ax, zorder)` | The groups of one `Axes3D`, or one zorder group of it |
| `raster_res(dpi)`, `raster_res(ax, dpi)`, `raster_res(ax, zorder, dpi)` | An image at `dpi` for the same scopes; the layout does not change. A `dpi` that is not finite and positive throws `std::invalid_argument` |

Each call returns the options, so calls chain:
`SvgExportOptions{}.vectorize().raster_res(ax, 300)` keeps one axes as images at 300 dpi.
The most specific rule wins (a group over an axes over the figure), and of two equally
specific ones the later. A rule for an axes not in the figure is ignored and reported. With
no OpenGL context every group is written as vector (`SvgSaveReport::raster_fallback`).

A visible `volume()` has no vector form. The export throws `std::invalid_argument` if its
group is vector, and `std::runtime_error` if no image can be drawn; neither touches the
file. `vectorize().raster_res(ax, zorder, dpi)` keeps just that group an image.

### SvgSaveReport

Returned by `Figure::savefig_svg()`.

| Field | Type | Meaning |
|---|---|---|
| `scene_order_exact` | `bool` | `false` if a bound was hit and part of a vector group is in plain depth order |
| `splits`, `tests` | `std::size_t` | Work done |
| `warning` | `std::string` | Which bound was hit and the number to beat; also ignored axes, the raster fallback, an `Affine` plane image's approximation or near-plane fallback, and a reduced image resolution. Empty when there is nothing to report. `render_svg()` also sends it through `set_message_handler()` |
| `raster_fallback` | `bool` | `true` when no OpenGL context could be made (or a plane's image failed): every group was written as vector |

### SvgRender

Returned by `Figure::render_svg()`.

| Field | Type | Meaning |
|---|---|---|
| `svg` | `std::string` | The document `savefig_svg()` would write |
| `report` | `SvgSaveReport` | As `savefig_svg()` returns |

### RgbaImage

Returned by `Figure::render_rgba()`: the pixels a PNG export encodes.

| Field | Type | Meaning |
|---|---|---|
| `width`, `height` | `int` | Output pixels (follow `PngExportOptions::dpi`) |
| `pixels` | `std::vector<std::uint8_t>` | 8-bit RGBA, top row first, no padding: `width * height * 4` bytes |

### FrameStats

Returned by `Figure::frame_stats()`; cumulative since `show()`.

| Field | Type | Meaning |
|---|---|---|
| `frames` | `unsigned long long` | Frames rendered |
| `total_ms` | `double` | Summed render work, excluding the vsync-blocking swap |
| `last_ms` | `double` | The most recent frame |
| `max_ms` | `double` | The worst single frame |

---

## 2D plot options

### LineOptions

On `Axes`, a non-finite point breaks the line. Each run has square ends and starts
its dash pattern anew, in the window, PNG and SVG.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `color` | `std::optional<Color>` | unset | Unset = the axes' next [colour-cycle](api.md#the-model) colour, taken at the call |
| `linewidth` | `float` | `1.5` | |
| `linestyle` | `LineStyle` | `Solid` | `None` draws no stroke and drops the series from the legend |
| `name` | `std::string` | empty | Legend key |
| `show_legend` | `bool` | `true` | Keyed when this is true and `name` is not empty |
| `visible` | `bool` | `true` | `false` hides the object as if absent: not drawn or exported, no legend key, colorbar, hover or pick, and out of the automatic limits. Its data stays. Also `set_line_visible()` and the like |
| `zorder` | `int` | `0` | Draw order: objects draw in ascending `zorder`, equal ones in call order. Also `Axes::set_zorder()` |
| `alpha` | `float` | `1` | |
| `loop` | `bool` | `false` | Add a closing segment from the last point to the first |
| `marker` | `MarkerStyle` | `None` | Markers at the points, in the line's colour and alpha, over the stroke (matplotlib's `'o-'`); with `LineStyle::None` they draw alone; the legend key shows both. Not on `PolarAxes::plot()` |
| `markersize` | `float` | `20` | Marker diameter, as `ScatterOptions::size`; finite and >= 0 |
| `drawstyle` | `DrawStyle` | `Default` | `StepsPre`, `StepsMid`, `StepsPost` draw the line as steps |
| `errorbar` | `ErrorBarOptions` | | Style of the error bars passed as an `ErrorBar` |
| `hint_labels` | `std::vector<std::string>` | empty | Extra hover text per point |

### ScatterOptions

| Field | Type | Default | Meaning |
|---|---|---|---|
| `color` | `std::optional<Color>` | unset | As `LineOptions::color` |
| `size` | `float` | `20` | Marker diameter; constant under zoom |
| `sizes` | `std::vector<double>` | empty | One diameter per point (a bubble chart); empty = `size`. A NaN or non-positive size hides the point. Kept as data: `ScatterData::sizes` |
| `marker` | `MarkerStyle` | `Circle` | |
| `name` | `std::string` | empty | Legend key |
| `show_legend` | `bool` | `true` | |
| `visible` | `bool` | `true` | As `LineOptions::visible` |
| `zorder` | `int` | `0` | As `LineOptions::zorder` |
| `alpha` | `float` | `0.8` | Opacity of the whole marker (fill, outline, error bars), multiplying each colour's own alpha |
| `filled` | `bool` | `true` | `false` draws the outline only (`edge_linewidth` > 0): a hollow marker |
| `edgecolor` | `std::optional<Color>` | unset | Outline colour; unset = the fill colour |
| `edge_linewidth` | `float` | `0` | Outline width, drawn inside the marker; 0 = none. The stroke width of the line markers |
| `errorbar` | `ErrorBarOptions` | | |
| `hint_labels` | `std::vector<std::string>` | empty | |

### ScatterZOptions

| Field | Type | Default | Meaning |
|---|---|---|---|
| `cmap` | `Colormap` | `Viridis` | |
| `size` | `float` | `20` | |
| `sizes` | `std::vector<double>` | empty | As `ScatterOptions::sizes` |
| `marker` | `MarkerStyle` | `Circle` | |
| `alpha` | `float` | `0.8` | |
| `filled` | `bool` | `true` | As `ScatterOptions::filled` |
| `edgecolor`, `edge_linewidth` | | unset, `0` | As in `ScatterOptions`; unset colour = each point's own |
| `vmin`, `vmax` | `float` | `0`, `1` | Data range the colormap spans |
| `norm` | `ColorNorm` | `linear()` | How values land on the colormap: see [ColorNorm](#colornorm) |
| `colorbar` | `bool` | `false` | Draw a colorbar for this series |
| `name` | `std::string` | empty | Titles the colorbar; also the legend key (marker filled white, black edge) |
| `show_legend` | `bool` | `true` | |
| `visible` | `bool` | `true` | As `LineOptions::visible` |
| `zorder` | `int` | `0` | As `LineOptions::zorder` |
| `errorbar` | `ErrorBarOptions` | | Unset colour = black |
| `hint_labels` | `std::vector<std::string>` | empty | Default hover text is `x=.., y=.., z=..` |

### BarOptions

Also the bar style of `sextant::hist()`. On `PolarAxes` only `Vertical` is valid.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `color` | `std::optional<Color>` | unset | As `LineOptions::color` |
| `orientation` | `Orientation` | `Vertical` | `Horizontal` lays the bars along x (matplotlib's `barh`) |
| `bottom` | `std::vector<double>` | empty | Where each bar starts: one value, or one per bar (stacking, waterfalls). Kept as data: `BarData::bottom` |
| `width` | `float` | `0.8` | Fraction of the bar spacing (for `hist()`, of the bin width) |
| `alpha` | `float` | `1` | |
| `name` | `std::string` | empty | Legend key |
| `show_legend` | `bool` | `true` | |
| `visible` | `bool` | `true` | As `LineOptions::visible` |
| `zorder` | `int` | `0` | As `LineOptions::zorder` |
| `edgecolor` | `Color` | `Black` | |
| `linewidth` | `float` | `0.5` | Edge width |
| `errorbar` | `ErrorBarOptions` | | Hung off the bar's end; unset colour = `edgecolor` |
| `hint_labels` | `std::vector<std::string>` | empty | |
| `widths` | `std::vector<double>` | empty | Full thicknesses in data units (radians on polar axes), overriding `width`. Finite and >= 0, or NaN to skip the bar and its error bars |
| `colors` | `std::vector<Color>` | empty | Fill colours instead of `color`, multiplied by `alpha`. The first supplies the legend key; the axes' colour cycle does not advance |

`widths` and `colors` are data, like `bottom`. Unlike `bottom`, neither repeats a
single entry: give one per bar or leave the vector empty. Read and replace them
through `BarData` or `bar_options()` / `set_bar_options()`.

### HistOptions

In `<sextant/derived.h>`; the binning of `sextant::hist()` on `Axes`, `Plane2D` and
`PolarAxes`. The result is a bar. Omit `BarOptions` and `width` is 1 (bins touch);
pass your own and it defaults to 0.8. `widths` overrides that fraction even for
unequal bins. Neither setting changes the density.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `density` | `bool` | `false` | Divide each bin's weight by the total in range and the bin width. With `cumulative`, divide the running total by the total in range only (last bin 1). A zero total gives zero heights in either case |
| `cumulative` | `bool` | `false` | Running totals from the lowest bin |
| `range` | `std::optional<Range>` | unset | Extent for even bins (10 by default); finite `lo < hi`. Unset = the samples' extent, widened by 0.5 each way for a single value; on polar axes, one turn from 0 |
| `edges` | `std::vector<double>` | empty | Instead of `bins` and `range`: at least two finite, strictly increasing edges. Each bin includes its left edge; only the last includes its right edge |
| `weights` | `std::vector<double>` | empty | One per sample, or empty for unit weights. Negative weights are allowed; NaN skips the sample, infinity throws |

Polar angles wrap into one turn from the first edge, in radians. Non-finite
samples are skipped. No samples left adds nothing; samples all outside the bins
give zero heights.

### EcdfOptions

In `<sextant/derived.h>`; for `sextant::ecdf()` on `Axes` and `Plane2D`. The
empirical cumulative distribution is one line, sorted by value. `ecdf()` sets
`LineOptions::drawstyle` itself.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `weights` | `std::vector<double>` | empty | As in [HistOptions](#histoptions). No samples left adds nothing; otherwise a zero total throws |
| `complementary` | `bool` | `false` | `true` draws 1 minus the distribution (`StepsPre`, from 1 to 0) instead of `StepsPost` from 0 to 1 |

### BoxWhiskerOptions

In `<sextant/derived.h>`; for `sextant::box_whisker()` on `Axes` and `Plane2D`.
Each box spans the first to third quartiles of one group's finite observations,
with a line at the median. Quartiles use linear interpolation. Whiskers reach the
outermost observations within the bounds below, stopping no nearer than the box
edges. Pixel lengths must be finite and nonnegative.

Box edges and whisker ends are stored as offsets from the median, as are the
range ends in `violin()`. On a log axis an end more than 15 decades below the
median can appear too high.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `positions` | `std::vector<double>` | empty | One finite position per group; empty = 1, 2, … |
| `widths` | `std::vector<double>` | empty | Full box widths in data units, one positive finite value or one per group. Empty = 0.15 times the span of the positions, clamped to [0.15, 0.5] |
| `orientation` | `Orientation` | `Vertical` | `Horizontal` puts the positions along y |
| `whis` | `double` | `1.5` | Reach beyond each quartile in multiples of the interquartile range; >= 0. Infinity reaches both extremes unless the quartiles coincide |
| `whis_percentiles` | `std::optional<Range>` | unset | Percentile bounds instead of `whis`, e.g. `Range{5, 95}`; `0 <= lo <= hi <= 100` |
| `capsize` | `float` | `6` | Total cap length; 0 = no caps |
| `outliers` | `bool` | `true` | Mark observations beyond the whiskers |
| `outlier_marker` | `MarkerStyle` | `Circle` | |
| `outlier_size` | `float` | `6` | Marker diameter |
| `outlier_color` | `std::optional<Color>` | unset | Unset = the group's colour |
| `means` | `bool` | `false` | Mark each group's mean |
| `mean_marker` | `MarkerStyle` | `Triangle` | |
| `mean_size` | `float` | `8` | Marker diameter |
| `mean_color` | `std::optional<Color>` | unset | Unset = the group's colour |
| `colors` | `std::vector<Color>` | empty | One per group; empty = one cycle colour for all groups. Either way the plot takes one cycle colour |
| `median_color` | `std::optional<Color>` | unset | Unset = the group's colour |
| `median_linewidth` | `float` | `2` | 0 hides the median |
| `linewidth` | `float` | `1` | Box outline and whiskers; 0 hides both and the fill |
| `box_alpha` | `float` | `0.25` | Fill opacity multiplier in [0, 1]; 0 = outline only |
| `name` | `std::string` | empty | Legend key on the first box only; empty = none |
| `visible` | `bool` | `true` | As `LineOptions::visible`, for all parts |
| `zorder` | `int` | `0` | As `LineOptions::zorder`, for all parts |

### BoxWhiskerParts

Returned by `sextant::box_whisker()`. Each field is a `std::vector<ObjectId>`
of individually removable scatters. With no finite observations all three are
empty and the colour cycle stays put.

| Field | Meaning |
|---|---|
| `boxes` | One scatter for all boxes, or one per group with `colors`. Empty groups keep their place as NaN points |
| `outliers`, `means` | One scatter per enabled series, or one per group with `colors`, in group order. Scatters with no points are omitted |

### ViolinOptions

In `<sextant/derived.h>`; for `sextant::violin()` on `Axes` and `Plane2D`. Each
body mirrors a Gaussian kernel density from the group's minimum to its maximum,
scaled to its own peak width. Non-finite samples are skipped. Pixel lengths must
be finite and nonnegative.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `positions` | `std::vector<double>` | empty | One finite position per group; empty = 1, 2, … |
| `widths` | `std::vector<double>` | empty | Full peak widths in data units, one positive finite value or one per group. Empty = 0.5 |
| `orientation` | `Orientation` | `Vertical` | `Horizontal` puts the positions along y |
| `points` | `int` | `100` | Equally spaced density samples including both ends; 2..65536 |
| `bandwidth` | `std::optional<double>` | unset | Positive finite multiplier of the sample standard deviation (divisor `n - 1`). Unset = Scott's factor `n^(-1/5)` for `n` finite observations in the group |
| `medians` | `bool` | `true` | Mark each median, even for a constant group |
| `median_marker` | `MarkerStyle` | `Circle` | |
| `median_size` | `float` | `6` | Marker diameter; 0 hides the marker |
| `median_color` | `std::optional<Color>` | unset | Unset = the group's colour |
| `lines` | `bool` | `true` | Join the minimum and maximum, independently of the median marker |
| `linewidth` | `float` | `1` | Range line and caps; 0 hides both |
| `line_color` | `std::optional<Color>` | unset | Unset = the group's colour |
| `capsize` | `float` | `6` | Total cap length; 0 = no caps |
| `body_alpha` | `float` | `0.3` | Opacity multiplier in [0, 1] for the body and its outline |
| `edgecolor` | `std::optional<Color>` | unset | Outline colour; unset = the group's colour |
| `edge_linewidth` | `float` | `0` | Outline width; 0 = none |
| `colors` | `std::vector<Color>` | empty | As in [BoxWhiskerOptions](#boxwhiskeroptions) |
| `name` | `std::string` | empty | Legend key on the first drawn body, else the first drawn scatter; empty = none |
| `visible` | `bool` | `true` | As `LineOptions::visible`, for all parts |
| `zorder` | `int` | `0` | As `LineOptions::zorder`, for all parts |

### ViolinParts

Returned by `sextant::violin()`. Both fields are `std::vector<ObjectId>`.
No groups adds nothing; an empty group keeps its place.

| Field | Meaning |
|---|---|
| `bodies` | One fill per group, a hidden empty fill for an empty or constant group |
| `lines` | One scatter for the range lines and median markers, or one per group with `colors`, including empty groups. None with both off |

### HeatmapOptions

| Field | Type | Default | Meaning |
|---|---|---|---|
| `cmap` | `Colormap` | `Viridis` | |
| `vmin`, `vmax` | `float` | `0`, `1` | Data range the colormap spans |
| `norm` | `ColorNorm` | `linear()` | How values land on the colormap: see [ColorNorm](#colornorm) |
| `colorbar` | `bool` | `false` | |
| `name` | `std::string` | empty | Titles the colorbar |
| `visible` | `bool` | `true` | As `LineOptions::visible` |
| `zorder` | `int` | `0` | As `LineOptions::zorder` |
| `origin` | `std::string` | `"lower"` | `"lower"` draws y index 0 at the bottom, `"upper"` at the top; anything else throws, and so does `"upper"` on a `heatmap_rec()` |
| `contours` | `std::vector<double>` | empty | Contour levels in data units |
| `contour_color` | `Color` | `Black` | |
| `contour_linewidth` | `float` | `1` | |
| `contour_labels` | `bool` | `false` | Write each level on its line |
| `contour_fontsize` | `float` | `10` | |
| `hint_labels` | `std::vector<std::string>` | empty | Per cell, indexed `i * ny + j` as the data; for `imshow()`, `row * cols + col` |

### ImageOptions

For `imshow_rgb()`. The image carries its own colours: no colormap, colorbar or contours.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `xrange`, `yrange` | `std::optional<Range>` | unset | Where the image sits, as `heatmap()`'s ranges; unset = `[0, cols]` and `[0, rows]` |
| `origin` | `std::string` | `"upper"` | `"upper"` draws row 0 at the top (as a photo), `"lower"` at the bottom; anything else throws |
| `visible` | `bool` | `true` | As `LineOptions::visible` |
| `zorder` | `int` | `0` | As `LineOptions::zorder` |
| `hint_labels` | `std::vector<std::string>` | empty | Row-major, `row * cols + col` |

### HeatmapRecOptions

For `heatmap_rec()`: `HeatmapOptions` without `origin` (y index 0 is at the first y edge).

| Field | Type | Default | Meaning |
|---|---|---|---|
| `cmap` | `Colormap` | `Viridis` | |
| `vmin`, `vmax` | `float` | `0`, `1` | |
| `norm` | `ColorNorm` | `linear()` | |
| `colorbar` | `bool` | `false` | |
| `name` | `std::string` | empty | Titles the colorbar |
| `visible` | `bool` | `true` | As `LineOptions::visible` |
| `zorder` | `int` | `0` | As `LineOptions::zorder` |
| `contours`, `contour_color`, `contour_linewidth`, `contour_labels`, `contour_fontsize` | | | As `HeatmapOptions`; traced between cell centres |
| `hint_labels` | `std::vector<std::string>` | empty | Per cell, indexed `i * ny + j` as the data |

### HeatmapTriOptions

For `heatmap_tri()`.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `cmap` | `Colormap` | `Viridis` | |
| `vmin`, `vmax` | `float` | `0`, `1` | |
| `norm` | `ColorNorm` | `linear()` | Applied per pixel to the interpolated value; under `log()` a vertex <= 0 leaves out its triangles |
| `colorbar` | `bool` | `false` | |
| `name` | `std::string` | empty | Titles the colorbar |
| `visible` | `bool` | `true` | As `LineOptions::visible` |
| `zorder` | `int` | `0` | As `LineOptions::zorder` |
| `hint_labels` | `std::vector<std::string>` | empty | One per vertex; hover shows the nearest vertex's |

### ContourOptions

For `contour()`, lines or filled (matplotlib's `contourf` is `contour(x, y, z, {.filled = true})`).

| Field | Type | Default | Meaning |
|---|---|---|---|
| `levels` | `std::vector<double>` | empty | In z's units, sorted and de-duplicated; at most 16384. Empty = `nlevels` nice values over z's range |
| `nlevels` | `int` | `7` | |
| `filled` | `bool` | `false` | Bands between neighbouring levels instead of lines; a value outside the first..last level is not filled |
| `cmap` | `Colormap` | `Viridis` | A line takes its level's colour, a band its midpoint's |
| `norm` | `ColorNorm` | `linear()` | |
| `vmin`, `vmax` | `std::optional<float>` | unset | Unset = the first and last level |
| `line_color` | `std::optional<Color>` | unset | One colour for every line instead of the colormap |
| `linewidth` | `float` | `1.5` | Lines only |
| `labels` | `bool` | `false` | Write each level on its line, breaking it to fit |
| `fontsize` | `float` | `10` | |
| `colorbar` | `bool` | `false` | A filled contour's is stepped, labelled at the levels |
| `name` | `std::string` | empty | Titles the colorbar |
| `visible` | `bool` | `true` | As `LineOptions::visible` |
| `zorder` | `int` | `0` | As `LineOptions::zorder` |

### Hist2dOptions

In `<sextant/derived.h>`; for `sextant::hist2d()`.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `xbins`, `ybins` | `int` | `10`, `10` | Even bins |
| `xrange`, `yrange` | `std::optional<Range>` | unset | Unset = the points' extent (widened by 0.5 each way when it is one value) |
| `x_edges`, `y_edges` | `std::vector<double>` | empty | Bin edges for that axis instead of bins and range; with either set the result is a `heatmap_rec()` |
| `density` | `bool` | `false` | Count / (points inside * bin area) instead of the count |
| `cmin`, `cmax` | `std::optional<double>` | unset | A bin below / above is empty; `cmin = 1` hides empty bins |
| `cmap` | `Colormap` | `Viridis` | |
| `norm` | `ColorNorm` | `linear()` | |
| `vmin`, `vmax` | `std::optional<float>` | unset | Unset = the bins' extent (under `log()`, from the smallest above 0) |
| `colorbar` | `bool` | `false` | |
| `name` | `std::string` | empty | Titles the colorbar |
| `visible` | `bool` | `true` | As `LineOptions::visible` |
| `zorder` | `int` | `0` | As `LineOptions::zorder` |

### HistHexOptions

In `<sextant/derived.h>`; for `sextant::hist_hex()` on `Axes` and `Plane2D`.
Counts finite pairs in hexagons in data units. The ranges locate the centres:
a point just outside can still fall in an edge hexagon. The result is one
`heatmap_tri()`, or nothing if `cmin` removes every bin.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `xbins` | `int` | `100` | Steps along x; both bin counts must be positive |
| `ybins` | `std::optional<int>` | unset | Steps along y; unset = `max(1, floor(xbins / sqrt(3)))` for roughly regular hexagons in a square frame |
| `xrange`, `yrange` | `std::optional<Range>` | unset | Finite `lo < hi`. Unset = extent of the finite pairs, widened by 0.5 each way for one value, or [0, 1] for none. Both x ends expand by `1e-9` times the span |
| `cmin` | `std::optional<double>` | unset | Omit counts below this; unset keeps zeros |
| `cmap` | `Colormap` | `Viridis` | |
| `norm` | `ColorNorm` | `linear()` | See [ColorNorm](#colornorm) |
| `vmin`, `vmax` | `std::optional<float>` | unset | Extent of the retained counts, from the smallest positive count under `log()`, widened to bracket the centre under `two_slope()` |
| `colorbar` | `bool` | `false` | |
| `name` | `std::string` | empty | Titles the colorbar |
| `visible` | `bool` | `true` | As `LineOptions::visible` |
| `zorder` | `int` | `0` | As `LineOptions::zorder` |

`heatmap_tri_data()` lists the `(xbins + 1) × (ybins + 1)` grid first, then the
`xbins × ybins` grid offset by half a step on both axes (at most 2²² hexagons
in all before filtering). Each grid runs x slowest, skipping omitted bins.
Each hexagon has six consecutive vertices, counter-clockwise from the lower
right, all with its count. The centre is midway between the top and bottom.

### ColorNorm

How values map onto a colormap, as matplotlib's norms. A `norm` field on the
heatmap kinds, `ContourOptions`, `Hist2dOptions`, `ScatterZOptions`,
`QuiverOptions`, and the colour-mapped 3D kinds: `SurfaceOptions`, `SurfaceTriOptions`,
`IsosurfaceOptions`, `VolumeOptions`, `Scatter3DOptions`, `Line3DOptions` and
`Quiver3DOptions`.

| Member | Meaning |
|---|---|
| `ColorNorm::linear()` | The default (`Normalize`) |
| `ColorNorm::log()` | `LogNorm`: vmin and vmax > 0; a value <= 0 has no colour |
| `ColorNorm::two_slope(float c)` | `TwoSlopeNorm`: c at the map's middle, strictly between vmin and vmax |
| `ColorNorm::boundaries(std::vector<double> b)` | `BoundaryNorm`: one colour per band `[b[i], b[i+1])`, the last closed; 2 to 16384 finite, increasing values; vmin / vmax unused; a value outside has no colour |
| `kind`, `center`, `bounds` | `Kind` (`Linear`, `Log`, `TwoSlope`, `Boundaries`), the centre, the boundaries |

A norm that doesn't fit its vmin / vmax throws `std::invalid_argument` at the call.

### FillOptions

Passed to `fill()`.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `orientation` | `Orientation` | `Horizontal` | `Horizontal` fills between y1(x) and y2(x) (`fill_between`); `Vertical` between x1(y) and x2(y) (`fill_betweenx`) |
| `color` | `std::optional<Color>` | unset | As `LineOptions::color` |
| `alpha` | `float` | `1` | |
| `edgecolor` | `std::optional<Color>` | unset | Outline of each region; unset = `color` |
| `linewidth` | `float` | `0` | Outline width; 0 = none |
| `linestyle` | `LineStyle` | `Solid` | Of the outline |
| `drawstyle` | `DrawStyle` | `Default` | Steps both curves |
| `exclude` | `std::vector<bool>` | empty | One flag per point leaving it out (the inverse of matplotlib's `where`); a NaN also splits the fill. Kept as data: `FillData::exclude` |
| `interpolate` | `bool` | `false` | Run a region on to where the curves cross |
| `name` | `std::string` | empty | Legend key |
| `show_legend` | `bool` | `true` | |
| `visible` | `bool` | `true` | As `LineOptions::visible` |
| `zorder` | `int` | `0` | As `LineOptions::zorder` |

### StackOptions

Passed to `stack()`, which makes one object of its own kind.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `orientation` | `Orientation` | `Horizontal` | `Horizontal` stacks up along y over x; `Vertical` along x over y |
| `baseline` | `StackBaseline` | `Zero` | Where the bottom layer starts: `Zero`, `Sym`, `Wiggle`, `WeightedWiggle` |
| `colors` | `std::vector<Color>` | empty | One per layer; empty = one cycle colour each |
| `names` | `std::vector<std::string>` | empty | One legend name per layer |
| `alpha`, `edgecolor`, `linewidth`, `linestyle`, `drawstyle` | | | As `FillOptions`, for every layer |
| `name` | `std::string` | empty | Names the stack itself (the Data panel's tab, the hover's last line); the legend lists `names` |
| `show_legend` | `bool` | `true` | |
| `visible` | `bool` | `true` | As `LineOptions::visible` |
| `zorder` | `int` | `0` | As `LineOptions::zorder` |

### BarStackOptions

Passed to `bar_stack()`: one object, each layer's bars on the ones below; negative heights stack down from the bottom.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `orientation` | `Orientation` | `Vertical` | As `BarOptions`: `Horizontal` lays the bars on y and stacks along x |
| `bottom` | `std::vector<double>` | empty | Where each bar's stack starts: empty = 0, one value, or one per bar. Kept as data: `BarStackData::bottom` |
| `colors` | `std::vector<Color>` | empty | One per layer; empty = one cycle colour each |
| `names` | `std::vector<std::string>` | empty | One legend name per layer |
| `width`, `alpha`, `edgecolor`, `linewidth` | | `0.8`, `1`, `Black`, `0.5` | As `BarOptions`, for every layer |
| `name` | `std::string` | empty | Names the stack itself (the Data panel's tab, the hover's last line); the legend lists `names` |
| `show_legend` | `bool` | `true` | |
| `visible` | `bool` | `true` | As `LineOptions::visible` |
| `zorder` | `int` | `0` | As `LineOptions::zorder` |
| `hint_labels` | `std::vector<std::string>` | empty | One per bar position, shown for every layer's bar there |

### QuiverOptions

Passed to `quiver()`.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `color` | `std::optional<Color>` | unset | As `LineOptions::color`; unused with a `c` per arrow (the cycle is not advanced) |
| `alpha` | `float` | `1` | Multiplies either colour's own alpha |
| `cmap` | `Colormap` | `Viridis` | For a `c` per arrow (a cyclic map wraps) |
| `vmin`, `vmax` | `float` | `0`, `1` | Data range the colormap spans |
| `norm` | `ColorNorm` | `linear()` | How values land on the colormap: see [ColorNorm](#colornorm) |
| `colorbar` | `bool` | `false` | Only with `c`; `name` titles it |
| `amp` | `std::optional<double>` | unset | Data units of arrow per unit of vector (matplotlib's `1/scale`). Unset = chosen from the data at the call, then kept, so animation frames stay comparable |
| `pivot` | `QuiverPivot` | `Tail` | Which part of the arrow sits on `(x, y)`: `Tail`, `Middle`, `Tip` |
| `width` | `float` | `2` | Shaft width in pixels |
| `head_width`, `head_length` | `float` | `7`, `8` | Head size in pixels; an arrow shorter than its head is all head |
| `name` | `std::string` | empty | Legend key; with `c`, also the colorbar title |
| `show_legend` | `bool` | `true` | |
| `visible` | `bool` | `true` | As `LineOptions::visible` |
| `zorder` | `int` | `0` | As `LineOptions::zorder` |
| `hint_labels` | `std::vector<std::string>` | empty | Default hover text is `x=.., y=.., u=.., v=..` (plus `c=..`) |

### AxLineOptions

Passed to `axline()`.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `orientation` | `Orientation` | `Horizontal` | A line at y = value (`axhline`), or with `Vertical` at x = value (`axvline`). Unused by the sloped forms |
| `color` | `std::optional<Color>` | unset | As `LineOptions::color` |
| `linewidth` | `float` | `1.5` | |
| `linestyle` | `LineStyle` | `Solid` | `None` draws nothing and keys nothing |
| `alpha` | `float` | `1` | |
| `from`, `to` | `double` | `0`, `1` | Where it starts and ends along the frame, as fractions of it (0 = left or bottom edge), whatever the limits. Unused by the sloped forms, which cross the whole frame |
| `name` | `std::string` | empty | Legend key |
| `show_legend` | `bool` | `true` | |
| `visible` | `bool` | `true` | As `LineOptions::visible` |
| `zorder` | `int` | `0` | As `LineOptions::zorder` |

### AxSpanOptions

Passed to `axspan()`.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `orientation` | `Orientation` | `Horizontal` | A band over y (`axhspan`), or with `Vertical` over x (`axvspan`) |
| `color` | `std::optional<Color>` | unset | Unset = `Blue`; a span takes no colour from the cycle |
| `alpha` | `float` | `0.25` | |
| `edgecolor` | `std::optional<Color>` | unset | Outline; unset = `color` |
| `linewidth` | `float` | `0` | Outline width; 0 = none |
| `from`, `to` | `double` | `0`, `1` | As `AxLineOptions` |
| `name` | `std::string` | empty | Legend key |
| `show_legend` | `bool` | `true` | |
| `visible` | `bool` | `true` | As `LineOptions::visible` |
| `zorder` | `int` | `0` | As `LineOptions::zorder` |

### PolyOptions

For `shape_poly()`.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `color` | `std::optional<Color>` | unset | As `LineOptions::color` |
| `alpha` | `float` | `1` | Multiplies fill and outline |
| `edgecolor` | `std::optional<Color>` | unset | Unset = `color` |
| `linewidth` | `float` | `0` | Outline width; 0 = none |
| `linestyle` | `LineStyle` | `Solid` | |
| `space` | `Coords` | `Data` | What every vertex is measured in |
| `name` | `std::string` | empty | Legend key |
| `show_legend` | `bool` | `true` | |
| `visible` | `bool` | `true` | As `LineOptions::visible` |
| `zorder` | `int` | `0` | As `LineOptions::zorder` |

### CircleOptions

For `shape_circle()`: `PolyOptions` without `space` (the centre and radius are `Pos`).

### WedgeOptions

For `shape_wedge()`: `CircleOptions` plus

| Field | Type | Default | Meaning |
|---|---|---|---|
| `inner` | `double` | `0` | The radius of a hole, in the space of `r`: a ring segment. Kept as data: `WedgeData::inner` |

### PieOptions

For `pie()`.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `labels` | `std::vector<std::string>` | empty | One per slice; also the legend's entries. Kept as data: `PieData` |
| `explode` | `std::vector<double>` | empty | Each slice's offset from the centre, a fraction of `radius`. Kept as data |
| `colors` | `std::vector<Color>` | empty | Slice k is `colors[k % size]`; empty = the colour cycle |
| `autopct` | `std::string` | empty | Each slice's percent drawn on it, a printf conversion (`"%1.1f%%"`); anything else throws |
| `pctdistance` | `double` | `0.6` | In radii from the centre |
| `labeldistance` | `std::optional<double>` | `1.1` | Unset = no labels drawn |
| `startangle` | `double` | `0` | Degrees counter-clockwise from +x where the first slice starts |
| `counterclock` | `bool` | `true` | |
| `radius` | `double` | `1` | Data units |
| `cx`, `cy` | `double` | `0`, `0` | The centre |
| `normalize` | `bool` | `true` | `false`: values are fractions of the circle, summing to at most 1 |
| `inner` | `double` | `0` | A hole's radius, < `radius`: a ring |
| `edgecolor` | `std::optional<Color>` | unset | Slice outline; unset = the slice's colour |
| `linewidth` | `float` | `0` | Outline width; 0 = none |
| `alpha` | `float` | `1` | |
| `fontsize` | `std::optional<float>` | unset | Labels and percents; unset = `AxesStyle::label_fontsize` |
| `textcolor` | `Color` | `Black` | |
| `name` | `std::string` | empty | The pie's (hover) |
| `show_legend` | `bool` | `true` | |
| `visible` | `bool` | `true` | As `LineOptions::visible` |
| `zorder` | `int` | `0` | As `LineOptions::zorder` |

### Range

An extent on one axis: a heatmap's placement, or what `xlim()` returns.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `lo`, `hi` | `double` | `0`, `1` | For a heatmap, the outer cell edges. `lo > hi` mirrors; `lo == hi` throws |

### ErrorBar

Error-bar **data**, passed before a 2D series' options. Every field is a
`std::span<const double>`, empty by default, one entry per point when given.

| Fields | Meaning |
|---|---|
| `x_cap_lo`, `x_cap_hi`, `y_cap_lo`, `y_cap_hi` | Capped whisker, as offsets below/above the point |
| `x_box_lo`, `x_box_hi`, `y_box_lo`, `y_box_hi` | Box, as offsets below/above the point |

One end given means symmetric; zero or NaN draws nothing on that side; a negative
value is read as its size.

### ErrorBarOptions

Error-bar **style**, the `errorbar` field of a 2D series' options.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `color` | `std::optional<Color>` | unset | Unset = the series' colour (`edgecolor` for bars, black for `scatter_z`) |
| `linewidth` | `float` | `1` | |
| `capsize` | `float` | `6` | Total cap length across a whisker end; 0 = no caps |
| `capstyle` | `CapStyle` | `Flat` | `Arrow` draws an open chevron pointing away from the point |
| `boxwidth` | `float` | `10` | Box width across the whisker, for a direction without box data |
| `box_alpha` | `float` | `0.25` | Box fill opacity, as a fraction of `color`'s; 0 = outline only |
| `whisker_from_box` | `bool` | `false` | Start each whisker at the box edge instead of crossing the box. An end not beyond that edge draws neither stem nor cap |
| `box_line` | `float` | `0` | Width of a stroke across the box at the point; finite and >= 0, 0 = off. Spans even a flat box, independently of `linewidth` |
| `box_line_color` | `std::optional<Color>` | unset | Unset = the error bar's colour. The series' `alpha` applies too |

The stroke is perpendicular to the axis with cap data, or with box data if
there is no cap data. In either case y takes precedence over x.

---

## Decoration and style

### Color

| Member | Meaning |
|---|---|
| `r`, `g`, `b`, `a` | `float` in 0..1; `a` defaults to 1 |
| `Blue`, `Red`, `Green`, `Orange`, `Purple`, `Cyan` | matplotlib's tab10 colours |
| `Black`, `White`, `Gray` | |
| `from_hex(uint32_t)` | `0xRRGGBB`, or `0xRRGGBBAA` when the value exceeds `0xFFFFFF` |
| `from_name(std::string_view)` | `"#RRGGBB"`, `"#RRGGBBAA"`, or one of `red`, `blue`, `green`, `orange`, `purple`, `cyan`, `black`, `white`, `gray`/`grey`; anything else throws |

### Colormap

A value type, not an enum: a `switch` over it does not compile.

| Member | Meaning |
|---|---|
| `Viridis` (the default), `Plasma`, `Inferno`, `Magma`, `Cividis`, `Turbo`, `Coolwarm`, `Gray` | The original eight |
| `Blues`, `Greens`, `Reds`, `Oranges`, `Purples`, `Greys`, `YlOrRd`, `YlGnBu`, `Hot`, `Jet` | Sequential and classic |
| `RdBu`, `Spectral`, `BrBG`, `PiYG` | Diverging |
| `Twilight`, `TwilightShifted`, `Hsv`, `Phase` | Cyclic: values outside `[vmin, vmax]` wrap round |
| `reversed()`, `is_reversed()` | The map run backwards, like matplotlib's `_r` |
| `name()`, `is_cyclic()` | |
| `Colormap::from_name(std::string_view)` | By name, any case, with `_r` for reversed; unknown throws |
| `Colormap::names()` | Every map, registered ones included |
| `register_colormap(name, colors, cyclic = false)` | A map from two or more colours, evenly spaced, for the rest of the process |

### AxesStyle

Passed to `set_axes_style()` on `Axes` and `Axes3D`.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `background` | `Color` | `White` | 2D plot-area fill, under the data; alpha 0 shows the figure background. A 3D box uses `Box3DStyle::pane_color` |
| `spine_color` | `Color` | `{0.3, 0.3, 0.3, 1}` | Frame and axis lines; every frame edge whose `Spine` has no colour |
| `spine_linewidth` | `float` | `1` | |
| `spines` | `Spines` | each on, no colour | The four 2D frame edges `bottom`, `left`, `top`, `right`, each a [Spine](#spine). Independent of ticks and labels; ignored in 3D and polar |
| `xaxis_y`, `xaxis_z` | `AxisPosition` | `Auto` | Where the x axis sits along y (and z, in 3D) |
| `yaxis_x`, `yaxis_z` | `AxisPosition` | `Auto` | Where the y axis sits along x (and z) |
| `zaxis_x`, `zaxis_y` | `AxisPosition` | `Auto` | Where the z axis sits (3D) |
| `origin_x`, `origin_y`, `origin_z` | `std::optional<double>` | unset | Put the other axes through this data value; overrides the enums |
| `frame_margin` | `float` | `0` | Space around the frame and its labels before an outside legend or colorbar |
| `show_xticks`, `show_yticks`, `show_zticks` | `bool` | `true` | `false` hides that axis' tick marks and labels and frees their room; grid lines stay. `show_zticks` is 3D only |
| `show_xtick_labels`, `show_ytick_labels` | `std::optional<bool>` | unset | 2D: show or hide an axis' tick labels, keeping its marks. Unset hides them on an inner axes of a share group |
| `tick_color` | `Color` | `{0.3, 0.3, 0.3, 1}` | |
| `tick_length` | `float` | `5` | |
| `tick_linewidth` | `float` | `1` | |
| `minor_xticks`, `minor_yticks`, `minor_zticks` | `std::optional<bool>` | unset | Unlabelled marks between the major ticks. Unset = on for log and symlog axes, off for linear; a linear axis with `set_xticks()` positions has none. `minor_zticks` is 3D only |
| `minor_tick_length` | `float` | `2.5` | |
| `label_color` | `Color` | `{0.2, 0.2, 0.2, 1}` | Tick labels |
| `label_fontsize` | `float` | `11` | |
| `xtick_color`, `ytick_color`, `ztick_color` | `std::optional<Color>` | unset | Per axis, over `tick_color`; unset takes the shared field. `z` in 3D only |
| `xtick_length`, `ytick_length`, `ztick_length` | `std::optional<float>` | unset | Likewise for `tick_length` |
| `xtick_linewidth`, `ytick_linewidth`, `ztick_linewidth` | `std::optional<float>` | unset | Likewise for `tick_linewidth` |
| `minor_xtick_length`, `minor_ytick_length`, `minor_ztick_length` | `std::optional<float>` | unset | Likewise for `minor_tick_length` |
| `xlabel_color`, `ylabel_color`, `zlabel_color` | `std::optional<Color>` | unset | Likewise for `label_color` |
| `xlabel_fontsize`, `ylabel_fontsize`, `zlabel_fontsize` | `std::optional<float>` | unset | Likewise for `label_fontsize` |
| `xtick_rotation`, `ytick_rotation` | `float` | `0` | Tick label angles in finite degrees counter-clockwise, centred on each tick. `Axes` only; ignored in 3D and polar |
| `title_color`, `title_fontsize` | `Color`, `float` | `{0.15, …}`, `18` | Also set by `set_title()` |
| `xtitle_color`, `xtitle_fontsize` | `Color`, `float` | `{0.15, …}`, `16.5` | |
| `ytitle_color`, `ytitle_fontsize` | `Color`, `float` | `{0.15, …}`, `16.5` | |
| `ztitle_color`, `ztitle_fontsize` | `Color`, `float` | `{0.15, …}`, `16.5` | 3D only |
| `font_path` | `std::string` | empty | Titles and tick labels; absolute path to a .ttf/.ttc/.otf |

On `Axes`, `set_xtick_count(n)` and `set_ytick_count(n)` target `n` automatic
ticks (default 7, minimum 1). Linear steps round to convenient values; log and
symlog axes thin the decades. Explicit tick positions take precedence. Like
limits and margins, the target applies to the whole share group.

### Spine

One frame edge: `AxesStyle::spines` is a `Spines`, whose `bottom`, `left`, `top` and
`right` are each a `Spine`.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `on` | `bool` | `true` | Draw this edge |
| `color` | `std::optional<Color>` | unset | Unset = `AxesStyle::spine_color` |

In a twinned cell the twin's own `Spine` styles the edge its axis lies on: the `twinx()`'s
`right`, the `twiny()`'s `top` (the twin's other spines are ignored). That edge is drawn
when the host's and the twin's spine are both on, in the twin's colour, else the host's,
else `spine_color`.

### ScaleOptions

Passed with a `Scale` to `set_xscale()` / `set_yscale()` (and `Axes3D::set_zscale()`); each used
value must be finite.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `base` | `double` | `10` | Log and symlog; > 1 |
| `linthresh` | `double` | `1` | Symlog: the half-width of the linear part around 0; > 0 |
| `linscale` | `double` | `1` | Symlog: the length of the linear part, in decades; > 0 |

`set_xlim_auto()` and `set_ylim_auto()` restore automatic limits on `Axes` and
`Axes3D`, as do `Axes3D::set_zlim_auto()` for z and `PolarAxes::set_rlim_auto()`
for the radius. On `Axes`, `set_xmargin()` and `set_ymargin()` set the padding
at each end as a fraction of the span in scale units (default 0.05, finite and
nonnegative). Fixed limits and heatmap extents stay unpadded.

### GridOptions

Passed to `grid(enable, opts)`.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `color` | `Color` | `{0.8, 0.8, 0.8, 1}` | |
| `linestyle` | `LineStyle` | `Solid` | `None` draws no grid lines |
| `linewidth` | `float` | `0.5` | |
| `minor` | `bool` | `false` | Also a line at each minor tick; in 3D on the panes |
| `minor_color` | `Color` | `{0.9, 0.9, 0.9, 1}` | Colour of those lines |

### SecondaryAxisStyle

Pass to `set_style()` on a [secondary axis](api.md#secondary-axes). Lengths and font sizes are in pixels.

| Field | Default | Meaning |
|---|---|---|
| `spine`, `spine_linewidth` | on, colour and width unset | Unset colour and width follow the host edge |
| `show_ticks`, `show_tick_labels` | both `true` | Show marks and labels independently |
| `minor_ticks` | unset | Automatic unless explicitly enabled or disabled |
| `tick_length`, `minor_tick_length`, `tick_linewidth` | `5`, `2.5`, `1` | Major and minor lengths and their shared width |
| `tick_color`, `label_color`, `title_color` | opaque greys `0.3`, `0.2`, `0.15` | Marks, tick labels and title, respectively |
| `label_fontsize`, `title_fontsize` | `11`, `16.5` | Tick label and axis title sizes |
| `tick_rotation` | `0` | Tick label rotation in degrees |
| `font_path` | empty | Font for this edge |

### InsetIndicatorOptions

For [inset indicators](api.md#inset-indicators), `color` defaults to `Color::Gray`, `linewidth` to
1 pixel, `linestyle` to `LineStyle::Solid`, `alpha` to `0.5` and `visible` to `true`.

### LegendOptions

Passed to `legend()`.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `entries` | `std::optional<std::vector<LegendEntry>>` | unset | Automatic when unset; an empty vector selects none. Each key takes `ObjectId id`, optional `std::size_t component` (stack layer or pie slice, zero-based) and optional `std::string label` |
| `anchor` | `LegendAnchor` | `OutsideRT` | Alignment inside or outside the frame |
| `anchor_x`, `anchor_y` | `std::optional<float>` | unset | Override position in frame fractions from the lower left, without reserving space. Values may lie outside 0–1 |
| `ncols` | `int` | `0` | Automatic wrapping. Positive counts fill down columns, extra entries in the first columns, capped at entry count. Negative throws |
| `title` | `std::string` | empty | Centred mathtext above the entries. Empty takes no space |
| `title_fontsize` | `std::optional<float>` | unset | Inherits `fontsize` |
| `title_color` | `std::optional<Color>` | unset | Inherits `text_color` |
| `margin` | `float` | `10` | Distance from the anchor; space reserved for an outside legend |
| `offset_x`, `offset_y` | `float` | `0` | Move the drawn box only |
| `fontsize` | `float` | `10` | |
| `frameon` | `bool` | `true` | Draw the box |
| `text_color` | `Color` | `{0.15, 0.15, 0.15, 1}` | |
| `frame_color` | `Color` | `{1, 1, 1, 0.85}` | Box fill |
| `border_color` | `Color` | `{0.5, 0.5, 0.5, 1}` | |
| `border_linewidth` | `float` | `1` | |
| `font_path` | `std::string` | empty | Independent of `AxesStyle::font_path` |

### ColorbarOptions

Passed to `set_colorbar_style()`; styles every colorbar of the axes.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `anchor` | `ColorbarAnchor` | `Right` | Side of the frame; `Top`/`Bottom` bars are horizontal |
| `width` | `float` | `15` | Thickness across the bar |
| `margin` | `float` | `15` | Space between a bar and the frame, legend or previous bar |
| `offset_x`, `offset_y` | `float` | `0` | Move the bars as drawn |
| `fontsize` | `float` | `10` | |
| `text_color` | `Color` | `{0.2, 0.2, 0.2, 1}` | |
| `border_color` | `Color` | `{0.3, 0.3, 0.3, 1}` | |
| `border_linewidth` | `float` | `1` | |
| `font_path` | `std::string` | empty | |

---

## Text

### Pos

One coordinate of a position, for `text()`, `annotate()`, the shapes and the sloped `axline()`.

| Member | Meaning |
|---|---|
| `Pos(double)` | A data value; implicit, so a plain number works |
| `Pos::fraction(double f)` | A fraction of the plot frame from its left (x) or bottom (y) edge |
| `Pos::pixels(double p)` | Pixels from the same edge (y up); as a radius, a length |
| `v`, `space` | The value and its `Coords` (`Data`, `Fraction`, `Pixels`) |

### FigureImageOptions

Passed to `Figure::figimage()` and `Figure::set_image_options()`. Colour mapping applies only to scalar images.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `xo`, `yo` | `int` | `0` | Logical pixels right and up from the canvas's lower left |
| `origin` | `std::string` | `"upper"` | Row zero at the top (`"upper"`) or bottom (`"lower"`) |
| `layer` | `FigureImageLayer` | `Background` | Behind cells, or `Foreground` above cells but below figure text |
| `cmap` | `Colormap` | `Viridis` | Scalar colour map |
| `vmin`, `vmax` | `std::optional<double>` | unset | Each missing bound follows finite values (positive only for log) |
| `norm` | `ColorNorm` | linear | As for heatmaps; masked samples and NaNs are transparent |
| `alpha` | `float` | `1` | Opacity in [0, 1], multiplying each pixel's alpha |
| `visible` | `bool` | `true` | Draw the image |
| `zorder` | `int` | `0` | Order within this image layer |

### TextOptions

Passed to `text()`, `annotate()` and the `Axes3D` ones, and to `Figure::text()` and
`Figure::set_text_options()`. Figure text always clips at the canvas, regardless of `clip_to_frame`.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `fontsize` | `float` | `12` | Pixels as drawn; constant under zoom and at any 3D distance |
| `color` | `Color` | `Black` | |
| `alpha` | `float` | `1` | Of everything the text draws (text, box, arrow) |
| `font_path` | `std::string` | empty | Empty = the default font |
| `ha` | `HAlign` | `Left` | Where the block sits against its anchor, across |
| `va` | `VAlign` | `Baseline` | ... and up/down; `Baseline` is the last line's |
| `rotation` | `float` | `0` | Degrees counter-clockwise, about the anchor |
| `dx`, `dy` | `float` | `0` | Nudge of the whole text, box included; y up |
| `linespacing` | `float` | `1.2` | Lines (`'\n'`) are `linespacing` × `fontsize` apart |
| `background` | `Color` | transparent | Box fill; alpha 0 = no fill |
| `edgecolor` | `std::optional<Color>` | unset | Box outline; unset = the text colour |
| `edge_linewidth` | `float` | `0` | 0 = no outline |
| `pad` | `float` | `4` | Box margin around the text |
| `clip_to_frame` | `bool` | `false` | Cut at the plot frame; by default a text whose data position leaves the view is hidden whole |
| `parse_math` | `bool` | `true` | Draw `$...$` as math (only when the figure's `mathtext` is on too) |
| `zorder` | `int` | `0` | `Figure` and `Axes3D` texts: a higher one draws over a lower one in the same text layer |

### ArrowOptions

The arrow `annotate()` draws from its text to the point.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `head` | `ArrowHead` | `Filled` | At the point |
| `tail` | `ArrowHead` | `None` | At the text |
| `head_length`, `head_width` | `float` | `10`, `7` | |
| `linewidth` | `float` | `1.25` | |
| `color` | `std::optional<Color>` | unset | Unset = the text colour |
| `linestyle` | `LineStyle` | `Solid` | |
| `gap_text`, `gap_point` | `float` | `2`, `0` | Pixels left clear at the text's box and before the point |
| `arc` | `float` | `0` | 0 = straight; otherwise it bows to one side by `arc` × its length (negative: the other side), as matplotlib's `arc3` |

---

## Events

### Event

What a callback registered with `Figure::connect()` receives. One flat record; the
`kind` says which fields mean anything. Valid only during the call.

| Field | Type | Kinds | Meaning |
|---|---|---|---|
| `kind` | `EventKind` | all | |
| `mods` | `int` | mouse, scroll, key | `EventMods` bits: `kModCtrl`, `kModShift`, `kModAlt`, `kModSuper` |
| `button` | `int` | `MouseDown/Up` | 0 left, 1 right, 2 middle |
| `double_click` | `bool` | `MouseDown` | |
| `x`, `y` | `float` | mouse, scroll | Logical pixels from the top left of the plot area |
| `axes` | `int` | mouse, scroll | Grid index under the cursor (first slot of a span); -1 for free cells, insets and misses |
| `cell_id` | `CellId` | mouse, scroll | Stable host identity, shared by twins. Compare with `cell_id()`; zero for no hit |
| `has_data`, `xdata`, `ydata`, `zdata` | `bool`, `double` | mouse, scroll | The data point under the cursor; in 3D where the cursor meets the nearest visible `Plane2D`, else `has_data` is false |
| `x2data`, `y2data` | `double` | mouse, scroll | A 2D axes with twins: the `twiny()`'s x and the `twinx()`'s y under the cursor (NaN without that twin) |
| `scroll_x`, `scroll_y` | `double` | `Scroll` | Notches; positive y = away from the user |
| `consumed` | `EventConsumed` | mouse | What sextant did with the input: `None`, `Select`, `Navigate`, `GridDrag`. Informational |
| `key` | `std::string` | `KeyDown/Up` | `"a"`, `"A"` (shift), `"ctrl+a"`, `"escape"`, `"f5"`, `"left"`, …; modifiers as `ctrl+`, `alt+`, `super+`, and `shift+` for keys other than letters |
| `width`, `height` | `int` | `Resize` | The new plot area |
| `pick_kind` | `PickKind` | `Pick` | What was hit |
| `pick_object` | `ObjectId` | `Pick` | The object's id (0 = none); `find_object()` on the axes or plane gives its kind and index |
| `pick_index` | `int` | `Pick` | Point, bar, marker or vertex; a surface sample; the flat cell index of a heatmap (`i * ny + j`) or `bar3d` (`i * nv + j`); a fill's segment *i* (between its points *i* and *i* + 1); a `heatmap_tri`'s triangle; a contour's level or a filled contour's band; a pie's slice; a stack's layer; a `bar_stack`'s flat index (layer * bars + bar); an isosurface's level index; a volume's flat sample index `(i * ny + j) * nz + k` (-1 if it does not fit an `int`) |
| `pick_row`, `pick_col` | `int` | `Pick` | The first and second index on a grid: x and y for a heatmap, u and v for a `bar3d` or a surface; a `bar_stack`'s layer and bar; else -1 |
| `pick_rows`, `pick_cols` | `int` | `Pick` | The size of that grid as drawn: nx, ny for a heatmap; layers, bars for a `bar_stack`; nu, nv for a `bar3d` or a surface; else 0 |
| `pick_plane` | `ObjectId` | `Pick` | The plane's id for an object on a `Plane2D`, else 0; `Axes3D::plane_index()` gives its index in `plane_at()` |
| `pick_twin` | `int` | `Pick` | In a cell with twins, the axes to ask `find_object()`: 0 the axes' own, 1 its `twinx()`, 2 its `twiny()` |

### ObjectLocation

Where an object is now, from `find_object(ObjectId)`.

| Field | Type | Meaning |
|---|---|---|
| `kind` | `PickKind` | Its kind |
| `index` | `std::size_t` | Its index within the kind: the `i` of `<kind>_data(i)` |

---

## 3D options

### Camera3D

Passed to `set_camera()` and `set_default_camera()`; returned by `camera()`.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `azimuth` | `double` | `-60` | Degrees about the box's z axis; 0 looks along +x |
| `elevation` | `double` | `30` | Degrees above the xy plane, clamped to ±89 |
| `target` | `Vec3` | `{0, 0, 0}` | Box-space point the camera orbits |
| `zoom` | `double` | `1` | Magnifies the fitted picture |
| `projection` | `Projection` | `Orthographic` | |
| `fov` | `double` | `45` | Vertical field of view, perspective only, 5..120 |

### Vec3

| Field | Type | Default |
|---|---|---|
| `x`, `y`, `z` | `double` | `0` |

### BoxAspect

Passed to `set_box_aspect()`.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `x`, `y`, `z` | `double` | `1` | Relative side lengths of the box |

### Aspect3D

Passed to `Axes3D::set_aspect()`; `set_box_aspect()` returns it to `Auto`.

| Value | Box sides |
|---|---|
| `Auto` | The `BoxAspect` |
| `Equal` | Proportional to the limit spans in scale space (decades on a log axis); the longest as long as the `BoxAspect`'s longest |
| `EqualXY`, `EqualXZ`, `EqualYZ` | The named pair proportional to its spans; the third keeps its `BoxAspect` side, scaled as the pair's diagonal is |

### Box3DStyle

Passed to `set_box_style()`.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `pane_xy`, `pane_yz`, `pane_zx` | `bool` | `true` | Draw the back pane spanning those two axes (`pane_xy` lies across z): off hides its fill and edges, its grid lines stay. Also `Axes3D::set_box_visible()` |
| `pane_color` | `Color` | `{0.94, 0.94, 0.96, 1}` | |
| `pane_edge_color` | `Color` | `{0.75, 0.75, 0.78, 1}` | |
| `margin` | `float` | `0.12` | Fraction of the cell left around the box for labels |

### Plane2DOptions

Passed to `Axes3D::plane()`.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `alpha` | `float` | `1` | Whole-plane opacity, multiplying its objects' own |
| `visible` | `bool` | `true` | Hides the drawing only; limits, colorbars and legend keys stay (unlike hiding one object, which leaves them) |
| `zorder` | `int` | `0` | Draw order of the whole plane in the scene: a higher zorder draws over a lower one whatever their depth; equal ones are depth-sorted. Independent of the order on the plane. Also `Axes3D::set_zorder()` |

### Bar3DOptions

| Field | Type | Default | Meaning |
|---|---|---|---|
| `color` | `std::optional<Color>` | unset | Unset = the scene's next colour-cycle colour (with `colormap` on, the next, without advancing) |
| `alpha` | `float` | `1` | Multiplies the own alpha of every colour, fill and edges alike |
| `width`, `depth` | `float` | `0.8` | Footprint as a fraction of the grid spacing along u and v |
| `bottom` | `double` | `0` | Base of every bar, unless `bottoms` is passed |
| `shading` | `float` | `0.45` | 0 = flat colour, 1 = the dimmest face black |
| `edges` | `bool` | `false` | Outline the bars |
| `edgecolor` | `Color` | `Black` | |
| `edge_linewidth` | `float` | `1` | At the bar's depth |
| `name` | `std::string` | empty | Legend key (a swatch of `color`) |
| `show_legend` | `bool` | `true` | |
| `visible` | `bool` | `true` | As `LineOptions::visible` |
| `hint_labels` | `std::vector<std::string>` | empty | Per bar, indexed like `heights` |
| `zorder` | `int` | `0` | As `Plane2DOptions::zorder`, for this object |

### SurfaceOptions

| Field | Type | Default | Meaning |
|---|---|---|---|
| `color` | `std::optional<Color>` | unset | Flat colour, unless `colormap`; unset = the next cycle colour |
| `colormap` | `bool` | `false` | Colour each cell by height |
| `cmap` | `Colormap` | `Viridis` | |
| `vmin`, `vmax` | `float` | `0`, `0` | Equal = the surface's own range (under `log()`, from the smallest height above 0) |
| `norm` | `ColorNorm` | `linear()` | See [ColorNorm](#colornorm); with `colormap`. A cell is coloured by its four heights' mean; one with no colour (<= 0 under `log()`, outside the boundaries) is not drawn |
| `colorbar` | `bool` | `false` | Only with `colormap` |
| `name` | `std::string` | empty | Colorbar title when colour-mapped, else legend key |
| `show_legend` | `bool` | `true` | |
| `visible` | `bool` | `true` | As `LineOptions::visible` |
| `alpha` | `float` | `1` | Multiplies the own alpha of every colour, fill and edges alike |
| `shading` | `float` | `0.45` | |
| `edges` | `bool` | `false` | Wireframe along the sampling grid |
| `edgecolor` | `Color` | `Black` | |
| `edge_linewidth` | `float` | `1` | At the box centre |
| `hint_labels` | `std::vector<std::string>` | empty | Per sample, indexed like `heights` |
| `zorder` | `int` | `0` | As `Plane2DOptions::zorder`, for this object |

### SurfaceTriOptions

| Field | Type | Default | Meaning |
|---|---|---|---|
| `color` | `std::optional<Color>` | unset | Flat colour, unless `colors` is passed; unset = the next cycle colour |
| `cmap` | `Colormap` | `Viridis` | For a `colors` vector |
| `vmin`, `vmax` | `float` | `0`, `0` | Equal = the mesh's own range (under `log()`, from the smallest value above 0) |
| `norm` | `ColorNorm` | `linear()` | With `colors`; applied per pixel to the interpolated value. A triangle with a vertex that has no colour (<= 0 under `log()`, outside the boundaries) is not drawn |
| `colorbar` | `bool` | `false` | Only with `colors` |
| `name` | `std::string` | empty | Colorbar title when colour-mapped, else legend key |
| `show_legend` | `bool` | `true` | |
| `visible` | `bool` | `true` | As `LineOptions::visible` |
| `alpha` | `float` | `1` | Multiplies the own alpha of every colour, fill and edges alike |
| `shading` | `float` | `0.45` | Per face, both sides lit |
| `edges` | `bool` | `false` | All three edges of every triangle |
| `edgecolor` | `Color` | `Black` | |
| `edge_linewidth` | `float` | `1` | At the box centre |
| `hint_labels` | `std::vector<std::string>` | empty | Per vertex |
| `zorder` | `int` | `0` | As `Plane2DOptions::zorder`, for this object |

### IsosurfaceOptions

For `isosurface()` and `isosurface_tet()`.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `color` | `std::optional<Color>` | unset | One colour for every level, unless `colormap`; unset = the next cycle colour |
| `colormap` | `bool` | `false` | Colour each level by its value |
| `cmap` | `Colormap` | `Viridis` | |
| `vmin`, `vmax` | `float` | `0`, `0` | Equal = the field's finite range (under `log()`, from the smallest value above 0) |
| `norm` | `ColorNorm` | `linear()` | See [ColorNorm](#colornorm); with `colormap`. A level with no colour is not drawn |
| `colorbar` | `bool` | `false` | Only with `colormap` |
| `name` | `std::string` | empty | Colorbar title when colour-mapped, else legend key |
| `show_legend` | `bool` | `true` | |
| `visible` | `bool` | `true` | As `LineOptions::visible` |
| `alpha` | `float` | `1` | |
| `shading` | `float` | `0.45` | Smooth, from the field's gradient, both sides lit; 0 = unshaded |
| `zorder` | `int` | `0` | As `Plane2DOptions::zorder`, for this object |

### VolumeOptions

For `volume()`. A volume has no legend key and takes no colour from the cycle.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `cmap` | `Colormap` | `Viridis` | |
| `vmin`, `vmax` | `float` | `0`, `0` | Equal = the field's finite range (under `log()`, from the smallest value above 0) |
| `norm` | `ColorNorm` | `linear()` | See [ColorNorm](#colornorm). A value with no colour is transparent |
| `opacity` | `std::vector<VolumeOpacity>` | empty | The opacity curve: up to 16384 points, strictly increasing in `value`; straight between points along the colorbar, flat past the ends. Empty = a ramp from 0 at `vmin` to 0.3 at `vmax` |
| `opacity_depth` | `float` | `0.1` | The thickness an opacity refers to, as a fraction (> 0) of the volume's longest drawn side: at 0.1, an alpha of 0.3 means a slab a tenth of the volume thick hides 30% of what is behind it |
| `alpha` | `float` | `1` | Multiplies the curve |
| `colorbar` | `bool` | `false` | |
| `name` | `std::string` | empty | Colorbar title |
| `visible` | `bool` | `true` | As `LineOptions::visible` |
| `zorder` | `int` | `0` | As `Plane2DOptions::zorder`, for this object |

### VolumeOpacity

One point of `VolumeOptions::opacity`.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `value` | `double` | `0` | In data units; finite |
| `alpha` | `float` | `0` | 0 to 1; 1 is solid at any thickness |

### Scatter3DOptions

| Field | Type | Default | Meaning |
|---|---|---|---|
| `color` | `std::optional<Color>` | unset | Flat colour, unless `colors` is passed; unset = the next cycle colour |
| `size` | `float` | `20` | Marker diameter, constant at any depth |
| `sizes` | `std::vector<double>` | empty | One diameter per point, as `ScatterOptions::sizes`; `Scatter3DData::sizes` |
| `marker` | `MarkerStyle` | `Circle` | |
| `alpha` | `float` | `1` | |
| `filled` | `bool` | `true` | As `ScatterOptions::filled` |
| `edgecolor`, `edge_linewidth` | | unset, `0` | Marker outline, as in `ScatterOptions`; darkened with `depthshade` |
| `depthshade` | `float` | `0` | Darken with distance; 0 = off |
| `cmap` | `Colormap` | `Viridis` | For a `colors` vector |
| `vmin`, `vmax` | `float` | `0`, `0` | Equal = the series' own range (under `log()`, from the smallest value above 0) |
| `norm` | `ColorNorm` | `linear()` | With `colors`. A point with no colour (<= 0 under `log()`, outside the boundaries) is not drawn or hovered; its error bars still are |
| `colorbar` | `bool` | `false` | Only with `colors` |
| `name` | `std::string` | empty | Legend key; with `colors`, also the colorbar title |
| `show_legend` | `bool` | `true` | |
| `visible` | `bool` | `true` | As `LineOptions::visible` |
| `errorbar` | `ErrorBar3DOptions` | | |
| `hint_labels` | `std::vector<std::string>` | empty | |
| `zorder` | `int` | `0` | As `Plane2DOptions::zorder`, for this object |

### Line3DOptions

| Field | Type | Default | Meaning |
|---|---|---|---|
| `color` | `std::optional<Color>` | unset | Flat colour, unless `colors` is passed; unset = the next cycle colour |
| `linewidth` | `float` | `1.5` | At the box centre; thinner with distance under perspective |
| `alpha` | `float` | `1` | |
| `loop` | `bool` | `false` | Close the path |
| `depthshade` | `float` | `0` | |
| `cmap` | `Colormap` | `Viridis` | For a `colors` vector |
| `vmin`, `vmax` | `float` | `0`, `0` | Equal = the path's own range (under `log()`, from the smallest value above 0) |
| `norm` | `ColorNorm` | `linear()` | With `colors`; applied per pixel to the interpolated value. A segment with an end that has no colour (<= 0 under `log()`, outside the boundaries) is not drawn |
| `colorbar` | `bool` | `false` | Only with `colors` |
| `name` | `std::string` | empty | Legend key |
| `show_legend` | `bool` | `true` | |
| `visible` | `bool` | `true` | As `LineOptions::visible` |
| `errorbar` | `ErrorBar3DOptions` | | |
| `hint_labels` | `std::vector<std::string>` | empty | Per vertex |
| `zorder` | `int` | `0` | As `Plane2DOptions::zorder`, for this object |

### Quiver3DOptions

For `quiver3d()`.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `color` | `std::optional<Color>` | unset | Flat colour; unset = the next cycle colour. With a `c` per arrow, unused |
| `alpha` | `float` | `1` | |
| `cmap` | `Colormap` | `Viridis` | For `c` |
| `vmin`, `vmax` | `float` | `0`, `0` | Equal = the arrows' own `c` range |
| `norm` | `ColorNorm` | `linear()` | |
| `colorbar` | `bool` | `false` | Only with `c`; `name` titles it |
| `amp` | `std::optional<double>` | unset | Data units of arrow per unit of vector: an arrow runs from (x, y, z) to (x, y, z) + amp * (u, v, w). Unset = chosen from the data at the call, as in 2D |
| `pivot` | `QuiverPivot` | `Tail` | Which part of the arrow sits on the point |
| `width` | `float` | `2` | Shaft width, at the box centre |
| `head_width`, `head_length` | `float` | `7`, `8` | The head, at the box centre; an arrow shorter than its head is all head |
| `depthshade` | `float` | `0` | As `Scatter3DOptions::depthshade` |
| `name` | `std::string` | empty | Legend key |
| `show_legend` | `bool` | `true` | |
| `visible` | `bool` | `true` | As `LineOptions::visible` |
| `hint_labels` | `std::vector<std::string>` | empty | Per arrow |
| `zorder` | `int` | `0` | As `Plane2DOptions::zorder`, for this object |

The arrows are flat and turn to face the eye.

### ErrorBar3D

Error-bar **data** in a scene, passed before a `scatter3d`/`line3d` series'
options. Every field is a `std::span<const double>`, empty by default.

| Fields | Meaning |
|---|---|
| `x_cap_lo`, `x_cap_hi`, `y_cap_lo`, `y_cap_hi`, `z_cap_lo`, `z_cap_hi` | Capped whisker offsets |
| `x_box_lo`, `x_box_hi`, `y_box_lo`, `y_box_hi`, `z_box_lo`, `z_box_hi` | Box offsets |

Same rules as `ErrorBar`.

### ErrorBar3DOptions

| Field | Type | Default | Meaning |
|---|---|---|---|
| `color` | `std::optional<Color>` | unset | Unset = the series' colour, or black with `colors` |
| `linewidth` | `float` | `1` | 0 draws no error bar at all |
| `capsize` | `float` | `6` | |
| `capstyle` | `CapStyle` | `Flat` | |
| `boxwidth` | `float` | `10` | Block extent on axes without box data |
| `box_alpha` | `float` | `0.25` | Block faces |

Pixel sizes here are measured at the box centre.

---

## Enums

| Enum | Values |
|---|---|
| `LineStyle` | `Solid`, `Dashed`, `Dotted`, `DashDot`, `None` |
| `DrawStyle` | `Default`, `StepsPre`, `StepsMid`, `StepsPost` |
| `Orientation` | `Vertical`, `Horizontal` |
| `MarkerStyle` | `None`, `Circle`, `Square`, `Triangle`, `Cross`, `Plus`, `Diamond`, `TriangleDown`, `TriangleLeft`, `TriangleRight`, `Star`, `Pentagon`, `Hexagon`, `ThinCross`, `ThinPlus`, `VLine`, `HLine` |
| `Scale` | `Linear`, `Log`, `Symlog` |
| `Adjustable` | `Box`, `Datalim` |
| `StackBaseline` | `Zero`, `Sym`, `Wiggle`, `WeightedWiggle` |
| `QuiverPivot` | `Tail`, `Middle`, `Tip` |
| `MathFontset` | `Text`, `Stix`, `Cm`, `Custom` |
| `CapStyle` | `Flat`, `Arrow` |
| `AxisPosition` | `Auto` (bottom/left in 2D; the box silhouette in 3D), `Low`, `Mid`, `High` |
| `LegendAnchor` | `InsideTL`, `InsideTR`, `InsideBL`, `InsideBR`, `OutsideTL`, `OutsideTR`, `OutsideBL`, `OutsideBR`, `OutsideLT`, `OutsideLB`, `OutsideRT`, `OutsideRB`, `InsideTC`, `InsideBC`, `InsideCL`, `InsideCR`, `InsideC`, `OutsideTC`, `OutsideBC`, `OutsideLC`, `OutsideRC` |
| `ColorbarAnchor` | `Left`, `Right`, `Top`, `Bottom` |
| `HAlign` | `Left`, `Center`, `Right` |
| `VAlign` | `Top`, `Center`, `Baseline`, `Bottom` |
| `Coords` | `Data`, `Fraction`, `Pixels` |
| `AxLineMode` | `Value`, `PointSlope`, `TwoPoints` |
| `ThetaZero` | `E`, `N`, `W`, `S`, `NE`, `NW`, `SW`, `SE` |
| `ArrowHead` | `None`, `Open`, `Filled`, `Bar` |
| `EventKind` | `Close`, `MouseDown`, `MouseUp`, `MouseMove`, `Scroll`, `KeyDown`, `KeyUp`, `Resize`, `Pick` |
| `PickKind` | `None`, `Line`, `Scatter`, `ScatterZ`, `Bar`, `Heatmap`, `Bar3D`, `Surface`, `SurfaceTri`, `Scatter3D`, `Line3D`, `Quiver`, `Fill`, `Poly`, `Circle`, `Wedge`, `HeatmapTri`, `Contour`, `Quiver3D`, `Pie`, `Stack`, `BarStack`, `Isosurface`, `IsosurfaceTet`, `Volume` |
| `EventConsumed` | `None`, `Select`, `Navigate`, `GridDrag` |
| `PanelTheme` | `Dark`, `Light`, `Classic` |
| `Figure::StyleDetail` | `Style` (the looks), `State` (adds titles, limits, tick positions and labels, the suptitle, the figure size) |
| `Projection` | `Orthographic`, `Perspective` |
| `PlaneOrientation` | `XY`, `YZ`, `ZX` |
| `Aspect3D` | `Auto`, `Equal`, `EqualXY`, `EqualXZ`, `EqualYZ`: see [Aspect3D](#aspect3d) |
| `SvgExportOptions::PlaneImage` | `Warped`, `Affine`: see [SvgExportOptions](#svgexportoptions) |

`LegendAnchor`: `Inside*` overlays the frame and reserves no space. `C` means centre.
`OutsideT*`/`OutsideB*` sit above or below the extended frame, aligned left, centre or right.
`OutsideL*`/`OutsideR*` sit left or right, aligned top, centre or bottom. Automatic layout
wraps into rows above and below and uses one column elsewhere.

---

## Data structs

Returned by `<kind>_data(i)` and accepted by `set_<kind>_data(i, …)`. Every
field is a `std::vector` unless noted.

| Struct | Fields |
|---|---|
| `LineData` | `x`, `y` (from `line(y)`, x is 0, 1, 2, …) |
| `ScatterData` | `x`, `y`, `sizes` (empty = the options' `size`) |
| `ScatterZData` | `x`, `y`, `z`, `sizes` |
| `BarData` | `x`, `height` (from `sextant::hist()`, bin centres and heights), `bottom` (empty = every bar on 0), `widths`, `colors` (`std::vector<Color>`). Empty `widths` or `colors` restores the uniform width or colour. The span overload of `set_bar_data()` keeps all three while the bar count stays the same |
| `FillData` | `x`, `y1`, `y2`, `exclude` (`std::vector<bool>`, empty = none); for `Vertical`, `x` holds y and `y1`, `y2` the x curves |
| `StackData` | `x` (y for a `Vertical` stack), `ys` (`std::vector<std::vector<double>>`, one per layer, bottom first, as given, not stacked) |
| `BarStackData` | `x`, `heights` (`std::vector<std::vector<double>>`, one per layer, bottom first, as given, not stacked), `bottom` (as `BarData::bottom`) |
| `QuiverData` | `x`, `y`, `u`, `v`, `c` (empty = a flat colour) |
| `AxLineData` | `value`, `slope` (`double`), `mode` (`AxLineMode`), `x`, `y`, `x2`, `y2` (`Pos`); the unused ones 0 |
| `AxSpanData` | `lo`, `hi` (`double`) |
| `HeatmapData` | `data` (x slowest, `data[i * ny + j]`, for images too), `nx`, `ny` (`int`), `xrange`, `yrange` (`Range`), `channels` (`int`: 1, or 3 / 4 for an `imshow_rgb()` image, `data` then `nx * ny * channels`), `x_edges`, `y_edges` (a `heatmap_rec()`'s, else empty). Values come back rounded to `float` |
| `HeatmapTriData` | `x`, `y`, `values`, `tri` (`std::uint32_t`; the derived triangulation if one was) |
| `ContourData` | `x`, `y`, `z` (x slowest, `z[i * y.size() + j]`), `levels` (as drawn; empty when set re-resolves them), `filled` (`bool`) |
| `PolyData` | `x`, `y` (in the options' `space`) |
| `CircleData` | `cx`, `cy`, `r` (`Pos`) |
| `WedgeData` | `cx`, `cy`, `r` (`Pos`), `theta1`, `theta2`, `inner` (`double`) |
| `PieData` | `values`, `labels`, `explode` |
| `Bar3DData` | `orient` (`PlaneOrientation`), `u`, `v`, `heights`, `bottoms` (empty = every bar on `bottom`) |
| `SurfaceData` | `orient`, `u`, `v`, `heights` |
| `SurfaceTriData` | `x`, `y`, `z`, `tri` (`std::uint32_t`; the derived triangulation if one was), `colors` (empty = flat) |
| `IsosurfaceData` | `x`, `y`, `z`, `values` (`values[(i * ny + j) * nz + k]`), `levels` |
| `IsosurfaceTetData` | `x`, `y`, `z`, `values` (one per point), `tets` (`std::uint32_t`, four per tetrahedron; the derived ones if any were), `levels` |
| `VolumeData` | `x`, `y`, `z`, `values` (as `IsosurfaceData`) |
| `Scatter3DData` | `x`, `y`, `z`, `colors` (empty = flat), `sizes` |
| `Line3DData` | `x`, `y`, `z`, `colors` (empty = flat) |
| `Quiver3DData` | `x`, `y`, `z`, `u`, `v`, `w`, `c` (empty = a flat colour) |
| `ErrorBarData` | From `<kind>_errorbar(i)` (line, scatter, scatter_z, bar): `x_cap_lo`, `x_cap_hi`, `x_box_lo`, `x_box_hi`, `y_cap_lo`, `y_cap_hi`, `y_box_lo`, `y_box_hi`, each empty or one per point; all empty = none. Converts to `ErrorBar` |
| `ErrorBar3DData` | From `scatter3d_errorbar(i)`, `line3d_errorbar(i)`: as `ErrorBarData` plus the `z_*` four. Converts to `ErrorBar3D` |
| `TextData` | `text` (`std::string`), `x`, `y` (`Pos`), `arrow` (`bool`), `px`, `py` (`double`, the arrow's point) |
| `Text3DData` | `text`, `x`, `y`, `z` (`double`), `in_frame` (`bool`, a `text2d()`: x, y are frame fractions), `arrow` (`bool`, an `annotate()`), `dx`, `dy` (`double`, its pixel offset) |
