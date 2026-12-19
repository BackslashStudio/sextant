#pragma once
// What a GUI-kit component gets to draw one figure: the snapshot,
// the edit channel, and the state shared by every component bound to that
// figure. A component's own state (CosmeticState, DataPanelState, ...) is
// passed beside it, owned by whoever hosts the component.
#include "panel_state.h"
#include <cstdint>

namespace sextant {
    struct FigureSnapshot;
    struct FigureAxesSnapshot;
    class FigureEditBox;

    struct FigureContext {
        const FigureSnapshot& snap;
        FigureEditBox&        edits;
        Selection&            selection;
        // Shared per figure; reach it through slot_view(), never directly.
        SlotViewState&        slot_view_state;
        // What the plot view showing this figure returned from its last frame
        // (resolved auto limits, the live plot size, its measurements); null
        // when none is on screen.
        const PlotViewInfo*   view;
        // For ImGui::PushID around each window's contents, so two figures'
        // widgets never share ids. Pushed as an int: a process-wide counter.
        std::uint64_t         figure_id;
    };

    // The selected slot's axes, after normalizing the selection to an existing
    // slot (the first one if it names none; a change bumps the generation).
    // Null when the figure has no axes.
    const FigureAxesSnapshot* normalize_selection(Selection& sel, const FigureSnapshot& fsnap);

    // The selected layer's 2D axes in `fa` (its own, or a twin; see
    // Selection::layer), null for a 3D cell. normalize_selection() has made
    // the layer one `fa` has.
    const RenderSnapshot* selected_layer(const Selection& sel, const FigureAxesSnapshot& fa);

    // The shared slot view, re-seeded from the selected slot if the selection has
    // moved since, and otherwise following the limits and camera the program set
    // since. Every reader and writer goes through here, so a slot change re-seeds
    // before anything writes, whichever panels are drawn.
    SlotViewState& slot_view(FigureContext& ctx);

    // The Data inspector's pull: refresh scratch on selection or identity
    // changes, program setters, style imports and undo/redo, keeping other
    // drags intact.
    void pull_data_panel(DataPanelState& st, const Selection& sel, const FigureAxesSnapshot& fa);

    // The measurements a plot view laid out with (`view`, from its last frame), or
    // a fresh measure before its first frame or with no view: what a save or a
    // frame-to-figure size conversion must match the screen with.
    std::shared_ptr<const FigureMeasure> on_screen_measure(const PlotViewInfo* view,
                                                           const FigureSnapshot& fsnap);

    // ImGui::PushID for a figure's widgets (see FigureContext::figure_id).
    void push_figure_id(std::uint64_t figure_id);
} // namespace sextant
