#pragma once
#include "sextant/style.h"
#include "sextant/axes3d.h"
#include "../hint_index.h"
#include "../plot_data_view.h"
#include "../plot_events.h"
#include "cell_shading.h"
#include "nav_history.h"
#include "../tick.h"
#include "../renderer/figure_layout.h"
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace sextant {
    class EventChannel;

    // Render-thread-only UI state for the window's shell and the kit components,
    // used only inside a frame (exceptions are marked below). Split by owner:
    // one struct per component or shell, none referring to another, so a host
    // can own each one; the library window aggregates them in FigureWindowState.
    //
    // Shared per figure (see FigureContext): Selection and SlotViewState. Each
    // state seeded from the selected slot remembers the Selection generation it
    // last synced and re-seeds itself when that moves, so no code has to know
    // which components exist.
    //
    // No access crosses owners: the camera/limit scratch is the shared
    // SlotViewState, Cosmetic reads the plot view through FigureContext::view,
    // and the dialogs read Selection and the live size through FigureContext and
    // return requests the shell performs. The menu, shell code, writes the plot
    // view's own settings (navigate/hints) and asks it to refit, as a host does.

    // A synced generation no Selection has: the first pull always seeds.
    inline constexpr std::uint64_t kNeverSynced = ~std::uint64_t{0};

    // Which subplot the panels address; shared by every component.
    struct Selection {
        CellId slot = 0; // Unset until the first snapshot chooses the initial cell.
        int twin_key = 0;
        // The layer of a twinned 2D cell the inspectors edit (Axes::twinx()):
        // 0 its own axes, kLayerTwinX/Y a twin. A new slot starts on 0.
        int layer = 0;
        // Bumped by every real change of `slot` or `layer` (select(),
        // select_layer(), or normalization to an existing one); the states
        // seeded from the selection compare against it.
        std::uint64_t generation = 0;

        void select(int s) {
            if (s == slot) return;
            slot = s;
            twin_key = 0;
            layer = 0;
            ++generation;
        }
        void select_layer(int l, int target = 0) {
            if (l == layer && target == twin_key) return;
            twin_key = target;
            layer = l;
            ++generation;
        }
        int key() const { return layer ? twin_key : slot; }
    };

    // The selected slot's view, written by both the plot view (pan/zoom/orbit)
    // and the Cosmetic inspector (the Limits and camera fields). Reached only
    // through slot_view(FigureContext&), which re-seeds it first when the
    // selection has moved -- whoever touches it, drawn panels or not -- and
    // otherwise follows limits and cameras the program set since.
    struct SlotViewState {
        bool xauto_local = true, yauto_local = true, zauto_local = true;
        double xmin_local = 0, xmax_local = 1, ymin_local = 0, ymax_local = 1;
        double zmin_local = 0, zmax_local = 1;
        // The snapshot limit_stamps the limits were seeded from; an axis whose
        // stamp changes was set by the program, so it is re-seeded.
        LimitStamps limit_stamps_local;
        Camera3D camera_local;
        // The snapshot camera_stamp camera_local was seeded from; a new one means
        // the program set the camera, so camera_local is re-seeded.
        unsigned long long camera_stamp_local = 0;
        std::uint64_t synced_generation = kNeverSynced;
    };

    // The library window's own chrome: docks, focus, pending resize.
    struct ShellState {
        // Show/hide for the "Cosmetic" dock (View menu). layout_cosmetic_visible
        // records what the dockspace was built for, so ensure_layout() rebuilds
        // only on a real toggle.
        bool cosmetic_visible = true;
        bool layout_cosmetic_visible = true;

        // The Data panel shares Cosmetic's dock node as a second tab; its own
        // layout mirror gates ensure_layout(). On by default.
        bool data_visible = true;
        bool layout_data_visible = true;

        // Which panel owns the shared tab bar after a rebuild (a rebuilt node
        // otherwise selects the last tab).
        bool focus_data_on_rebuild = false;

        // The panel ("Cosmetic" or "Data") to focus after a rebuild, once both are
        // drawn (the last-drawn window otherwise wins). A string literal or null.
        const char* pending_panel_focus = nullptr;

        // Requested plot size in logical pixels (> 0 = pending). Written from any
        // thread (Figure::resize()) or the dialog; applied by
        // FigureWindowShell::frame().
        std::atomic<int> pending_plot_w{0};
        std::atomic<int> pending_plot_h{0};
    };

    // The plot view: navigation, selection gesture, hints, events, layout.
    struct PlotViewState {
        // Pan/zoom: left-drag pans and scroll zooms the selected slot only; a drag
        // must start on it and continues if the cursor leaves.
        bool navigate_enabled = false;
        bool resize_grid = false;

        // Click-to-select: the slot under the press (-1 = none), cleared on
        // release. Selection changes on release of a click that stayed in the cell.
        int press_slot = -1;
        int press_key = 0; // selected layer at capture
        int press_twin_x = 0, press_twin_y = 0; // navigation moves every layer
        // Whether the press was on the already-selected cell (only those navigate).
        bool press_on_selected = false;
        // Set by a selecting release, so the double-click completing it doesn't
        // also reset that cell's view.
        bool selected_by_last_click = false;

        // A box zoom being dragged: from the press (x0, y0) to the cursor (x1,
        // y1), plot pixels. `active` from a Shift press on the selected 2D cell
        // to its release or Esc.
        struct BoxDrag {
            bool active = false;
            bool cancelled = false; // Esc: the rest of the press does nothing
            float x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
        };
        BoxDrag box;

        // Back, Forward and Home (Edit menu; the double-click is Home for its cell).
        NavHistory nav;

        // Dragging a grid boundary. Captured at the press (`cols`: between columns;
        // `k`: the track after it), so each frame is computed from the press state.
        struct GridDrag {
            std::uint64_t grid_epoch = 1;
            bool active = false;
            bool cols = true;
            int k = 0;
            float press = 0.0f;
            std::vector<float> w0;
            float len_a = 0.0f, len_b = 0.0f;
            float min_a = 0.0f, min_b = 0.0f;
            float last_a = -1.0f; // the split last pushed, so a still cursor pushes nothing
        };

        GridDrag grid_drag;

        // Where the plot's mouse/scroll/key/resize events go (Figure::connect()),
        // and the window's messages (EventChannel::push_message()).
        // Borrowed from the Figure, which outlives the window thread; null in a
        // test's bare panel. The tracker is what turns frames of input into events.
        EventChannel* events = nullptr;
        PlotEventTracker event_tracker;

        // The hover tooltip toggle (Cosmetic panel's "Hints").
        bool hints_enabled = true;

        // Spatial index for find_hint(), keyed on data_generation.
        HintIndexCache hint_index;

        // The plot's last laid-out size in logical pixels -- what the layout,
        // the panels and a save see. Exception: read from any thread by
        // savefig_png()/savefig_svg().
        std::atomic<int> live_plot_w{0};
        std::atomic<int> live_plot_h{0};

        // The same plot in framebuffer pixels (logical x display scale), for
        // the one thing that has to add window chrome to it: a resize.
        std::atomic<int> live_plot_fb_w{0};
        std::atomic<int> live_plot_fb_h{0};

        // The window's stored layout. fit() is render-thread only; load() is read
        // from any thread (savefig(), size_for_frame()); the panels read it
        // through PlotViewInfo::measure.
        LayoutStore layout;
    };

    // What one slot's auto limits resolved to in a drawn frame (the snapshot only
    // has the declared limits). Was also named ResolvedLimits, like
    // axis_limits.h's: two types under one name broke the one-definition rule,
    // and their std::vector code got merged at link time (heap corruption).
    struct DrawnLimits {
        int slot = 0;
        bool is_3d = false;
        double xmin = 0.0, xmax = 1.0;
        double ymin = 0.0, ymax = 1.0;
        double zmin = 0.0, zmax = 1.0; // 3D only
    };

    // What the plot view learned drawing a frame, returned by PlotView::draw()
    // and read by the other components through FigureContext::view:
    // only a drawn frame knows the live size and the resolved auto limits.
    struct PlotViewInfo {
        // The plot's laid-out size in logical pixels; 0 before the first frame.
        int plot_w = 0;
        int plot_h = 0;

        // The view's stored measurements (PlotViewState::layout); null before
        // its first fit.
        std::shared_ptr<const FigureMeasure> measure;

        // One per slot drawn.
        std::vector<DrawnLimits> resolved;

        const DrawnLimits* resolved_for(int slot) const {
            for (const DrawnLimits& r: resolved)
                if (r.slot == slot) return &r;
            return nullptr;
        }
    };

    // The Cosmetic inspector's scratch: what its widgets bind to between edits.
    struct CosmeticState {
        char title_buf[256]{};
        char xtitle_buf[128]{};
        char ytitle_buf[128]{};

        bool grid_local = false;
        std::vector<Tick> xticks_scratch, yticks_scratch;

        // Each axis' scale and tick format as edited (z: 3D only); a format
        // the check refuses stays in its buffer, marked bad, and is not sent.
        AxisScale xscale_local, yscale_local, zscale_local;
        char xfmt_buf[64]{}, yfmt_buf[64]{}, zfmt_buf[64]{};
        struct SecondaryFields {
            char title[512]{}, format[64]{};
        } secondary_x, secondary_y;
        bool xfmt_bad = false, yfmt_bad = false, zfmt_bad = false;

        // 2D: Axes::set_aspect() as edited, and the Aspect combo's choice
        // (0 Auto, 1 Equal, 2 Ratio), kept apart so Ratio stays chosen at 1.
        AxesAspect aspect2d_local;
        int aspect_mode = 0;

        // Live values for the optional origin_x/origin_y drag boxes; also restores
        // the previous number when a pin is re-ticked.
        double origin_x_scratch = 0.0, origin_y_scratch = 0.0;
        // z is kept with x/y (one control group in the panel).
        double origin_z_scratch = 0.0;

        // Cosmetics sections. Color widgets bind to &<field>.r.
        AxesStyle axes_style_local;
        GridOptions grid_opts_local;
        bool legend_enabled_local = false;
        LegendOptions legend_local;
        FigureLegend figure_legend;
        unsigned long long figure_legend_stamp = 0;
        ColorbarOptions colorbar_local;

        // 3D-only scratch (third axis, box); the shared fields above are reused.
        // The limits and camera are in SlotViewState.
        char ztitle_buf[128]{};
        std::vector<Tick> zticks_scratch;
        Box3DStyle box3d_local;
        BoxAspect aspect_local;

        // Figure-level, seeded once per grid (not per slot).
        std::uint64_t grid_epoch = 1;
        template<class Options>
        struct TitleFields {
            std::string text;
            Options opts;
            unsigned text_id = 0;
        };
        TitleFields<SuptitleOptions> suptitle;
        TitleFields<SharedTitleOptions> supxtitle, supytitle;
        unsigned long long title_generation = 0;
        bool suptitle_synced = false;

        // Layout controls: figure-level, seeded once (re-seeding every frame would
        // fight a drag).
        FigureMargins margins_local;
        Color background_local = {0.93f, 0.93f, 0.93f, 1.0f};
        bool layout_synced = false;

        // The Selection generation the per-slot fields above were seeded at.
        std::uint64_t synced_generation = kNeverSynced;
    };

    // A cell edit the Data panel made on a bound object (DataPanelState::bound),
    // handed to the host instead of applied: the object, and the cell as
    // PlotCellEdit addresses it (`column` 0 = x, 1 = y, then the kind's further
    // columns; a matrix's `element` is row-major; `plane_index` -1 off a plane).
    struct BoundCellEdit {
        ObjectId id = 0;
        PlotKind kind = PlotKind::Line;
        int column = 0;
        std::size_t element = 0;
        double value = 0.0;
        int plane_index = -1;
    };

    // The Data inspector: cell display, and the per-object appearance scratch its
    // tabs edit (re-seeded by pull_data_panel() in panel.cpp).
    struct DataPanelState {
        // Objects whose data the host owns (a studio plot bound to worksheet
        // columns), set by the host. Their tabs say so; a cell edit is returned by
        // draw_data_panel() as a BoundCellEdit, not applied; inserting or removing
        // points, rows or columns is disabled. Appearance edits apply as usual.
        std::vector<ObjectId> bound;
        // What the tab says under its title for a bound object.
        std::string bound_note = "Bound: edits go to its source; rows follow it.";

        bool is_bound(ObjectId id) const {
            if (id == 0) return false;
            for (const ObjectId b: bound) if (b == id) return true;
            return false;
        }

        // Display format for Data-panel cells.
        ValueFormat value_format;

        // Tint Data-panel cells by their column's min/max (see cell_shading.h),
        // with the cached ranges.
        bool shade_cells = true;
        CellShadingCache cell_shading;

        // First matrix column shown when a grid is wider than one table (see
        // kMaxGridCols); shared by all grids and clamped every frame.
        int grid_col_offset = 0;

        // Which bar3d matrix the grid cells edit: false = heights, true = per-bar
        // bases (offered only when the plot has bases).
        bool bar3d_show_bases = false;

        // Scratch buffer for the one name field the Data panel draws per frame;
        // text_field() re-seeds it while inactive.
        char name_buf[128]{};

        // What each appearance copy was seeded from. Separate field stamps let
        // a drag stay ahead of the snapshot when only visible or zorder moved.
        struct Seed {
            ObjectId id = 0;
            unsigned long long opts = 0, refresh = 0, visible = 0, zorder = 0, data_style = 0;
        };

        // One plane's Data-panel tab. Placement takes the place of opts.
        struct PlaneUi {
            PlaneOrientation orient = PlaneOrientation::XY;
            double offset = 0.0;
            Plane2DOptions opts;
            Seed seed;
        };

        std::vector<PlaneUi> planes_local;

        // The 3D kinds' appearance, scratch for the same reason; re-seeded in
        // pull_data_panel() on the same rule (a remove and an add leave the
        // count alone but not the ids).
        std::vector<Bar3DOptions> bars3d_local;
        std::vector<SurfaceOptions> surfaces_local;
        std::vector<Scatter3DOptions> scatter3d_local;
        std::vector<Line3DOptions> line3d_local;
        std::vector<SurfaceTriOptions> surface_tri_local;
        std::vector<IsosurfaceOptions> isosurfaces_local, isosurface_tets_local;
        std::vector<VolumeOptions> volumes_local;
        int opacity_drag = -1, opacity_popup = -1;
        VolumeOpacity opacity_input;
        std::vector<TextStyle> texts_local;
        std::vector<Quiver3DOptions> quiver3d_local;
        std::vector<Seed> scene_seeds;   // kind by kind

        // The 2D kinds' appearance, for a 2D axes' own sheet and for each plane's
        // sheet in 3D; same rule. hint_labels are dropped (an edit keeps the
        // object's own).
        struct SheetStyles {
            std::vector<LineOptions> lines;
            std::vector<ScatterOptions> scatters;
            std::vector<BarOptions> bars;
            std::vector<HeatmapOptions> heatmaps;
            std::vector<ScatterZOptions> scatter_z;
            std::vector<TextStyle> texts;
            std::vector<AxLineOptions> axlines;
            std::vector<AxSpanOptions> axspans;
            std::vector<FillOptions> fills;
            std::vector<QuiverOptions> quivers;
            std::vector<PolyOptions> polys;
            std::vector<CircleOptions> circles;
            std::vector<WedgeOptions> wedges;
            std::vector<HeatmapTriOptions> heatmap_tris;
            std::vector<ContourOptions> contours;
            std::vector<PieOptions> pies;
            std::vector<StackOptions> stacks;
            std::vector<BarStackOptions> bar_stacks;
            std::vector<Seed> seeds;   // kind by kind
        };

        SheetStyles sheet_local;
        std::vector<SheetStyles> plane_sheets_local;

        // The value under a bar-width drag while it is active (the snapshot lags
        // the op by a frame); re-read from the snapshot otherwise. One suffices,
        // since only one drag is active at a time.
        double width_held = 0.0;

        // The open text tab's string and placement while one of its fields is
        // active (the snapshot otherwise), and the string's edit buffer.
        TextContent text_local;
        char text_buf[1024]{};

        // The open circle/wedge tab's numbers and the sloped reference line's, while one
        // of their fields is active (the snapshot otherwise).
        WedgeData shape_local;
        // The open pie tab's table, the same way.
        PieData pie_local;
        AxLineData axline_local;

        // The Selection generation the per-object scratch was seeded at; changed
        // objects re-seed on their own, every frame the panel draws.
        std::uint64_t synced_generation = kNeverSynced;
    };

    // "File > Save" dialog. width/height <= 0 = the Plot panel's live size.
    struct SaveDialogState {
        bool open = false;
        char path_buf[260] = "figure.png";
        int width = 0;
        int height = 0;

        // Whether the save size is the whole figure or the selected plot frame
        // (then converted via figure_size_for_frame()).
        enum class SizeMode { Figure, PlotFrame };

        SizeMode size_mode = SizeMode::Figure;

        // Export bounds (0 = automatic): SvgExportOptions::max_splits and
        // PngExportOptions::peel_layers. Only the current format's field is shown.
        bool vectorize = false;
        int max_splits = 0;
        int peel_layers = 0;

        // Warning from the last save; non-empty opens its window (cleared by OK).
        // failed: the file was not written and warning says why.
        std::string warning;
        bool failed = false;
    };

    // "File > Resize to plot frame" dialog; its request goes to
    // ShellState::pending_plot_w/h.
    struct ResizeDialogState {
        bool open = false;
        int frame_w = 0;
        int frame_h = 0;
    };

    // "File > Export Style..." / "Import Style..." dialog: one window, two modes.
    struct StyleDialogState {
        bool open = false;
        bool importing = false;
        char path_buf[260] = "style.yaml";

        // Export: Style (looks) or State (looks and titles, limits, ticks).
        bool with_state = false;

        // The cell it is about, or -1: the whole figure (export) / the whole
        // file (import).
        int cell = -1;

        // The last attempt's outcome, shown in the dialog until the next one.
        // failed: nothing was written/applied and `message` says why.
        std::string message;
        bool failed = false;
        std::vector<std::string> issues;
    };

    // The library window's state: its shell's own
    // plus that of the components it hosts, for the one figure it shows. Lives in
    // Figure::Impl, not in FigureWindowShell: other threads read its atomics and
    // LayoutStore (Figure::resize(), savefig()), and it outlives a window (a
    // second show() keeps the selection and the inspectors' scratch).
    struct FigureWindowState {
        Selection         selection;
        SlotViewState     slot_view;
        ShellState        shell;
        PlotViewState     plot;
        CosmeticState     cosmetic;
        DataPanelState    data;
        SaveDialogState   save;
        ResizeDialogState resize;
        StyleDialogState  style;

        // The plot view's output from its last frame, kept by the shell for
        // FigureContext::view (the menu, drawn before the view, sees the
        // previous frame's).
        PlotViewInfo      plot_info;

        // The figure's id for ImGui::PushID (FigureContext::figure_id); set once
        // by Figure::Impl.
        std::uint64_t     figure_id = 0;
    };
} // namespace sextant
