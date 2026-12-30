#pragma once
#include "figure_edits.h"
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace sextant {

// The ids of the objects and planes a per-axes edit names by index, and the
// style and placement stamps, from the snapshot it is made over,
// so each edit follows its object whatever moves before it is applied. An id
// already set (by an earlier update(), or by a host) is kept.
namespace stamp_detail {

template <class Holder>
void fill_id(ObjectId& id, const Holder& h, PlotKind kind, int index) {
    if (id == 0) id = object_id_at(h, kind, index);
}

// PlotStyleEdit's alternatives are in PlotKind's 2D order, then a text's, a
// reference line's, a span's, a fill's, a quiver's, the three shapes', a
// heatmap_tri's, then a contour's.
inline PlotKind style_kind(const PlotStyleEdit& p) {
    using Opts = decltype(PlotStyleEdit::opts);
    static_assert(static_cast<int>(PlotKind::Heatmap) == 3
                  && std::is_same_v<std::variant_alternative_t<3, Opts>, HeatmapOptions>
                  && static_cast<int>(PlotKind::ScatterZ) == 4
                  && std::is_same_v<std::variant_alternative_t<4, Opts>, ScatterZOptions>
                  && std::is_same_v<std::variant_alternative_t<5, Opts>, TextStyle>
                  && std::is_same_v<std::variant_alternative_t<6, Opts>, AxLineOptions>
                  && std::is_same_v<std::variant_alternative_t<7, Opts>, AxSpanOptions>
                  && std::is_same_v<std::variant_alternative_t<8, Opts>, FillOptions>
                  && std::is_same_v<std::variant_alternative_t<9, Opts>, QuiverOptions>
                  && std::is_same_v<std::variant_alternative_t<10, Opts>, PolyOptions>
                  && std::is_same_v<std::variant_alternative_t<11, Opts>, CircleOptions>
                  && std::is_same_v<std::variant_alternative_t<12, Opts>, WedgeOptions>
                  && std::is_same_v<std::variant_alternative_t<13, Opts>, HeatmapTriOptions>
                  && std::is_same_v<std::variant_alternative_t<14, Opts>, ContourOptions>
                  && std::is_same_v<std::variant_alternative_t<15, Opts>, PieOptions>
                  && std::is_same_v<std::variant_alternative_t<16, Opts>, StackOptions>
                  && std::is_same_v<std::variant_alternative_t<17, Opts>, BarStackOptions>);
    switch (p.opts.index()) {
        case 5: return PlotKind::Text;
        case 6: return PlotKind::AxLine;
        case 7: return PlotKind::AxSpan;
        case 8: return PlotKind::Fill;
        case 9: return PlotKind::Quiver;
        case 10: return PlotKind::Poly;
        case 11: return PlotKind::Circle;
        case 12: return PlotKind::Wedge;
        case 13: return PlotKind::HeatmapTri;
        case 14: return PlotKind::Contour;
        case 15: return PlotKind::Pie;
        case 16: return PlotKind::Stack;
        case 17: return PlotKind::BarStack;
        default: return static_cast<PlotKind>(p.opts.index());
    }
}

// An undo can outlive a reorder or removal. Read stamps from the same
// object that apply will find, not the current occupant of its old index.
template <class Edit, class Snap>
void stamp_appearance(Edit& e, const Snap& s, PlotKind kind) {
    e.revision.stamp_refresh();
    const int i = with_kind(s, kind, [&](const auto& v) {
        const auto* p = edits_detail::find_object(v, e.plot_index, e.id);
        return p ? static_cast<int>(p - v.data()) : -1;
    }, -1);
    e.visible_seen = visible_stamp_at(s, kind, i);
    e.zorder_seen = zorder_stamp_at(s, kind, i);
    e.opts_seen = opts_stamp_at(s, kind, i);
    if constexpr (std::is_same_v<Edit, PlotStyleEdit>) {
        if (i < 0) return;
        const auto index = static_cast<std::size_t>(i);
        if (kind == PlotKind::Contour) e.bands_seen = s.contours[index].bands_stamp;
        if (kind == PlotKind::Stack) e.layers_seen = s.stacks[index].layers_stamp;
        if (kind == PlotKind::BarStack) e.layers_seen = s.bar_stacks[index].layers_stamp;
    }
}

} // namespace stamp_detail

inline void stamp_edit(AxesEdit& e, const RenderSnapshot& s) {
    using stamp_detail::fill_id;
    e.style_seen = s.style_stamps;
    for (PlotDataOp& op : e.plot_ops)
        std::visit([&s](auto& o) { fill_id(o.id, s, o.kind, o.plot_index); }, op);
    for (PlotStyleEdit& p : e.plot_styles) {
        const auto kind = stamp_detail::style_kind(p);
        fill_id(p.id, s, kind, p.plot_index);
        stamp_detail::stamp_appearance(p, s, kind);
    }
}

// A polar axes' view and style stamps; its objects take stamp_edit().
inline void stamp_polar(AxesEdit& e, const RenderSnapshotPolar& s) { e.polar_seen = s.stamps; }

inline void stamp_edit(AxesEdit3D& e, const RenderSnapshot3D& s) {
    using stamp_detail::fill_id;
    e.style_seen = s.style_stamps;
    // An entry on a plane: the plane's id, then the object's on its sheet.
    const auto on_plane = [&s](ObjectId& id, ObjectId& plane_id, int pi,
                               PlotKind kind, int index) {
        const PlaneSnapshot* p = edits_detail::find_plane(s, pi, plane_id);
        if (plane_id == 0) plane_id = p ? p->id : kNoObject;
        if (p) fill_id(id, p->sheet, kind, index);
        else if (id == 0) id = kNoObject;
        return p;
    };
    for (auto& pe : e.planes) {
        pe.revision.stamp_refresh();
        if (const PlaneSnapshot* p = edits_detail::find_plane(s, pe.plane_index, pe.id)) {
            pe.seen = p->placement_stamp;
            pe.zorder_seen = p->zorder_stamp;
            if (pe.id == 0) pe.id = p->id;
        } else if (pe.id == 0) {
            pe.id = kNoObject;
        }
    }
    for (PlotStyleEdit& ps : e.plot_styles) {
        const auto kind = stamp_detail::style_kind(ps);
        if (const auto* p = on_plane(ps.id, ps.plane_id, ps.plane_index, kind, ps.plot_index))
            stamp_detail::stamp_appearance(ps, p->sheet, kind);
        else ps.revision.stamp_refresh();
    }
    for (PlotDataOp& op : e.plot_ops)
        std::visit([&](auto& o) {
            if (o.plane_index < 0) fill_id(o.id, s, o.kind, o.plot_index);
            else on_plane(o.id, o.plane_id, o.plane_index, o.kind, o.plot_index);
        }, op);
    const auto objects = [&s](auto& edits, PlotKind kind) {
        for (auto& o : edits) {
            fill_id(o.id, s, kind, o.plot_index);
            stamp_detail::stamp_appearance(o, s, kind);
        }
    };
    objects(e.bars3d, PlotKind::Bar3D);
    objects(e.surfaces, PlotKind::Surface);
    objects(e.scatter3d, PlotKind::Scatter3D);
    objects(e.lines3d, PlotKind::Line3D);
    objects(e.surface_tri, PlotKind::SurfaceTri);
    objects(e.isosurfaces, PlotKind::Isosurface);
    objects(e.volumes, PlotKind::Volume);
    objects(e.isosurface_tets, PlotKind::IsosurfaceTet);
    objects(e.texts, PlotKind::Text);
    objects(e.quivers3d, PlotKind::Quiver3D);
}

// The stamps a push site records itself (titles, limits, the camera), from
// the same snapshot.
template <class E, class Snap>
void stamp_view(E& e, const Snap& s) {
    e.title_seen = s.title_stamps;
    e.lim_seen = s.limit_stamps;
    if constexpr (requires { e.camera_seen; s.camera_stamp; }) e.camera_seen = s.camera_stamp;
}

// Every stamp and id of a whole edit, from snapshot `snap`: what
// Figure::Impl::apply_edits() does to an edit (an undo) before applying it.
inline void stamp_figure_edits(FigureEdits& f, const FigureSnapshot& snap) {
    if (!f.grid_epoch) f.grid_epoch = snap.grid_epoch;
    for (auto& [idx, e] : f.per_axes)
        if (const RenderSnapshot* s = snap.find2d(idx)) {
            stamp_edit(e, *s);
            stamp_view(e, *s);
            for (auto& edge : e.secondary)
                if (const auto* current = s->secondary_at(edge.x); current && current->id == edge.id)
                    edge.seen = current->stamps;
            if (const RenderSnapshotPolar* p = snap.findpolar(idx)) stamp_polar(e, *p);
        }
    for (auto& [idx, e] : f.per_axes3d)
        if (const RenderSnapshot3D* s = snap.find3d(idx)) {
            stamp_edit(e, *s);
            stamp_view(e, *s);
        }
    for (auto& [id, e] : f.cells)
        if (const auto* cell = snap.find_cell(id)) e.seen = cell->slot.cell_stamps;
    const auto stamp = [](auto& o, const auto& plots) {
        o.revision.stamp_refresh();
        if (const auto* t = edits_detail::find_object(plots, o.plot_index, o.id)) {
            o.id = t->id;
            o.opts_seen = t->opts_stamp;
            o.visible_seen = t->visible_stamp;
            o.zorder_seen = t->zorder_stamp;
        } else if (!o.id) o.id = kNoObject;
    };
    for (auto& o : f.texts) stamp(o, snap.texts);
    for (auto& o : f.images) stamp(o, snap.images);
    f.fig_seen = snap.stamps;
}

// What journaling one axes edit reads from the snapshot it is applied to: the
// limits its scale turns auto there (scale_limit_resets()) and, for a shared
// axis, every other member with its resets (journal_shared()).
// Figure::Impl's patch takes it just before it applies the edit, so the journal
// reads what the patch reads (FigureEditBox::journal_view()).
struct JournalView {
    struct Member {
        int key = 0;
        bool x = false, y = false;
        LimitEdits resets;
    };
    LimitEdits resets;
    std::vector<Member> members;
};

// One JournalView per axes edit of a FigureEdits, in its order (empty: none).
struct JournalViews {
    std::vector<JournalView> per_axes, per_axes3d;
};

// Thread-safe merge holder for widget-panel edits (the reverse of SnapshotBox):
// per-field deltas accumulate between drains. Draining is destructive, so each
// edit is applied exactly once.
//
// The render-thread drain only patches the published snapshot, so every edit
// is also journaled and replayed onto Axes::Impl/Figure::Impl by the caller
// thread (take_journal()): data ops in order, everything else as its latest
// value (in order where that would change the replay), each with the stamps of the snapshot it was made over so a later
// setter call wins.
class FigureEditBox {
public:
    void update(int slot_index, const std::function<void(AxesEdit&)>& fn) {
        std::scoped_lock lk(mutex_);
        AxesEdit& e = slot_edit(slot_index);
        fn(e);
        stamp_from_drawn(slot_index, e);
    }

    // Same, for an Axes3D slot.
    void update3d(int slot_index, const std::function<void(AxesEdit3D&)>& fn) {
        std::scoped_lock lk(mutex_);
        AxesEdit3D& e = slot_edit3d(slot_index);
        fn(e);
        stamp_from_drawn(slot_index, e);
    }

    // Keep drawn_ until the panel starts its next frame: callbacks still
    // running over the retired snapshot must not write to the new grid.
    // Return figure edits in replay order: appearance survives a clear.
    std::pair<FigureEdits, FigureEdits> reset_grid(std::uint64_t epoch) {
        std::scoped_lock lk(mutex_);
        grid_epoch_ = epoch;
        // A render drain may still be patching the retired snapshot. Its
        // appearance comes after the journal and before pending edits.
        merge_figure_edits(journal_.figure, in_flight_);
        in_flight_ = {};
        auto edits = std::make_pair(std::move(journal_.figure), std::move(pending_));
        pending_ = {};
        journal_ = {};
        return edits;
    }

    // Figure-level edits (currently the suptitle).
    void update_figure(const std::function<void(FigureEdits&)>& fn) {
        std::scoped_lock lk(mutex_);
        if (drawn_ && drawn_->grid_epoch != grid_epoch_) return;
        fn(pending_);
        if (drawn_) pending_.fig_seen = drawn_->stamps;
    }

    // A whole edit made over the drawn snapshot (an imported style file): stamped
    // like update()'s, then merged into what is pending, the latest value winning.
    void push(FigureEdits edits) {
        std::scoped_lock lk(mutex_);
        if ((drawn_ && drawn_->grid_epoch != grid_epoch_)
            || (edits.grid_epoch && edits.grid_epoch != grid_epoch_)) return;
        if (drawn_) stamp_figure_edits(edits, *drawn_);
        for (auto& [idx, e] : edits.per_axes) merge_axes(slot_edit(idx), e);
        for (auto& [idx, e] : edits.per_axes3d) merge_axes(slot_edit3d(idx), e);
        merge_figure_edits(pending_, edits);
        if (edits.col_ratios) pending_.col_ratios = edits.col_ratios;
        if (edits.row_ratios) pending_.row_ratios = edits.row_ratios;
        if (drawn_) pending_.fig_seen = drawn_->stamps;
    }

    // The snapshot the panels are drawn from this frame. update() records its
    // stamps (StyleStamps, placement and figure stamps) on every edit, and the
    // ids of the objects and planes it names by index, so a push site need
    // not. Exact because the render thread drains once per frame: everything
    // pending was pushed over this one snapshot. Without one (tests, no window)
    // edits keep their any() stamps and no ids, so they address by index.
    void set_drawn(std::shared_ptr<const FigureSnapshot> snap) {
        std::scoped_lock lk(mutex_);
        drawn_ = std::move(snap);
    }

    // Drain without a journal: the caller thread's (applied straight to
    // Axes::Impl), and the render thread's, whose patch journals what it
    // drained (journal(f, views)) as it publishes.
    std::optional<FigureEdits> load_and_clear() {
        std::scoped_lock lk(mutex_);
        return take_pending();
    }

    // How many discard_ratios() a drain had seen, per dimension: the render
    // thread journals what it drained later, and a setter in between must
    // still win over the drained ratios (journal(f, views, since)).
    struct DrainMark { std::uint64_t cols = 0, rows = 0; };
    std::optional<FigureEdits> load_and_clear(DrainMark& mark) {
        std::scoped_lock lk(mutex_);
        mark = {col_discards_, row_discards_};
        // Only the single render thread uses this drain; retain just the
        // figure fields until its matching journal commit or a grid reset.
        merge_figure_edits(in_flight_, pending_);
        return take_pending();
    }

    // Drain and journal over one snapshot `over` (else the drawn one): every
    // edit's view is taken from it, which is exact for one axes edit, or none
    // on a shared axis. The figure journals through the patch instead (tests).
    std::optional<FigureEdits> load_and_clear_journaled(const FigureSnapshot* over = nullptr) {
        std::scoped_lock lk(mutex_);
        journal_locked(pending_, views_over(pending_, over ? over : drawn_.get()));
        return take_pending();
    }

    // Journals `f` after anything already journaled, each axes edit with its
    // view (JournalView) from the snapshot the patch applied it to.
    void journal(const FigureEdits& f, const JournalViews& views) {
        std::scoped_lock lk(mutex_);
        journal_locked(f, views);
    }

    // The same for edits drained at `since`: grid ratios a discard_ratios()
    // has overridden since then are left out.
    void journal(const FigureEdits& f, const JournalViews& views, const DrainMark& since) {
        std::scoped_lock lk(mutex_);
        if (f.grid_epoch == grid_epoch_) in_flight_ = {};
        journal_locked(f, views, since.cols == col_discards_, since.rows == row_discards_);
    }

    // What journaling axes edit `e` at key `idx` reads from `at`, the snapshot
    // it is about to be applied to.
    static JournalView journal_view(int idx, const AxesEdit& e, const FigureSnapshot& at) {
        JournalView v;
        const RenderSnapshot* s = at.find2d(idx);
        if (!s) return v;
        v.resets = scale_limit_resets(e, *s);
        if (!s->xshare && !s->yshare) return v;
        // Twins are members like any other.
        at.for_each2d([&](int key, const RenderSnapshot& m) {
            if (key == idx) return;
            const bool x = s->xshare && m.xshare == s->xshare;
            const bool y = s->yshare && m.yshare == s->yshare;
            if (!x && !y) return;
            JournalView::Member mv{key, x, y, {}};
            mv.resets = scale_limit_resets(shared_part(e, mv), m);
            v.members.push_back(mv);
        });
        return v;
    }
    static JournalView journal_view(int idx, const AxesEdit3D& e, const FigureSnapshot& at) {
        JournalView v;
        if (const RenderSnapshot3D* s = at.find3d(idx)) v.resets = scale_limit_resets(e, *s);
        return v;
    }

    // An explicit set_col_ratios()/set_row_ratios() overrides any pending or
    // journaled drag.
    void discard_ratios(bool cols, bool rows) {
        std::scoped_lock lk(mutex_);
        if (cols) { pending_.col_ratios.reset(); journal_.col_ratios.reset(); ++col_discards_; }
        if (rows) { pending_.row_ratios.reset(); journal_.row_ratios.reset(); ++row_discards_; }
    }

    // Whether a replay is waiting for the caller thread. Pending edits are not
    // counted: a host driving the figure itself asks after the frame's drain,
    // which journals them (see Figure::Impl::host_frame()).
    bool has_journal() {
        std::scoped_lock lk(mutex_);
        return !journal_.empty();
    }

    std::optional<PlotDataJournal> take_journal() {
        std::scoped_lock lk(mutex_);
        if (journal_.empty()) return std::nullopt;
        PlotDataJournal out = std::move(journal_);
        journal_ = PlotDataJournal{};
        return out;
    }

private:
    std::optional<FigureEdits> take_pending() {
        // FigureEdits::empty(): a figure-level edit has no per-axes entry.
        if (pending_.empty()) return std::nullopt;
        FigureEdits out = std::move(pending_);
        out.grid_epoch = grid_epoch_;
        pending_ = FigureEdits{};
        return out;
    }

    // `src` into `dst`, field by field, src winning (and bringing its stamps).
    template <class E>
    static void merge_axes(E& dst, const E& src) {
        merge_style_edits(dst, src);
        TitleEdits t;
        merge_title_edits(t, dst);
        merge_title_edits(t, src);
        dst.title = t.title; dst.xtitle = t.xtitle; dst.ytitle = t.ytitle;
        if constexpr (requires { dst.ztitle; }) dst.ztitle = t.ztitle;
        dst.title_seen = t.title_seen;
        LimitEdits l;
        merge_limit_edits(l, dst);
        merge_limit_edits(l, src);
        dst.xlim_auto = l.xlim_auto; dst.xmin = l.xmin; dst.xmax = l.xmax;
        dst.ylim_auto = l.ylim_auto; dst.ymin = l.ymin; dst.ymax = l.ymax;
        if constexpr (requires { dst.zmin; }) {
            dst.zlim_auto = l.zlim_auto; dst.zmin = l.zmin; dst.zmax = l.zmax;
        }
        dst.lim_seen = l.lim_seen;
        if constexpr (requires { dst.camera; }) {
            if (src.camera) { dst.camera = src.camera; dst.camera_seen = src.camera_seen; }
        }
        edits_detail::append_plot_ops(dst.plot_ops, src.plot_ops);
    }

    AxesEdit& slot_edit(int idx) {
        for (auto& [i, e] : pending_.per_axes)
            if (i == idx) return e;
        // Built in place: GCC reads the moved-from temporary of a braced pair as
        // possibly uninitialized (-Wmaybe-uninitialized, Release).
        pending_.per_axes.emplace_back(std::piecewise_construct, std::forward_as_tuple(idx), std::forward_as_tuple());
        return pending_.per_axes.back().second;
    }

    AxesEdit3D& slot_edit3d(int idx) {
        for (auto& [i, e] : pending_.per_axes3d)
            if (i == idx) return e;
        // Built in place: GCC reads the moved-from temporary of a braced pair as
        // possibly uninitialized (-Wmaybe-uninitialized, Release).
        pending_.per_axes3d.emplace_back(std::piecewise_construct, std::forward_as_tuple(idx), std::forward_as_tuple());
        return pending_.per_axes3d.back().second;
    }

    // The drawn snapshot's stamps and ids for slot `idx`, onto a pending edit
    // (see stamp_edit()).
    template <class E>
    void stamp_from_drawn(int idx, E& e) const {
        using Snap = std::conditional_t<std::is_same_v<E, AxesEdit3D>, RenderSnapshot3D,
                                        RenderSnapshot>;
        if (const Snap* s = drawn_axes<Snap>(idx)) stamp_edit(e, *s);
        if constexpr (std::is_same_v<E, AxesEdit>)
            if (const RenderSnapshotPolar* p = drawn_ ? drawn_->findpolar(idx) : nullptr) stamp_polar(e, *p);
    }

    // Every axes edit's view from the one snapshot `at` (none without one).
    static JournalViews views_over(const FigureEdits& f, const FigureSnapshot* at) {
        JournalViews v;
        if (!at) return v;
        for (const auto& [idx, e] : f.per_axes) v.per_axes.push_back(journal_view(idx, e, *at));
        for (const auto& [idx, e] : f.per_axes3d) v.per_axes3d.push_back(journal_view(idx, e, *at));
        return v;
    }

    // A shared member's copy of `e`: the limits and scale of the axes it
    // shares, with `e`'s own stamps. A group has one ticks stamp
    // (Axes::Impl::stamp_ticks()), so the member rejects the copy exactly when the
    // source rejects `e`, whichever snapshot the patch applied it to.
    static AxesEdit shared_part(const AxesEdit& e, const JournalView::Member& m) {
        AxesEdit part;
        if (m.x) {
            part.xlim_auto = e.xlim_auto; part.xmin = e.xmin; part.xmax = e.xmax;
            part.lim_seen.x = e.lim_seen.x;
            part.xscale = e.xscale;
        }
        if (m.y) {
            part.ylim_auto = e.ylim_auto; part.ymin = e.ymin; part.ymax = e.ymax;
            part.lim_seen.y = e.lim_seen.y;
            part.yscale = e.yscale;
        }
        part.style_seen = e.style_seen;
        return part;
    }

    // Both lanes into one journal keyed by slot (a slot is one kind only).
    void journal_locked(const FigureEdits& f, const JournalViews& v, bool cols = true, bool rows = true) {
        if (f.grid_epoch && f.grid_epoch != grid_epoch_) return;
        const auto view = [](const std::vector<JournalView>& vs, std::size_t i) {
            return i < vs.size() ? &vs[i] : nullptr;
        };
        for (std::size_t i = 0; i < f.per_axes.size(); ++i) {
            const auto& [idx, e] = f.per_axes[i];
            const JournalView* jv = view(v.per_axes, i);
            journal_titles(idx, e);
            journal_limits(idx, e, jv ? &jv->resets : nullptr);
            journal_style(journal_.styles, idx, e);
            if (jv) journal_shared(e, *jv);
            if (e.plot_ops.empty()) continue;
            auto& dst = journal_slot(idx);
            dst.insert(dst.end(), e.plot_ops.begin(), e.plot_ops.end());
        }
        for (std::size_t i = 0; i < f.per_axes3d.size(); ++i) {
            const auto& [idx, e] = f.per_axes3d[i];
            const JournalView* jv = view(v.per_axes3d, i);
            journal_titles(idx, e);
            journal_limits(idx, e, jv ? &jv->resets : nullptr);
            journal_style(journal_.styles3d, idx, e);
            if (e.camera) journal_camera(idx, {*e.camera, e.camera_seen});
            if (!e.plot_ops.empty()) edits_detail::append_plot_ops(journal_slot(idx), e.plot_ops);
        }
        merge_figure_edits(journal_.figure, f);
        // Grid ratios, latest value only.
        if (cols && f.col_ratios) journal_.col_ratios = f.col_ratios;
        if (rows && f.row_ratios) journal_.row_ratios = f.row_ratios;
    }

    // A 2D key may name a twin (AxesSlot::key()); 3D axes have none.
    template <class Snap>
    const Snap* drawn_axes(int idx) const {
        if (!drawn_) return nullptr;
        if constexpr (std::is_same_v<Snap, RenderSnapshot>) return drawn_->find2d(idx);
        else return drawn_->find3d(idx);
    }

    // Everything without a lane of its own, merged into the slot's latest
    // entry unless that would change the replay (merges_in_order()).
    template <class E>
    static void journal_style(std::vector<std::pair<int, E>>& lane, int idx, const E& e) {
        if (style_edits_empty(e)) return;
        for (auto it = lane.rbegin(); it != lane.rend(); ++it) {
            if (it->first != idx) continue;
            if (merges_in_order(it->second, e)) { merge_style_edits(it->second, e); return; }
            break;
        }
        E made;
        merge_style_edits(made, e);
        lane.push_back({idx, std::move(made)});
    }

    // Titles, latest value only.
    template <typename E>
    void journal_titles(int idx, const E& e) {
        TitleEdits typed;
        merge_title_edits(typed, e);
        if (typed.empty()) return;
        for (auto& [i, t] : journal_.titles)
            if (i == idx) { merge_title_edits(t, typed); return; }
        journal_.titles.push_back({idx, std::move(typed)});
    }

    // Limits, latest value only, with `resets`: the limits a scale in `e`
    // turns to auto on the snapshot `e` is applied to (JournalView). The
    // replay's style lane keeps set limits (ScaleLimits::Keep), so these are
    // what drop them.
    template <typename E>
    void journal_limits(int idx, const E& e, const LimitEdits* resets) {
        LimitEdits made;
        merge_limit_edits(made, e);
        if (resets) merge_limit_edits(made, *resets);
        if (made.empty()) return;
        for (auto& [i, l] : journal_.limits)
            if (i == idx) { merge_limit_edits(l, made); return; }
        journal_.limits.push_back({idx, made});
    }

    // A shared axis' limits and scale (Axes::sharex()), journaled for every
    // other member of its group too. The journal keeps one latest value per
    // slot and no order across slots, so a replay member by member would
    // otherwise end on whichever slot comes last, not on the latest edit.
    // The members (and their resets) come from the edit's JournalView.
    void journal_shared(const AxesEdit& e, const JournalView& v) {
        for (const JournalView::Member& m : v.members) {
            const AxesEdit part = shared_part(e, m);
            journal_limits(m.key, part, &m.resets);
            journal_style(journal_.styles, m.key, part);
        }
    }

    // The camera, latest value only.
    void journal_camera(int idx, PlotDataJournal::CameraEdit c) {
        for (auto& [i, cur] : journal_.cameras)
            if (i == idx) { cur = c; return; }
        journal_.cameras.push_back({idx, c});
    }

    std::vector<PlotDataOp>& journal_slot(int idx) {
        for (auto& [i, ops] : journal_.per_axes)
            if (i == idx) return ops;
        journal_.per_axes.push_back({idx, {}});
        return journal_.per_axes.back().second;
    }

    std::mutex      mutex_;
    std::uint64_t   col_discards_ = 0, row_discards_ = 0;   // DrainMark
    std::uint64_t   grid_epoch_ = 1;
    FigureEdits     pending_;
    FigureEdits     in_flight_;
    PlotDataJournal journal_;
    std::shared_ptr<const FigureSnapshot> drawn_;
};

} // namespace sextant
