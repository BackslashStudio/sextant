# sextant API guide

All public symbols live in namespace `sextant`, behind one header:

```cpp
#include <sextant/sextant.h>
```

This guide covers figures, 2D plots, the window and live updates. 3D has its
own page, **[3d.md](3d.md)**; every option struct and enum is tabulated in
**[reference.md](reference.md)**; building and linking are in
**[build.md](build.md)**.

**Contents**

- [The model](#the-model)
- [2D plot types](#2d-plot-types): [line](#line) · [scatter](#scatter) ·
  [scatter_z](#scatter_z) · [bar](#bar) · [hist](#hist) · [ecdf](#ecdf) ·
  [box_whisker](#box_whisker) · [violin](#violin) · [heatmap and imshow](#heatmap-and-imshow) ·
  [imshow_rgb](#imshow_rgb) · [heatmap_rec](#heatmap_rec) · [heatmap_tri](#heatmap_tri) · [hist2d](#hist2d) ·
  [hist_hex](#hist_hex) · [fill](#fill) · [stack](#stack) · [bar_stack](#bar_stack) · [quiver](#quiver) ·
  [axline and axspan](#axline-and-axspan) · [shapes](#shapes) · [pie](#pie)
- [Error bars](#error-bars)
- [Contours](#contours): [on a heatmap](#contour-lines-on-a-heatmap) · [contour](#contour)
- [Colormaps](#colormaps): [colour norms](#colour-norms)
- [Titles, legends, colorbars and ticks](#titles-legends-colorbars-and-ticks)
- [Scales, shared and twin axes](#scales-shared-and-twin-axes): [log and symlog](#log-and-symlog-axes) ·
  [tick formats and minor ticks](#tick-formats-and-minor-ticks) · [shared axes](#shared-axes) ·
  [twin axes](#twin-axes) · [secondary axes](#secondary-axes) · [equal aspect](#equal-aspect)
- [Styling](#styling)
- [Layout](#layout): [subplots and spans](#subplots-and-spans) · [free cells and insets](#free-cells-and-insets) · [a 3D cell](#a-3d-cell-in-the-same-grid) ·
  [sizing a figure](#sizing-a-figure)
- [Polar axes](#polar-axes)
- [Saving and exporting](#saving-and-exporting)
- [Style files](#style-files)
- [The interactive window](#the-interactive-window)
- [Text and annotations](#text-and-annotations)
- [Math in text](#math-in-text)
- [Events and picking](#events-and-picking)
- [Live updates and threads](#live-updates-and-threads)
- [Objects and ids](#objects-and-ids)
- [Reading back](#reading-back)
- [Errors](#errors)
- [Linking](#linking)

---

## The model

`Figure` is a window (or a file). Inside it is a grid of cells, each holding an
`Axes` (a 2D plot area) or an `Axes3D` (a 3D scene, see [3d.md](3d.md)). An
`Axes3D` can in turn hold `Plane2D`s: 2D plot areas placed inside the scene.

```cpp
auto fig = sextant::Figure::create({.width = 900, .height = 500});
auto ax  = fig->axes();          // the figure's single default axes
ax->line(x, y).grid();
fig->show();
```

`Figure::create()` returns a `std::shared_ptr<Figure>` and is the only way to
make one. **Keep that pointer alive for as long as you want the window open**:
destroying the `Figure` closes it.

Every `Axes` method returns `Axes&`, so calls chain:

```cpp
fig->axes()
    ->line(x, y, {.name = "signal"})
    .scatter(px, py, {.name = "samples"})
    .set_title("Run 41")
    .legend()
    .grid();
```

Note the `->` on the first call and `.` afterwards: `axes()` hands back a smart
pointer, and everything after that is a reference.

**Options are structs written with designated initializers.** You name the
fields you set, in the order they are declared, and leave the rest at their
defaults; the compiler checks the names. Every field is listed in
[reference.md](reference.md).

**Data goes in as `std::span<const double>`**, so a `std::vector`, a
`std::array`, a C array, a pointer and a length, or a contiguous container such
as Armadillo's `arma::vec` all work unchanged. **Nothing is retained by
reference**: each call copies what it needs, and your buffers are yours again
immediately.

**Colours cycle.** A series plotted without a `color` takes the axes' next colour
from matplotlib's tab10 palette (the first is `Color::Blue`), so several lines in
one axes come out distinct with no styling. `color` is a `std::optional<Color>` in
every options struct: setting one compiles as before, and reading it back from your
own options is `opts.color->r`. Colormapped plots use none. `set_color_cycle()` sets
your own palette (empty restores tab10), `cla()` restarts the cycle, and a 3D axes'
planes share its cycle.

```cpp
ax->set_color_cycle({sextant::Color::from_hex(0x264653), sextant::Color::from_hex(0xe76f51)});
```

**Objects draw in the order you plotted them**, whatever their kinds: a heatmap
plotted after a line covers it, and a `scatter_z` plotted before a `scatter` is
under it. Every 2D kind's options take a **`zorder`** (default 0) to change that:
objects draw in ascending `zorder`, equal ones in call order. The window, PNG, SVG,
planes, twinned axes and the hover hint all follow it; the legend and the colorbars
list series in call order. `set_zorder(id, z)` and `zorder(id)` change and read it
later (see [objects and ids](#objects-and-ids)).

```cpp
ax->heatmap(field, {0.0, 1.0}, {0.0, 1.0}, nx, ny);
ax->line(x, y, {.zorder = -1});     // under the heatmap, though plotted after it
```

**Any object can be hidden** without removing it: `visible = false` in its options,
or later `set_<kind>_visible(i, bool)` / `<kind>_visible(i)` on `Axes`, `Plane2D` and
`Axes3D`. A hidden object is not drawn or exported, has no legend key or colorbar,
takes no hover or pick, and **leaves the automatic limits**. Its data and place stay,
and the Data panel has a Visible checkbox per object.

---

## 2D plot types

### line

```cpp
Axes& line(std::span<const double> x, std::span<const double> y, LineOptions opts = {});
Axes& line(std::span<const double> y, LineOptions opts = {});   // x = 0, 1, 2, …
```

```cpp
ax->line(t, volts, {.color = sextant::Color::Blue,
                    .linewidth = 2.0f,
                    .linestyle = sextant::LineStyle::Dashed,
                    .name = "channel A"});
```

![line styles](images/docs/line.png)

Line styles are `Solid`, `Dashed`, `Dotted`, `DashDot` and `None`. `None` draws
no stroke at all, and a series set to it drops out of the legend. Dashing is
honoured in the window, in PNG and in SVG alike. A NaN or infinite coordinate
breaks the line: the stretches on either side end squarely at their last finite
points, and the dash pattern starts afresh after the gap.

`loop = true` adds one closing segment from the last point back to the first. It
adds no point, so limits, hover and the legend are unchanged, and a dash pattern
carries on across the seam.

`drawstyle` draws the line as steps (matplotlib's `drawstyle` and `step()`):
`DrawStyle::StepsPre`, `StepsMid` or `StepsPost` put the riser before, between or
after each point. The vertices, hover and picks are still the data's.

**Markers on a line.** `marker` (a `MarkerStyle`, `None` by default) and
`markersize` (a diameter in pixels) draw a marker at each point in the line's
colour, over the stroke, as matplotlib's `plot(x, y, 'o-')`; the legend key shows
the stroke with its marker. With `LineStyle::None` the markers draw alone. For
outlines, hollow markers or a size per point use `scatter()` on the same data.
`PolarAxes::plot()` ignores them.

```cpp
ax->line(t, volts, {.name = "sampled", .marker = sextant::MarkerStyle::Circle, .markersize = 8.0f});
```

Lines are the type that scales: a million points pans and zooms.

### scatter

```cpp
Axes& scatter(std::span<const double> x, std::span<const double> y,
              ScatterOptions opts = {});
```

```cpp
ax->scatter(px, py, {.color = sextant::Color::Orange,
                     .size = 24.0f,
                     .marker = sextant::MarkerStyle::Diamond,
                     .alpha = 0.6f});
```

![the marker shapes](images/docs/scatter.png)

`size` is a diameter in pixels and does not change when you zoom. Sixteen
`MarkerStyle`s, as matplotlib's `o s ^ v < > D * p h X P x + | _`: `Circle`,
`Square`, `Triangle`, `TriangleDown`, `TriangleLeft`, `TriangleRight`, `Diamond`,
`Star`, `Pentagon`, `Hexagon`, `Cross`, `Plus`, the line markers `ThinCross`,
`ThinPlus`, `VLine` and `HLine` (stroked `edge_linewidth` thick), and `None`.

![the sixteen marker shapes](images/docs/marker_shapes.png)

**A size per point** makes a bubble chart: `sizes` holds one diameter in pixels per
point (empty: all `size`). A NaN or non-positive size hides that point. `scatter_z`
and `scatter3d` take it too, and `ScatterData::sizes` reads and sets it.

**Outlines and hollow markers.** `edge_linewidth` (pixels, 0 by default) draws an
outline inside the marker, so `size` stays its full diameter. `edgecolor` sets its
colour (unset: the marker's own). `filled = false` leaves the fill out: a hollow
marker. Every shape takes an outline, `Cross` and `Plus` included. `scatter_z` and
`scatter3d` have the same fields.

**One alpha rule.** Every part of an object (fill, outline, error bars) is drawn at
its own colour's alpha times the object's `alpha`, in the window, PNG and SVG. So
`alpha` fades an outline along with its fill; for a faint fill with a solid outline,
put the alpha in `color` and leave `alpha` at 1. Bars, fills, spans, shapes,
`bar3d` and surface wireframes follow the same rule.

```cpp
ax->scatter(px, py, {.color = sextant::Color::Orange, .size = 16.0f,
                     .filled = false, .edge_linewidth = 2.0f});      // hollow
```

![filled, outlined, hollow and translucent markers](images/docs/markers.png)

### scatter_z

A scatter whose colour carries a third value z.

```cpp
Axes& scatter_z(std::span<const double> x, std::span<const double> y,
                std::span<const double> z, ScatterZOptions opts = {});
```

```cpp
ax->scatter_z(x, y, temperature, {.vmin = -10.0f, .vmax = 40.0f,
                                  .colorbar = true, .name = "T (°C)"});
```

![scatter coloured by a third value](images/docs/scatter_z.png)

Each point's colour is `z[i]` mapped through `cmap`, `vmin` and `vmax`.
`colorbar = true` draws a bar explaining the mapping. `name` titles that bar and
also keys the series in the legend, as its marker shape filled white with a black
edge (the colour means nothing on its own).

### bar

```cpp
Axes& bar(std::span<const double> x, std::span<const double> height,
          BarOptions opts = {});
```

```cpp
ax->bar(months, balance, {.color = sextant::Color::Blue,
                          .width = 0.7f,
                          .name = "surplus",
                          .edgecolor = sextant::Color::Black});
```

![diverging bars with named ticks](images/docs/bar.png)

`width` is a fraction of the spacing between bars, so `1.0` makes them touch.
Negative heights draw downward from zero. A missing bar contributes neither its
centre, base nor error bars to automatic limits. Name the positions with
[`set_xticks()`](#titles-legends-colorbars-and-ticks).

**Per-bar widths and colours.** In [`BarOptions`](reference.md#baroptions),
`widths` overrides `width` with full widths in **data units**, centred on the
positions. Give finite, non-negative widths, or NaN to skip a bar and its error
bars. `colors` overrides `color` without taking a cycle colour. The first colour
supplies the legend key; `alpha` and the outline apply to all the bars. Give one
entry per bar in each list you use, not a single value to repeat.

```cpp
auto fig = sextant::Figure::create();
double x[]{1, 3, 6}, height[]{4, 2, 5};
fig->axes()->bar(x, height, {.widths = {1, 2, 3},
                             .colors = {sextant::Color::Blue, sextant::Color::Orange,
                                        sextant::Color::Blue}});
```

**Horizontal and stacked bars.** `orientation = Orientation::Horizontal` lays the
bars along x (matplotlib's `barh`: positions on y, `height` the length), and
`bottom` sets where each bar starts, one value or one per bar; error bars hang off
the bar's end, and `BarData::bottom` reads and sets the bases. Stacking by hand is a
bar call per layer, each with the previous tops as `bottom`; [`bar_stack()`](#bar_stack)
does it in one object.

```cpp
ax->bar(pos, a, {.color = Color::Blue, .orientation = Orientation::Horizontal, .name = "a"})
   .bar(pos, b, {.color = Color::Orange, .orientation = Orientation::Horizontal,
                 .bottom = a, .name = "b"});
```

![horizontal stacked bars, and step lines](images/docs/bars_steps.png)

### hist

A histogram is a bar plot whose bars come from binning, so it takes both option
structs. It is a free function, declared in `<sextant/derived.h>` (which
`sextant.h` includes), that takes the axes first and returns it:

```cpp
Axes& hist(Axes& ax, std::span<const double> data, int bins = 10,
           BarOptions  bar_opts  = {.width = 1.0f},
           HistOptions hist_opts = {});
```

```cpp
sextant::hist(*ax, a, 40, {.color = sextant::Color::Blue, .width = 1.0f, .alpha = 0.6f,
                           .name = "A"}, {.density = true});
sextant::hist(*ax, b, 40, {.color = sextant::Color::Orange, .width = 1.0f, .alpha = 0.6f,
                           .name = "B"}, {.density = true})
    .legend();
```

![two overlaid densities](images/docs/hist.png)

[`HistOptions`](reference.md#histoptions) chooses the bins. By default they are
even over the data extent. Set `range` to bound them, or give `edges` instead of
both `bins` and `range`: at least two finite, strictly increasing values. Each bin
includes its left edge; only the last includes its right edge.

```cpp
auto fig = sextant::Figure::create();
double times[]{0.5, 1, 2, 4};
sextant::hist(*fig->axes(), times, 3, {.width = 1.0f},
              {.cumulative = true, .edges = {0, 1, 3, 6}, .weights = {2, 1, 3, 1}});
// Running totals: 2, 6, 7.
```

`weights` gives one weight per sample instead of counting each as one. Negative
weights are allowed; infinite weights throw. Non-finite samples, NaN weights and
samples outside the bins don't count. `density` divides each bin's total by the
weight in range and the bin width, for unit area. `cumulative` adds up the bins
from the left; with `density` it adds up their mass instead, ending at 1. Both
density modes give zero heights for zero total weight.

[`BarOptions`](reference.md#baroptions) says how the bars are *drawn*. `width`
is a fraction of each **bin** width; `widths` overrides it in data units.
Neither changes the density.

**One wart worth knowing.** `hist()`'s default argument raises `width` to `1.0`
so bins touch. If you pass your own `BarOptions` you get `BarOptions`' own
default of `0.8` back, and gapped bins read as a bar chart. Set `.width = 1.0f`
yourself whenever you pass bar options to `hist()`.

`hist()` takes no error bars: a bin height is a count sextant derived, not
something you measured. `BarOptions::orientation` and `bottom` apply to it too.
The result is an ordinary bar: it reads back through `bar_data()` (bin centres and
heights), picks as `PickKind::Bar` and is removed as one. No finite samples, or
`bins < 1` without `edges`, adds nothing. `hist()` also takes a `Plane2D` or
[polar axes](#polar-axes).

### ecdf

For a cumulative distribution without choosing bins, use `ecdf()`. Like `hist()`,
it is a free function in `<sextant/derived.h>`.

```cpp
Axes& ecdf(Axes& ax, std::span<const double> data,
           LineOptions line_opts = {}, EcdfOptions opts = {});
```

```cpp
auto fig = sextant::Figure::create();
double times[]{4, 1, 2, 2, 8};
sextant::ecdf(*fig->axes(), times, {.name = "fraction still waiting"},
              {.complementary = true}).legend();
```

On `Axes` or `Plane2D` this adds one ordinary [line](#line), sorted by value.
It sets `drawstyle` itself: `StepsPost` from 0 to 1, or `StepsPre` from 1 to 0
for the complement. [`EcdfOptions`](reference.md#ecdfoptions) takes `weights`
as for `hist()`. With no samples left it adds nothing; a zero total weight
otherwise throws `std::invalid_argument`.

### box_whisker

```cpp
BoxWhiskerParts box_whisker(Axes& ax, std::span<const double> data,
                            const BoxWhiskerOptions& opts = {});
BoxWhiskerParts box_whisker(Axes& ax, std::span<const std::vector<double>> groups,
                            const BoxWhiskerOptions& opts = {});
```

```cpp
auto fig = sextant::Figure::create();
auto parts = sextant::box_whisker(*fig->axes(), {{1, 2, 2, 3, 9}, {2, 3, 4, 5, 6}},
                                  {.means = true});
```

Give one sample or a vector of samples, one per group. Both `box_whisker()` and
[`violin()`](#violin) are free functions on `Axes` and `Plane2D`. They skip
non-finite observations and put the groups at 1, 2, … unless you give `positions`.
Set `orientation = Orientation::Horizontal` to put those positions on y. `widths`
takes one full width in data units or one per group. Each plot takes one cycle
colour even if you give `colors` per group, and a `name` gives one legend key.

The box spans the middle half of the observations, with a line at the median.
The whiskers reach the outermost observations within `whis` (default 1.5) times
the interquartile range of either box edge. Use `whis_percentiles = Range{5, 95}`
for percentile limits instead. Points beyond the whiskers are drawn separately;
see [`BoxWhiskerOptions`](reference.md#boxwhiskeroptions).

The result is a [`BoxWhiskerParts`](reference.md#boxwhiskerparts), not the axes.
Its `boxes`, `outliers` and
`means` are lists of [object ids](#objects-and-ids) for ordinary scatters. One
scatter holds all the boxes, or one per group with `colors`. Empty groups keep
their box slots but contribute no markers. With no finite data all three lists
are empty.

### violin

```cpp
ViolinParts violin(Axes& ax, std::span<const double> data,
                   const ViolinOptions& opts = {});
ViolinParts violin(Axes& ax, std::span<const std::vector<double>> groups,
                   const ViolinOptions& opts = {});
```

```cpp
auto fig = sextant::Figure::create();
auto parts = sextant::violin(*fig->axes(), {{1, 1, 2, 3, 5}, {1, 3, 4, 4, 5}},
                             {.widths = {0.8}, .lines = false});
```

Give the groups as for [`box_whisker()`](#box_whisker). Each body mirrors a
Gaussian kernel density from the group's minimum to its maximum, scaled to the
group's own peak width. [`ViolinOptions`](reference.md#violinoptions) sets the
number of density samples (`points`) and the smoothing (`bandwidth`, a multiple
of the sample standard deviation). By default a dot marks the median and a
capped line joins the extremes. Turn them off separately with `medians` and `lines`.

In [`ViolinParts`](reference.md#violinparts), `bodies` holds one [fill](#fill)
id per group, `lines` the scatter
ids for the dots and ranges (one scatter, or one per group with `colors`). An
empty or constant group keeps an empty fill; a constant group still has a median.

### heatmap and imshow

```cpp
Axes& heatmap(std::span<const double> data, Range xrange, Range yrange,
              int nx, int ny, HeatmapOptions opts = {});

// <sextant/derived.h>, free functions:
Axes&    imshow(Axes& ax, std::span<const double> data, int rows, int cols,
                HeatmapOptions opts = {});
Plane2D& imshow(Plane2D& plane, std::span<const double> data, int rows, int cols,
                HeatmapOptions opts = {});
```

```cpp
// Where the data lives in your own coordinates: 140 cells over 400..700 nm, 90 in y.
ax->heatmap(field, {400.0, 700.0}, {-1.0, 1.0}, 140, 90,
            {.cmap = sextant::Colormap::Inferno, .vmin = 0.0f, .vmax = 1.0f,
             .colorbar = true, .name = "intensity"})
   .set_xtitle("wavelength (nm)");

// Or, when the indices *are* the coordinates:
sextant::imshow(*ax, field, rows, cols, {.colorbar = true});
```

![a heatmap over a real extent](images/docs/heatmap.png)

`data` holds `nx * ny` values with **x slowest**: `data[i * ny + j]` is the cell at x
index *i* and y index *j*. `hint_labels` are indexed the same way. Every sample grid
(`heatmap_rec`, `contour`, and in 3D `surface`, `bar3d`, `isosurface` and `volume`) is
laid out like this. Values are stored in single precision.

`xrange` and `yrange` say where the image sits in data space. They are the
**outer edges** of the mesh, not cell centres, so a cell is `(hi - lo) / count`
across and a tick at 3 falls on the boundary between two cells. The mesh is
uniform; there is no per-cell coordinate vector.

`imshow()` takes a matrix as an image is stored: **row-major**, `rows * cols` values
(and `hint_labels`) indexed `row * cols + col`, drawn over `{0, cols}` by `{0, rows}`,
one unit per cell. After the call it is a heatmap with `nx = cols` and `ny = rows`:
`heatmap_data()`, `set_heatmap_data()` and picks have x slowest.

A reversed range (`lo > hi`) mirrors that axis. A degenerate (`lo == hi`) or
non-finite one throws.

Automatic limits never pad a heatmap: the image meets the frame edge, as
matplotlib's `imshow` does. Other data on the same axes is padded as usual, and
where it reaches past the image only its own side gets the room.

`origin` decides which end y index 0 (row 0 of an `imshow()`) draws at: `"lower"`
(default) puts it at the bottom, `"upper"` at the top; any other value throws. The buffer layout does not
change either way.

Hovering a cell reports the x and y of its **centre** and its value.

On a **log or symlog axis** each cell is placed through the scale, so cells that
are even in data are uneven on screen ([`heatmap_rec`](#heatmap_rec) with log-spaced
edges gives even ones). On a log axis the part of a cell at or below 0 is not drawn,
and the automatic limits cover the cells that can be drawn.

A **NaN** cell is empty (transparent) in the window, PNG, SVG and on planes;
contours leave out the squares that touch it, and hover says "no value".

### imshow_rgb

```cpp
Axes& imshow_rgb(std::span<const double> data, int rows, int cols, int channels,
                 ImageOptions opts = {});
Axes& imshow_rgb(std::span<const std::uint8_t> data, int rows, int cols, int channels,
                 ImageOptions opts = {});
```

```cpp
std::vector<std::uint8_t> rgba = load_png_somehow();   // rows * cols * 4 bytes
ax->imshow_rgb(rgba, rows, cols, 4);                     // row 0 at the top, as a photo
```

An image whose pixels carry their own colour: row-major, `channels` (3 or 4) values
per pixel, doubles in [0, 1] (clamped when drawn) or bytes 0..255. A NaN channel
leaves its pixel empty. `ImageOptions` sets `xrange` / `yrange` (the pixel index by
default), `origin` (`"upper"` by default, as matplotlib's `imshow`), `visible`,
`zorder` and `hint_labels`.

An image counts as a heatmap: `heatmap_count()`, `heatmap_data(i)` (with
`HeatmapData::channels` 3 or 4), `set_heatmap_data(i, …)` (the channel count cannot
change), visibility, `remove()` and picks work as for heatmaps, with **x slowest**:
channel *c* of a pixel is `data[(i * ny + j) * channels + c]`. It has no colorbar
and no contours; hover shows the pixel's colour. `Plane2D` has it too.

### heatmap_rec

Cells of any size, as matplotlib's `pcolormesh`:

```cpp
Axes& heatmap_rec(std::span<const double> data,
                  std::span<const double> x_edges, std::span<const double> y_edges,
                  HeatmapRecOptions opts = {});
```

```cpp
std::vector<double> xe = {1, 10, 100, 1000}, ye = {0, 1, 3, 6};   // 3 x 3 cells
ax->heatmap_rec(values, xe, ye, {.colorbar = true})
   .set_xscale(sextant::Scale::Log);                                // even cells on screen
```

`data[i * ny + j]` spans `x_edges[i]..x_edges[i+1]` and `y_edges[j]..y_edges[j+1]`: the
edge counts give `nx + 1` and `ny + 1`, and y index 0 is at the first y edge.
Edges are finite and strictly increasing or decreasing; log-spaced edges give even
cells on a log axis. `HeatmapRecOptions` is `HeatmapOptions` without `origin`:
colormap, `vmin` / `vmax`, `norm`, colorbar, name, `visible`, `zorder`,
`hint_labels` and the [contour fields](#contour-lines-on-a-heatmap), traced between
cell centres.

It counts as a heatmap: `heatmap_data(i)` returns its edges in
`HeatmapData::x_edges` / `y_edges` (empty for the other kinds), and
`set_heatmap_data(i, HeatmapData)` takes new ones; the span form of
`set_heatmap_data()` throws for it, and so does an `origin` other than `"lower"` in
`set_heatmap_options()`. A wrong edge count, unordered or non-finite
edges, or too little data throw `std::invalid_argument`. `Plane2D` has it too.

### heatmap_tri

Values on the vertices of a triangle mesh, as matplotlib's
`tripcolor(shading="gouraud")`:

```cpp
Axes& heatmap_tri(std::span<const double> x, std::span<const double> y,
                  std::span<const double> values, std::span<const std::uint32_t> tri,
                  HeatmapTriOptions opts = {});
Axes& heatmap_tri(std::span<const double> x, std::span<const double> y,
                  std::span<const double> values, HeatmapTriOptions opts = {});   // Delaunay
```

```cpp
ax->heatmap_tri(px, py, temperature, {.cmap = sextant::Colormap::Inferno,
                                      .colorbar = true, .name = "°C"});
```

One value per vertex, interpolated across each triangle and coloured per pixel.
`tri` holds three vertex indices per triangle; without it the points are
triangulated once, at the call (Delaunay: a concave domain fills to its convex
hull, so pass `tri` for one). Edges are straight on screen on any scale. A NaN value,
or a vertex at or below 0 on a log axis, leaves out its triangles. Automatic limits
are the vertices' extent, unpadded. `HeatmapTriOptions` has the colormap,
`vmin` / `vmax`, `norm`, colorbar, name, `visible`, `zorder` and `hint_labels` (one
per vertex: hover shows the interpolated value and the nearest vertex's label).

It is a kind of its own: `heatmap_tri_count()`, `heatmap_tri_data(i)`
(`HeatmapTriData`), `set_heatmap_tri_data(i, …)` with or without new triangles,
`set_heatmap_tri_visible()` and `PickKind::HeatmapTri`. Without new triangles,
`set_heatmap_tri_data(i, x, y, values)` keeps the triangles while x and y are
unchanged and triangulates the points again when they move, so the vertex count may
change. `heatmap_tri(x, y, values,
{})` is ambiguous between the two forms: leave the options out or name a field.
Mismatched lengths, fewer than 3 vertices, non-finite x or y, an index past the last
vertex or an index count that is not a multiple of 3 throw `std::invalid_argument`.
`Plane2D` has it too.

### hist2d

A free function in `<sextant/derived.h>`, as `hist()`:

```cpp
Axes& hist2d(Axes& ax, std::span<const double> x, std::span<const double> y,
             Hist2dOptions opts = {});
```

```cpp
sextant::hist2d(*ax, px, py, {.xbins = 40, .ybins = 30, .cmin = 1.0,   // empty bins left blank
                              .norm = sextant::ColorNorm::log(), .colorbar = true});
```

As matplotlib's `hist2d`: counts the points in each bin and adds a heatmap, or a
`heatmap_rec` when `x_edges` / `y_edges` are given, so it reads back, picks and
removes as one (x slowest, y index 0 the lowest y bin). `Hist2dOptions` sets the bin counts and
ranges (unset: the points' extent), `density`, `cmin` / `cmax` (bins below / above
are empty), the colormap, norm, `vmin` / `vmax` (unset: the bins' extent; under log,
the smallest count above 0) and colorbar. Bins are numpy's: half-open, the last one
including its upper edge; points outside or with a NaN are not counted. Unequal
lengths, a bin count below 1, an empty range or unordered edges throw
`std::invalid_argument`. Not on `Plane2D`.

### hist_hex

```cpp
Axes& hist_hex(Axes& ax, std::span<const double> x, std::span<const double> y,
               HistHexOptions opts = {});
```

```cpp
auto fig = sextant::Figure::create();
double x[]{1, 1, 2, 3, 3, 3}, y[]{1, 1, 2, 1, 1, 2};
sextant::hist_hex(*fig->axes(), x, y, {.xbins = 4, .cmin = 1, .colorbar = true});
```

Like [`hist2d()`](#hist2d), but counting finite pairs in hexagons. This free
function takes an `Axes` or a `Plane2D`. In [`HistHexOptions`](reference.md#histhexoptions),
leave `ybins` unset for roughly regular hexagons in a square frame. `xrange` and
`yrange` bound the **centres**, so a point just outside can still count. Bins
are in data units even on a log axis. `cmin = 1` leaves out empty bins; if none
remain, nothing is added.

The result is one [heatmap_tri](#heatmap_tri). Hover shows the count, and
`heatmap_tri_data()` gives six consecutive vertices per hexagon, each with that
count, counter-clockwise from the lower right. The grid of centres comes first,
then the grid offset half a step both ways, x slowest in each.

### fill

The area between two curves, as matplotlib's `fill_between`:

```cpp
Axes& fill(std::span<const double> x, std::span<const double> y1,
           std::span<const double> y2, FillOptions opts = {});
Axes& fill(std::span<const double> x, std::span<const double> y1,
           double y2 = 0.0, FillOptions opts = {});          // down to a value
```

```cpp
ax->fill(x, lo, hi, {.color = Color::Blue, .alpha = 0.3f, .interpolate = true, .name = "±σ"})
   .line(x, mean, {.color = Color::Blue});
```

![fills between curves, down to zero with a stretch left out, and across in x](images/docs/fill.png)

`orientation = Orientation::Vertical` fills between two x curves along y
(`fill_betweenx`; the spans then read as y, x1, x2). `exclude` is one flag per point
that leaves it out (the inverse of matplotlib's `where`), and a NaN splits the fill;
each run left is a region of its own. Where the two curves cross, `interpolate =
true` runs a region on to the crossing instead of stopping at the last point.
`drawstyle` steps the curves, and `edgecolor` with `linewidth` outlines the region.
Lengths that disagree throw `std::invalid_argument`.

Automatic limits cover every point of both curves. A fill draws in call order, has a
legend key, and is picked and hovered anywhere inside it (`PickKind::Fill`, with the
segment under the cursor in `pick_index`). `fill_data(i)` / `set_fill_data(i, …)`
read and replace it, and the Data panel edits it. `Plane2D` has `fill()` too.

### stack

Stacked areas, as matplotlib's `stackplot`: each layer fills from the top of the
layers below it.

```cpp
Axes& stack(std::span<const double> x, std::span<const std::vector<double>> ys,
            StackOptions opts = {});
```

```cpp
ax->stack(t, layers, {.baseline = StackBaseline::Wiggle, .names = {"a", "b", "c", "d"}});
```

![a stack on a zero baseline, and a streamgraph](images/docs/stack.png)

`baseline` is `Zero`, `Sym` (centred on zero), `Wiggle` or `WeightedWiggle`
(streamgraphs). `colors` and `names` take one entry per layer (the legend lists
`names`), and `alpha`, `edgecolor`, `linewidth`, `linestyle` and `drawstyle` apply
to all; `name` names the stack itself, in the Data panel and the hover. Layers of
another length throw `std::invalid_argument`. A NaN carries up the stack.

A stack is **one object**, a kind of its own: `stack_count()`, `stack_data(i)`
(`StackData`: `x` and the layers `ys` as given, not stacked), `set_stack_data(i, …)`,
`set_stack_visible()`, and `PickKind::Stack` with the layer in `pick_index`. The
curves are worked out from the layers when drawn, so editing a layer restacks the
ones above it. It is not a fill: `fill_count()` does not count it. `Plane2D` has
`stack()` too.

### bar_stack

Stacked bars, one object for all the layers:

```cpp
Axes& bar_stack(std::span<const double> x, std::span<const std::vector<double>> heights,
                BarStackOptions opts = {});
```

```cpp
std::vector<std::vector<double>> sales = {north, south, west};   // one value per quarter each
ax->bar_stack(quarter, sales, {.names = {"north", "south", "west"}, .width = 0.6f})
   .legend();
```

Layer *k*'s bar *i* sits on the layers below it, `heights[k]` giving one value per
position of `x`. Positive heights stack up from the bar's `bottom` (empty: 0, one
value for every bar, or one per bar) and negative ones down from it, each on its own
side; a NaN height draws no bar. `orientation = Orientation::Horizontal` lies the
bars on y and stacks them along x. `colors` and `names` take one entry per layer, as
for `stack()`; `width`, `alpha`, `edgecolor` and `linewidth` apply to every layer,
`name` names the stack itself, and `hint_labels` take one entry per bar position.
A layer of another length throws `std::invalid_argument`. It takes no error bars.

It is a kind of its own: `bar_stack_count()`, `bar_stack_data(i)` (`BarStackData`:
`x`, the `heights` as given and `bottom`), `set_bar_stack_data(i, …)`,
`set_bar_stack_visible()`, and `PickKind::BarStack` with the layer in `pick_row` and
the bar in `pick_col` (the layer and bar counts in `pick_rows`, `pick_cols`); the hover names the layer. It is restacked when drawn, so
editing a layer moves the ones above it. `Plane2D` has `bar_stack()` too.

### quiver

An arrow per point, as matplotlib's `quiver` with `angles='xy'` and
`scale_units='xy'`:

```cpp
Axes& quiver(std::span<const double> x, std::span<const double> y,
             std::span<const double> u, std::span<const double> v,
             QuiverOptions opts = {});
Axes& quiver(x, y, u, v, std::span<const double> c, QuiverOptions opts = {});   // colored
```

```cpp
ax->quiver(x, y, u, v, speed, {.cmap = Colormap::Viridis, .colorbar = true,
                               .amp = 0.18, .pivot = QuiverPivot::Middle})
   .set_aspect(1.0);
```

![a vortex field, each arrow colored by its speed](images/docs/quiver.png)

An arrow runs from `(x, y)` along `(u, v)` times `amp`, **in data units**, so it
points the way the data does only at [equal aspect](#equal-aspect). `amp` (matplotlib's
`1/scale`) is chosen from the data when unset and then kept, so the frames of an
animation stay comparable. `pivot` is `Tail`, `Middle` or `Tip`; `width`,
`head_width` and `head_length` are in pixels. With `c`, each arrow is colored through
`cmap`, `vmin` and `vmax`, with an optional colorbar; an arrow with a NaN, a zero
vector or an end at or below 0 on a log axis is not drawn. Automatic limits cover
whole arrows. Hover shows the vector (`PickKind::Quiver`), and `quiver_data(i)` /
`set_quiver_data(i, …)` read and replace it. `Plane2D` has `quiver()` too.

**On a grid**, as matplotlib's `quiver(X, Y, U, V)` with 1D X and Y: `x` holds one
value per column, `y` one per row, and `u`, `v` (and `c`) one per grid point,
row-major, `u[i * x.size() + j]` at `(x[j], y[i])`. That form is used when `u` has
`x.size() * y.size()` values; `quiver_data()` reads back one point per arrow.

```cpp
ax->quiver(xs, ys, u, v);   // xs: 20 columns, ys: 15 rows, u and v: 300 values each
```

### axline and axspan

Reference lines and bands across the frame:

```cpp
Axes& axline(double value, AxLineOptions opts = {});
Axes& axline(Pos x, Pos y, double slope, AxLineOptions opts = {});
Axes& axline(Pos x1, Pos y1, Pos x2, Pos y2, AxLineOptions opts = {});
Axes& axspan(double lo, double hi, AxSpanOptions opts = {});
```

```cpp
ax->axspan(0.7, 1.3, {.color = Color::Green, .name = "±0.3"})        // axhspan
   .axline(1.0, {.linestyle = LineStyle::Dashed, .name = "mean"})     // axhline
   .axline(6.2, {.orientation = Orientation::Vertical, .name = "event"});  // axvline
```

![a mean line, a tolerance band, an event line and an excluded span](images/docs/refs.png)

Horizontal by default (at y = value, over y); `orientation = Vertical` puts them on
x. `from` and `to` (fractions of the frame, 0..1) limit them to part of it, and a
span can be outlined with `edgecolor` and `linewidth`. They stay put through pan and
zoom along their length, draw in call order, have legend keys, and are edited in the
Data panel. Automatic limits include their values (on a log axis only those > 0);
a non-finite value throws. Read back and moved with `axline_data(i)` /
`set_axline_data(i, …)` and the `axspan_` equivalents.

The **sloped** forms draw the infinite line through a point with a slope, or
through two points (matplotlib's `axline`). In data units it is the line of the
data: straight on linear axes, a curve on log and symlog axes. If any point is a
`Pos::fraction()` or `Pos::pixels()` position it is a straight line on screen, its
slope the screen's. `AxLineData` reads back the form (`mode`) and its `x`, `y`,
`x2`, `y2` and `slope`.

```cpp
ax->axline(0.0, 0.0, 1.0, {.linestyle = LineStyle::Dashed, .name = "y = x"})
   .axline(Pos::fraction(0), Pos::fraction(0), Pos::fraction(1), Pos::fraction(1));  // the diagonal
```

### shapes

```cpp
Axes& shape_poly(std::span<const double> x, std::span<const double> y, PolyOptions opts = {});
Axes& shape_circle(Pos cx, Pos cy, Pos r, CircleOptions opts = {});
Axes& shape_wedge(Pos cx, Pos cy, Pos r, double theta1, double theta2, WedgeOptions opts = {});
```

```cpp
std::vector<double> tx = {1, 3, 2}, ty = {1, 1, 2.5};
ax->shape_poly(tx, ty, {.color = Color::Orange, .alpha = 0.6f, .name = "region"})
   .shape_circle(4.0, 2.0, 0.5, {.edgecolor = Color::Black, .linewidth = 1.5f})
   .shape_wedge(Pos::fraction(0.9), Pos::fraction(0.85), Pos::pixels(24), 0, 270,
                {.inner = 12});   // a ring segment, 24 px across, in the corner
```

A filled polygon, circle, and wedge or ring. Centre and radius are each a `Pos`. A
radius in data units follows the axes: an ellipse where the two scales differ, bent
on a log axis. A radius in pixels, or as a fraction of the frame's shorter side,
stays round. A wedge's `inner` (in the space of `r`) makes it a ring; its angles are
in degrees, counter-clockwise from +x. A polygon's vertices are all in its options'
`space`, and it must not cross itself.

The options have `color` (from the cycle when unset), `alpha`, an outline
(`edgecolor`, `linewidth`, `linestyle`), `name`, `show_legend`, `visible` and
`zorder`. Each shape kind has its count, `shape_poly_data(i)` (`PolyData`, and
`CircleData`, `WedgeData`), `set_*_data(i, …)` and visible calls, a legend key, a
hover hint and a Data panel form. Automatic limits include only shapes in data
units. A radius <= 0, fewer than 3 vertices, or a data radius on a non-data centre
throw `std::invalid_argument`. `Plane2D` has the shapes too.

### pie

```cpp
Axes& pie(std::span<const double> values, PieOptions opts = {});
```

```cpp
std::vector<double> share = {45, 30, 15, 10};
ax->pie(share, {.labels = {"A", "B", "C", "D"}, .explode = {0.08, 0, 0, 0},
                .autopct = "%1.1f%%", .startangle = 90});
```

As matplotlib's `pie`: `labels`, `explode` (a fraction of the radius), `colors`,
`autopct` (matplotlib's format strings), `pctdistance` and `labeldistance`,
`startangle`, `counterclock`, `radius`, centre `cx` / `cy`, `normalize` (false:
values are fractions of the circle, leaving a gap), a ring through `inner`, and
edge, alpha and text style. Each labelled slice has a legend entry; hover shows
`label: value (pct%)` and a pick gives the slice in `pick_index`. `pie()` turns the
[axis off](#styling) and sets aspect 1. `pie_count()`, `pie_data(i)` (`PieData`),
`set_pie_data()` and `set_pie_visible()`; the Data panel has a tab for it. A
negative or non-finite value, labels or explode of another length, or an `autopct`
it cannot format throw `std::invalid_argument`.

---

## Error bars

An error bar decorates a series you already drew. Its **data** is an `ErrorBar`
passed just before the options; its **style** is the `errorbar` field of those
options. It is two shapes, either omittable:

- a **capped whisker**, for an observed range (`*_cap_lo`, `*_cap_hi`);
- a **box**, for a spread such as one standard deviation (`*_box_lo`, `*_box_hi`).

Every value is an **offset from the point**, not an absolute coordinate, and
magnitude-valued (a negative number is read as its size). Give one end only and
the bar is symmetric; give a zero and that side draws nothing, which is how you
make a one-sided bar. A NaN also leaves that side undrawn.

```cpp
// A whisker for the observed range and a box for one standard deviation:
ax->line(x, y, {.y_cap_lo = range_lo, .y_cap_hi = range_hi, .y_box_lo = sigma},
         {.color = sextant::Color::Blue, .name = "measured"});

// One-sided "at least this much": zeros below, arrow caps above.
ax->scatter(x, y, {.y_cap_lo = zeros, .y_cap_hi = up},
            {.errorbar = {.capstyle = sextant::CapStyle::Arrow}});

// Bars hang theirs off the tip, not the baseline:
ax->bar(centers, heights, {.y_cap_lo = err},
        {.errorbar = {.color = sextant::Color::Black, .capsize = 10.0f}});

// x and y at once; a box with both becomes a real 2D rectangle:
ax->scatter(x, y, {.x_box_lo = sx, .y_box_lo = sy});
```

![error bars on line, scatter and bar](images/docs/errorbars.png)

**Write the `ErrorBar` with field names.** A bare `{}` is ambiguous with the
overload that takes no error bars, and the fields are spans, so name vectors
rather than writing braced lists in place.

`line`, `scatter`, `scatter_z` and `bar` take error bars in both directions;
`hist` takes none. They can also be added, read back, replaced or removed after the
call: see [reading back](#reading-back). Every non-empty span must hold exactly one entry per point, or
the call throws. Without box data in a direction, the box is `boxwidth` pixels
across. Automatic limits widen to fit the bars, so nothing is clipped. Hovering a
point shows its offsets: `y=2.5 box ±0.3 cap +0.6/-0.5`.

By default the whisker crosses the box. Set `whisker_from_box = true` in
[`ErrorBarOptions`](reference.md#errorbaroptions) to start it at the box edges;
an end that doesn't reach past its edge gets neither stem nor cap. `box_line`
draws a line across the box at the data point. Its width in pixels (0 for none)
is independent of `linewidth`; `box_line_color` defaults to the error bar's colour.
These options apply in 2D and on planes. For boxes and whiskers calculated from
samples, see [`box_whisker()`](#box_whisker).

An unset error bar colour is the series' own (a bar's edge colour); for
`scatter_z` it is black.

---

## Contours

### Contour lines on a heatmap

A heatmap can trace iso-lines through itself.

```cpp
ax->heatmap(field, {-3.0, 3.0}, {-3.0, 3.0}, n, n, {
        .cmap = sextant::Colormap::Coolwarm, .vmin = -8.0f, .vmax = 8.0f,
        .colorbar = true,
        .contours = {-6, -4, -2, 0, 2, 4, 6},
        .contour_color = sextant::Color::from_hex(0x222222),
        .contour_labels = true});
```

![labelled contour lines](images/docs/contours.png)

Levels are **z values in your data's own units**: the numbers the colorbar shows,
not a 0..1 scale. An empty list draws nothing and computes nothing. Levels are
sorted and de-duplicated for you; a non-finite one throws.

`contour_labels` writes each level onto its own line, rotated to follow it, with
the line broken to make room. A line too short to break keeps the line and drops
the label.

Lines pass through **cell centres**, so a contour stops half a cell inside the
image, and a heatmap smaller than 2×2 traces nothing. The traced geometry is in
data space, so it follows the extent you gave the heatmap. `origin` is honoured.

### contour

```cpp
Axes& contour(std::span<const double> x, std::span<const double> y, std::span<const double> z,
              ContourOptions opts = {});
```

```cpp
ax->contour(xs, ys, z, {.nlevels = 10, .filled = true,             // contourf
                        .cmap = sextant::Colormap::RdBu, .colorbar = true})
   .contour(xs, ys, z, {.nlevels = 10, .line_color = Color::Black, .linewidth = 0.8f,
                        .labels = true});
```

As matplotlib's `contour` with 1D x and y, and with `filled = true` its
`contourf`, except that `z` has **x slowest**: `z[i * y.size() + j]` at `(x[i], y[j])`,
the transpose of matplotlib's `Z`. NaN is allowed (its squares are left out). x and y are finite and strictly monotone. `ContourOptions` sets
`levels` (or `nlevels` nice values over z's range, 7 by default), the colormap,
`norm`, `vmin` / `vmax`, `line_color` (one colour for every line), `linewidth`,
`labels` and `fontsize`, colorbar, name, `visible` and `zorder`.

A line is coloured at its level, a band at its midpoint. A filled contour leaves
values outside the first..last level unfilled and has a stepped colorbar, and contour
lines over filled contours of the same data follow the band edges. Labels break each line at
its level. On a plane the lines are drawn without labels.

It is a kind of its own: `contour_count()`, `contour_data(i)` (`ContourData`),
`set_contour_data(i, …)` with or without new levels, `set_contour_visible()` and
`PickKind::Contour`. Hover shows a band's value and levels, or a line's level. Wrong
lengths, unordered or non-finite x or y, a non-finite level, `nlevels` out of range
or a norm that doesn't fit throw `std::invalid_argument`. `Plane2D` has it too.

---

## Colormaps

Every colour-mapped kind takes a `Colormap`: `heatmap`, `scatter_z`, `quiver` with
a `c`, and in 3D `surface`, `surface_tri`, `scatter3d` and `line3d`.

![the 26 built-in colormaps](images/docs/colormaps.png)

| | For |
|---|---|
| `Viridis` | The default. Perceptually uniform, readable in greyscale |
| `Plasma` | Like Viridis with more contrast |
| `Inferno`, `Magma` | Dark-to-bright; data that should glow against black |
| `Cividis` | Designed for colour-vision deficiency |
| `Turbo` | A rainbow for readers used to jet; not perceptually uniform |
| `Gray`, `Greys`, `Hot`, `Jet` | Greyscale images, and the classic heat and rainbow maps |
| `Blues`, `Greens`, `Reds`, `Oranges`, `Purples`, `YlOrRd`, `YlGnBu` | Sequential, light to dark: counts, densities |
| `Coolwarm`, `RdBu`, `Spectral`, `BrBG`, `PiYG` | Diverging: data with a meaningful centre, such as signed values |
| `Twilight`, `TwilightShifted`, `Hsv`, `Phase` | Cyclic: angles and phases, whose ends meet |

The colours match matplotlib's maps of the same names. `vmin` and `vmax` choose
the data range the map spans; values outside it take the end colours, **except with
a cyclic map, where they wrap round it**, so an angle reads right past ±π.

`Colormap` is a class, not an enum: `Colormap::Viridis` and the other names work as
before, but a `switch` over it no longer compiles. Beyond the names:

```cpp
auto r = sextant::Colormap::Viridis.reversed();                  // matplotlib's Viridis_r
auto m = sextant::Colormap::from_name("magma_r");                // any case, "_r" for reversed
auto c = sextant::register_colormap("sunset", {Color::Blue, Color::White, Color::Red});
auto h = sextant::register_colormap("clock", colors, /*cyclic=*/true);
for (const auto& name : sextant::Colormap::names()) { /* every map, registered ones included */ }
```

`register_colormap()` builds a map from two or more colours, evenly spaced, for the
rest of the process; `name()` and `is_cyclic()` read a map back. The panel's
colormap list shows registered maps, grouped as sequential, diverging and cyclic,
with a "Reversed" toggle.

### Colour norms

A `ColorNorm norm` on `HeatmapOptions`, `HeatmapRecOptions`, `HeatmapTriOptions`,
`ContourOptions`, `Hist2dOptions`, `ScatterZOptions`, `QuiverOptions` and
`Quiver3DOptions` sets how values land on the colormap, as matplotlib's norms:

| | matplotlib | |
|---|---|---|
| `ColorNorm::linear()` | `Normalize` | The default: vmin..vmax evenly over the map |
| `ColorNorm::log()` | `LogNorm` | vmin and vmax above 0; a value at or below 0 has no colour |
| `ColorNorm::two_slope(c)` | `TwoSlopeNorm` | vmin..c on the map's lower half, c..vmax on its upper; c strictly between them |
| `ColorNorm::boundaries(b)` | `BoundaryNorm` | One colour per band `[b[i], b[i+1])` (the last closed), spread over the whole map; vmin / vmax unused |

```cpp
ax->heatmap(anomaly, {0, 360}, {-90, 90}, nx, ny,
            {.cmap = sextant::Colormap::RdBu, .vmin = -2.0f, .vmax = 6.0f,
             .norm = sextant::ColorNorm::two_slope(0.0f), .colorbar = true});
```

A value with no colour is drawn as NaN is: the cell is empty, a triangle heatmap
leaves out its triangles, a point or arrow is not drawn. A triangle heatmap applies
the norm per pixel. `boundaries()` takes 2 to 16384 finite, strictly increasing
values, and a value outside them has no colour; its colorbar is stepped, equal
blocks labelled at each boundary. A norm that doesn't fit its vmin / vmax throws
`std::invalid_argument` at the call; one that stops fitting after a panel edit draws
as linear until it fits again. The Data panel has a Norm choice with Centre and
Bounds fields.

---

## Titles, legends, colorbars and ticks

```cpp
ax->set_title("Run 41", 18.0f)
   .set_xtitle("time (s)")
   .set_ytitle("voltage (V)")
   .set_xlim(0.0, 10.0)
   .set_ylim(-1.0, 1.0)
   .grid()
   .legend();

fig->suptitle("Experiment 7");     // one title over the whole subplot grid
```

![titles, an outside legend and named ticks](images/docs/legend_ticks.png)

"Title" names an axis or the whole axes; "label" is the text under an individual
tick. `fontsize` is in pixels as drawn.

**Shared axis titles.** Give the grid one x title below it and one y title on the left:

```cpp
fig->supxtitle("Elapsed time (s)");
fig->supytitle("Power (W)");
fig->set_supxtitle_style({.fontsize = 18, .offset_y = 2});
```

Both default to 16.5 px and centre on the grid, not the canvas. The y title reads
bottom to top. Each gets a band measured from its text, including math and line breaks.
Pass `""` to release just that band. Outside figure legends sit beyond these bands,
but a top legend stays below the suptitle. Free axes keep their rectangles.
`set_supxtitle_style()` and `set_supytitle_style()` each replace all
[SharedTitleOptions](reference.md#sharedtitleoptions) for that title, including its size.

**Figure images.** Place a raster at a fixed pixel offset, even without axes:

```cpp
const double samples[] = {0, 1, 2, 3, 4, 5};
fig->figimage(samples, 2, 3, 1, {.xo = 20, .yo = 10,
    .layer = sextant::FigureImageLayer::Foreground, .alpha = 0.8f});
auto id = fig->last_object();
if (auto i = fig->image_index(id)) {
    auto pixels = fig->image_data(*i);
    pixels.data[0] = 5;
    fig->set_image_data(*i, pixels);
}
```

`figimage(data, rows, cols, channels, options)` copies row-major samples. Each sample
occupies one logical pixel regardless of figure size. `xo` and `yo` locate the image's
lower left from the canvas's lower left. Negative offsets crop at the edge. `origin`
only determines which row appears first from the top. See [FigureImageOptions](reference.md#figureimageoptions).

Pass doubles for scalar (1 channel) or interleaved RGB or RGBA (3 or 4 channels).
Colour channels are clipped to [0, 1]; `unsigned char` RGB(A) uses [0, 255].
`FigureImageData` holds `data` as doubles, `rows`, `cols` and `channels`.
`image_count()` includes hidden images. Use `image_options(i)` and `set_image_options(i, opts)`
to read or replace all options, `image_visible(i)` and `set_image_visible(i, bool)` for visibility.
Style and State copy appearance onto existing images in creation order, never pixels or offsets.

Images and notes share `last_object()`, `object_kind(id)`, `remove(id)`, `set_zorder(id, z)`,
`zorder(id)` and `clear()`. Neither reserves space. The figure paints its background,
background images, cells, foreground images, notes, shared titles and figure legend in that
order. Within each image or note layer, lower orders paint first, ties in creation order.

**Figure text.** Place a note on the whole canvas, even without axes:

```cpp
fig->text(0.5, 0.1, "Trial 1\n$x^2$", {.ha = sextant::HAlign::Center, .rotation = 15});
auto note = fig->last_object();
if (auto i = fig->text_index(note)) {
    sextant::FigureTextData data = fig->text_data(*i);
    data.y = 0.2;
    fig->set_text_data(*i, data);
}
```

`x` and `y` are finite fractions from the bottom left. Notes follow a resize and clip at the
figure edges. They take [TextOptions](reference.md#textoptions), not data coordinates or arrows.
They affect neither limits nor legends. They draw above cells, below the figure titles and legend,
in ascending `zorder` then creation order (`set_zorder(id, z)` and `zorder(id)`).

`text_count()` includes hidden notes. `set_text_data(i, text, x, y)` keeps the ID and appearance;
`text_options(i)` reads and `set_text_options(i, opts)` replaces all options. `set_text_visible(i, bool)` and `text_visible(i)`
change and read visibility. `remove(id)` shifts later indices; `clear()` removes all notes and resets
`last_object()` to zero. Style and State match existing notes in creation order and save only their
appearance, never their strings or anchor coordinates.

**Limits.** `set_xlim()` and `set_ylim()` pin the limits. `set_xlim_auto()`
and `set_ylim_auto()` let either axis follow the data again, error bars included,
without changing its scale or ticks. This also undoes a pan or zoom on that axis.
`Axes3D` has the same two calls and `set_zlim_auto()`; [polar axes](#polar-axes)
have `set_rlim_auto()`.

On 2D `Axes`, `set_xmargin()` and `set_ymargin()` set the padding at **each end**
of the automatic limits as a fraction of the span (default 0.05). On a log axis
that's a fraction of the span in decades. Fixed limits and heatmap extents aren't
padded. A negative or non-finite margin throws `std::invalid_argument`.

```cpp
auto fig = sextant::Figure::create();
double y[]{3, 1, 4, 2};
auto ax = fig->axes();
ax->line(y).set_xlim(1, 2);              // just the middle two points
ax->set_xmargin(0).set_xlim_auto();      // all four, x from 0 to 3
```

**Legend.** By default, a series appears in the legend when it has a non-empty `name` and
`show_legend` is left `true`. `legend()` places it: `LegendOptions::anchor` puts
it inside the frame (`InsideC` centres it, reserving no space) or outside it
(`OutsideRT` by default), where the plot shrinks to make room. By default the keys
wrap above and below the frame and form one column elsewhere. Set `ncols` to fill
columns from top to bottom instead.

```cpp
ax->legend({.anchor = sextant::LegendAnchor::OutsideTC, .ncols = 2, .title = "Signals $x_i$"});
```

`Figure::legend(LegendOptions)` replaces a separate figure legend. It collects across attached cells in
creation order, keeping duplicates and ignoring cell legend switches and selections. Explicit entries can
refer to any supported object in this figure. Outside anchors reserve grid space; inside anchors overlay
the figure. Neither moves free rectangles. `Figure::remove_legend()` removes only this legend. Style files
save appearance and columns; State also saves the title. Neither transfers object selections.

On an axes, `legend()` replaces the cell's legend; `remove_legend()` removes it. Select live keys by
`last_object()` ID from this cell, including its twins or planes:

```cpp
ax->legend({.entries = std::vector<sextant::LegendEntry>{{ax->last_object(), {}, "Signal"}}});
```

Entries keep order and duplicates and ignore `show_legend`. The optional `component` selects a
zero-based stack layer or pie slice; omit it for all. Missing or empty `label` follows the source
name; an override never changes the plot. Hidden, removed, undrawable or still unnamed keys are
skipped. Invalid components, unsupported objects and IDs outside the cell throw `std::invalid_argument`
without replacing the legend.

**Colorbars.** A colorbar appears because a plot object asked for one
(`colorbar = true` on a heatmap, `scatter_z` or colored `quiver`), and its `name` titles it along
the bar's outer side. Several can be asked for on one axes: each gets its own
bar, measured for its own numbers, stacked outward from the frame in plot order.
`set_colorbar_style()` styles all of an axes' bars, and chooses the side with
`ColorbarOptions::anchor` (`Left`, `Right`, `Top`, `Bottom`).

**Automatic ticks.** On 2D `Axes`, `set_xtick_count()` and `set_ytick_count()`
set a target, not an exact number (default 7; less than 1 throws). Linear steps
round to convenient values; on log and symlog axes the count controls how many
decades are skipped. On a symlog axis only visible decades count toward that
spacing. Explicit positions take precedence, but labels outside the visible
limits reserve no space.

To make room for long labels, set `xtick_rotation` or `ytick_rotation` in
[`AxesStyle`](reference.md#axesstyle). Give finite degrees counter-clockwise.
The labels stay centred on their ticks. Rotation applies only to 2D `Axes`.

```cpp
auto fig = sextant::Figure::create();
double days[]{1, 2, 3}, totals[]{20, 14, 18};
fig->axes()->set_axes_style({.xtick_rotation = 45.0f})
           .bar(days, totals)
           .set_xticks(days, {"Monday", "Tuesday", "Wednesday"})
           .set_ytick_count(5);
```

**Explicit ticks:**

```cpp
std::vector<double> days{0, 1, 2, 3, 4};
ax->set_xticks(days, {"Mon", "Tue", "Wed", "Thu", "Fri"});
ax->set_xticks(days);                // positions only, values as labels
```

The positions have to be a named array or vector, not a braced list written in
place: they arrive as `std::span<const double>`, and `std::span` gains a
constructor from `std::initializer_list` only in C++26. The labels are a
`std::vector<std::string>`, so those *can* be written inline. An empty span goes
back to automatic ticks; to hide an axis' ticks, see [Styling](#styling).

`cla()` resets the axes completely: plot objects, limits, margins, titles, styles,
legend and ticks. A shared axis stays shared and keeps its limits and scale, but
its margin and tick count reset for the whole group. To change a live plot, use
[`set_*_data()`](#live-updates-and-threads) instead, which keeps everything else.

> **Ordering gotcha.** `set_title(text, size)` stores its size in the axes style,
> so a later `set_axes_style()` resets it. Call `set_axes_style()` first.

---

## Scales, shared and twin axes

### Log and symlog axes

```cpp
ax->set_xscale(sextant::Scale::Log)
   .set_yscale(sextant::Scale::Symlog, {.linthresh = 1.0})
   .grid(true, {.minor = true});
```

![log-log with a minor grid, a log y axis, and a symlog y axis](images/docs/scales.png)

`Scale::Linear` (the default), `Log` and `Symlog`, with `ScaleOptions`: `base`
(10), and for symlog `linthresh` (the linear range around 0) and `linscale`, as
matplotlib's. `xscale()` / `yscale()` read them back. **Limits stay in data units**;
pan and zoom move whole decades.

On a log axis values <= 0 are clipped off the frame (a bar stands on its bottom
edge) and ignored by the automatic limits, and `set_xlim()` / `set_ylim()` with an
end <= 0 throw. Switching to `Log` drops set limits that reach 0 back to automatic.
Ticks fall on the decades, labelled `10^3`; symlog adds 0 and the negative decades.
A [heatmap](#heatmap-and-imshow) follows the scale: cells evenly spaced in data
units have unequal widths on a log axis.

### Tick formats and minor ticks

`set_xtick_format("%.1f")` / `set_ytick_format()` take printf's format for one
number (`%f`, `%e` or `%g`, with flags, width and precision, plus any text,
[math](#math-in-text) included): `"%.0f%%"`, `"$%.1f$ ms"`. It labels the generated
ticks and any `set_xticks()` positions given without a label. Empty restores the
default; anything else (no conversion, or two) throws.

Minor ticks are unlabelled marks between the major ones, on by default for log and
symlog axes; `AxesStyle::minor_xticks` / `minor_yticks` turn them on or off, and
`minor_tick_length` sizes them. `GridOptions::minor` adds grid lines at them, in
`minor_color`.

`AxesStyle` also has per-axis variants of the tick and label fields (`xtick_color`,
`ytick_length`, `zlabel_fontsize`, …), unset by default so the shared field applies,
and `show_xtick_labels` / `show_ytick_labels` to hide an axis' labels while keeping
its marks.

### Shared axes

```cpp
top->line(x, a);
bottom->line(x, b).sharex(*top);        // also sharey()
top->set_xlim(2.0, 8.0);                // moves both
```

Axes that share an axis hold **one set of limits and one scale**: `set_xlim()`,
`set_xscale()`, pan, zoom and the panel's fields on any of them move them all, and
automatic limits cover all their data. The margin and automatic tick count are
shared too. Tick positions you give explicitly, formats, label rotation and titles
stay per axes. Inner subplots hide their tick labels by themselves, as
`plt.subplots(sharex=True)`, and give the room back; frames along a shared axis stay
aligned, even with a legend or colorbar beside one. There is no unsharing. Sharing
an axes of another figure throws.

### Twin axes

```cpp
auto host = fig->axes();
host->line(t, temperature).set_ytitle("temperature [°C]");
auto twin = host->twinx();                 // shares x, its own y on the right
twin->line(t, rain).set_ytitle("rain [mm/h]");
host->set_axes_style({.spines = {.left = {.color = Color::Red}}});
twin->set_axes_style({.spines = {.right = {.color = Color::Blue}}});
```

![twinx() with a second y axis, and two sharex() subplots](images/docs/twin_share.png)

`twinx()` returns a second axes over the same frame that shares the x axis and has
its own y axis on the right; `twiny()` the same with the axes swapped. Plot into it
as into any axes; the objects of both draw in the order they were plotted, the twin
continues the host's colour cycle, and pan, zoom and reset move both.

The cell's title, legend (which lists both axes' series), colorbars and shared axis
stay the host's: on a `twinx()`, `set_title()`, `legend()`, `set_xtitle()`,
`set_xticks()` and `set_xtick_format()` act on the host. A twin owns one frame
edge, the right for a `twinx()` and the top for a `twiny()`: its `AxesStyle::spines`
entry for that edge sets it (a colour left unset falls back to the host's), so each
axis can take its series' colour; its other spines are ignored. Events
report the twin's coordinate as `Event::y2data` (`x2data` for a `twiny()`), and a
pick names whose object it found in `Event::pick_twin`. In the window, a menu-bar
selector next to the subplot selector picks which layer the panels edit.

### Secondary axes

For a second unit system on the same data, attach a conversion rather than a
second plotting layer. A `SecondaryAxis` chooses ticks in its own units, then maps
them back onto the host's frame. It follows shared limits, inversion, aspect, zoom
and pan. It has no independent limits, navigation, grid, plots, picks or selection.

```cpp
auto top = host->secondary_xaxis(AxisTransform::affine(1.8, 32)); // °C to °F
top->set_title("Temperature (°F)").set_tick_count(6).set_tick_format("%.0f");
auto freezing = top->transform().inverse(32);                    // 0 °C
SecondaryAxisStyle look;
look.spine.color = look.tick_color = look.label_color = Color::Blue;
top->set_style(look).set_tick_rotation(30);
auto right = host->secondary_yaxis(AxisTransform::table({0, 2, 6}, {10, 6, -6}));
auto reading = right->transform().forward(4);                    // 0
right->remove();
```

`forward()` takes primary units and `inverse()` takes secondary units. Both return
`std::optional<double>`: non-finite inputs, overflow, division by zero, reciprocal underflow to zero and values
outside a table's closed domain give `std::nullopt`.

- `affine(a, b)` computes `a*x + b`; `reciprocal(k)` computes `k/x`.
- `table(x, y)` owns the samples and interpolates linearly in both directions.
  Supply equal lengths of at least two, strictly increasing `x` and strictly
  increasing or strictly decreasing `y`.
- All parameters and samples must be finite, and `a` and `k` must be nonzero.
  Invalid construction throws `std::invalid_argument`.

Cartesian hosts, including free cells and insets, have one top (`secondary_xaxis`)
slot and one right (`secondary_yaxis`) slot. A `twiny()` needs the top and a
`twinx()` needs the right. A same-edge conflict in either order, or asking a twin
for a secondary axis, throws `std::invalid_argument`.

- `set_scale(Scale, ScaleOptions = {})` selects the tick spacing, not the conversion
  or the host scale. Linear by default; Log and Symlog use the same options and
  validation as `Axes::set_xscale`. Automatic log ticks require positive converted
  endpoints. For bases so close to one that exponents exceed 40,000 in magnitude,
  the ticker samples a subset of powers and labels their values. A table ticks only
  its intersection with the view. A reciprocal view
  touching or crossing zero has **no ticks**, even explicit ones, until it moves clear.
- `set_ticks(positions, labels = {})` takes secondary values. Supplied labels win;
  remaining positions use `set_tick_format(fmt)` (one floating-point conversion,
  as for `set_xtick_format`; `""` restores defaults). `set_ticks({})` restores
  automatic ticks. `set_tick_count(n)` sets their positive target (default 7).
- `set_title(text)` and `set_visible(on)` have `title()` and `visible()` getters.
  Hiding the decoration restores the host edge. Visible marks, labels and titles
  take measured space like other decorations; they never contribute to data limits.
- `set_style(SecondaryAxisStyle)` replaces the look; `style()` reads it. `spine`
  has `on` and optional `color`; the host must also enable the edge. Unset color
  and `spine_linewidth` follow the host. `show_ticks`, `show_tick_labels` and
  `minor_ticks` control marks and labels. Set `tick_color`, `tick_length`,
  `tick_linewidth`, `minor_tick_length`, `label_color`, `label_fontsize`,
  `title_color`, `title_fontsize` and `font_path` for this edge only. `tick_rotation`
  or `set_tick_rotation(degrees)` turns labels counter-clockwise. Dimensions,
  rotation and colour channels must be finite. Widths and lengths must be
  nonnegative, and font sizes must be positive.

The host's Cosmetic panel has a section for each attached edge. You can edit
visibility, title, appearance, tick count, format and explicit ticks there.
These edits support undo and redo. Removing an edge and adding another in its
place does not transfer pending edits or undo history to the new handle.

Style files use `secondary_x` and `secondary_y` under the host axes. **Style**
saves `visible` and `style` (including label rotation). **State** also saves
`title`, `tick_count`, `tick_format` and `ticks` in secondary units. Neither
stores or changes the conversion or secondary scale. Import matches existing
edges only and reports missing ones rather than creating them.

Repeating the call updates only the conversion on the same shared handle. `remove()` returns `true` once.
Removing the host, destroying it or calling its `cla()` also detaches the handle:
`attached()` becomes false, `transform()` stays readable, and `remove()` returns
false even if the edge has since been reused.

### Equal aspect

`set_aspect(ratio, adjustable)` draws one y unit `ratio` x units long, as
matplotlib's: `1.0` keeps a circle round, `0` (the default) fills the frame. Units
are the scales', so on log-log a decade is as long on both axes.

```cpp
ax->line(cx, cy, {.loop = true}).set_aspect(1.0);
```

`Adjustable::Box` (the default) shrinks the frame, centred, with its ticks, titles,
legend and colorbars; `Adjustable::Datalim` keeps the frame and widens one axis'
limits. Pan and zoom keep the ratio. `aspect()` and `adjustable()` read them back;
`cla()` resets them. A negative or non-finite ratio throws, as does `set_aspect()`
on a twin (its host's aspect sets the cell).

![a circle in a frame that fills, and at set_aspect(1.0)](images/docs/aspect.png)

---

## Styling

Colours are plain `{r, g, b, a}` floats in 0..1, with named constants and two
parsers:

```cpp
sextant::Color::Blue;                        // also Red Green Orange Purple
                                             // Cyan Black White Gray
sextant::Color::from_hex(0x1f77b4);          // 0xRRGGBB
sextant::Color::from_hex(0x1f77b480);        // 0xRRGGBBAA
sextant::Color::from_name("orange");         // or "#1f77b4" / "#1f77b480"
sextant::Color{0.2f, 0.4f, 0.9f, 0.5f};      // half-transparent blue
```

`from_name()` takes a `#` followed by exactly 6 or 8 hex digits, or one of the
names below; anything else throws. `from_hex()` reads a value above `0xFFFFFF` as
`0xRRGGBBAA`, so an RGBA value whose red is 0 reads as RGB there; `from_name()`
has no such ambiguity.

The named colours are matplotlib's tab10 palette, so `Color::Blue` is
`rgb(31,119,180)` rather than pure blue. `Black`, `White` and `Gray` are the
plain ones.

Four structs cover the rest, each applied through its own setter:

```cpp
ax->set_axes_style({.spine_color = sextant::Color::Gray,
                    .spines = {.top = {.on = false}, .right = {.on = false}},
                    .label_fontsize = 13.0f,
                    .font_path = "C:/Windows/Fonts/times.ttf"});

ax->grid(true, {.color = {0.85f, 0.85f, 0.85f, 1.0f},
                .linestyle = sextant::LineStyle::Dashed});

ax->legend({.fontsize = 12.0f, .frameon = true});

ax->set_colorbar_style({.anchor = sextant::ColorbarAnchor::Bottom});
fig->set_suptitle_style({.fontsize = 26.0f, .align = sextant::HAlign::Left});
```

![a styled axes](images/docs/styling.png)

`font_path` is an absolute path to a `.ttf`/`.ttc`/`.otf`. Leave it empty for the
default, which sextant discovers from your system font directories. The legend,
colorbar and suptitle each have their own `font_path` and do **not** inherit the
axes one.

**Where the axes sit.** By default the x axis runs along the bottom of the frame
and the y axis up its left side. `AxesStyle` moves them: `xaxis_y` and `yaxis_x`
take `Low`, `Mid` or `High`, and `origin_x`/`origin_y` put them through a data
value, so `{.origin_x = 0.0, .origin_y = 0.0}` draws axes crossing at the origin,
matplotlib-style. On automatic limits, an origin outside the data widens the view
to include it. `spines` sets each frame edge (`bottom`, `left`, `top`, `right`) on
its own: a `Spine { on, color }` turns it on or off and colours it, and an edge
without a colour uses `spine_color`.

**Backgrounds.** `FigureOptions::background` (or `Figure::set_background()`) fills
behind the whole figure: margins, gaps and the suptitle, light gray by default.
`AxesStyle::background` fills a 2D plot area, white by default (a 3D box colours
its panes with `Box3DStyle::pane_color`). Alpha 0 leaves a PNG or SVG transparent
there; the window shows its panel colour instead.

**Hiding ticks.** `AxesStyle::show_xticks` and `show_yticks` (and `show_zticks` in
3D) set to `false` drop that axis' tick marks and labels and give their room back
to the plot; grid lines stay. `set_xticks({})` is different: it means automatic
ticks.

```cpp
auto fig = sextant::Figure::create({.background = sextant::Color::from_hex(0xdde6ef)});
fig->axes()->set_axes_style({.background = sextant::Color::from_hex(0x1e1f29),
                             .show_xticks = false});
```

![figure and plot-area backgrounds; hidden x ticks with the grid kept](images/docs/backgrounds.png)

**Axis off.** `set_axis_visible(false)`, as matplotlib's `axis('off')`, hides the
spines, ticks, tick labels, axis titles, grid and background, and the frame grows
into the freed room. Data, title, legend, colorbars and texts stay;
`set_axis_visible(true)` brings back exactly what was set, and `axis_visible()`
reads it. The window has an "Axis" checkbox for it, and `pie()` turns it off.
`set_xaxis_visible(false)` and `set_yaxis_visible(false)` hide one axis: its
spine, ticks, labels, title and grid lines, and the frame grows into that side
(and, at the ends, into the room its outermost tick labels overhung); the other
spines and the background stay. On a twin they hide its own axis.

---

## Layout

### Subplots and spans

```cpp
auto fig = sextant::Figure::create({.width = 1000, .height = 620,
                                    .subplot_col_gap = 10.0f,
                                    .subplot_row_gap = 10.0f});

fig->add_subplot(2, 3, {1, 3})->line(x, y);   // the whole top row
sextant::hist(*fig->add_subplot(4), n, 30);   // the grid shape is known by now
fig->add_subplot(5)->bar(bx, bh);
fig->add_subplot(6)->heatmap(f, {-2, 2}, {-2, 2}, 40, 40);
```

![a subplot grid with a spanning cell](images/docs/subplots.png)

Cells are numbered `1..rows*cols`, row-major, like matplotlib. A `SubplotSpan`
`{first, last}` covers the rectangle from its top-left cell to its bottom-right
one (write it braced; a plain pair of ints would read as a grid shape).

A figure has **one grid shape**, fixed by the first call that gives one (`axes()`
counts as 1×1). After that, `add_subplot(index)` and `add_subplot({first, last})`
use it, and a different shape throws. Asking again for the same cell or span
returns what is there; any other request touching an occupied cell throws. A
span is addressed afterwards by its first cell.

Use `fig->set_subplot_gaps(col_gap, row_gap)` to change both gaps after creation.
Both are finite, nonnegative logical pixel counts; zero removes the extra space.
The gaps separate *whole subplots*, labels and titles included. The space each
decoration needs is measured from its own text, so changing a font size moves the
text and the room made for it together; there is nothing to tune.

**Column and row weights** share out the grid unevenly:

```cpp
fig->set_col_ratios({2.0f, 1.0f, 1.0f});   // first column twice as wide
fig->set_row_ratios({1.0f, 2.0f});
```

A weight sizes the whole cell, decorations included, and a span gets the sum of
its weights. Enable **Edit → Resize grid** (off by default) to drag a boundary
between columns or rows, or double-click it to give the two equal weight.

`FigureMargins` is the border between the figure edge and the grid:

```cpp
fig->set_margins({.left = 20.0f, .right = 20.0f,
                  .top = 20.0f, .bottom = 20.0f});
```

### Free cells and insets

Use `add_axes()` for a rectangle fixed to the figure and `inset_axes()` for one that follows
another plot's fitted data frame. Both take `AxesRect{left, bottom, width, height}` in fractions
from the bottom left. The rectangle includes titles, ticks and other decorations. Width and height
must be positive. Here the inset follows the main frame as it resizes, while the note stays put:

```cpp
#include <sextant/sextant.h>
#include <vector>

int main() {
    using namespace sextant;
    auto fig = Figure::create();
    auto ax = fig->add_axes({.03, .10, .94, .88});
    std::vector<double> t{0, 1, 2, 3, 4}, temp{20, 21, 22, 26, 32};
    ax->line(t, temp, {.name = "Probe A"}).set_xtitle("Time (s)").set_ytitle("Celsius");
    auto probe = ax->last_object();
    ax->secondary_yaxis(AxisTransform::affine(1.8, 32))->set_title("Fahrenheit");
    auto detail = ax->inset_axes({.06, .56, .38, .40});
    detail->line(t, temp).set_xlim(0, 2).set_ylim(19, 23);
    ax->indicate_inset_zoom(*detail);
    ax->legend({.anchor = LegendAnchor::InsideBR});
    fig->legend({.anchor = LegendAnchor::InsideBR,
                 .entries = std::vector<LegendEntry>{{probe, {}, "Room temperature"}}});
    fig->text(.04, .05, "Warm-up run");
    fig->savefig("warmup.png");
}
```

Each call creates a distinct cell without occupying a grid slot. Use `add_axes3d()` or
`add_axes_polar()` for other projections; any projection can host `inset_axes()`, `inset_axes3d()`
or `inset_axes_polar()`, including another inset. `position()` and `set_position(rect)` use the
same fractions as creation and reject grid cells. A twin addresses its host's rectangle.

`set_cell_zorder(int)` moves the whole cell, including twins, not individual plots. Lower values
paint first. At equal order (default zero), grid cells precede free cells, in creation order within
each group. Insets stay above their parent. The top frame receives input even when transparent.

`fig->remove_axes(ax)` frees the cell and detaches its twins and nested insets. Removing just a twin
keeps the host. Retained handles keep their data but cannot reattach. The grid shape and weights stay
fixed even after the last removal. Use `fig->clear()` to discard the grid and figure decorations too,
without closing the window or disconnecting callbacks.

### Inset indicators

```cpp
auto detail = ax->inset_axes({.55, .55, .45, .45}); // fractions of the parent frame
detail->set_xlim(2, 4).set_ylim(1, 3);
ax->indicate_inset_zoom(*detail, {.color = Color::Gray, .linewidth = 2});
auto id = ax->last_object();
```

Use `ax->indicate_inset({2, 1, 2, 2}, *detail)` instead for a fixed rectangle
(left, bottom, positive width and height **in parent data units**). Both calls require a
Cartesian parent and its direct Cartesian inset. The zoom form uses the inset's displayed
limits, including aspect adjustment. Each draw maps the rectangle through the parent and
chooses two corner connectors to the inset frame. The annotation is skipped when a corner
is outside the parent scale's domain.

`InsetIndicatorOptions` defaults to gray, `linewidth = 1` pixel, solid `linestyle`,
`alpha = 0.5` and `visible = true`. The three strokes are one parent annotation above
the data, with no legend key, picking or autoscale effect. Use `inset_indicator_count()`,
`inset_indicator_visible(i)`, `set_inset_indicator_visible(i, false)` or `remove(id)` on
the parent. Removing the inset drops its indicators; clearing the parent with `cla()`
removes its indicators but keeps the inset.

### A 3D cell in the same grid

`add_subplot3d()` puts an `Axes3D` in a cell, under the same grid rules, so 2D
and 3D subplots sit side by side:

```cpp
fig->add_subplot(1, 2, 1)
    ->heatmap(cells, {-3.0, 3.0}, {-3.0, 3.0}, 60, 60)
    .set_title("add_subplot: heatmap");

fig->add_subplot3d(1, 2, 2)
    ->surface(sextant::PlaneOrientation::XY, u, u, heights,
              {.colormap = true, .colorbar = true})
    .set_title("add_subplot3d: surface")
    .set_view(-55.0, 30.0);   // azimuth, elevation in degrees
```

![a 2D and a 3D cell in one grid](images/docs/subplot3d.png)

The two are siblings, not a hierarchy: an `Axes3D` is not an `Axes` and has its
own plot methods. Asking for a cell that already holds the other kind throws.
Everything about 3D is in **[3d.md](3d.md)**.

### Sizing a figure

Every size in sextant (`width`/`height`, font sizes, line widths, marker sizes,
margins) is a **logical pixel**, 1/96 inch. The window draws them at the
display's scale, so a figure looks the same on every monitor and sharper on a
high-DPI one. A PNG is written at `FigureOptions::dpi / 96` output pixels per
logical pixel: 96 (the default) gives an 800×600 file for an 800×600 figure,
192 twice that, with the same layout.

`FigureOptions::width`/`height` and `resize()` describe the **plot area**, which
is what `savefig()` writes. An open window grows by whatever its menu bar and
side panels occupy, so the plot lands on the size you asked for.

You can also work backwards from the data area you want:

```cpp
sextant::FigureSize s = fig->size_for_frame(400, 300);   // figure size for a
                                                         // 400x300 plot frame
fig->resize_to_frame(400, 300);                          // …and apply it
fig->resize_to_frame(400, 300, /*slot_index=*/2);        // of subplot 2
```

`slot_index` matters because a legend or colorbar is carved out of the cell that
owns it, so two subplots of one grid can have different frame sizes. The result
is exact apart from rounding to whole pixels.

---

## Polar axes

```cpp
std::shared_ptr<PolarAxes> add_subplot_polar(int rows, int cols, int index);
std::shared_ptr<PolarAxes> add_subplot_polar(int rows, int cols, SubplotSpan span);
std::shared_ptr<PolarAxes> add_subplot_polar(int index);           // in the figure's grid
std::shared_ptr<PolarAxes> add_subplot_polar(SubplotSpan span);
```

```cpp
auto pax = fig->add_subplot_polar(1, 2, 2);
std::vector<double> th(400), r(400);
for (int i = 0; i < 400; ++i) { th[i] = i * 0.05; r[i] = 0.2 * th[i]; }
pax->plot(th, r, {.name = "spiral"})
    .set_theta_zero_location(sextant::ThetaZero::N)
    .set_theta_direction(-1)
    .legend();
```

A polar subplot, as matplotlib's `projection="polar"`. θ is in **radians** in data
(plotting calls, read-back, events) and in **degrees** in every setter that places
the frame or its grid, as matplotlib's. r runs outward from rmin at the centre to
rmax at the frame.

The plot kinds take the options of their `Axes` counterparts:

| | |
|---|---|
| `plot(theta, r)`, `plot(r)` | Lines, curved along θ: steps, `loop`, dashes, legend and colour cycle as on `Axes` |
| `scatter(theta, r)`, `scatter_z(theta, r, z)` | Markers; `scatter_z` with a colorbar beside the frame (`set_colorbar_style()`) |
| `bar(theta, height)` | Ring sectors, `width`, `colors` and `bottom` as in 2D, `widths` in radians; horizontal bars throw |
| [`sextant::hist(ax, theta, …)`](#hist) | Angles in radians, wrapped into one turn from the first edge (default 0 to 2π). To straddle zero, give increasing edges from 3π/2 to 5π/2, for example. Vertical bars only |
| `fill(theta, r1, r2)`, `fill(theta, r)` | The area between two curves, or inside one (a radar chart's); `Orientation::Vertical` fills between two θ curves |
| `shape_poly(theta, r)` | A filled polygon in data coordinates |
| `text(s, theta, r)`, `annotate(theta, r, s, ttheta, tr)` | Texts at (θ, r), or with both coordinates as frame fractions or pixels; mixed spaces throw |

Edges are straight in (θ, r), so they are arcs where θ changes; everything is cut to
the r limits and the sector, markers at the rim.

**The frame.** `set_rlim()`, `set_rmin()` and `set_rmax()` set the radial limits.
`set_rlim_auto()` follows the data again without changing the turn, direction or
sector. By default r runs from 0 to the largest r, rounded out to a tick; a
negative r lowers rmin. Set the rings and their labels with `set_rticks()`,
`set_rtick_format()` and `set_rlabel_position()`. For θ there are
`set_thetagrids()` (every 45° by default),
`set_theta_zero_location()` / `set_theta_offset()`, `set_theta_direction()` (1
counter-clockwise, -1 clockwise), and a sector with `set_thetamin()` /
`set_thetamax()` / `set_thetalim()` (at most 360° apart). `rlim()`,
`rlabel_position()`, `theta_offset()`, `theta_direction()` and `thetalim()` read
them back; `grid()` turns the rings and spokes on and off; `set_title()`,
`legend()`, `set_color_cycle()`, `set_axes_style()` and `cla()` work as on `Axes`.

Objects read back, change, hide, remove and order as on `Axes`: `line_data(i)` gives
θ in `x` and r in `y`, and so on for each kind. Picks use the 2D kinds
(`PickKind::Line`, `Scatter`, `Bar`, `Fill`, …), hover shows θ and r, and an event's
`xdata` / `ydata` are θ and r. In the window, drag turns the frame, Shift-drag moves
r and the wheel zooms r; Back, Forward and Home follow. The Cosmetic panel edits
θ = 0, the direction, the sector, the r limits and the labels, and the Data panel the
θ and r columns. PNG and SVG output match the window.

Invalid values (a non-finite or empty r range, a direction other than ±1, a bad
sector) throw `std::invalid_argument`, as do `add_subplot()` on a polar cell and
`add_subplot_polar()` on a cell of another kind.

---

## Saving and exporting

```cpp
fig->savefig("plot.png");
fig->savefig("plot.svg");
```

The format comes from the extension; anything else throws. **No window is
required for either**: both work headless, and a 2D SVG needs no OpenGL context at
all, so it runs on a server with no display. On **Linux with no display at
all** (a container, CI, an SSH session) PNG export renders through EGL, with Mesa
(software rendering included) or the GPU driver; it needs `libegl1` and Mesa at
run time and otherwise falls back to a hidden window, which needs a display.

- **PNG** is supersampled and box-filtered, and matches the figure size exactly.
  `FigureOptions::supersample` sets the factor (default 2, max 4, 1 to disable);
  cost is quadratic.
- **SVG** is vector and resolution-independent, except that a 3D scene's geometry
  is written as one image per zorder group by default (see below). Text names a
  font family for the viewer to resolve, matching what the window draws.

Each format has its own entry point for the options only it has:

```cpp
fig->savefig_png("plot@2x.png", {.dpi = 192});          // twice the pixels
fig->savefig_png("small.png", {}, 640, 400);            // another size
sextant::SvgSaveReport r = fig->savefig_svg("scene.svg");
```

**3D in SVG.** Each zorder group of a 3D scene is written as one transparent image,
at twice the figure's dpi, while the box, ticks, labels, legend, colorbars and text
stay vector: no seams between thousands of triangles in an SVG editor. The
`SvgExportOptions` builders choose per figure, per axes or per zorder group (the
most specific rule wins): `vectorize()` writes polygons instead, and `raster_res()`
sets an image's dpi. If no OpenGL context can be made, the whole file is written as
vector and `SvgSaveReport::raster_fallback` is `true`. A visible
[`volume`](3d.md#volume) has no vector form: vectorizing its group, or having no OpenGL
context, throws and leaves the file alone. A plane's heatmap in a vector
group is one image too, warped to its on-screen shape (`plane_image = Warped`, the
default) or unwarped under one transform (`Affine`, easier to edit).

```cpp
auto ax3 = fig->add_subplot3d(1, 1, 1);
// ... plot, with .zorder = 1 on what should stay editable
fig->savefig_svg("scene.svg", sextant::SvgExportOptions{}.vectorize(ax3, 1)  // group 1 as polygons
                                  .raster_res(300.0f));                       // the rest at 300 dpi
```

A vector 3D scene whose translucent objects interpenetrate is ordered per polygon,
and a PNG per pixel, and both have a work bound. Hitting one is not an error: the
file is written, with part of it in plain depth order, and `SvgSaveReport` (plus a
warning through the [message handler](#errors), and a comment in the file) says so
and names the number to raise. See [3d.md](3d.md#translucency-and-depth-order), and
[reference.md](reference.md#svgexportoptions) for every option.

**Export to memory.** For a web server, a GUI or a test, the same output without a
file:

```cpp
std::vector<std::uint8_t> png = fig->render_png();      // the bytes savefig_png() writes
sextant::SvgRender svg = fig->render_svg();             // svg.svg, svg.report
sextant::RgbaImage img = fig->render_rgba({.dpi = 192}); // width, height, pixels
```

They take the same options and sizes as `savefig_png()`/`savefig_svg()`, and
return exactly the bytes those write. `RgbaImage::pixels` is 8-bit RGBA, top row
first, no padding: the PNG's pixels before encoding.

A failed write (a missing directory, a full disk) throws `std::system_error`. On
Windows a file name containing `:` other than a drive letter is refused with
`EINVAL`, since NTFS would otherwise hide the image in a data stream.

Saving does not need `refresh()` for your own calls. Edits made in the window
reach a caller's `savefig()` once `refresh()` has folded them in; the window's
own **File → Save** always saves what is on screen. It takes `.png` and `.svg`
names only, and a failed save shows its reason in the window instead of ending
the program.

---

## Style files

A figure's looks can be written out as a readable YAML file and applied to another
figure, shown or not:

```cpp
std::string style_yaml(StyleDetail detail = StyleDetail::Style) const;
std::vector<std::string> apply_style_yaml(std::string_view yaml);
void save_style(std::string_view path, StyleDetail detail = StyleDetail::Style) const;
std::vector<std::string> load_style(std::string_view path);
```

```cpp
fig->save_style("house.yaml");                                         // the looks only
fig->save_style("run41.yaml", sextant::Figure::StyleDetail::State);    // and titles, limits, size

auto other = sextant::Figure::create();
other->axes()->line(x, y);
for (const std::string& m : other->load_style("house.yaml"))
    std::printf("skipped: %s\n", m.c_str());
```

`StyleDetail::Style` is how the figure looks: margins, gaps and background, each
axes' style, grid, legend, colorbars, scales, tick formats and aspect, the 3D camera
and box, polar rings, and every plot object's options. `State` adds what is
content-like: titles (including all three figure titles), limits, tick positions and labels, figure
size, cell zorder and free-cell rectangles (including insets). Plot data is
never written, nor annotation text or `dpi`. The file
starts with `sextant_style: 1`, its format version. `style_yaml()` reads a shown
figure with the window's pending edits folded in, as `refresh()` does.

`apply_style_yaml()` and `load_style()` never add or remove cells. Grid entries
still use `cell` (the first position of a span). Free cells use `free_path`:
`figure/2:polar/1`, for example, means the first inset of the second surviving
free cell, a polar parent. `grid/3:axes/1` starts at Cartesian grid cell 3.
Siblings count from one in creation order across all projections, regardless of
zorder or runtime ID. The target kind must also match. State adds `cell_zorder`
and, for free cells, `rect: [left, bottom, width, height]` in the cell's usual
figure or parent-frame fractions. Older files leave these fields alone.

Plot objects match by kind and index. What the file names and this figure lacks (another grid
shape, a missing axes, fewer plots) and any bad value are skipped and described in
the returned messages (empty: everything applied); what the file does not mention is
left alone. On a shown figure the result is published, as `refresh()` does. Text
that is not YAML, not a sextant style file, or a newer format version than this
library reads throws `std::invalid_argument`; a file that cannot be read or written
throws `std::system_error`. The window does the same from **File → Export Style…**
and **Import Style…**.

---

## The interactive window

`fig->show()` opens a window with a **Cosmetic** panel and a **Data** panel
docked beside the plot. It always runs on its own thread.

**Menus**

| | |
|---|---|
| **File → Save** | Write PNG or SVG at a chosen size, or at a chosen *plot-frame* size |
| **File → Resize to plot frame** | Resize the live window so a plot area hits a target |
| **File → Refit layout** | Re-measure tick labels after panning has widened them |
| **File → Export Style… / Import Style…** | Write or apply a [style file](#style-files), for the whole figure or one axes, Style or State |
| **View → Cosmetic Panel / Data Panel** | Show or hide either panel |
| **Edit → Navigate** | Pan, zoom, box-zoom and orbit with the mouse |
| **Edit → Resize grid** | Enable grid boundary dragging and double-click equalization (off by default) |
| **Edit → Back / Forward / Home** | Step through the views: pans, zooms, boxes and 3D camera moves |
| **Edit → Hints** | Hover for values (on by default) |
| **Subplot selector** | Which subplot the panels edit (with more than one) |

**Selecting a subplot.** Click a subplot to select it (it is outlined), or pick it
in the menu bar. The panels edit the selected subplot, and navigation acts on it.

**Navigating** is on by default. Set `navigate` in [`FigureOptions`](reference.md#figureoptions)
with `Figure::create({.navigate = false})` to
start with it off, or toggle it with Edit → Navigate.
In 2D, left-drag pans, the wheel zooms at the
cursor, and Shift+drag draws a box to zoom to (a thin box zooms one axis, Esc
cancels; with an aspect ratio the box keeps the frame's shape). On a log axis pan and
zoom move whole decades. In 3D, left-drag orbits, the wheel zooms and W/A/S/D/Q/E
fly; see [3d.md](3d.md#camera).

**Back, Forward and Home** step through the views. Home is
the limits and camera *your program set* (automatic where it set none), and a
**double-click goes Home** for its subplot, so it returns to your `set_xlim()` or
`set_view()` rather than to automatic limits; a 3D axes with `set_default_camera()`
still returns to that camera.

**Hints** work over any subplot and read out the values under the cursor: `x` and
`y`, plus `z` for `scatter_z`, the cell centre and value for a heatmap, and the
offsets of a series with error bars. Give each point extra hover text with
`hint_labels`, index-aligned with your data:

```cpp
ax->line(x, y, {.hint_labels = {"", "", "Peak", "", "Trough"}});
```

The panels have their own guide: [panels.md](panels.md).

**Cosmetic panel.** Titles, limits, ticks and tick labels, grid, frame and axis
positions, legend, colorbars, the suptitle, margins, gaps and grid weights, and
every colour and font size, all live. Each plot object's own appearance is in its
tab of the Data panel.

**Data panel.** One tab per plot object: its appearance (colour, width, marker,
colormap and so on) and its data as an editable table, with x/y/z columns side by
side and heatmap matrices as a grid. You can retype any value, insert and delete
points, insert and delete matrix rows and columns, and choose the numeric
notation and precision. Cells are tinted by where their value falls in their
column's range; *Shade cells* turns that off. A text or annotation gets a tab too,
with its string, position, box and arrow.

The panels' look is set once at creation, and they follow the monitor's DPI:

```cpp
sextant::Figure::create({.theme = sextant::PanelTheme::Dark,   // or Light,
                         .panel_width = 300.0f});              // Classic
```

---

## Text and annotations

```cpp
Axes& text(std::string_view s, Pos x, Pos y, TextOptions opts = {});
Axes& annotate(double px, double py, std::string_view s, Pos tx, Pos ty,
               TextOptions opts = {}, ArrowOptions arrow = {});
```

`text()` writes a string over the plot; `annotate()` writes one with an arrow to
the data point `(px, py)`. Each coordinate of the text's position is a **`Pos`**:
a plain number is a data value, `Pos::fraction(f)` a fraction of the plot frame
from its left (x) or bottom (y) edge, and `Pos::pixels(p)` pixels from that same
edge (y up). The two are independent, so a label can
follow the data on one axis and stay put on the other:

```cpp
using sextant::Pos;
ax->text("threshold", 2.5, Pos::fraction(0.95), {.va = sextant::VAlign::Top})
   .text("n = 120", Pos::fraction(0.02), Pos::fraction(0.04))
   .annotate(t_peak, x_peak, "first peak", Pos::fraction(0.6), Pos::fraction(0.8),
             {.fontsize = 14.0f, .background = sextant::Color::White,
              .edgecolor = sextant::Color::Gray, .edge_linewidth = 1.0f},
             {.arc = 0.2f});
```

![text alignment, rotation, a box, a frame-anchored label and arrow ends](images/docs/text.png)

`TextOptions` sets the look: `fontsize` (pixels), `color`, `alpha`, `font_path`;
`ha`/`va`, how the block sits against its anchor (`va = Baseline` by default);
`rotation` in degrees; `dx`/`dy`, a nudge in pixels (y up); multi-line text
(`'\n'`) with `linespacing`; and a box, `background` filled and `edge_linewidth`
outlined, `pad` pixels out. `ArrowOptions` sets the arrow: `head` and `tail`
(`None`, `Open`, `Filled`, `Bar`), their size, `linewidth`, `color` (unset: the
text's), `linestyle`, the gaps left at the text and the point, and `arc`, which
bows the arrow (as matplotlib's `arc3`).

Texts are drawn over the data at a fixed pixel size: they never widen the
automatic limits and reserve no room. A text whose **data** coordinate leaves the
view is hidden whole; `clip_to_frame = true` cuts it at the frame instead. An
annotation is hidden while its point is out of view. A non-finite coordinate
throws `std::invalid_argument`.

Texts appear in the window, PNG and SVG, have a tab in the Data panel, and read
back like plot objects: `text_count()`, `text_data(i)` (a `TextData`: the string,
both coordinates and their `Coords`, the arrow and its point) and
`set_text_data(i, …)`. 3D has `text()`, `text2d()` and `annotate()` of its own;
see [3d.md](3d.md#text-and-annotations).

---

## Math in text

Every string sextant draws can hold math: titles, axis titles, the suptitle,
legend and colorbar names, custom tick labels and texts, in 2D and 3D. Write it
between dollars, as in matplotlib:

```cpp
ax->set_xtitle(R"($\theta$ [rad])")
   .set_title(R"(Damped oscillator: $x(t) = e^{-\gamma t}\sin(\omega t)$)");
```

It is a large subset of matplotlib's mathtext, laid out by sextant itself:

- superscripts and subscripts, `x^2`, `x_i`, `x_{i,j}^{2}`, nestable;
- Greek letters and about 150 symbols by name: `\alpha`, `\Delta`, `\pm`,
  `\times`, `\leq`, `\neq`, `\approx`, `\infty`, `\nabla`, `\rightarrow`, …;
- function names set upright, `\sin`, `\cos`, `\log`, `\exp`, `\max`, …;
- TeX spacing (`\,`, `\;`, `\quad`, …) and the spacing around operators;
- **fractions and roots**: `\frac{a}{b}` (also `\tfrac`, `\dfrac`), `\binom{n}{k}`,
  `\sqrt{x}`, `\sqrt[n]{x}`, `\overline{}`, `\underline{}`;
- **accents**: `\hat`, `\bar`, `\tilde`, `\dot`, `\ddot`, `\acute`, `\grave`,
  `\breve`, `\check`, `\mathring`, `\vec`, and across a whole body `\widehat`,
  `\widetilde`, `\overrightarrow`, `\overleftarrow`;
- **delimiters sized to their contents**: `\left( … \middle| … \right)` with any of
  `( ) [ ] \{ \} | \| / \backslash < >` or `.` for none, and `\big`, `\Big`,
  `\bigg`, `\Bigg` for a fixed size;
- **big operators and limits**: `\sum`, `\prod`, `\int`, `\iint`, `\oint`,
  `\bigcup`, … draw larger, with limits above and below (`\lim`, `\max`, `\sup`
  too), `\overset`, `\underset`, `\stackrel`, `\substack`, `\operatorname`;
- **fonts and alphabets**: `\mathrm{}` (upright), `\mathit{}` (italic), `\mathbf{}`
  (bold), `\mathcal{}` and `\mathscr{}`, `\mathbb{}`, `\mathfrak{}`, `\mathsf{}`,
  `\mathtt{}`, and `\text{}` (upright, spaces kept).

![strings as written beside how they draw](images/docs/mathtext.png)

Letters draw italic, as in TeX; digits, symbols, Greek capitals and function names
stay upright. The italic is the font's own italic face, or its regular face
slanted when it has none, and bold likewise. Symbols the font lacks come from a
system symbol font (Segoe UI Symbol and Cambria Math on Windows, STIX Two Math on
macOS, DejaVu Sans on Linux). The SVG writes math as `<tspan>`s, so it stays text.

**Math fonts.** `FigureOptions::math_fontset` chooses the font math draws in, as
matplotlib's `mathtext.fontset`, from the fonts installed (none is bundled):
`MathFontset::Text` (the default) is the text's own font; `Stix` takes STIX Two
Math, STIX Two Text or STIXGeneral; `Cm` takes Latin Modern Math, CMU Serif or
Latin Modern Roman; `Custom` takes the font file at `math_font_path`. With none
installed the text font is used, and creating the figure sends one message. `\text{}`
stays in the text font. It is fixed when the figure is created.

**When a string is math.** As in matplotlib: when it has an even, nonzero number
of `$` not preceded by a backslash. `\$` is a literal dollar, and a string with
one `$` or none draws as written. Math that does not parse (an unknown command, an
unclosed brace) is drawn as written, and the call that set it sends a warning
through [`set_message_handler()`](#errors).

Turn it off for a whole figure with `FigureOptions::mathtext = false`, or for one
text with `TextOptions::parse_math = false`. Not supported: `\boldsymbol`, `\color`,
matrices and environments, and `usetex`.

---

## Events and picking

Your code can react to what the user does in the window, like matplotlib's
`mpl_connect`:

```cpp
int id = fig->connect(sextant::EventKind::MouseDown, [](const sextant::Event& e) {
    if (e.has_data) std::printf("clicked (%g, %g) in subplot %d\n", e.xdata, e.ydata, e.axes);
});
fig->connect(sextant::EventKind::Pick, [&](const sextant::Event& e) {
    if (e.pick_kind == sextant::PickKind::Line)
        if (auto at = ax->find_object(e.pick_object))     // where that line is now
            std::printf("line %zu, point %d\n", at->index, e.pick_index);
});
fig->connect(sextant::EventKind::KeyDown, [&](const sextant::Event& e) {
    if (e.key == "escape") fig->close();
});
fig->show(false);
sextant::Figure::run();          // deliver events until every window is closed
fig->disconnect(id);
```

| `EventKind` | When | Fields |
|---|---|---|
| `MouseDown`, `MouseUp` | A button over the plot (the release also off it, if the press began on it) | `button` (0 left, 1 right, 2 middle), `double_click`, position, data, `mods` |
| `MouseMove` | The cursor moves over the plot, or during a press begun on it | position, data, `mods` |
| `Scroll` | The wheel over the plot | `scroll_x`, `scroll_y` in notches, position, data |
| `KeyDown`, `KeyUp` | A key, while no text field is being edited | `key`: `"a"`, `"A"`, `"ctrl+s"`, `"escape"`, `"f5"`, `"left"`, …; `mods` |
| `Resize` | The plot area changed size | `width`, `height` |
| `Close` | The window closed, by the user or `close()` | |
| `Pick` | A plot object was under a press, sent right after its `MouseDown` | `pick_*`, below |

The **position** `x`, `y` is in the figure's logical pixels from the top left of
the plot area; `axes` is the grid index `add_subplot()` takes, or -1 for a free cell,
inset or miss. Compare `cell_id` with `ax->cell_id()` to identify the host independently
of its position (zero for a miss). The **data** `xdata`, `ydata` is the point under the cursor
in that subplot's coordinates, with `has_data` true; on an axes with twins, `y2data`
is the `twinx()`'s y under the cursor and `x2data` the `twiny()`'s x (NaN without that
twin). In a 3D subplot it is where
the cursor meets the nearest visible `Plane2D` (`zdata` too); elsewhere in 3D
`has_data` is false. `consumed` says what sextant itself did with the input
(selected a subplot, navigated, dragged a grid boundary): every event is reported
either way, and a callback cannot suppress sextant's own handling.

**Picking.** A press on a plot object also sends one `Pick` event. A point, marker,
arrow or path vertex within the **pick radius** answers first, the nearest
(`FigureOptions::pick_radius`, 12 pixels by default, or `Figure::set_pick_radius()`);
otherwise the topmost bar, fill, stack layer, heatmap cell, triangle, contour band,
shape or pie slice the press is *inside*, whose position is the event's `xdata` / `ydata`. The
event carries:

- `pick_kind`: `Line`, `Scatter`, `ScatterZ`, `Bar`, `Heatmap`, `HeatmapTri`,
  `Contour`, `Quiver`, `Fill`, `Stack`, `BarStack`, `Poly`, `Circle`, `Wedge`, `Pie`; `Bar3D`, `Surface`,
  `SurfaceTri`, `Scatter3D`, `Line3D`, `Quiver3D`, `Isosurface`, `IsosurfaceTet`, `Volume`.
- `pick_object`: the object's [`ObjectId`](#objects-and-ids) (0 = none).
  `find_object(id)` on the axes, or on the `Plane2D`, gives its kind and its index
  within the kind (the `i` of `line_data(i)` and friends), or nothing if it has been
  removed since. An id stays valid when other objects are removed.
- `pick_index`: the point, bar, marker or vertex; the flat cell index of a heatmap
  (`i * ny + j`) or `bar3d`; an isosurface's level; a volume's flat sample index
  (`(i * ny + j) * nz + k`, or -1 if it does not fit an `int`); a fill's segment *i*, between its points *i* and *i* + 1; a triangle
  heatmap's triangle; a contour's level, or a filled contour's band; a pie's slice; a
  stack's layer; a bar stack's flat index (layer × bars + bar). `pick_row` /
  `pick_col` for the grids (a heatmap's x and y index), and a bar stack's layer and bar; `pick_rows` / `pick_cols`
  the grid's size as drawn (nx, ny for a heatmap; layers, bars; nu, nv for a `bar3d`
  or a surface), else 0.
- `pick_plane`: the plane's `ObjectId` for an object on a `Plane2D` (0 otherwise);
  `Axes3D::plane_index(id)` gives its index in `plane_at()`.
- `pick_twin`: in a cell with twins, the axes to ask `find_object()`: 0 the axes'
  own, 1 its `twinx()`, 2 its `twiny()`.

Reference lines, spans and texts are decorations and are never picked. It finds what the hover
hints find. The indices refer to the data the window drew.

**Where callbacks run.** The window never calls them. It queues events, and they
run **on your thread**, inside `wait_closed()`, `Figure::run()`,
`Figure::poll_events()` or `dispatch_events()`, in order. So a callback may block,
change the figure, or close it. A program that never calls one of those sees no
events; a loop that keeps a window up should call one of them each pass:

```cpp
while (!fig->wait_closed(1.0 / 60)) {   // delivers events while it waits
    step();
    fig->refresh();
}
```

`dispatch_events()` delivers one figure's queue and returns how many it ran, for
a loop with its own way of pumping. Callbacks for one kind run in the order
connected; an exception a callback throws goes to the message handler and does not
stop delivery; events nobody connected for are never queued. `disconnect(id)`
also drops that callback's queued events, and may be called from inside a
callback.

---

## Live updates and threads

The window renders on its own thread from a snapshot of your data. Your thread
keeps the `Figure` and its axes, changes them, and publishes with `refresh()`:

```cpp
auto fig = sextant::Figure::create();
auto ax  = fig->axes();
ax->line(x, y, {.name = "u(t)"}).set_title("Simulation");
fig->show(false);                       // returns at once

while (!fig->wait_closed(1.0 / 60)) {   // until the user closes the window
    simulate_step(y);
    ax->set_line_data(0, x, y);         // replace series 0, keep everything else
    fig->refresh();                     // publish a new snapshot
}
```

**`set_<kind>_data(i, …)` replaces object `i`'s data in place** and keeps its
options, the axes' titles, limits and styles, and anything edited in the window.
It exists for every kind (`set_line_data`, `set_scatter_data`,
`set_scatter_z_data`, `set_bar_data`, `set_heatmap_data`, `set_fill_data`,
`set_stack_data`, `set_bar_stack_data`, `set_quiver_data`, `set_axline_data`,
`set_axspan_data`, and the 3D ones), in two
forms: the plotting call's own arguments as spans, or the struct `<kind>_data(i)`
returns. It checks the data as the plotting call would and throws without
changing anything if it is bad. Error bars and `hint_labels` stay while the point
count is unchanged and are dropped otherwise; to change the count and keep error
bars, pass them along: `set_line_data(i, data, err)` (see
[reading back](#reading-back)).

**Waiting for the window.**

| | |
|---|---|
| `show(true)` (the default) | Blocks until you press ENTER at the console; the window keeps running |
| `show(false)` | Returns at once |
| `wait_closed(timeout_s)` | Returns `true` once this figure's window has closed, `false` if the timeout ran out first; negative waits forever. Any thread, any number of waiters |
| `Figure::run()` | Waits until every open figure in the process has closed |
| `Figure::poll_events()` | Pumps window events once and delivers every figure's queued events; see macOS below |
| `dispatch_events()` | Delivers this figure's queued events |

The waits deliver [events](#events-and-picking) on the waiting thread, and with them the
window's [messages](#errors), such as a failed File → Save.

**The rules:**

- **One call at a time per figure.** A `Figure` with its `Axes`, `Axes3D` and
  `Plane2D`s is one object graph, which the window thread never touches (it draws a
  published copy). Any thread may call into it, window open or not, but calls must
  not overlap: serialize them yourself, as with a standard container. Separate
  figures are independent.
- **Safe from any thread at any time**, even during another call on the same
  figure: `is_open()`, `wait_closed()`, `frame_stats()`, `connect()`,
  `disconnect()`, `dispatch_events()`, `set_message_handler()`, and, where they are
  allowed, `poll_events()` and `run()`.
- **Calls that block:** `show()` until the window is up; `close()` and the
  destructor until the window's thread has joined; `savefig*()`/`render_*()` for
  the render, on the window's thread when one is open.
- `refresh()` throws `std::logic_error` before `show()` or after the window has
  closed.
- **Edits made in the window survive `refresh()`**: typed titles, a panned view,
  retyped data, styles, all of it. When both you and the user change the same
  thing, the later change wins: a `set_xlim()` after the user panned replaces the
  pan, and a pan after your `set_xlim()` replaces that. `cla()` resets everything,
  window edits included.
- **macOS**: window events belong to the main thread there. Call `poll_events()`
  in any loop that holds a window up on the main thread (on Windows and Linux it
  only delivers events, so the loop stays portable), or use `wait_closed()`/`run()`,
  which pump while they wait. `poll_events()` throws `std::logic_error` off the
  main thread. `show(true)` on the main thread keeps the window live while it
  waits for ENTER.

`frame_stats()` reports render timing, cumulative since `show()`:

```cpp
auto a = fig->frame_stats();
/* … */
auto b = fig->frame_stats();
double ms_per_frame = (b.total_ms - a.total_ms) / (b.frames - a.frames);
```

It measures render work and excludes the vsync-blocking buffer swap, so
`b.frames` over wall time is the rate actually achieved while `total_ms` is what
scales with your data size. Set `FigureOptions::vsync = false` to measure
end-to-end cost.

---

## Objects and ids

Every object a plotting call makes has an **`ObjectId`** (an integer, never reused;
0 means none). `last_object()` is the id of the object the latest call made; keep
it to change or remove the object later:

```cpp
ax->line(x, y, {.name = "fit"});
sextant::ObjectId fit = ax->last_object();
// ...
ax->set_zorder(fit, 5);                         // draw it above the rest
if (auto at = ax->find_object(fit))             // its kind and index now
    auto d = ax->line_data(at->index);
ax->remove(fit);                                 // gone for good
```

`remove(id)` takes the object out; the indices of later objects of its kind shift
down, so `*_data(i)` and `set_*_data(i)` follow the new order, while ids stay.
`find_object(id)` gives the object's `ObjectLocation` (its `PickKind` and index), or
nothing for an id that is gone. `set_zorder(id, z)` and `zorder(id)` change and read
its [draw order](#the-model). An id that is not there (removed already, unknown,
another axes') changes nothing, returns `false` and sends a message through the
message handler; it never throws.

The same calls are on `Plane2D` (over the plane's objects; `id()` is the plane's own
id) and `PolarAxes`. `Axes3D` has `last_object()`, `remove()` and `find_object()` over
its own objects. Its `set_zorder()` and `zorder()` take an object's or a plane's id
and put it in a zorder group: a higher group draws over a lower one whatever their
depth, and objects in one group are depth-sorted (see [3d.md](3d.md)).
`Axes3D::last_plane()` is the latest `plane()`'s id, `remove_plane(id)` takes a
plane out (a `Plane2D` you still hold stays usable but is not drawn), and
`plane_index(id)` is its index in `plane_at()`.

---

## Reading back

`Axes`, `Plane2D` and `Axes3D` report what they hold now, including edits made in
the window once `refresh()` has folded them in:

```cpp
std::string t = ax->title();          // also xtitle(), ytitle()
sextant::Range xr = ax->xlim();        // as drawn: set, panned, or automatic
sextant::Scale sc = ax->yscale();      // also aspect(), adjustable()
std::size_t n = ax->line_count();
sextant::LineData d = ax->line_data(0);   // a copy: d.x, d.y
```

Every kind has a `<kind>_count()` and a `<kind>_data(i)` returning a copy in a
struct named after the kind (`LineData`, `ScatterData`, `ScatterZData`,
`BarData`, `HeatmapData`, `HeatmapTriData`, `ContourData`, `FillData`, `StackData`,
`BarStackData`, `QuiverData`, `AxLineData`, `AxSpanData`, `PolyData`, `CircleData`,
`WedgeData`, `PieData`; in 3D `Bar3DData`, `SurfaceData`, `SurfaceTriData`,
`IsosurfaceData`, `IsosurfaceTetData`, `VolumeData`, `Scatter3DData`, `Line3DData`,
`Quiver3DData`), with fields named after the plotting
call's arguments. `line_data()` covers `ecdf()` and `bar_data()` covers `hist()`
(bin centres and heights). `BarData::bottom`, `widths` and `colors` are data,
not style: change them with `set_bar_data(i, data)`. The span overload keeps them
while the bar count stays the same. `heatmap_data()` covers `imshow()`,
`imshow_rgb()`, `heatmap_rec()` and `hist2d()`, and `heatmap_tri_data()` covers
`hist_hex()`. Texts and annotations read back the same way:
`text_count()`, `text_data(i)` (`TextData`; in 3D `Text3DData`) and
`set_text_data(i, …)`. An index past the count throws `std::out_of_range`.
`hint_labels` are not read back.

The structs are exactly what `set_<kind>_data()` takes, so read, edit, write back
is three lines:

```cpp
auto d = ax->line_data(0);
for (double& v : d.y) v *= 2.0;
ax->set_line_data(0, d);
```

**Error bars.** `line_errorbar(i)`, `scatter_errorbar(i)`, `scatter_z_errorbar(i)`
and `bar_errorbar(i)` on `Axes` and `Plane2D` (`scatter3d_errorbar(i)` and
`line3d_errorbar(i)` on `Axes3D`) return the object's error bars as given, in an
`ErrorBarData` (`ErrorBar3DData`): every span empty means none. It converts to
`ErrorBar`, so it can be passed back to any call taking one.
`set_<kind>_errorbar(i, err)` adds, replaces or, with an empty `err`, removes them,
keeping the points; each span is empty or one entry per point, else
`std::invalid_argument`. `set_<kind>_data(i, data, err)` replaces the data and the
error bars together, so the point count may change:

```cpp
std::vector<double> sigma(n, 0.2);
ax->set_line_errorbar(0, {.y_box_lo = sigma});           // add them after the call
ax->set_line_errorbar(0, {});                            // and take them off
ax->set_line_data(0, longer, {.y_cap_lo = longer_err});  // new points, new error bars
```

**Options.** `<kind>_options(i)` returns the options an object holds: what its
plotting call took, with the colour it took from the cycle filled in, and later
edits (the panels, `set_<kind>_visible()`, `set_zorder()`). `set_<kind>_options(i,
opts)` replaces them, checked as the plotting call checks them
(`std::invalid_argument`, nothing changed); the data, error bars, id and index stay,
an unset `color` keeps the object's, and its `hint_labels` are kept. There are both
for `line`, `scatter`, `scatter_z`, `bar`, `heatmap` (with `heatmap_rec()` and the
images), `heatmap_tri` and `contour` on `Axes` and `Plane2D`, and `surface`,
`surface_tri`, `isosurface`, `isosurface_tet`, `volume`, `scatter3d` and `line3d` on
`Axes3D`:

```cpp
auto o = ax->line_options(0);
o.linewidth = 3.0f;
ax->set_line_options(0, o);
```

---

## Errors

sextant throws standard exceptions; it never aborts. Anything that would silently
draw a misleading plot is an exception rather than a best guess.

| Thrown | When |
|---|---|
| `std::invalid_argument` | Mismatched lengths (`x`/`y`, `x`/`y`/`z`, `x`/`height`). An error-bar span that is not one entry per point. Heatmap `nx`/`ny` (an image's `rows`/`cols`) not positive, data too small, or a degenerate or non-finite range; an `origin` other than `"lower"`/`"upper"`, or other than `"lower"` on a `heatmap_rec()`. A non-finite contour level. A non-finite text or annotation coordinate. `fill()`, `stack()`, `bar_stack()` and `quiver()` spans of different lengths. Options passed to `set_*_options()` that the plotting call would refuse. A style file that is not YAML, not a sextant style file, or of a newer format version. A non-finite `axline()` / `axspan()` value, `from` or `to`. `set_xlim()` / `set_ylim()` with an end <= 0 on a log axis. A tick format without exactly one numeric conversion. `sharex()` / `sharey()` with an axes of another figure; `twinx()` on a twin; a negative or non-finite aspect ratio or pick radius. An invalid subplot index, a different grid shape, a cell already taken, a shape-less `add_subplot()` before any shape. Invalid grid weights. A non-positive size or dpi. An unknown `savefig` extension. A bad colour name or hex string. An empty event callback. In 3D, see [3d.md](3d.md#errors) |
| `std::out_of_range` | A read-back or `set_*_data()` index past the count |
| `std::logic_error` | `refresh()` before `show()` or after the window closed; `poll_events()` off the main thread on macOS |
| `std::runtime_error` | The window or OpenGL context could not be created |
| `std::system_error` | Writing a file failed, including a full disk, or a style file could not be read; on Windows, a file name containing `:` (`EINVAL`) |

**Warnings** that do not fail the call (math that does not parse, an export that
hit its work bound, a fallback to a hidden window, a missing font) go to the
message handler, which prints them to `stderr` as `sextant: <message>` by default.
Route them elsewhere, process-wide:

```cpp
auto previous = sextant::Figure::set_message_handler([](std::string_view msg) {
    my_log.warn("sextant: {}", msg);
});
```

The handler runs on the thread making the call that raised the message, inside that
call, and possibly on several threads at once. It never runs on a window's thread:
what a window reports by itself (a failed File → Save) is queued and delivered where
its [events](#events-and-picking) are, or by `close()`. sextant holds none of its locks
while calling it, so it may block or call back into sextant.
An empty handler restores the default; an exception it throws is ignored.

---

## Linking

```cmake
list(APPEND CMAKE_PREFIX_PATH "/path/to/sextant/dist")   # where you installed it
find_package(sextant 1.2 CONFIG REQUIRED)
target_link_libraries(my_app PRIVATE sextant::sextant)
```

Installed through **vcpkg** (the BackslashStudio registry; see
[build.md](build.md#installing-with-vcpkg)), drop the first line: the toolchain
finds the package, and links `sextant::sextant` as shared or static to match your
triplet.

`sextant::sextant` is the shared library. Building against it needs only the installed package: none of sextant's dependencies have to be on your machine. On Windows, copy `sextant.dll` next to your executable.

`sextant::sextant_static` links statically instead, and your project then resolves FreeType, libpng and GLFW itself.

The [build guide](build.md) covers installing, finding the library at runtime on each platform (with a copy step for Windows), and [linking statically](build.md#linking-statically), including the vcpkg triplet to pin.
