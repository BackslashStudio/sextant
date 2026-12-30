#include "sextant/figure.h"
#include "figure_impl.h"
#include "figure_image.h"
#include "axes_rect.h"
#include "axes_impl.h"
#include "axes3d_impl.h"
#include "window_thread.h"
#include "window_registry.h"
#include "window_broker.h"
#include "event_channel.h"
#include "snapshot_box.h"
#include "edit_box.h"
#include "figure_edits.h"
#include "figure_export.h"
#include "read_back.h"
#include "widgets/panel.h"
#include "widgets/panel_state.h"
#include "renderer/gl_context.h"
#include "renderer/render_device.h"
#include "renderer/data_renderer.h"
#include "renderer/figure_layout.h"
#include "widgets/figure_window_shell.h"
#include "platform/platform.h"
#include "messages.h"
#include "rich_text.h"
#include "output/file_write.h"
#include "output/png_writer.h"
#include <algorithm>
#include <future>
#include <iostream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <atomic>
#include <chrono>
#include <cmath>
#include <thread>
#include <unordered_set>

namespace sextant {

namespace {

// Pass the export's warning to the message handler, so a caller who ignores
// SvgSaveReport still hears about misordering, fallback and ignored rules.
void warn_if_inexact(std::string_view path, const SvgSaveReport& r) {
    if (r.warning.empty()) return;
    emit_message(std::string(path) + ": " + r.warning);
}

// Share groups (Axes::sharex()) on the snapshot: copying one member's shared
// fields to the rest. Twins are members like any other (Axes::twinx()).
void sync_snapshot_groups(FigureSnapshot& fs, const RenderSnapshot& src) {
    fs.for_each2d([&](int, RenderSnapshot& s) {
        if (&s == &src) return;
        if (src.xshare && s.xshare == src.xshare) copy_shared_x(s, src);
        if (src.yshare && s.yshare == src.yshare) copy_shared_y(s, src);
    });
}

} // namespace

void Axes::Impl::apply_shared_edit(const AxesEdit& e) {
    apply_axes_edit(*this, e);
    sync_shared_x();
    sync_shared_y();
}
ScaledAxes Axes::Impl::replay_shared_edit(const AxesEdit& e) {
    AxesEdit undo;
    apply_axes_edit(*this, e, &undo, ScaleLimits::Keep);
    sync_shared_x();
    sync_shared_y();
    return ScaledAxes::written(undo);
}

// -------------------------------------------------------------------------
// Figure::Impl (declared in figure_impl.h)
// -------------------------------------------------------------------------
void Figure::Impl::mark_closed() {
    // Once per show(). The Close event is queued before `open` reads false,
    // so a wait that sees the window closed and then drains delivers it.
    if (registered.exchange(false)) {
        Event e;
        e.kind = EventKind::Close;
        events->push(std::move(e));
        open.store(false);
        unregister_open_window();
    } else {
        open.store(false);
    }
}

Figure::Impl::Slot* Figure::Impl::find_or_reserve_slot(const char* who, int rows, int cols,
                                                       int first, int last) {
    const std::string w(who);
    if (rows <= 0 || cols <= 0)
        throw std::invalid_argument(w + ": rows/cols must be positive");
    constexpr int grid_limit = 1 << 20;
    if (static_cast<long long>(rows) * cols >= grid_limit)
        throw std::invalid_argument(w + ": a grid has fewer than "
                                    + std::to_string(grid_limit) + " cells");
    if (first < 1 || first > rows * cols || last < 1 || last > rows * cols)
        throw std::invalid_argument(w + ": index out of range");

    // All slots share one grid shape (including the implicit 1x1 from
    // axes()), so overlap can be checked cell by cell.
    const Shape g = grid_shape();
    if (g.rows != 0 && (g.rows != rows || g.cols != cols))
        throw std::invalid_argument(
            w + ": rows/cols must be consistent across calls on the same Figure");
    if (g.rows == 0) check_ratios_for_shape(w, rows, cols);

    const AxesSlot req{ rows, cols, first, last };
    if (req.row1() < req.row0() || req.col1() < req.col0())
        throw std::invalid_argument(
            w + ": a span's last cell must be at or below and right of its first ("
            + describe(first, last) + ")");

    for (auto& s : slots) {
        if (s.index < 0) continue;
        if (s.index == first && s.last == last) return &s;   // the same request again
        const AxesSlot have{ s.rows, s.cols, s.index, s.last };
        const bool disjoint = req.row1() < have.row0() || have.row1() < req.row0()
                           || req.col1() < have.col0() || have.col1() < req.col0();
        if (!disjoint)
            throw std::invalid_argument(
                w + ": " + describe(first, last)
                + (first == last ? " overlaps" : " overlap") + " the subplot at "
                + describe(s.index, s.last));
    }
    return nullptr;
}

template <class A>
std::shared_ptr<A> Figure::Impl::add_impl(const char* who, const char* other,
                                          int rows, int cols, int first, int last) {
    if (Slot* s = find_or_reserve_slot(who, rows, cols, first, last)) {
        auto p = std::get_if<std::shared_ptr<A>>(&s->axes);
        // A cell holding the other kind throws rather than being replaced.
        if (s->aspolar())
            throw std::invalid_argument(
                std::string(who) + ": " + describe(first, last)
                + (first == last ? " already holds a " : " already hold a ")
                + "polar axes");
        if (!p)
            throw std::invalid_argument(
                std::string(who) + ": " + describe(first, last)
                + (first == last ? " already holds a " : " already hold a ")
                + other + " axes");
        return *p;
    }
    return make_cell<A>(rows, cols, first, last);
}

template <class A>
std::shared_ptr<A> Figure::Impl::make_cell(int rows, int cols, int first, int last,
                                          std::optional<AxesRect> rect, CellId parent) {
    if (rect) check_axes_rect(*rect);
    auto ax = std::shared_ptr<A>(new A());
    auto& state = [&]() -> auto& {
        if constexpr (std::is_same_v<A, PolarAxes>) return ax->d->sheet;
        else return *ax->d;
    }();
    state.mathtext = opts.mathtext;
    state.figure = figure;
    state.cell_id = allocate_cell_id();
    state.rect = rect;
    if constexpr (!std::is_same_v<A, Axes3D>) state.owner = window_state.figure_id;
    if constexpr (std::is_same_v<A, Axes>) state.next_twin_key = next_twin_key;
    slots.push_back({rows, cols, first, last, ax, parent});
    if (!rect) grid = {rows, cols};
    return ax;
}

std::shared_ptr<Axes> Figure::Impl::add_subplot_impl(int rows, int cols, int first, int last) {
    return add_impl<Axes>("Figure::add_subplot", "3D", rows, cols, first, last);
}
std::shared_ptr<Axes3D> Figure::Impl::add_subplot3d_impl(int rows, int cols, int first, int last) {
    return add_impl<Axes3D>("Figure::add_subplot3d", "2D", rows, cols, first, last);
}
std::shared_ptr<PolarAxes> Figure::Impl::add_subplot_polar_impl(int rows, int cols, int first, int last) {
    const char* who = "Figure::add_subplot_polar";
    if (Slot* s = find_or_reserve_slot(who, rows, cols, first, last)) {
        if (auto p = std::get_if<std::shared_ptr<PolarAxes>>(&s->axes)) return *p;
        throw std::invalid_argument(
            std::string(who) + ": " + describe(first, last)
            + (first == last ? " already holds a " : " already hold a ")
            + (s->as3d() ? "3D" : "2D") + " axes");
    }
    return make_cell<PolarAxes>(rows, cols, first, last);
}

FigureSnapshot Figure::Impl::build_figure_snapshot() const {
    FigureSnapshot fs;
    fs.grid_epoch = grid_epoch;
    fs.grid_rows = grid.rows;
    fs.grid_cols = grid.cols;
    // Rebuilt from live Axes::Impl, so bump both generations.
    fs.generation      = next_snapshot_generation();
    fs.data_generation = next_snapshot_generation();
    // refresh() always triggers a layout refit.
    fs.layout_generation = next_snapshot_generation();
    fs.col_gap = opts.subplot_col_gap;
    fs.row_gap = opts.subplot_row_gap;
    fs.spacing = spacing;
    fs.margins       = opts.margins;
    fs.mathtext      = opts.mathtext;
    fs.math_font     = math_font;
    fs.background    = opts.background;
    fs.pick_radius   = opts.pick_radius;
    fs.col_ratios    = col_ratios;
    fs.row_ratios    = row_ratios;
    fs.suptitle      = suptitle_text;
    fs.suptitle_opts = suptitle_opts;
    fs.shared_titles = shared_titles;
    fs.legend = legend;
    fs.texts = texts;
    fs.images = images;
    fs.stamps        = stamps;
    fs.axes.reserve(slots.size());
    for (const auto& s : slots) {
        const AxesSlot slot = s.address();
        if (const Axes3D* a3 = s.as3d()) {
            fs.axes.push_back({ slot, a3->d->build_snapshot() });
            continue;
        }
        if (const PolarImpl* p = polar_impl(s)) {
            fs.axes.push_back({ slot, p->build_snapshot() });
            continue;
        }
        const Axes::Impl& d2 = *s.as2d()->d;
        FigureAxesSnapshot fa{ slot, d2.build_snapshot() };
        if (d2.twin_x) fa.twins.push_back({ kLayerTwinX, d2.twin_x->d->build_snapshot() });
        if (d2.twin_y) fa.twins.push_back({ kLayerTwinY, d2.twin_y->d->build_snapshot() });
        fs.axes.push_back(std::move(fa));
    }
    return fs;
}

void Figure::Impl::fold_ratios(const std::optional<std::vector<float>>& cols,
                               const std::optional<std::vector<float>>& rows) {
    const Shape g = grid_shape();
    const auto fits = [](const std::vector<float>& r, int n) {
        if (r.empty()) return true;
        if (static_cast<int>(r.size()) != n) return false;
        for (float x : r) if (!std::isfinite(x) || x <= 0.0f) return false;
        return true;
    };
    if (cols && g.cols > 0 && fits(*cols, g.cols)) col_ratios = *cols;
    if (rows && g.rows > 0 && fits(*rows, g.rows)) row_ratios = *rows;
}

void Figure::Impl::apply_figure_level(const FigureEdits& e) {
    apply_figure_edits(e, stamps, suptitle_text, suptitle_opts, opts.margins,
                       opts.background, opts.subplot_col_gap, opts.subplot_row_gap, nullptr, &spacing,
                       &legend, &texts, &shared_titles, &images);
}

void Figure::Impl::apply_layout(const FigureEdits& f) {
    for (const auto& [id, e] : f.cells) {
        if (id <= 0) continue;
        if (auto* a = find_slot_impl(id)) apply_cell_edit(*a, e);
        else if (auto* a3 = find_slot_impl3d(id)) apply_cell_edit(*a3, e);
    }
    apply_figure_level(f);
}

void Figure::Impl::replay_journal() {
    // Journal first: those ops were applied on the render thread before
    // anything still pending, and order matters for structural ops.
    if (auto journal = edit_box.take_journal()) {
        for (const auto& [idx, ops] : journal->per_axes) {
            if (Axes::Impl* d2 = find_slot_impl(idx))
                apply_plot_data_ops(*d2, ops);
            else if (Axes3D::Impl* d3 = find_slot_impl3d(idx))
                apply_plot_data_ops(*d3, ops);   // routed to the named plane
        }
        for (const auto& [idx, t] : journal->titles) {
            if (Axes::Impl* d2 = find_slot_impl(idx))
                apply_title_edits(*d2, t);
            else if (Axes3D::Impl* d3 = find_slot_impl3d(idx))
                apply_title_edits(*d3, t);
        }
        for (const auto& [idx, l] : journal->limits) {
            if (Axes::Impl* d2 = find_slot_impl(idx)) {
                apply_limit_edits(*d2, l);
                d2->sync_shared_x();
                d2->sync_shared_y();
            }
            else if (Axes3D::Impl* d3 = find_slot_impl3d(idx))
                apply_limit_edits(*d3, l);
        }
        for (const auto& [idx, c] : journal->cameras)
            if (Axes3D::Impl* d3 = find_slot_impl3d(idx))
                if (d3->camera_stamp <= c.seen) d3->camera = c.camera;
        // The style lane holds no titles, limits, camera or ops, so the
        // whole-edit appliers apply just its styles. Its scales keep the set
        // limits (the limit lane above carried their resets, in order); on an
        // axis whose scale was written, what the final scale still can't place
        // turns auto at the end.
        std::vector<std::pair<Axes::Impl*, ScaledAxes>> scaled2d;
        std::vector<std::pair<Axes3D::Impl*, ScaledAxes>> scaled3d;
        for (const auto& [idx, e] : journal->styles) {
            if (Axes::Impl* d2 = find_slot_impl(idx))
                if (const ScaledAxes s = d2->replay_shared_edit(e); s.any()) scaled2d.emplace_back(d2, s);
            if (PolarImpl* p = find_slot_polar(idx)) apply_polar_edit(*p, e);
        }
        for (const auto& [idx, e] : journal->styles3d)
            if (Axes3D::Impl* d3 = find_slot_impl3d(idx)) {
                AxesEdit3D undo;
                apply_axes3d_edit(*d3, e, &undo, ScaleLimits::Keep);
                if (const ScaledAxes s = ScaledAxes::written(undo); s.any()) scaled3d.emplace_back(d3, s);
            }
        for (auto [d2, s] : scaled2d) {
            drop_unplaceable_limits(*d2, s);
            d2->sync_shared_x();
            d2->sync_shared_y();
        }
        for (auto [d3, s] : scaled3d) drop_unplaceable_limits(*d3, s);
        apply_layout(journal->figure);
        fold_ratios(journal->col_ratios, journal->row_ratios);
    }
}

void Figure::Impl::apply_edits_and_publish() {
    replay_journal();
    if (auto edits = edit_box.load_and_clear()) {
        for (const auto& [idx, e] : edits->per_axes) {
            if (Axes::Impl* d2 = find_slot_impl(idx)) d2->apply_shared_edit(e);
            if (PolarImpl* p = find_slot_polar(idx)) apply_polar_edit(*p, e);
        }
        for (const auto& [idx, e] : edits->per_axes3d)
            if (Axes3D::Impl* d3 = find_slot_impl3d(idx)) apply_axes3d_edit(*d3, e);
        // Figure-level, outside the per-axes loop.
        apply_layout(*edits);
        fold_ratios(edits->col_ratios, edits->row_ratios);
    }
    snapshot_box.store(std::make_shared<const FigureSnapshot>(build_figure_snapshot()));
}

void Figure::Impl::apply_panel_edits_to_snapshot(FigureEdits* inv) {
    FigureEditBox::DrainMark mark;
    auto edits = edit_box.load_and_clear(mark);
    if (!edits) return;
    for (;;) {
        auto prev = snapshot_box.load();
        if (!prev) {
            edit_box.journal(*edits, JournalViews{}, mark);
            return;
        }
        if (edits->grid_epoch != prev->grid_epoch) return;
        FigureEdits undo;
        JournalViews views;
        auto next = patched(*prev, *edits, inv ? &undo : nullptr, &views);
        if (snapshot_box.compare_and_store(prev, std::move(next),
                                           [&] { edit_box.journal(*edits, views, mark); })) {
            if (inv) *inv = std::move(undo);
            return;
        }
        // A caller publish came in between: patch that one.
    }
}

std::shared_ptr<FigureSnapshot> Figure::Impl::patched(const FigureSnapshot& prev, const FigureEdits& edits,
                                                      FigureEdits* inv, JournalViews* views) const {
    if (inv) inv->grid_epoch = prev.grid_epoch;
    // Shares plot buffers (CowVec); apply_plot_data_ops() clones on write.
    auto next = std::make_shared<FigureSnapshot>(prev);
    // New content, so a new generation.
    next->generation = next_snapshot_generation();

    // Bump data_generation only for data ops, so pan/zoom keeps the caches.
    bool data_changed = false;
    for (const auto& [idx, e] : edits.per_axes)
        if (!e.plot_ops.empty()) { data_changed = true; break; }
    if (!data_changed)
        for (const auto& [idx, e] : edits.per_axes3d)
            if (!e.plot_ops.empty()) { data_changed = true; break; }
    if (data_changed) next->data_generation = next_snapshot_generation();
    bool relayout = !is_navigation_only(edits);
    for (const auto& [idx, e] : edits.per_axes)
        if (const RenderSnapshotPolar* p = prev.findpolar(idx); p && polar_relayouts(e, *p)) relayout = true;
    if (relayout) next->layout_generation = next_snapshot_generation();

    for (const auto& [idx, e] : edits.per_axes) {
        // Its view first: the journal reads what this patch reads.
        if (views) views->per_axes.push_back(FigureEditBox::journal_view(idx, e, *next));
        // A 3D slot is addressed on the other lane.
        RenderSnapshot* sp = next->find2d(idx);
        if (!sp) continue;
        AxesEdit undo;
        apply_axes_edit(*sp, e, inv ? &undo : nullptr);
        if (RenderSnapshotPolar* p = next->findpolar(idx)) apply_polar_edit(*p, e, inv ? &undo : nullptr);
        // The group follows; the inverse, applied to this axes, brings it back the same way.
        sync_snapshot_groups(*next, *sp);
        if (inv && !axes_edit_empty(undo)) inv->per_axes.push_back({idx, std::move(undo)});
    }

    for (const auto& [idx, e] : edits.per_axes3d) {
        if (views) views->per_axes3d.push_back(FigureEditBox::journal_view(idx, e, *next));
        if (RenderSnapshot3D* s3 = next->find3d(idx)) {
            AxesEdit3D undo;
            apply_axes3d_edit(*s3, e, inv ? &undo : nullptr);
            if (inv && !axes_edit_empty(undo))
                inv->per_axes3d.push_back({idx, std::move(undo)});
        }
    }
    // Figure-level edits, patched on the snapshot (also applied in
    // apply_edits_and_publish()) so they take effect without refresh().
    apply_figure_edits(edits, next->stamps, next->suptitle, next->suptitle_opts,
                       next->margins, next->background, next->col_gap, next->row_gap, inv, &next->spacing,
                       &next->legend, &next->texts, &next->shared_titles, &next->images);
    for (auto& a : next->axes) {
        const auto* edit = edits.find_cell_edit(a.slot.cell_id);
        if (!edit) continue;
        CellEdit undo;
        apply_cell_edit(a.slot, *edit, inv ? &undo : nullptr);
        if (inv && (undo.rect || undo.zorder)) inv->cells.emplace_back(a.slot.cell_id, undo);
    }
    if (edits.col_ratios) {
        if (inv) inv->col_ratios = next->col_ratios;
        next->col_ratios = *edits.col_ratios;
    }
    if (edits.row_ratios) {
        if (inv) inv->row_ratios = next->row_ratios;
        next->row_ratios = *edits.row_ratios;
    }
    // Undo runs the batch backwards: an edit on a shared axis may change what
    // a later one found (and recorded), so the later inverse goes first.
    if (inv) {
        std::reverse(inv->per_axes.begin(), inv->per_axes.end());
        std::reverse(inv->per_axes3d.begin(), inv->per_axes3d.end());
    }
    return next;
}

std::shared_ptr<const FigureSnapshot> Figure::Impl::begin_panel_frame(FigureEdits* inv) {
    apply_panel_edits_to_snapshot(inv);
    auto snap = snapshot_box.load();
    // Panel edits pushed this frame record this snapshot's stamps.
    edit_box.set_drawn(snap);
    return snap;
}

// Host-driven figures need a fresh snapshot after a structural change,
// including a twin added directly through Axes between frames.
void Figure::Impl::ensure_host_snapshot() {
    ensure_any_axes();
    const auto snap = snapshot_box.load();
    if (snap && snap->grid_epoch == grid_epoch && snap->axes.size() == slots.size()) {
        std::size_t i = 0;
        std::shared_ptr<FigureSnapshot> moved;
        for (; i < slots.size(); ++i) {
            const auto s = slots[i].address();
            const auto& old = snap->axes[i].slot;
            if (s.cell_id != old.cell_id || s.twin_x != old.twin_x || s.twin_y != old.twin_y) break;
            // A removed or replaced edge invalidates the host's drawn controls
            // even when the cell and its twins are unchanged.
            if (const Axes* a = slots[i].as2d()) {
                const auto* drawn = snap->axes[i].snap2d();
                const auto changed = [&](bool x) {
                    const auto* now = a->d->secondary_at(x);
                    const auto* prev = drawn ? drawn->secondary_at(x) : nullptr;
                    return now && prev ? now->id != prev->id : now != prev;
                };
                if (!drawn) break;
                if (changed(true) || changed(false)) {
                    // Keep drawn edits on surviving identities. A full publish
                    // here would drain pending edits before inverse capture.
                    if (!moved) moved = std::make_shared<FigureSnapshot>(*snap);
                    auto& edges = moved->axes[i].snap2d()->secondary;
                    edges.clear();
                    for (bool x : {true, false})
                        if (const auto* now = a->d->secondary_at(x))
                            edges.push_back(changed(x) ? *now : *drawn->secondary_at(x));
                }
            }
            // Until journal replay, the snapshot (not the live axes) owns
            // panel changes. Only replace fields explicitly set since then.
            const bool rect = s.cell_stamps.rect != old.cell_stamps.rect;
            const bool order = s.cell_stamps.zorder != old.cell_stamps.zorder;
            if (rect || order) {
                if (!moved) moved = std::make_shared<FigureSnapshot>(*snap);
                auto& slot = moved->axes[i].slot;
                if (rect) slot.rect = s.rect;
                if (order) slot.cell_zorder = s.cell_zorder;
                slot.cell_stamps = s.cell_stamps;
            }
        }
        if (i == slots.size()) {
            // Retain journal cosmetics on surviving IDs, including when
            // removing an earlier object shifts their indices.
            const auto sync = [&]<class T>(const std::vector<T>& plots, std::vector<T> FigureSnapshot::*member) {
                const auto& prev = (*snap).*member;
                if (std::ranges::equal(plots, prev,
                    [](const auto& a, const auto& b) {
                        return a.id == b.id && a.data_stamp == b.data_stamp && a.opts_stamp <= b.opts_stamp
                            && a.visible_stamp == b.visible_stamp && a.zorder_stamp == b.zorder_stamp;
                    })) return;
                if (!moved) moved = std::make_shared<FigureSnapshot>(*snap);
                (*moved).*member = plots;
                for (auto& t : (*moved).*member) {
                    const auto old = std::ranges::find(prev, t.id, &T::id);
                    if (old == prev.end() || t.opts_stamp > old->opts_stamp) continue;
                    auto appearance = old->opts;
                    if constexpr (std::is_same_v<T, FigureImagePlot>)
                        figure_image::reconcile(appearance, *t.data, t.opts);
                    if (t.visible_stamp > old->visible_stamp) appearance.visible = t.opts.visible;
                    if (t.zorder_stamp > old->zorder_stamp) appearance.zorder = t.opts.zorder;
                    t.opts = appearance;
                    t.opts_stamp = old->opts_stamp;
                    t.refresh_stamp = old->refresh_stamp;
                    t.order_import = old->order_import;
                }
            };
            sync(texts, &FigureSnapshot::texts);
            sync(images, &FigureSnapshot::images);
            // Placement and stacking reuse cached measurements and data. Do
            // not drain the edit box: begin_panel_frame captures the inverse.
            if (moved) {
                moved->generation = next_snapshot_generation();
                snapshot_box.store(std::move(moved));
            }
            return;
        }
    }
    apply_edits_and_publish();
}

std::shared_ptr<const FigureSnapshot> Figure::Impl::host_frame(FigureEdits* inverse) {
    if (open.load())
        throw std::logic_error(
            "Figure::Impl::host_frame(): the figure is shown, and its window thread "
            "drives it (close() it first)");
    ensure_host_snapshot();
    if (inverse) *inverse = FigureEdits{};
    return begin_panel_frame(inverse);
}

FigureEdits Figure::Impl::apply_edits(FigureEdits edits) {
    if (open.load())
        throw std::logic_error(
            "Figure::Impl::apply_edits(): the figure is shown, and its window thread "
            "drives it (close() it first)");
    ensure_host_snapshot();
    FigureEdits inv;
    if (edits.empty() || (edits.grid_epoch && edits.grid_epoch != grid_epoch)) return inv;
    // The host's thread drives the figure: nothing publishes in between.
    const auto prev = snapshot_box.load();
    stamp_figure_edits(edits, *prev);
    JournalViews views;
    auto next = patched(*prev, edits, &inv, &views);
    edit_box.journal(edits, views);
    snapshot_box.store(std::move(next));
    return inv;
}

std::shared_ptr<const FigureMeasure> Figure::Impl::on_screen_measure() const {
    return open.load() ? window_state.plot.layout.load() : nullptr;
}

void Figure::Impl::resolve_live_save_size(Figure& fig, int& w, int& h) {
    if (!open.load()) fig.show(false);
    if (w > 0 && h > 0) return;

    using namespace std::chrono;
    const auto deadline = steady_clock::now() + milliseconds(1000);
    while (window_state.plot.live_plot_w.load(std::memory_order_relaxed) == 0 &&
           steady_clock::now() < deadline) {
        std::this_thread::sleep_for(milliseconds(2));
    }
    if (w <= 0) w = window_state.plot.live_plot_w.load(std::memory_order_relaxed);
    if (h <= 0) h = window_state.plot.live_plot_h.load(std::memory_order_relaxed);
    if (w <= 0) w = opts.width;   // window closed again / never rendered a frame
    if (h <= 0) h = opts.height;
}

std::optional<RgbaImage> Figure::Impl::render_via_window(WindowThread::ExportDraw draw) {
    if (!open.load() || !window_thread) return std::nullopt;
    auto fut = window_thread->submit_rgba_export([this, draw = std::move(draw)](RenderDevice& dev, DataRenderer& data) {
        data.set_window_events(events.get());
        return draw(dev, data);
    });
    // On macOS the render thread can need the main run loop even for a GL
    // draw. Keep it moving without dispatching figure callbacks mid-export.
    // The draw borrows the caller's snapshot: a pump that throws keeps
    // pumping until the job is done, then rethrows the first error.
    if (pump_runs_here()) {
        std::exception_ptr pump_error;
        while (fut.wait_for(std::chrono::milliseconds(1)) != std::future_status::ready) {
            try {
                pump_windows(0.0);
            } catch (...) {
                if (!pump_error) pump_error = std::current_exception();
            }
        }
        if (pump_error) std::rethrow_exception(pump_error);
    }
    WindowThread::ExportResult r = fut.get();
    if (!r.serviced) return std::nullopt;
    if (r.error) std::rethrow_exception(r.error);
    if (export_test_probe) {
        ++export_test_probe->window_draws;
        window_thread->stop();
    }
    return std::move(r.image);
}

float Figure::Impl::png_scale(const PngExportOptions& o) const {
    if (!std::isfinite(o.dpi) || o.dpi < 0.0f)
        throw std::invalid_argument("Figure: PngExportOptions::dpi must be 0 "
                                    "(the figure's) or finite and positive");
    return (o.dpi > 0.0f ? o.dpi : opts.dpi) / 96.0f;
}

RgbaImage Figure::Impl::render_rgba(int peel_layers, float scale, int w, int h) {
    ensure_any_axes();
    const FigureSnapshot fsnap = build_figure_snapshot();
    const auto on_screen = on_screen_measure();
    const auto draw = [&fsnap, w, h, ss = opts.supersample, peel_layers, on_screen, scale]
                      (RenderDevice& dev, DataRenderer& data) {
        return render_figure_rgba(dev, data, fsnap, w, h, ss, peel_layers, on_screen.get(), scale);
    };
    if (auto img = render_via_window(draw)) return std::move(*img);

    return render_headless(draw);
}

SvgRender Figure::Impl::render_svg(const SvgExportOptions& o, int w, int h) {
    ensure_any_axes();
    const FigureSnapshot fsnap = build_figure_snapshot();
    const auto on_screen = on_screen_measure();
    // Acquire GL lazily: a 2D or all-vector document never touches it.
    SvgRasterContext raster;
    raster.dpi = opts.dpi;
    for (const auto& slot : slots) raster.axes.push_back(slot.as3d());
    raster.batch = [this, ss = opts.supersample](const SvgRasterContext::Batch& batch) {
        if (open.load() && window_thread) {
            bool unserved = false;
            batch([&](const RenderSnapshot3D& group, const Projector3D& proj, SvgRasterTarget target, float dpi, bool last) {
                auto img = render_via_window([&](RenderDevice&, DataRenderer& data) {
                    // The window's export renderer persists across documents.
                    // Retire meshes once, not between groups of the same SVG.
                    RgbaImage image;
                    try {
                        image = render_svg_group(data, group, proj, target, dpi, ss);
                    } catch (...) {
                        data.end_frame();
                        throw;
                    }
                    if (last || image.pixels.empty()) data.end_frame();
                    return image;
                });
                if (img) return std::move(*img);
                unserved = true;
                return RgbaImage{};
            });
            // A serviced but empty image means vector fallback, not a retry.
            if (!unserved) return;
        }
        // One headless session for all groups the window didn't serve.
        render_headless([&](RenderDevice&, DataRenderer& data) {
            batch([&](const RenderSnapshot3D& group, const Projector3D& proj, SvgRasterTarget target, float dpi, bool) {
                return render_svg_group(data, group, proj, target, dpi, ss);
            });
            return RgbaImage{};
        }, true);
    };
    SvgRender r;
    r.svg = render_figure_svg(fsnap, w, h, o, &r.report, on_screen.get(), raster);
    return r;
}

Figure::Figure(FigureOptions opts) : d(std::make_unique<Impl>()) {
    // Process-unique, for ImGui::PushID: two figures' widgets never share ids.
    static std::atomic<std::uint64_t> s_next_figure_id{1};
    d->window_state.figure_id = s_next_figure_id.fetch_add(1, std::memory_order_relaxed);
    d->window_state.plot.navigate_enabled = opts.navigate;
    if (!std::isfinite(opts.dpi) || opts.dpi <= 0.0f)
        throw std::invalid_argument("Figure: FigureOptions::dpi must be finite and positive");
    if (!std::isfinite(opts.pick_radius) || opts.pick_radius < 0.0f)
        throw std::invalid_argument("Figure: FigureOptions::pick_radius must be finite and >= 0");
    d->opts = std::move(opts);
        // Normalize supersample once here.
    d->opts.supersample = std::clamp(d->opts.supersample, 1, kMaxSupersample);
    std::string message;
    d->math_font = resolve_math_font(d->opts.math_fontset, d->opts.math_font_path, message);
    if (!message.empty()) emit_message("Figure: " + message);
}

Figure::~Figure() {
    close();
}

std::shared_ptr<Figure> Figure::create(FigureOptions opts) {
    auto fig = std::shared_ptr<Figure>(new Figure(std::move(opts)));
    fig->d->figure = fig;
    return fig;
}

std::shared_ptr<Axes> Figure::axes() {
    return d->get_or_create_axes();
}

std::shared_ptr<Axes> Figure::add_axes(AxesRect rect) {
    return d->make_cell<Axes>(0, 0, -1, -1, rect);
}
std::shared_ptr<Axes3D> Figure::add_axes3d(AxesRect rect) {
    return d->make_cell<Axes3D>(0, 0, -1, -1, rect);
}
std::shared_ptr<PolarAxes> Figure::add_axes_polar(AxesRect rect) {
    return d->make_cell<PolarAxes>(0, 0, -1, -1, rect);
}

std::vector<ObjectId> detail::CellAccess::indicator_ids(const Axes& a) {
    std::vector<ObjectId> ids;
    for (const auto& indicator : a.d->indicators) ids.push_back(indicator.id);
    return ids;
}

static Range sampling_limits(const Axes& a, bool x, const auto& impl, const auto* figure) {
    // xlim()/ylim() deliberately report the limits before Datalim widens
    // them. Sample the current frame, before attaching the new decoration.
    if (impl.aspect.datalim()) {
        if (figure) {
            const auto& d = *figure;
            const auto snap = d.build_figure_snapshot();
            const auto screen = d.on_screen_measure();
            int w = screen ? d.window_state.plot.live_plot_w.load() : 0;
            int h = screen ? d.window_state.plot.live_plot_h.load() : 0;
            d.default_size(w, h);
            const auto layout = compute_figure_layout(snap, measure_figure(snap, screen.get()), w, h);
            for (const auto& cell : layout.cells) {
                if (cell.slot.cell_id != impl.cell_id) continue;
                const auto& t = cell.tr;
                return x ? Range{t.xmin, t.xmax} : Range{t.ymin, t.ymax};
            }
        }
    }
    return x ? a.xlim() : a.ylim();
}

std::tuple<Range, Scale, ScaleOptions> detail::CellAccess::sampling_view(const Axes& a, bool x, bool limits) {
    // A conversion is frozen once. Fold in already drawn navigation and
    // scale edits using refresh's setter-stamp rules before taking that view.
    const auto fig = a.d->figure.lock();
    auto* d = fig ? fig->d.get() : nullptr;
    // Leave pending edits for the panel frame that captures their undo.
    if (d) d->replay_journal();
    const auto& s = x ? a.d->xscale : a.d->yscale;
    const Range domain = limits ? sampling_limits(a, x, *a.d, d) : Range{};
    return {domain, s.kind, ScaleOptions{s.base, s.linthresh, s.linscale}};
}

bool detail::CellAccess::attached(const Axes& a) { return !a.d->cell().figure.expired(); }
bool detail::CellAccess::attached(const Axes3D& a) { return !a.d->figure.expired(); }
bool detail::CellAccess::attached(const PolarAxes& a) { return !a.d->sheet.figure.expired(); }

template<class Child, class Parent>
std::shared_ptr<Child> detail::CellAccess::inset(Parent& parent, AxesRect rect) {
    std::shared_ptr<Figure> fig = [&] {
        if constexpr (std::is_same_v<Parent, Axes>) return parent.d->cell().figure.lock();
        else if constexpr (std::is_same_v<Parent, PolarAxes>) return parent.d->sheet.figure.lock();
        else return parent.d->figure.lock();
    }();
    if (!fig) throw std::invalid_argument("inset_axes: parent is not attached to a figure");
    return fig->d->make_cell<Child>(0, 0, -1, -1, rect, parent.cell_id());
}

std::shared_ptr<Axes> Axes::inset_axes(AxesRect r) { return detail::CellAccess::inset<Axes>(*this, r); }
std::shared_ptr<Axes3D> Axes::inset_axes3d(AxesRect r) { return detail::CellAccess::inset<Axes3D>(*this, r); }
std::shared_ptr<PolarAxes> Axes::inset_axes_polar(AxesRect r) { return detail::CellAccess::inset<PolarAxes>(*this, r); }

Axes& Axes::add_indicator(std::optional<AxesRect> bounds, const Axes& inset, InsetIndicatorOptions opts) {
    const auto& c = opts.color;
    if (!std::isfinite(opts.linewidth) || !std::isfinite(opts.alpha) || !std::isfinite(c.r) ||
        !std::isfinite(c.g) || !std::isfinite(c.b) || !std::isfinite(c.a) || !std::isfinite(c.a * opts.alpha))
        throw std::invalid_argument("indicate_inset: stroke options must be finite");
    const auto fig = d->cell().figure.lock();
    if (fig) {
        for (const auto& slot : detail::FigureAccess::impl(*fig).slots) {
            if (slot.parent != cell_id() || slot.as2d() != &inset) continue;
            d->indicators.push_back({inset.cell_id(), bounds, opts, d->new_id()});
            return *this;
        }
    }
    throw std::invalid_argument("indicate_inset: expected a direct Cartesian inset of this axes");
}

Axes& Axes::indicate_inset(AxesRect bounds, const Axes& inset, InsetIndicatorOptions opts) {
    check_axes_rect(bounds);
    if (!std::isfinite(bounds.left + bounds.width) || !std::isfinite(bounds.bottom + bounds.height))
        throw std::invalid_argument("indicate_inset: bounds must have finite endpoints");
    return add_indicator(bounds, inset, opts);
}

Axes& Axes::indicate_inset_zoom(const Axes& inset, InsetIndicatorOptions opts) {
    return add_indicator(std::nullopt, inset, opts);
}

std::shared_ptr<Axes> Axes3D::inset_axes(AxesRect r) { return detail::CellAccess::inset<Axes>(*this, r); }
std::shared_ptr<Axes3D> Axes3D::inset_axes3d(AxesRect r) { return detail::CellAccess::inset<Axes3D>(*this, r); }
std::shared_ptr<PolarAxes> Axes3D::inset_axes_polar(AxesRect r) { return detail::CellAccess::inset<PolarAxes>(*this, r); }

std::shared_ptr<Axes> PolarAxes::inset_axes(AxesRect r) { return detail::CellAccess::inset<Axes>(*this, r); }
std::shared_ptr<Axes3D> PolarAxes::inset_axes3d(AxesRect r) { return detail::CellAccess::inset<Axes3D>(*this, r); }
std::shared_ptr<PolarAxes> PolarAxes::inset_axes_polar(AxesRect r) { return detail::CellAccess::inset<PolarAxes>(*this, r); }

std::shared_ptr<Axes> Figure::add_subplot(int rows, int cols, int index) {
    return d->add_subplot_impl(rows, cols, index, index);
}
std::shared_ptr<Axes> Figure::add_subplot(int rows, int cols, SubplotSpan span) {
    return d->add_subplot_impl(rows, cols, span.first, span.last);
}
std::shared_ptr<Axes> Figure::add_subplot(int index) {
    const auto g = d->require_shape("Figure::add_subplot");
    return d->add_subplot_impl(g.rows, g.cols, index, index);
}
std::shared_ptr<Axes> Figure::add_subplot(SubplotSpan span) {
    const auto g = d->require_shape("Figure::add_subplot");
    return d->add_subplot_impl(g.rows, g.cols, span.first, span.last);
}

std::shared_ptr<Axes3D> Figure::add_subplot3d(int rows, int cols, int index) {
    return d->add_subplot3d_impl(rows, cols, index, index);
}
std::shared_ptr<Axes3D> Figure::add_subplot3d(int rows, int cols, SubplotSpan span) {
    return d->add_subplot3d_impl(rows, cols, span.first, span.last);
}
std::shared_ptr<Axes3D> Figure::add_subplot3d(int index) {
    const auto g = d->require_shape("Figure::add_subplot3d");
    return d->add_subplot3d_impl(g.rows, g.cols, index, index);
}
std::shared_ptr<Axes3D> Figure::add_subplot3d(SubplotSpan span) {
    const auto g = d->require_shape("Figure::add_subplot3d");
    return d->add_subplot3d_impl(g.rows, g.cols, span.first, span.last);
}

std::shared_ptr<PolarAxes> Figure::add_subplot_polar(int rows, int cols, int index) {
    return d->add_subplot_polar_impl(rows, cols, index, index);
}
std::shared_ptr<PolarAxes> Figure::add_subplot_polar(int rows, int cols, SubplotSpan span) {
    return d->add_subplot_polar_impl(rows, cols, span.first, span.last);
}
std::shared_ptr<PolarAxes> Figure::add_subplot_polar(int index) {
    const auto g = d->require_shape("Figure::add_subplot_polar");
    return d->add_subplot_polar_impl(g.rows, g.cols, index, index);
}
std::shared_ptr<PolarAxes> Figure::add_subplot_polar(SubplotSpan span) {
    const auto g = d->require_shape("Figure::add_subplot_polar");
    return d->add_subplot_polar_impl(g.rows, g.cols, span.first, span.last);
}

// -------------------------------------------------------------------------
// Removal and clear
// -------------------------------------------------------------------------
void Figure::Impl::detach(Slot& slot) {
    if (auto* host = slot.as2d()) {
        for (auto* twin : {&host->d->twin_x, &host->d->twin_y}) {
            if (!*twin) continue;
            (*twin)->d->detach();
            twin->reset();
        }
        host->d->detach();
    } else if (auto* scene = slot.as3d()) {
        scene->d->figure.reset();
    } else {
        slot.aspolar()->d->sheet.figure.reset();
    }
}

template <class A>
void Figure::Impl::remove_axes(const std::shared_ptr<A>& axes) {
    // IDs are figure-local, and a twin has its host's ID. Match the handle.
    for (auto it = slots.begin(); it != slots.end(); ++it) {
        if (auto p = std::get_if<std::shared_ptr<A>>(&it->axes); p && *p == axes) {
            // Creation order is parent-first, even for interleaved subtrees.
            std::unordered_set<CellId> removed{axes->cell_id()};
            for (auto child = it + 1; child != slots.end(); ++child)
                if (removed.contains(child->parent)) removed.insert(child->address().cell_id);
            for (auto& slot : slots) {
                if (removed.contains(slot.address().cell_id)) detach(slot);
                else if (auto* host = slot.as2d(); host && host->cell_id() == it->parent) {
                    for (auto* layer : {host, host->d->twin_x.get(), host->d->twin_y.get()})
                        if (layer) std::erase_if(layer->d->indicators, [&](const auto& indicator) {
                            return removed.contains(indicator.inset);
                        });
                }
            }
            std::erase_if(slots, [&](const Slot& slot) { return removed.contains(slot.address().cell_id); });
            // Retire the old snapshot's share membership before another
            // panel patch can journal a removed layer's edits onto a survivor.
            if (snapshot_box.load()) apply_edits_and_publish();
            return;
        }
        if constexpr (std::is_same_v<A, Axes>) {
            auto* host = it->as2d();
            if (!host || !axes) continue;
            for (auto* twin : {&host->d->twin_x, &host->d->twin_y}) {
                if (*twin != axes) continue;
                axes->d->detach();
                twin->reset();
                if (snapshot_box.load()) apply_edits_and_publish();
                return;
            }
        }
    }
    throw std::invalid_argument("Figure::remove_axes: axes is not attached to this figure");
}

void Figure::remove_axes(const std::shared_ptr<Axes>& axes) { d->remove_axes(axes); }
void Figure::remove_axes(const std::shared_ptr<Axes3D>& axes) { d->remove_axes(axes); }
void Figure::remove_axes(const std::shared_ptr<PolarAxes>& axes) { d->remove_axes(axes); }

void Figure::clear() {
    for (auto& slot : d->slots) Impl::detach(slot);
    d->slots.clear();
    d->grid = {};
    d->col_ratios.clear();
    d->row_ratios.clear();
    auto [journal, pending] = d->edit_box.reset_grid(++d->grid_epoch);
    d->apply_figure_level(journal);
    d->apply_figure_level(pending);
    remove_legend();
    d->texts.clear();
    d->images.clear();
    d->last_object = 0;
    d->suptitle_text.clear();
    d->suptitle_opts = {};
    d->shared_titles = {};
    if (d->snapshot_box.load()) d->apply_edits_and_publish();
}

// -------------------------------------------------------------------------
// show
// -------------------------------------------------------------------------
void Figure::show(bool pause) {
    // A second show() replaces the window. Tear the first one down here, so its
    // close callback cannot land after the new window has opened and report the
    // figure closed.
    close();

    d->ensure_any_axes();

    // Publish the initial snapshot before the render loop starts.
    d->apply_edits_and_publish();

    // render_fn captures `this`; safe because close()/~Figure() join the
    // thread first. It never touches live Axes::Impl.
    auto render_fn = [this](GLContext& ctx, RenderDevice& dev, FigureWindowShell& shell) {
        auto snap = d->begin_panel_frame();  // loaded ONCE, reused for both draws below
        shell.frame(ctx, dev, *snap, d->edit_box, d->window_state);
    };

    auto wt = std::make_unique<WindowThread>(
        d->opts,
        std::move(render_fn),
        [this]{ d->mark_closed(); },
        d->frame_counters
    );

    // Registered before the thread runs, so the close callback always has a
    // registration to take back.
    d->window_state.plot.events = d->events.get();
    d->open.store(true);
    d->registered.store(true);
    register_open_window();

    d->window_thread = std::move(wt);
    try {
        d->window_thread->start();  // blocks until window visible, then returns
    } catch (...) {
        // No window was made: undo the registration without the Close event a
        // window that never opened has no business sending.
        // `open` first, as in mark_closed(): unregistering wakes wait_closed(),
        // which sleeps again if the figure still reads open.
        d->window_thread.reset();
        d->open.store(false);
        if (d->registered.exchange(false)) unregister_open_window();
        throw;
    }

    if (pause) {
        std::cout << "Press ENTER to continue (the plot window stays open)..." << std::endl;
        if (pump_runs_here()) {
            // A blocking console read here would starve the window this thread
            // pumps. So pump, and read only once a line (or EOF) is waiting --
            // then the read is whole: a terminal hands over the line at once.
            pump_until([] {
                if (!platform::console_input_ready()) return false;
                std::cin.ignore(std::numeric_limits<std::streamsize>::max(), '\n');
                return true;
            }, -1.0);
        } else {
            std::cin.get();
        }
    }
}

// -------------------------------------------------------------------------
// close / is_open / refresh
// -------------------------------------------------------------------------
void Figure::close() {
    if (d->window_thread) {
        d->window_thread->stop();   // joins; the close callback has run by now
        d->window_thread.reset();
    }
    // No writer is left, so frame_stats() reads zero from here to the next show().
    d->frame_counters.reset();
    // The render thread handed its window back on its way out. Where this
    // thread is the one that unmakes windows, do it now rather than leave it on
    // screen until whatever poll comes next.
    serve_broker_requests();
    d->mark_closed();
    // What the window had to say, for a caller that never drains. Its events
    // wait for a drain.
    d->events->deliver_messages();
}

bool Figure::is_open() const {
    return d->open.load();
}

namespace {
    // A drain that found nothing to take although something is queued means
    // another thread is mid-drain (or this is a callback waiting on its own
    // figure); a short sleep keeps the caller's wait loop from spinning.
    void drain_or_yield(EventChannel& ch) {
        if (ch.dispatch() == 0 && ch.has_pending())
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
} // namespace

bool Figure::wait_closed(double timeout_s) {
    EventChannel& ch = *d->events;
    // Read the flag before draining: the Close event is queued before the flag
    // flips, so a wait that saw "closed" has that event to deliver.
    auto step = [this, &ch] {
        const bool closed = !d->open.load();
        drain_or_yield(ch);
        return closed;
    };

    // On the thread that owns the windows there is nobody else to pump them:
    // blocking here would freeze the very window we are waiting for.
    if (pump_runs_here()) return pump_until(step, timeout_s);

    const bool finite = timeout_s >= 0.0;   // negative or NaN: forever
    const auto deadline = std::chrono::steady_clock::now() +
        std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::duration<double>(finite ? std::min(timeout_s, 1e9) : 0.0));
    for (;;) {
        if (step()) return true;
        double left = -1.0;
        if (finite) {
            left = std::chrono::duration<double>(deadline - std::chrono::steady_clock::now()).count();
            if (left <= 0.0) return !d->open.load();
        }
        // Woken by the close, or by an event to deliver.
        wait_window_closed_or(d->open, left, [&ch] { return ch.has_pending(); });
    }
}

int Figure::connect(EventKind kind, EventCallback callback) {
    if (!callback) throw std::invalid_argument("Figure::connect: empty callback");
    return d->events->connect(kind, std::move(callback));
}

void Figure::disconnect(int id) {
    d->events->disconnect(id);
}

int Figure::dispatch_events() {
    return d->events->dispatch();
}

void Figure::poll_events() {
    // Each window thread polls its own events inside its render loop on Windows
    // and Linux; on a platform whose events belong to the main thread this is
    // the pump, and throws if it is not called there. Either way it then
    // delivers the events the windows have queued, on this thread.
    pump_windows(0.0);
    dispatch_all_events();
}

MessageHandler Figure::set_message_handler(MessageHandler handler) {
    return exchange_message_handler(std::move(handler));
}

void Figure::run() {
    // Same order as wait_closed(): note that no window is open, then drain, so
    // the Close events of the last windows are delivered before this returns.
    auto step = [] {
        const bool none = open_window_count() == 0;
        if (dispatch_all_events() == 0 && any_events_pending())
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        return none;
    };
    if (pump_runs_here()) {
        pump_until(step, -1.0);
        return;
    }
    while (!step())
        wait_all_windows_closed_or(-1.0, [] { return any_events_pending(); });
}

FrameStats Figure::frame_stats() const {
    // The counters are the Figure's, never the WindowThread's, so this reads
    // nothing close() can free; any thread, during show() or close() alike.
    return d->frame_counters.load();
}

void Figure::refresh() {
    if (!d->open.load()) {
        throw std::logic_error(
            "Figure::refresh(): figure is not open (call show() first, or "
            "the window has already been closed)");
    }
    d->apply_edits_and_publish();
}

// -------------------------------------------------------------------------
// File output
// -------------------------------------------------------------------------
void Figure::savefig(std::string_view path) {
    const auto s   = std::string(path);
    const auto dot = s.rfind('.');
    const auto ext = (dot == std::string::npos) ? "" : s.substr(dot);
    if      (ext == ".png" || ext == ".PNG") savefig_png(path);
    else if (ext == ".svg" || ext == ".SVG") savefig_svg(path);
    else throw std::invalid_argument("savefig: unsupported extension '" + ext + "'");
}

// The savefig_* functions are the render_* ones plus a file write, so a file
// is byte-identical to the in-memory output.
RgbaImage Figure::render_rgba(PngExportOptions opts, int w, int h) {
    d->default_size(w, h);
    const float scale = d->png_scale(opts);
    return d->render_rgba(opts.peel_layers, scale, w, h);
}

std::vector<std::uint8_t> Figure::render_png(PngExportOptions opts, int w, int h) {
    const RgbaImage img = render_rgba(opts, w, h);
    return write_png_to_memory(img.width, img.height, img.pixels);
}

SvgRender Figure::render_svg(const SvgExportOptions& opts, int w, int h) {
    d->default_size(w, h);
    SvgRender r = d->render_svg(opts, w, h);
    warn_if_inexact("render_svg", r.report);
    return r;
}

void Figure::savefig_png(std::string_view path, PngExportOptions opts, int w, int h) {
    write_file(path, render_png(opts, w, h), "savefig_png");
}

SvgSaveReport Figure::savefig_svg(std::string_view path, const SvgExportOptions& opts,
                                  int w, int h) {
    d->default_size(w, h);
    SvgRender r = d->render_svg(opts, w, h);
    write_file(path, r.svg, "savefig_svg");
    warn_if_inexact(path, r.report);
    return r.report;
}

void Figure::savefig_png_live(std::string_view path, PngExportOptions opts,
                              int w, int h) {
    const float scale = d->png_scale(opts);
    d->ensure_any_axes();
    d->resolve_live_save_size(*this, w, h);
    // Normally routed to the window thread; the headless fallback lets this be
    // called from any thread.
    const RgbaImage img = d->render_rgba(opts.peel_layers, scale, w, h);
    write_png(path, img.width, img.height, img.pixels);
}

SvgSaveReport Figure::savefig_svg_live(std::string_view path, const SvgExportOptions& opts,
                                       int w, int h) {
    d->ensure_any_axes();
    d->resolve_live_save_size(*this, w, h);
    SvgRender r = d->render_svg(opts, w, h);
    write_file(path, r.svg, "savefig_svg");
    warn_if_inexact(path, r.report);
    return r.report;
}

void Figure::set_margins(FigureMargins m) {
    d->opts.margins = m;
    d->stamps.margins = next_snapshot_generation();
}

static void check_gap(float gap) {
    if (!std::isfinite(gap) || gap < 0.0f)
        throw std::invalid_argument("subplot gaps must be finite and nonnegative");
}

void Figure::set_subplot_gaps(float col_gap, float row_gap) {
    check_gap(col_gap);
    check_gap(row_gap);
    d->opts.subplot_col_gap = col_gap;
    d->opts.subplot_row_gap = row_gap;
    d->spacing = {};
    d->stamps.col_gap = d->stamps.row_gap = next_snapshot_generation();
}

void detail::CellAccess::set_spacing(Figure& f, std::optional<float> width, std::optional<float> height) {
    if (width) check_gap(*width);
    if (height) check_gap(*height);
    if (width) {
        f.d->spacing.width = width;
        f.d->stamps.col_gap = next_snapshot_generation();
    }
    if (height) {
        f.d->spacing.height = height;
        f.d->stamps.row_gap = next_snapshot_generation();
    }
}

// Preflight a batch against actual occupancy, including axes added outside pyplot.
std::shared_ptr<Axes> detail::CellAccess::check_subplot(Figure& f, int rows, int cols, int first, int last,
                                                       std::string_view kind) {
    if (auto* slot = f.d->find_or_reserve_slot("add_subplot", rows, cols, first, last)) {
        if (kind != (slot->as3d() ? "3d" : slot->aspolar() ? "_polar" : ""))
            throw std::invalid_argument("add_subplot: existing subplot has another projection");
        if (slot->as2d()) return std::get<std::shared_ptr<Axes>>(slot->axes);
    }
    return {};
}

void detail::CellAccess::check_sharing(const Axes& ax, bool x, bool y) {
    if (ax.d->aspect.datalim() && (x || ax.d->xshare) && (y || ax.d->yshare))
        throw std::invalid_argument("add_subplot: Datalim needs an unshared axis");
}

void Figure::set_background(Color c) {
    d->opts.background = c;
    d->stamps.background = next_snapshot_generation();
}

void Figure::set_pick_radius(float px) {
    if (!std::isfinite(px) || px < 0.0f)
        throw std::invalid_argument("Figure::set_pick_radius: the radius must be finite and >= 0");
    d->opts.pick_radius = px;
}

float Figure::pick_radius() const { return d->opts.pick_radius; }

void Figure::set_col_ratios(std::vector<float> ratios) {
    Impl::check_ratios("Figure::set_col_ratios", ratios, d->grid_shape().cols, "columns");
    d->col_ratios = std::move(ratios);
    d->edit_box.discard_ratios(true, false);
}

void Figure::set_row_ratios(std::vector<float> ratios) {
    Impl::check_ratios("Figure::set_row_ratios", ratios, d->grid_shape().rows, "rows");
    d->row_ratios = std::move(ratios);
    d->edit_box.discard_ratios(false, true);
}

std::vector<float> Figure::col_ratios() const { return d->col_ratios; }
std::vector<float> Figure::row_ratios() const { return d->row_ratios; }

void Figure::resize(int width, int height) {
    if (width <= 0 || height <= 0)
        throw std::invalid_argument("Figure::resize: width/height must be positive");
    d->opts.width  = width;
    d->opts.height = height;
    // The window resizes itself on its own thread next frame (GLFW is
    // thread-bound), adding menu bar and panel so the plot area gets the size.
    d->window_state.shell.pending_plot_w.store(width,  std::memory_order_relaxed);
    d->window_state.shell.pending_plot_h.store(height, std::memory_order_relaxed);
}

FigureSize Figure::size_for_frame(int frame_w, int frame_h, int slot_index) const {
    if (frame_w <= 0 || frame_h <= 0)
        throw std::invalid_argument("Figure::size_for_frame: frame size must be positive");
    if (d->slots.empty()) return {};

    const FigureSnapshot fsnap = d->build_figure_snapshot();
    // Use the open window's layout, if any.
    const FigureMeasure m = measure_figure(fsnap, d->on_screen_measure().get());
    const LayoutSize s = figure_size_for_frame(fsnap, m, slot_index,
                                               static_cast<float>(frame_w),
                                               static_cast<float>(frame_h));
    return { static_cast<int>(std::lround(s.width)),
             static_cast<int>(std::lround(s.height)) };
}

void Figure::resize_to_frame(int frame_w, int frame_h, int slot_index) {
    d->ensure_any_axes();
    const FigureSize s = size_for_frame(frame_w, frame_h, slot_index);
    if (s.width > 0 && s.height > 0) resize(s.width, s.height);
}
void detail::CellAccess::reverse_legend(Axes& a) { a.d->cell().legend_reverse = true; }
void detail::CellAccess::reverse_legend(PolarAxes& a) { a.d->sheet.legend_reverse = true; }
void detail::CellAccess::reverse_legend(Axes3D& a) { a.d->legend_reverse = true; }
void detail::CellAccess::reverse_legend(Figure& f) { f.d->legend.reverse = true; }

template<class T>
auto& detail::CellAccess::legend_cell(T& a) {
    if constexpr (std::is_same_v<T, Axes>) return a.d->cell();
    else if constexpr (std::is_same_v<T, PolarAxes>) return a.d->sheet;
    else return *a.d;
}

template<class T>
void detail::CellAccess::replay_clear(T& a) {
    // Unlike a public cla(), replacing an adapter log preserves live cosmetics.
    auto& before = legend_cell(a);
    const auto stamp = before.style_stamps.legend;
    const FigureLegend saved{before.legend_enabled, before.legend_opts, before.legend_reverse};
    if constexpr (std::is_same_v<T, Axes>) {
        // The edge handles point at these slots in the stable Impl. Hide them
        // from cla() during artist replay, not during a user-requested clear.
        auto x = std::move(a.d->secondary_x);
        auto y = std::move(a.d->secondary_y);
        const auto restore = [&] {
            a.d->secondary_x = std::move(x);
            a.d->secondary_y = std::move(y);
        };
        try {
            a.cla();
        } catch (...) {
            restore();
            throw;
        }
        restore();
    } else {
        a.cla();
    }
    auto& after = legend_cell(a);
    after.legend_enabled = saved.enabled;
    after.legend_opts = saved.opts;
    after.legend_reverse = saved.reverse;
    after.style_stamps.legend = stamp;
}

template<class T>
void detail::CellAccess::rebind_legend(T& a, LegendOptions opts) {
    auto& cell = legend_cell(a);
    const auto stamp = cell.style_stamps.legend;
    const bool enabled = cell.legend_enabled;
    auto current = cell.legend_opts;
    current.entries = std::move(opts.entries);
    a.legend(std::move(current));
    cell.legend_enabled = enabled;
    cell.style_stamps.legend = stamp;
}

static std::vector<std::string> key_names(std::vector<LegendKey> keys) {
    std::vector<std::string> names;
    names.reserve(keys.size());
    for (auto& key : keys) names.push_back(std::move(key.name));
    return names;
}

std::pair<bool, bool> detail::CellAccess::legend_flags(Figure& f) {
    const auto& legend = f.d->legend;
    return {legend.enabled, legend.opts.frameon};
}

template<class T>
std::pair<bool, bool> detail::CellAccess::legend_flags(T& a) {
    const auto& cell = legend_cell(a);
    return {cell.legend_enabled, cell.legend_opts.frameon};
}

template std::pair<bool, bool> detail::CellAccess::legend_flags(Axes&);
template std::pair<bool, bool> detail::CellAccess::legend_flags(Axes3D&);
template std::pair<bool, bool> detail::CellAccess::legend_flags(PolarAxes&);

std::vector<std::string> detail::CellAccess::legend_labels(Figure& f) {
    return key_names(collect_legend_entries(f.d->build_figure_snapshot()));
}

template<class T>
std::vector<std::string> detail::CellAccess::legend_labels(T& a) {
    auto& cell = legend_cell(a);
    if (!cell.legend_enabled) return {};
    if constexpr (std::is_same_v<T, Axes>) {
        FigureAxesSnapshot fa{{}, cell.build_snapshot()};
        if (cell.twin_x) fa.twins.push_back({kLayerTwinX, cell.twin_x->d->build_snapshot()});
        if (cell.twin_y) fa.twins.push_back({kLayerTwinY, cell.twin_y->d->build_snapshot()});
        return key_names(collect_legend_entries(fa));
    } else return key_names(collect_legend_entries(cell.build_snapshot()));
}

template void detail::CellAccess::replay_clear(Axes&);
template void detail::CellAccess::replay_clear(Axes3D&);
template void detail::CellAccess::replay_clear(PolarAxes&);
template void detail::CellAccess::rebind_legend(Axes&, LegendOptions);
template void detail::CellAccess::rebind_legend(Axes3D&, LegendOptions);
template void detail::CellAccess::rebind_legend(PolarAxes&, LegendOptions);
template std::vector<std::string> detail::CellAccess::legend_labels(Axes&);
template std::vector<std::string> detail::CellAccess::legend_labels(Axes3D&);
template std::vector<std::string> detail::CellAccess::legend_labels(PolarAxes&);

void detail::CellAccess::rebind_legend(Figure& f, LegendOptions opts) {
    // Replayed IDs do not supersede cosmetic edits (including pending ones).
    f.d->check_legend(opts);
    f.d->legend.opts.entries = std::move(opts.entries);
}

void Figure::Impl::check_legend(const LegendOptions& value) const {
    read_back::check_legend(value, opts.mathtext, [&](read_back::LegendSources& sources) {
        for (const auto& slot : slots) {
            if (const auto* scene = slot.as3d()) {
                read_back::add_legend_sources(sources, *scene->d);
                for (std::size_t i = 0; i < scene->d->plane_count(); ++i)
                    read_back::add_legend_sources(sources, scene->d->plane_at(i).sheet);
            } else if (const auto* polar = Impl::polar_impl(slot)) {
                read_back::add_legend_sources(sources, polar->sheet);
            } else {
                const auto& host = *slot.as2d()->d;
                read_back::add_legend_sources(sources, host);
                if (host.twin_x) read_back::add_legend_sources(sources, *host.twin_x->d);
                if (host.twin_y) read_back::add_legend_sources(sources, *host.twin_y->d);
            }
        }
    }, "figure");
}

void Figure::legend(LegendOptions opts) {
    d->check_legend(opts);
    d->legend = {true, std::move(opts)};
    d->stamps.legend = next_snapshot_generation();
}

void Figure::remove_legend() {
    d->legend = {};
    d->stamps.legend = next_snapshot_generation();
}

ObjectId Figure::last_object() const { return d->last_object; }

std::optional<std::size_t> Figure::text_index(ObjectId id) const {
    const auto it = std::ranges::find(d->texts, id, &FigureTextPlot::id);
    if (it == d->texts.end()) return std::nullopt;
    return static_cast<std::size_t>(it - d->texts.begin());
}

bool Figure::remove(ObjectId id) {
    if (const auto i = text_index(id)) {
        d->texts.erase(d->texts.begin() + static_cast<std::ptrdiff_t>(*i));
        return true;
    }
    if (const auto i = image_index(id)) {
        d->images.erase(d->images.begin() + static_cast<std::ptrdiff_t>(*i));
        return true;
    }
    object_remove::warn_missing("Figure::remove", "object", id);
    return false;
}

bool Figure::set_zorder(ObjectId id, int z) {
    if (const auto i = text_index(id)) {
        auto& t = d->texts[*i];
        t.opts.zorder = z;
        t.zorder_stamp = next_snapshot_generation();
        return true;
    }
    if (const auto i = image_index(id)) {
        auto& p = d->images[*i];
        p.opts.zorder = z;
        p.zorder_stamp = next_snapshot_generation();
        return true;
    }
    object_remove::warn_missing("Figure::set_zorder", "object", id);
    return false;
}

std::optional<int> Figure::zorder(ObjectId id) const {
    if (const auto i = text_index(id)) return d->texts[*i].opts.zorder;
    if (const auto i = image_index(id)) return d->images[*i].opts.zorder;
    object_remove::warn_missing("Figure::zorder", "object", id);
    return std::nullopt;
}

std::optional<FigureObjectKind> Figure::object_kind(ObjectId id) const {
    if (text_index(id)) return FigureObjectKind::Text;
    if (image_index(id)) return FigureObjectKind::Image;
    return std::nullopt;
}

static void check_image_shape(std::size_t size, int rows, int cols, int channels, bool bytes) {
    if (rows <= 0 || cols <= 0 || (channels != 3 && channels != 4 && (bytes || channels != 1))
        || static_cast<std::uint64_t>(rows) * cols * channels != size)
        throw std::invalid_argument("Figure image requires rows x cols scalar or RGB(A) data (bytes: RGB(A) only)");
}

template<class T>
static FigureImagePlot make_image(std::span<const T> data, int rows, int cols, int channels, FigureImageOptions opts) {
    constexpr bool bytes = std::is_same_v<T, unsigned char>;
    check_image_shape(data.size(), rows, cols, channels, bytes);
    auto image = std::make_shared<FigureImageData>();
    image->rows = rows;
    image->cols = cols;
    image->channels = channels;
    image->data.assign(data.begin(), data.end());
    if constexpr (bytes) for (auto& v : image->data) v /= 255.0;
    figure_image::validate(*image, opts);
    return {next_object_id(), std::move(image), std::move(opts)};
}

Figure& Figure::figimage(std::span<const double> data, int rows, int cols, int channels, FigureImageOptions opts) {
    d->images.push_back(make_image(data, rows, cols, channels, std::move(opts)));
    d->last_object = d->images.back().id;
    return *this;
}

Figure& Figure::figimage(std::span<const unsigned char> data, int rows, int cols, int channels, FigureImageOptions opts) {
    d->images.push_back(make_image(data, rows, cols, channels, std::move(opts)));
    d->last_object = d->images.back().id;
    return *this;
}

std::size_t Figure::image_count() const { return d->images.size(); }

std::optional<std::size_t> Figure::image_index(ObjectId id) const {
    const auto it = std::ranges::find(d->images, id, &FigureImagePlot::id);
    if (it == d->images.end()) return std::nullopt;
    return static_cast<std::size_t>(it - d->images.begin());
}

std::vector<detail::CellAccess::ImageOrder> detail::CellAccess::image_orders(const Figure& f) {
    std::vector<ImageOrder> orders;
    orders.reserve(f.d->images.size());
    for (const auto& p : f.d->images) orders.emplace_back(p.id, p.opts.zorder, p.order_import, p.opts.layer);
    return orders;
}

FigureImageData Figure::image_data(std::size_t i) const {
    return *read_back::at(d->images, i, "Figure::image_data").data;
}

Figure& Figure::set_image_data(std::size_t i, const FigureImageData& data) {
    auto& p = read_back::at(d->images, i, "Figure::set_image_data");
    check_image_shape(data.data.size(), data.rows, data.cols, data.channels, false);
    figure_image::validate(data, p.opts);
    p.data = std::make_shared<const FigureImageData>(data);
    p.data_stamp = next_snapshot_generation();
    return *this;
}

FigureImageOptions Figure::image_options(std::size_t i) const {
    return read_back::at(d->images, i, "Figure::image_options").opts;
}

Figure& Figure::set_image_options(std::size_t i, const FigureImageOptions& opts) {
    auto& p = read_back::at(d->images, i, "Figure::set_image_options");
    figure_image::validate(*p.data, opts);
    p.opts = opts;
    p.opts_stamp = next_snapshot_generation();
    return *this;
}

Figure& Figure::set_image_visible(std::size_t i, bool visible) {
    auto& p = read_back::at(d->images, i, "Figure::set_image_visible");
    p.opts.visible = visible;
    p.visible_stamp = next_snapshot_generation();
    return *this;
}

bool Figure::image_visible(std::size_t i) const {
    return read_back::at(d->images, i, "Figure::image_visible").opts.visible;
}

static FigureTextData figure_text_data(std::string_view text, double x, double y, bool math) {
    if (!std::isfinite(x) || !std::isfinite(y))
        throw std::invalid_argument("Figure text requires finite figure fractions");
    warn_math(math, "Figure::text", text);
    return {std::string(text), x, y};
}

Figure& Figure::text(double x, double y, std::string_view text, const TextOptions& opts) {
    auto data = figure_text_data(text, x, y, d->opts.mathtext && opts.parse_math);
    d->texts.push_back({next_object_id(), std::move(data), opts});
    d->last_object = d->texts.back().id;
    return *this;
}

std::size_t Figure::text_count() const { return d->texts.size(); }

std::vector<detail::CellAccess::TextOrder> detail::CellAccess::text_orders(const Figure& f) {
    std::vector<TextOrder> orders;
    orders.reserve(f.d->texts.size());
    for (const auto& t : f.d->texts) orders.emplace_back(t.id, t.opts.zorder, t.order_import);
    return orders;
}

FigureTextData Figure::text_data(std::size_t i) const {
    return read_back::at(d->texts, i, "Figure::text_data").data;
}

Figure& Figure::set_text_data(std::size_t i, const FigureTextData& data) {
    return set_text_data(i, data.text, data.x, data.y);
}

Figure& Figure::set_text_data(std::size_t i, std::string_view text, double x, double y) {
    auto& t = read_back::at(d->texts, i, "Figure::set_text_data");
    t.data = figure_text_data(text, x, y, d->opts.mathtext && t.opts.parse_math);
    t.data_stamp = next_snapshot_generation();
    return *this;
}

TextOptions Figure::text_options(std::size_t i) const {
    return read_back::at(d->texts, i, "Figure::text_options").opts;
}

Figure& Figure::set_text_options(std::size_t i, const TextOptions& opts) {
    auto& t = read_back::at(d->texts, i, "Figure::set_text_options");
    if (!t.opts.parse_math && opts.parse_math) warn_math(d->opts.mathtext, "Figure::set_text_options", t.data.text);
    t.opts = opts;
    t.opts_stamp = next_snapshot_generation();
    return *this;
}

Figure& Figure::set_text_visible(std::size_t i, bool visible) {
    auto& t = read_back::at(d->texts, i, "Figure::set_text_visible");
    t.opts.visible = visible;
    t.visible_stamp = next_snapshot_generation();
    return *this;
}

bool Figure::text_visible(std::size_t i) const {
    return read_back::at(d->texts, i, "Figure::text_visible").opts.visible;
}

std::pair<std::string, SharedTitleOptions> detail::CellAccess::shared_title(const Figure& f, bool y) {
    const auto& t = f.d->shared_titles;
    return y ? std::pair{t.y, t.y_opts} : std::pair{t.x, t.x_opts};
}

void detail::CellAccess::set_shared_title_text(Figure& f, bool y, std::string_view text) {
    warn_math(f.d->opts.mathtext, y ? "Figure::supytitle" : "Figure::supxtitle", text);
    auto& t = f.d->shared_titles;
    (y ? t.y : t.x) = text;
    (y ? f.d->stamps.supytitle : f.d->stamps.supxtitle) = next_snapshot_generation();
}

void Figure::supxtitle(std::string_view text, float fontsize) {
    detail::CellAccess::set_shared_title_text(*this, false, text);
    d->shared_titles.x_opts.fontsize = fontsize;
    d->stamps.supxtitle_style = d->stamps.supxtitle;
}

void Figure::supytitle(std::string_view text, float fontsize) {
    detail::CellAccess::set_shared_title_text(*this, true, text);
    d->shared_titles.y_opts.fontsize = fontsize;
    d->stamps.supytitle_style = d->stamps.supytitle;
}

void Figure::set_supxtitle_style(SharedTitleOptions opts) {
    d->shared_titles.x_opts = std::move(opts);
    d->stamps.supxtitle_style = next_snapshot_generation();
}

void Figure::set_supytitle_style(SharedTitleOptions opts) {
    d->shared_titles.y_opts = std::move(opts);
    d->stamps.supytitle_style = next_snapshot_generation();
}

void Figure::suptitle(std::string_view text, float fontsize) {
    warn_math(d->opts.mathtext, "Figure::suptitle", text);
    d->suptitle_text = text;
    d->suptitle_opts.fontsize = fontsize;
    d->stamps.suptitle = d->stamps.suptitle_style = next_snapshot_generation();
}
void Figure::set_suptitle_style(SuptitleOptions opts) {
    d->suptitle_opts = std::move(opts);
    d->stamps.suptitle_style = next_snapshot_generation();
}

} // namespace sextant
