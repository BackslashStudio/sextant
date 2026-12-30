#pragma once
#include "export.h"
#include "axes.h"
#include "axes3d.h"
#include "polar_axes.h"
#include "events.h"
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace sextant {
    // Color preset for the panel chrome only (not plot rendering); fixed at create().
    enum class PanelTheme { Dark, Light, Classic };

    // The font math draws in (FigureOptions::math_fontset): matplotlib's
    // mathtext.fontset, from the fonts installed.
    enum class MathFontset { Text, Stix, Cm, Custom };

    struct FigureOptions {
        int width = 800;
        int height = 600;
        std::string title = "sextant";
        bool resizable = true;

        // Every size in this library -- width/height, font sizes, line widths,
        // marker sizes, margins -- is a logical pixel, 1/96 inch. The window
        // draws them at the display's scale (sharper on a Retina or 150%
        // display, laid out the same). A PNG is written at dpi / 96 output pixels
        // per logical pixel: 96 (the default) gives an 800x600 file for an
        // 800x600 figure on every machine, 192 twice that. Default for
        // PngExportOptions::dpi; must be finite and positive.
        float dpi = 96.0f;

        // Gap in pixels between subplot cells (a cell includes its decorations).
        float subplot_col_gap = 0.0f;
        float subplot_row_gap = 0.0f;

        // Figure edge to subplot grid; see FigureMargins. Also set_margins().
        FigureMargins margins;

        // Fill behind everything (margins, gaps, suptitle). Alpha 0 leaves a PNG
        // or SVG transparent there; the window shows its panel color. Also
        // set_background().
        Color background = {0.93f, 0.93f, 0.93f, 1.0f};

        // How near, in pixels, the cursor must come to a point, marker, arrow or
        // path vertex for the hover hint and a Pick to find it. Bars, fills and
        // heatmaps answer where the cursor is inside them instead. Must be
        // finite and >= 0. Also set_pick_radius().
        float pick_radius = 12.0f;

        // Math in text: a string with an even, nonzero count of `$` not preceded
        // by a backslash draws its $...$ spans as math, a subset of matplotlib's
        // mathtext (x^2, x_i, \alpha, \pm, ...). Titles, tick labels, legend and
        // colorbar names, suptitle and text()/annotate() all take it. Math that
        // does not parse draws as written, with a warning through
        // set_message_handler() from the call that set it. false draws every
        // string as written.
        bool mathtext = true;

        // The font $...$ spans draw in, as matplotlib's mathtext.fontset, from
        // installed fonts (none is bundled): Text, the text's own font (the
        // default); Stix, the first installed of STIX Two Math, STIX Two Text,
        // STIXGeneral; Cm, of Latin Modern Math, CMU Serif, Latin Modern Roman;
        // Custom, the font file at math_font_path. None installed, or the file
        // unreadable: the text font, and creating the figure sends one message
        // through set_message_handler(). \text{} and \mathdefault{} stay in the
        // text font. Fixed at create().
        MathFontset math_fontset = MathFontset::Text;
        std::string math_font_path;

        // Initial width of the docked Cosmetic panel (show() only, never exported).
        float panel_width = 240.0f;

        // Supersampling for window, PNG and raster SVG groups, clamped to
        // [1, kMaxSupersample]; 1 disables it. No effect on vectors or panel chrome.
        int supersample = 2;

        // Cap the render loop at the display refresh rate. Turn off only to measure.
        bool vsync = true;

        PanelTheme theme = PanelTheme::Light;

        // Initial state of Edit → Navigate in the window. No effect on exports.
        bool navigate = true;
    };

    // A subplot spanning grid cells `first`..`last` (top-left to bottom-right,
    // 1-based, row-major), like matplotlib's subplot(2, 3, (4, 6)).
    struct SubplotSpan {
        int first = 1;
        int last = 1;
    };

    // Figure size in pixels (the plot area, not the window frame). {0,0} means no
    // axes to size against.
    struct FigureSize {
        int width = 0;
        int height = 0;
    };

    // Upper bound for FigureOptions::supersample.
    inline constexpr int kMaxSupersample = 4;

    // Render-loop timing counters, cumulative since show(); difference two reads for
    // an interval. The ms fields exclude the vsync-blocking swap. Relaxed atomics, so
    // `frames` may be one frame out of step with the sums.
    struct FrameStats {
        unsigned long long frames = 0; // frames rendered since show()
        double total_ms = 0.0; // summed render work
        double last_ms = 0.0; // most recent frame
        double max_ms = 0.0; // worst single frame — hitches
    };

    // Interpenetrating 3D geometry is ordered per piece (vector SVG) or per
    // pixel (PNG and raster SVG), with a separate bound for each method.

    // SVG: each 3D zorder group is one transparent image by default, at twice
    // the figure dpi. Furniture and text stay vector. The most specific rule
    // wins (group, axes, figure); for ties the last call wins.
    struct SvgExportOptions {
        // Maximum splits. 0 = automatic (`8 * polygons + 64`). This is the bound
        // that binds in practice; SvgSaveReport::splits reports where it stopped.
        std::size_t max_splits = 0;

        // Maximum pairwise comparisons. 0 = 20,000,000. The wall-clock bound.
        std::size_t max_tests = 0;

        // Plane images in vector groups. Warped samples the perspective view at
        // the group's raster dpi. Affine keeps an editable approximation unless
        // the near plane cuts it, in which case it uses Warped. Both use affine
        // placement under orthographic projection. See SvgSaveReport::warning.
        enum class PlaneImage { Warped, Affine };
        PlaneImage plane_image = PlaneImage::Warped;

        // Use Newell ordering with polygon splits instead of an image.
        // If a visible volume's group resolves to vector, the export (not this
        // call) throws std::invalid_argument. Keep just that group raster with
        // opts.vectorize().raster_res(ax, zorder, dpi).
        SvgExportOptions& vectorize() { return add({}, {}, 0); }
        SvgExportOptions& vectorize(const std::shared_ptr<Axes3D>& ax) { return add(ax, {}, 0); }
        SvgExportOptions& vectorize(const std::shared_ptr<Axes3D>& ax, int zorder) {
            return add(ax, zorder, 0);
        }

        // Select raster output at the given dpi, without changing the layout.
        SvgExportOptions& raster_res(float dpi) { return add({}, {}, checked(dpi)); }
        SvgExportOptions& raster_res(const std::shared_ptr<Axes3D>& ax, float dpi) {
            return add(ax, {}, checked(dpi));
        }
        SvgExportOptions& raster_res(const std::shared_ptr<Axes3D>& ax, int zorder, float dpi) {
            return add(ax, zorder, checked(dpi));
        }

        struct Rule {
            std::optional<std::weak_ptr<Axes3D>> axes;
            std::optional<int> zorder;
            float dpi; // zero selects vector
        };
        std::vector<Rule> rules{};

    private:
        static float checked(float dpi) {
            if (!(std::isfinite(dpi) && dpi > 0))
                throw std::invalid_argument("SvgExportOptions::raster_res: dpi must be finite and positive");
            return dpi;
        }
        SvgExportOptions& add(std::optional<std::weak_ptr<Axes3D>> ax, std::optional<int> z, float dpi) {
            rules.push_back({std::move(ax), z, dpi});
            return *this;
        }
    };

    // Result of an SVG export. `scene_order_exact == false` means part of the file
    // is misordered. `warning` also reports ignored axes, raster fallback and
    // plane image approximations, near-plane fallback or resolution reductions.
    struct SvgSaveReport {
        bool scene_order_exact = true;
        std::size_t splits = 0;
        std::size_t tests = 0;
        std::string warning;
        bool raster_fallback = false; // rasterization failed: all groups vector (no visible volumes)
    };

    // PNG: translucent geometry is depth-peeled front to back.
    struct PngExportOptions {
        // Depth-peeling layers, 1..64; 0 = 8. Each extra layer costs one geometry
        // pass, but only where a ray crosses that many translucent surfaces.
        int peel_layers = 0;

        // Output resolution for this file; 0 = FigureOptions::dpi. The layout is
        // the same at any dpi; only the pixel count scales (192 = 2x). Must be
        // 0 or finite and positive.
        float dpi = 0.0f;
    };

    // A rendered figure as raw pixels: 8-bit RGBA, rows top to bottom, no
    // padding (pixels.size() == width * height * 4). The pixels a PNG export
    // encodes, so its size follows PngExportOptions::dpi the same way.
    struct RgbaImage {
        int width = 0;
        int height = 0;
        std::vector<std::uint8_t> pixels;
    };

    // Receives sextant's diagnostics (see Figure::set_message_handler()): one
    // message per call, no "sextant: " prefix, no trailing newline.
    using MessageHandler = std::function<void(std::string_view message)>;

    // An SVG document in memory, with the report savefig_svg() would return.
    struct SvgRender {
        std::string svg;
        SvgSaveReport report;
    };

    class Figure;

    // Internal (src/figure_impl.h): in-tree code that drives a Figure itself.
    namespace detail {
        struct FigureAccess;
        // Graph access for inset creation and adapter registry cleanup.
        struct CellAccess {
            static bool attached(const Axes&);
            static std::tuple<Range, Scale, ScaleOptions> sampling_view(const Axes&, bool x, bool limits);
            using TextOrder = std::tuple<ObjectId, int, unsigned long long>;
            static std::vector<TextOrder> text_orders(const Figure&);
            using ImageOrder = std::tuple<ObjectId, int, unsigned long long, FigureImageLayer>;
            static std::vector<ImageOrder> image_orders(const Figure&);
            // Adapter-only selection state, independent of saved cosmetics.
            static void reverse_legend(Axes&);
            static void reverse_legend(PolarAxes&);
            static void reverse_legend(Axes3D&);
            static void reverse_legend(Figure&);
            static void rebind_legend(Figure&, LegendOptions);
            static std::vector<std::string> legend_labels(Figure&);
            static std::pair<std::string, SharedTitleOptions> shared_title(const Figure&, bool y);
            static void set_shared_title_text(Figure&, bool y, std::string_view text);
            static std::pair<bool, bool> legend_flags(Figure&);
            template<class T> static std::pair<bool, bool> legend_flags(T&);
            template<class T> static auto& legend_cell(T&);
            template<class T> static void replay_clear(T&);
            template<class T> static void rebind_legend(T&, LegendOptions);
            template<class T> static std::vector<std::string> legend_labels(T&);
            static void set_spacing(Figure&, std::optional<float> width, std::optional<float> height);
            static std::shared_ptr<Axes> check_subplot(Figure&, int rows, int cols, int first, int last,
                                                       std::string_view kind);
            static void check_sharing(const Axes&, bool x, bool y);
            static std::vector<ObjectId> indicator_ids(const Axes&);
            static bool attached(const Axes3D&);
            static bool attached(const PolarAxes&);
            template<class Child, class Parent>
            static std::shared_ptr<Child> inset(Parent& parent, AxesRect rect);
        };
    }

    // Threads. A Figure and the Axes, Axes3D and Plane2D it hands out form one
    // object graph that the window thread never touches (it draws a copy
    // published by show()/refresh()). So any thread may call into a graph, and
    // an open window is never a reason to stop, but calls into one graph must
    // not overlap: serialize them yourself, as with a standard container. The
    // exceptions, safe from any thread at any time, even during another call
    // on the same figure: is_open(), wait_closed(), frame_stats(), connect(),
    // disconnect(), dispatch_events(), and the statics set_message_handler() and,
    // where it is allowed, poll_events()/run(). Separate figures are independent.
    //
    // Events. connect() registers a callback for a kind of event (mouse, key,
    // scroll, resize, close). The window thread never calls it: it only queues,
    // and the callbacks run on the thread that drains the queue -- inside
    // poll_events(), wait_closed(), run() or dispatch_events(). So a callback
    // may block, call close(), or use any figure's graph as that thread would
    // (the rule above still applies: not while another thread is in a call on
    // the same graph). A program that never calls one of those never sees an
    // event. A window's messages (set_message_handler()) wait in the same queue.
    //
    // Calls that block: show() until the window is up; close() and the
    // destructor until its thread has joined; savefig*()/render_*() for the
    // render, on the window thread when one is open; wait_closed()/run().
    class SEXTANT_API Figure {
    public:
        static std::shared_ptr<Figure> create(FigureOptions opts = {});

        ~Figure();

        // Subplot access. The first call with rows/cols (or axes(), 1x1) fixes the
        // grid; a different shape later throws, as does a shape-less call before one
        // is fixed. Cells are 1-based, row-major; a span {first, last} is addressed
        // afterwards by its first cell. Returns the subplot already at exactly that
        // cell/span or creates one; any other request touching an occupied cell throws.
        std::shared_ptr<Axes> axes();

        std::shared_ptr<Axes> add_subplot(int rows, int cols, int index);

        std::shared_ptr<Axes> add_subplot(int rows, int cols, SubplotSpan span);

        std::shared_ptr<Axes> add_subplot(int index);

        std::shared_ptr<Axes> add_subplot(SubplotSpan span);

        // Create a distinct, grid-independent cell. Unlike matplotlib's add_axes,
        // rect describes the whole cell including titles and legends, not just the
        // data frame. Values must be finite with positive width and height; parts
        // outside the figure are clipped. Figure margins and suptitle do not inset it.
        // As in a subplot, furniture too large to fit can overflow a small cell.
        // Extreme pixel coordinates may be approximated for rendering.
        std::shared_ptr<Axes> add_axes(AxesRect rect);
        std::shared_ptr<Axes3D> add_axes3d(AxesRect rect);
        std::shared_ptr<PolarAxes> add_axes_polar(AxesRect rect);

        // 3D axes on the same grid, same rules. A cell holding the other kind throws.
        std::shared_ptr<Axes3D> add_subplot3d(int rows, int cols, int index);

        std::shared_ptr<Axes3D> add_subplot3d(int rows, int cols, SubplotSpan span);

        std::shared_ptr<Axes3D> add_subplot3d(int index);

        std::shared_ptr<Axes3D> add_subplot3d(SubplotSpan span);

        // A polar axes (PolarAxes) on the same grid, same rules.
        std::shared_ptr<PolarAxes> add_subplot_polar(int rows, int cols, int index);

        std::shared_ptr<PolarAxes> add_subplot_polar(int rows, int cols, SubplotSpan span);

        std::shared_ptr<PolarAxes> add_subplot_polar(int index);

        std::shared_ptr<PolarAxes> add_subplot_polar(SubplotSpan span);

        // Detach a cell (including its insets and twins), or just one twin. Retained
        // handles keep their data. Null, foreign or detached handles throw
        // std::invalid_argument. Vacated cells stay in the same fixed grid.
        void remove_axes(const std::shared_ptr<Axes>& axes);
        void remove_axes(const std::shared_ptr<Axes3D>& axes);
        void remove_axes(const std::shared_ptr<PolarAxes>& axes);

        // Detach all axes and forget the grid, its weights, figure objects, titles and legend.
        // Keep the window, size, appearance and event connections.
        void clear();

        // Display. The window always runs on its own background thread.
        // pause: block the caller until ENTER is pressed on the console. The window
        // closes when this Figure is destroyed or close() is called. Use
        // wait_closed() to wait for the window itself, with no console in it.
        //
        // On macOS, where the window's events belong to the main thread, a
        // blocking console read there would freeze the plot it just opened:
        // called on the main thread, pause keeps pumping the window while it
        // waits for ENTER. Closing the window does not end the wait, as on
        // every other platform.
        void show(bool pause = true);

        // Closes the window if it is open and joins its thread. Then hands the
        // message handler any window message not delivered yet
        // (set_message_handler()), also when the window had closed by itself; a
        // delivery already under way does that instead. Queued events wait for
        // dispatch_events().
        void close();

        bool is_open() const;

        // Block until this figure's window has closed, or until timeout_s seconds
        // have passed; a negative timeout waits forever. Returns true once closed
        // (at once if the figure was never shown), false if the timeout ran out
        // first. Callable from any thread, and from several at once. Delivers this
        // figure's events (see connect()) and its window's messages
        // (set_message_handler()) on the calling thread while it waits, and the
        // Close event before it returns true.
        bool wait_closed(double timeout_s = -1);

        // Pump this process's window events once, deliver every figure's queued
        // events (see connect()) and window messages (set_message_handler()) on
        // this thread, and return. On Windows and Linux every window pumps its
        // own events on its own thread, so there the pump is a no-op and the
        // delivery works from any thread; call it in a loop that keeps a window
        // up, so the loop stays portable. On macOS it is the pump, and has to be
        // called on the main thread -- anywhere else it throws std::logic_error.
        static void poll_events();

        // Block until every open figure in this process has closed, delivering
        // events and window messages meanwhile. Returns at once when none is open
        // (after delivering what is queued).
        static void run();

        // Register `callback` for events of `kind` on this figure; returns an id
        // for disconnect(). Callbacks for a kind run in the order connected. The
        // Event is only valid during the call. An exception a callback throws
        // goes to the message handler and does not stop delivery. The callback
        // is not called for events that predate this call, and events of a kind
        // nobody wants are not queued at all. Throws std::invalid_argument for
        // an empty callback. Events are reported whatever sextant did with the
        // input (Event::consumed says); a callback cannot suppress it.
        int connect(EventKind kind, EventCallback callback);

        // Stops a callback, including for events already queued. Unknown ids are
        // ignored. Callable from inside a callback.
        void disconnect(int id);

        // Deliver this figure's queued events on the calling thread, in order,
        // and return how many there were. What poll_events() does for every
        // figure, for a loop that has its own way of pumping. Returns 0 when
        // called from inside one of this figure's callbacks or while another
        // thread is delivering. A Close event queued by a window that has
        // closed is delivered here too; events still queued when the figure is
        // destroyed are dropped. The window's messages go to the message handler
        // first and are not counted.
        int dispatch_events();

        // Where diagnostics go, process-wide: warnings that do not fail the call
        // that raised them (an SVG whose 3D order is inexact, a fallback to a
        // hidden window, a window still waiting for the main thread's pump).
        // Default, and after an empty handler: stderr, as "sextant: <message>".
        // Returns the previous handler (empty = the default).
        //
        // Thread contract: the handler runs on the thread making the call that
        // raised the message, inside that call; it may run on several threads at
        // once. Never on a window's thread: what a window reports by itself (a
        // failed File > Save) is queued, and delivered where its events are (see
        // Events above), whether or not anything is connected, or by close().
        // sextant holds none of its locks while calling it, so the handler may
        // block (e.g. take Python's GIL) or call back into sextant, including
        // this function. Using the figure whose call raised the message is
        // subject to the one-call-at-a-time rule, as that call has not returned.
        // An exception it throws is ignored.
        static MessageHandler set_message_handler(MessageHandler handler);

        // Publish the current Axes state to the render thread, which keeps drawing
        // meanwhile. Throws std::logic_error before show() or after the window
        // closed.
        void refresh();

        // Headless file output; format from the extension, default options. Use
        // savefig_svg() to get the SvgSaveReport (its warning also goes through
        // set_message_handler(), stderr by default). For SVG, the same volume
        // restrictions as savefig_svg() apply.
        void savefig(std::string_view path);

        // Per-format output with options. width/height <= 0 use the Figure's size.
        // SVG throws std::invalid_argument if a visible volume's zorder group
        // is vector. With a visible volume, unavailable GL or a failed raster
        // target throws std::runtime_error instead of falling back to vector.
        // Neither error creates or overwrites the file.
        SvgSaveReport savefig_svg(std::string_view path, const SvgExportOptions& opts = {},
                                  int width = 0, int height = 0);

        void savefig_png(std::string_view path, PngExportOptions opts = {},
                         int width = 0, int height = 0);

        // In-memory output, for a caller that wants no file. render_png() and
        // render_svg() return exactly the bytes savefig_png()/savefig_svg() write
        // with the same arguments; the savefig_* functions are these plus a file
        // write. render_rgba() is the PNG's pixels before encoding. Any
        // render_svg() report warning is also sent through
        // set_message_handler() (stderr by default).
        std::vector<std::uint8_t> render_png(PngExportOptions opts = {},
                                             int width = 0, int height = 0);

        // Same volume errors as savefig_svg(): std::invalid_argument for a
        // vector group, std::runtime_error if rasterization is unavailable.
        SvgRender render_svg(const SvgExportOptions& opts = {}, int width = 0, int height = 0);

        RgbaImage render_rgba(PngExportOptions opts = {}, int width = 0, int height = 0);

        // Figure edge to subplot grid; see FigureMargins.
        void set_margins(FigureMargins margins);

        // Space between whole cells, in logical pixels. Both must be finite and nonnegative.
        void set_subplot_gaps(float col_gap, float row_gap);

        // The fill behind the whole figure; see FigureOptions::background.
        void set_background(Color color);

        // See FigureOptions::pick_radius; shown at the next refresh(). Throws
        // std::invalid_argument for a negative or non-finite radius.
        void set_pick_radius(float px);

        float pick_radius() const;

        // Relative column widths / row heights of the subplot grid, e.g. {2, 1};
        // a span gets the sum of its weights. Empty = equal (default). Throws
        // std::invalid_argument for a non-finite/non-positive weight or a count not
        // matching the grid. Edit → Resize grid enables dragging boundaries.
        void set_col_ratios(std::vector<float> ratios);

        void set_row_ratios(std::vector<float> ratios);

        // Current weights; empty when equal.
        std::vector<float> col_ratios() const;

        std::vector<float> row_ratios() const;

        // Resize the plot area (what savefig() writes). An open window grows by its
        // menu bar and panel so the plot lands on the requested size. Also the
        // default size for later headless savefig().
        void resize(int width, int height);

        // Figure size at which subplot `slot_index`'s data frame is frame_w x frame_h,
        // given insets, margins, gaps, suptitle and legend/colorbar. May be off by
        // up to a pixel.
        FigureSize size_for_frame(int frame_w, int frame_h, int slot_index = 1) const;

        // size_for_frame() followed by resize().
        void resize_to_frame(int frame_w, int frame_h, int slot_index = 1);

        // Figure objects are independent of axes. The last creation id is 0
        // before the first call and after clear(). Removal shifts later indices.
        ObjectId last_object() const;
        bool remove(ObjectId id);
        bool set_zorder(ObjectId id, int zorder);
        std::optional<int> zorder(ObjectId id) const;

        std::optional<FigureObjectKind> object_kind(ObjectId id) const;

        // One logical pixel per sample. Scalar (1 channel) or RGB(A) (3 or 4).
        // Byte input is RGB(A) only; read-back always uses doubles.
        Figure& figimage(std::span<const double> data, int rows, int cols, int channels,
                         FigureImageOptions opts = {});
        Figure& figimage(std::span<const unsigned char> data, int rows, int cols, int channels,
                         FigureImageOptions opts = {});
        std::size_t image_count() const;
        std::optional<std::size_t> image_index(ObjectId id) const;
        FigureImageData image_data(std::size_t i) const;
        Figure& set_image_data(std::size_t i, const FigureImageData& data);
        FigureImageOptions image_options(std::size_t i) const;
        Figure& set_image_options(std::size_t i, const FigureImageOptions& opts);
        Figure& set_image_visible(std::size_t i, bool visible);
        bool image_visible(std::size_t i) const;

        // Fractions from the bottom left, clipped to the full figure. Drawn
        // above cells in (zorder, id) order, below the figure titles and legend.
        Figure& text(double x, double y, std::string_view text, const TextOptions& opts = {});
        std::size_t text_count() const;
        std::optional<std::size_t> text_index(ObjectId id) const;
        FigureTextData text_data(std::size_t i) const;
        Figure& set_text_data(std::size_t i, const FigureTextData& data);
        Figure& set_text_data(std::size_t i, std::string_view text, double x, double y);
        // Read a copy of the current appearance, or replace it in full.
        TextOptions text_options(std::size_t i) const;
        Figure& set_text_options(std::size_t i, const TextOptions& opts);
        Figure& set_text_visible(std::size_t i, bool visible);
        bool text_visible(std::size_t i) const;

        // fontsize is in pixels and stored in SuptitleOptions, so a later
        // set_suptitle_style() resets it.
        void suptitle(std::string_view text, float fontsize = 21.0f);

        void set_suptitle_style(SuptitleOptions opts = {});

        // Shared axis titles below and left of the grid (y reads bottom to top).
        // Empty text releases that band. Each style setter replaces all options.
        void supxtitle(std::string_view text, float fontsize = 16.5f);
        void supytitle(std::string_view text, float fontsize = 16.5f);
        void set_supxtitle_style(SharedTitleOptions opts = {});
        void set_supytitle_style(SharedTitleOptions opts = {});

        // Independent of cell legends. Collect all attached cells in creation
        // order, or select live objects anywhere in this figure with entries.
        // Outside anchors reserve grid space; free axes keep their rectangles.
        void legend(LegendOptions opts = {});
        void remove_legend();

        // --- Style files (YAML) ---------------------------------------------
        //
        // The look of this figure as a YAML document, and the way back. Style
        // is everything that is how the figure looks: figure margins, gaps and
        // background, each axes' style, grid, legend, colorbar, scales, tick
        // formats, aspect, 3D camera and box, polar rings, and the options of
        // every plot object. State adds what is content-like: titles and the
        // suptitle, limits, tick positions and labels, figure size, cell zorder
        // and free-cell rectangles. Plot data is never written.
        //
        // style_yaml() reads the figure as it is now; on a shown figure it first
        // folds the window's pending edits in, as refresh() does.
        //
        // apply_style_yaml() applies a document to this figure. Axes are
        // matched by grid position or free-cell path (surviving sibling order
        // under each parent), then by kind. No cells are created or removed.
        // Plot objects match by kind and index. What
        // the file names and this figure lacks, and any bad value, is skipped
        // and described in the returned messages (empty = everything applied);
        // what the file does not mention is left alone. Throws
        // std::invalid_argument for text that is not YAML, is not a sextant style
        // file, or is a newer format version than this library reads.
        // On a shown figure it is published, as refresh() does.
        enum class StyleDetail { Style, State };

        std::string style_yaml(StyleDetail detail = StyleDetail::Style) const;

        std::vector<std::string> apply_style_yaml(std::string_view yaml);

        // File forms. Throw std::system_error (a runtime_error, carrying the errno) when the file cannot be written
        // or read, and the above for its contents.
        void save_style(std::string_view path, StyleDetail detail = StyleDetail::Style) const;

        std::vector<std::string> load_style(std::string_view path);

        // Render-loop timing; all zero before show() and after close(). Any
        // thread, including while another thread is in show() or close().
        FrameStats frame_stats() const;

    private:
        struct Impl;
        std::unique_ptr<Impl> d;
        friend struct detail::FigureAccess;
        friend struct detail::CellAccess;

        explicit Figure(FigureOptions opts);

        // Export at the live "Plot" panel size (width/height <= 0), opening a window
        // if needed. Currently has no callers.
        void savefig_png_live(std::string_view path, PngExportOptions opts = {},
                              int width = 0, int height = 0);

        SvgSaveReport savefig_svg_live(std::string_view path, const SvgExportOptions& opts = {},
                                       int width = 0, int height = 0);
    };
} // namespace sextant
