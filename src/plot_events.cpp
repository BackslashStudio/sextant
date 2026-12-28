#include "plot_events.h"
#include "coord_transform3d.h"
#include "hint.h"
#include "key_names.h"
#include "polar_geometry.h"
#include <optional>
#include <utility>

namespace sextant {
namespace {
    void fill_location(Event& e, const PointLocation& p) {
        e.axes = p.axes;
        e.cell_id = p.cell_id;
        e.layers = p.layers;
        e.has_data = p.has_data;
        if (!p.has_data) return;
        e.xdata = p.x;
        e.ydata = p.y;
        // A 2D axes has no third coordinate; locate_point() leaves it NaN there.
        e.zdata = p.z;
        e.x2data = p.x2;
        e.y2data = p.y2;
    }
} // namespace

int event_pick_index(std::size_t element) {
    return std::in_range<int>(element) ? static_cast<int>(element) : -1;
}

PointLocation locate_point(const FigureSnapshot& fsnap,
                           const std::vector<AxesLayout>& layout, float x, float y) {
    PointLocation loc;
    const AxesLayout* cell = find_hint_cell(layout, x, y);
    if (!cell) return loc;

    const FigureAxesSnapshot* fa = fsnap.find_cell(cell->slot.cell_id);
    if (!fa) return loc;
    loc.axes = fa->slot.index;
    loc.cell_id = fa->slot.cell_id;

    if (const RenderSnapshotPolar* sp = fa->snappolar()) {
        // A polar cell: θ (radians) and r, inside its frame only.
        const PolarMap m = polar_map(*sp);
        const double ux = cell->tr.to_data_x(x), uy = cell->tr.to_data_y(y);
        if (!m.inside(ux, uy)) return loc;
        loc.has_data = true;
        m.from_unit(ux, uy, loc.x, loc.y);
        loc.z = std::numeric_limits<double>::quiet_NaN();
        return loc;
    }
    if (fa->snap2d()) {
        loc.has_data = true;
        loc.x = cell->tr.to_data_x(x);
        loc.y = cell->tr.to_data_y(y);
        loc.z = std::numeric_limits<double>::quiet_NaN();
        for (const AxesLayout::Twin& t : cell->twins) {
            if (fa->slot.key(t.layer) != cell->slot.key(t.layer)) continue;
            if (t.layer == kLayerTwinX) {
                loc.layers.right = cell->slot.twin_x;
                loc.y2 = t.tr.to_data_y(y);
            }
            if (t.layer == kLayerTwinY) {
                loc.layers.top = cell->slot.twin_y;
                loc.x2 = t.tr.to_data_x(x);
            }
        }
        return loc;
    }

    // 3D: the nearest visible plane the cursor ray meets.
    if (const RenderSnapshot3D* s3 = fa->snap3d(); s3 && cell->proj3d) {
        float best_depth = 0.0f;
        for (const PlaneSnapshot& pl : s3->planes) {
            if (!plane_drawn(pl)) continue;
            double u = 0.0, v = 0.0;
            float depth = 0.0f;
            const double offset = plane_offset(cell->proj3d->transform(), pl.orient, pl.offset);
            if (!plane_ray_hit(*cell->proj3d, pl.orient, offset, x, y, u, v, depth)) continue;
            if (loc.has_data && depth >= best_depth) continue;
            const Vec3 p = plane_point(pl.orient, u, v, offset);
            loc.has_data = true;
            best_depth = depth;
            loc.x = p.x; loc.y = p.y; loc.z = p.z;
        }
    }
    return loc;
}

static bool fill_pick(Event& e, const FigureSnapshot& fsnap, const std::vector<AxesLayout>& layout,
               HintIndexCache* index) {
    const AxesLayout* cell = find_hint_cell(layout, e.x, e.y);
    if (!cell) return false;
    const FigureAxesSnapshot* fa = fsnap.find_cell(cell->slot.cell_id);
    if (!fa) return false;

    std::optional<PickHit> hit;
    int twin = 0;
    ObjectId object = 0, plane = 0;   // what the hit names, by identity
    if (fa->snap2d() && !cell->twins.empty()) {
        // Every layer of a twinned cell.
        const CellLayers l = cell_layers(*fa, *cell);
        std::size_t k = 0;
        hit = find_pick_layers(l, e.x, e.y, k, index, fsnap.data_generation, fsnap.pick_radius);
        if (hit) {
            twin = l.layers[k];
            object = pick_object_id(*l.snaps[k], hit->kind, hit->object);
        }
    } else if (const RenderSnapshotPolar* sp = fa->snappolar()) {
        hit = find_pick(*sp, HintProjector(cell->tr), e.x, e.y, fsnap.pick_radius);
        if (hit) object = pick_object_id(sp->objects, hit->kind, hit->object);
    } else if (fa->snap2d()) {
        if (index) index->set_frame_key(fsnap.data_generation, cell->slot.cell_id);
        hit = find_pick(*fa->snap2d(), HintProjector(cell->tr), e.x, e.y, index, fsnap.pick_radius);
        if (hit) object = pick_object_id(*fa->snap2d(), hit->kind, hit->object);
    } else if (fa->snap3d() && cell->proj3d) {
        if (index) index->set_frame_key(fsnap.data_generation, cell->slot.cell_id);
        hit = find_pick3d(*fa->snap3d(), *cell->proj3d, e.x, e.y, index, fsnap.pick_radius);
        if (hit && hit->plane >= 0) {
            const PlaneSnapshot& pl = fa->snap3d()->planes[hit->plane];
            plane  = pl.id;
            object = pick_object_id(pl.sheet, hit->kind, hit->object);
        } else if (hit) {
            object = pick_object_id(*fa->snap3d(), hit->kind, hit->object);
        }
    }
    if (!hit) return false;

    e.kind = EventKind::Pick;
    e.pick_kind = hit->kind;
    e.pick_object = object;
    e.pick_index = event_pick_index(hit->element);
    e.pick_row = hit->row;
    e.pick_col = hit->col;
    e.pick_rows = hit->rows;
    e.pick_cols = hit->cols;
    e.pick_plane = plane;
    e.pick_twin = twin;
    return true;
}

void collect_plot_events(PlotEventTracker& t, const PlotInputFrame& in,
                         const PlotEventInfo& what, const FigureSnapshot& fsnap,
                         const std::vector<AxesLayout>& layout,
                         std::uint32_t wanted, std::vector<Event>& out,
                         HintIndexCache* hint_index) {
    // The pointer's own fields, filled once and only if something needs them.
    bool located = false;
    PointLocation loc;
    auto pointer_event = [&](EventKind kind) {
        if (!located) { loc = locate_point(fsnap, layout, in.x, in.y); located = true; }
        Event e;
        e.kind = kind;
        e.mods = in.mods;
        e.x = in.x;
        e.y = in.y;
        fill_location(e, loc);
        return e;
    };

    bool any_began = false;
    for (int b = 0; b < 3; ++b) {
        if (in.down[b] && !t.prev_down[b]) {
            if (in.hovered) {
                t.began[b] = true;
                t.held[b] = EventConsumed::None;
                if (b == 0) {
                    if (what.grid_owns) t.held[b] = EventConsumed::GridDrag;
                    else if (what.nav_drag || what.nav_reset) t.held[b] = EventConsumed::Navigate;
                }
                const bool want_down = wanted & event_bit(EventKind::MouseDown);
                const bool want_pick = wanted & event_bit(EventKind::Pick);
                if (want_down || want_pick) {
                    Event e = pointer_event(EventKind::MouseDown);
                    e.button = b;
                    e.double_click = in.double_click[b];
                    e.consumed = t.held[b];
                    // The pick is the same press, found only when someone asked.
                    Event pick = e;
                    const bool picked = want_pick && fill_pick(pick, fsnap, layout, hint_index);
                    if (want_down) out.push_back(std::move(e));
                    if (picked) out.push_back(std::move(pick));
                }
            }
        } else if (!in.down[b] && t.prev_down[b] && t.began[b]) {
            if (wanted & event_bit(EventKind::MouseUp)) {
                Event e = pointer_event(EventKind::MouseUp);
                e.button = b;
                e.consumed = (b == 0 && what.selected_now) ? EventConsumed::Select : t.held[b];
                out.push_back(std::move(e));
            }
            t.began[b] = false;
        }
        t.prev_down[b] = in.down[b];
        any_began = any_began || t.began[b];
    }

    const bool moved = !t.have_pos || in.x != t.last_x || in.y != t.last_y;
    t.have_pos = true;
    t.last_x = in.x;
    t.last_y = in.y;
    if (moved && (in.hovered || any_began) && (wanted & event_bit(EventKind::MouseMove))) {
        Event e = pointer_event(EventKind::MouseMove);
        e.consumed = t.began[0] ? t.held[0]
                                : (what.grid_owns ? EventConsumed::GridDrag : EventConsumed::None);
        out.push_back(std::move(e));
    }

    if (in.hovered && (in.wheel_x != 0.0f || in.wheel_y != 0.0f)
        && (wanted & event_bit(EventKind::Scroll))) {
        Event e = pointer_event(EventKind::Scroll);
        e.scroll_x = in.wheel_x;
        e.scroll_y = in.wheel_y;
        e.consumed = what.nav_wheel ? EventConsumed::Navigate : EventConsumed::None;
        out.push_back(std::move(e));
    }

    if (in.width > 0 && in.height > 0) {
        const bool changed = t.have_size && (in.width != t.last_w || in.height != t.last_h);
        t.have_size = true;
        t.last_w = in.width;
        t.last_h = in.height;
        if (changed && (wanted & event_bit(EventKind::Resize))) {
            Event e;
            e.kind = EventKind::Resize;
            e.width = in.width;
            e.height = in.height;
            out.push_back(std::move(e));
        }
    }
}

bool make_key_event(int glfw_key, int mods, bool down, Event& out) {
    std::string name = key_event_name(glfw_key, mods);
    if (name.empty()) return false;
    out = Event{};
    out.kind = down ? EventKind::KeyDown : EventKind::KeyUp;
    out.mods = mods;
    out.key = std::move(name);
    return true;
}
} // namespace sextant
