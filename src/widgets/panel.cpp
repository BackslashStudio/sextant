#include "panel.h"
#include "data_panel.h"
#include "panel_state.h"
#include "figure_context.h"
#include "panel_widgets.h"
#include "../axes_rect.h"
#include "../describe.h"
#include "../figure_edits.h"
#include "../edit_box.h"
#include "../plot_objects.h"
#include "../render_frame.h"
#include "../hint.h"
#include "../figure_export.h"
#include "../plot_data_view.h"
#include "../polar_geometry.h"
#include "../renderer/figure_layout.h"
#include "../font_discovery.h"
#include "../ticker.h"
#include "../messages.h"
#include "../style_file.h"
#include "../yaml_io.h"
#include "sextant/figure.h"
#include <imgui.h>
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

namespace sextant {

std::shared_ptr<const FigureMeasure> on_screen_measure(const PlotViewInfo* view,
                                                       const FigureSnapshot& fsnap) {
    if (view && view->measure) return view->measure;
    return std::make_shared<const FigureMeasure>(measure_figure(fsnap));
}

namespace {

// Never copy the per-point labels, even temporarily. The snapshot is shared
// and immutable, so visit the corresponding fields without moving anything out.
template <class O>
void copy_appearance(O& dst, const O& src) {
    if constexpr (requires { src.hint_labels; }) {
        auto copy = [](std::string_view name, auto& to, const auto& from) {
            if (name != "hint_labels") to = from;
        };
        describe(copy, dst, src);
    } else {
        dst = src;
    }
}

// Walk the scratch and its seeds in the same order. The snapshot can lag a
// drag by a frame: refresh only the object (or single field) the program set.
struct SyncAppearance {
    std::vector<DataPanelState::Seed>& seeds;
    bool reset;
    std::size_t at = 0;

    template <class O, class P>
    void operator()(std::vector<O>& out, const std::vector<P>& plots) {
        // Keep later kinds aligned when this list changes size. Without ids
        // (a synthetic snapshot), a count change invalidates the whole kind.
        const auto old_size = out.size();
        out.resize(plots.size());
        if (old_size != plots.size()) {
            const auto end = seeds.begin() + static_cast<std::ptrdiff_t>(at + old_size);
            if (old_size < plots.size()) seeds.insert(end, plots.size() - old_size, {});
            else seeds.erase(end - static_cast<std::ptrdiff_t>(old_size - plots.size()), end);
        }
        for (std::size_t i = 0; i < plots.size(); ++i) {
            const auto& p = plots[i];
            auto& seed = seeds[at++];
            // An import can reach the window before an older data setter is published.
            unsigned long long data_style = 0;
            if constexpr (requires { p.bands_stamp; }) data_style = p.bands_stamp;
            if constexpr (requires { p.layers_stamp; }) data_style = p.layers_stamp;
            if (reset || seed.id != p.id || (!p.id && old_size != plots.size())
                || seed.opts != p.opts_stamp || seed.refresh != p.refresh_stamp) {
                copy_appearance(out[i], p.opts);
            } else {
                // A data setter replaced only the fields it derives (a contour's
                // bands, a stack's per-layer styles): re-read just those, so a
                // panel edit the journal has not replayed yet is not lost.
                if (seed.data_style != data_style) {
                    if constexpr (requires { p.bands_stamp; }) {
                        out[i].levels = p.opts.levels;
                        out[i].filled = p.opts.filled;
                    }
                    if constexpr (requires { p.layers_stamp; }) {
                        out[i].colors = p.opts.colors;
                        out[i].names = p.opts.names;
                    }
                }
                if (seed.visible != p.visible_stamp) visible_flag(out[i]) = object_shown(p);
                if (seed.zorder != p.zorder_stamp) zorder_field(out[i]) = zorder_field(p.opts);
            }
            seed = {p.id, p.opts_stamp, p.refresh_stamp, p.visible_stamp, p.zorder_stamp, data_style};
        }
    }
};

void sync_sheet(DataPanelState::SheetStyles& dst, const RenderSnapshot& sn, bool reset) {
    SyncAppearance copy{dst.seeds, reset};
    copy(dst.lines, sn.lines);
    copy(dst.scatters, sn.scatters);
    copy(dst.bars, sn.bars);
    copy(dst.heatmaps, sn.heatmaps);
    copy(dst.scatter_z, sn.scatter_z);
    copy(dst.texts, sn.texts);
    copy(dst.axlines, sn.axlines);
    copy(dst.axspans, sn.axspans);
    copy(dst.fills, sn.fills);
    copy(dst.quivers, sn.quivers);
    copy(dst.polys, sn.polys);
    copy(dst.circles, sn.circles);
    copy(dst.wedges, sn.wedges);
    copy(dst.heatmap_tris, sn.heatmap_tris);
    copy(dst.contours, sn.contours);
    copy(dst.pies, sn.pies);
    copy(dst.stacks, sn.stacks);
    copy(dst.bar_stacks, sn.bar_stacks);
}

// Ticks & labels' look, 2D and 3D: the shared fields under Both, each axis'
// own beside them (AxesStyle::xtick_color ..., see tick_look()). `axes`: 2 or
// 3 columns (x, y[, z]); `locked`: an axis column that is another layer's (a
// twin's shared axis, its host's), or -1; `minor`: a minor length row;
// `polar`: a polar frame's columns, Theta and R, with the label rows only (it
// draws no tick marks). True when anything changed.
bool tick_look_table(AxesStyle& s, int axes, int locked, bool minor, bool is3d, bool polar = false) {
    if (!ImGui::BeginTable("ticklook", 2 + axes, ImGuiTableFlags_SizingFixedFit)) return false;
    ImGui::TableSetupColumn("##label", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 4.5f);
    for (int c = 0; c < 1 + axes; ++c) ImGui::TableSetupColumn("##v", ImGuiTableColumnFlags_WidthStretch, 1.0f);
    static const char* kHead[] = {"Both", "X", "Y", "Z"};
    static const char* kPolarHead[] = {"Both", "Theta", "R"};
    ImGui::TableNextRow();
    ImGui::TableNextColumn();
    for (int c = 0; c < 1 + axes; ++c) {
        ImGui::TableNextColumn();
        ImGui::TextDisabled("%s", polar && c < 3 ? kPolarHead[c] : c < 4 ? kHead[c] : "");
        if (c > 0 && c - 1 == locked && ImGui::IsItemHovered())
            ImGui::SetTooltip("This axis is the host's: see Host.");
    }

    using S = AxesStyle;
    struct ColorRow { const char* label; Color S::*shared; std::optional<Color> S::*own[3]; };
    struct FloatRow {
        const char* label; float S::*shared; std::optional<float> S::*own[3];
        float lo, hi, speed; const char* fmt;
    };
    const float len_hi = is3d ? 40.0f : 20.0f;
    const float w_lo = is3d ? 0.1f : 0.5f, w_hi = is3d ? 10.0f : 6.0f, w_speed = is3d ? 0.05f : 0.02f;
    const ColorRow mark{"Mark", &S::tick_color, {&S::xtick_color, &S::ytick_color, &S::ztick_color}};
    const FloatRow len{"Length", &S::tick_length, {&S::xtick_length, &S::ytick_length, &S::ztick_length},
                       0.0f, len_hi, 0.1f, "%.1f px"};
    const FloatRow width{"Width", &S::tick_linewidth,
                         {&S::xtick_linewidth, &S::ytick_linewidth, &S::ztick_linewidth},
                         w_lo, w_hi, w_speed, "%.2f px"};
    const FloatRow minor_len{"Minor", &S::minor_tick_length, {&S::minor_xtick_length, &S::minor_ytick_length, &S::minor_ztick_length},
                             0.0f, len_hi, 0.1f, "%.1f px"};
    const ColorRow label{"Label", &S::label_color, {&S::xlabel_color, &S::ylabel_color, &S::zlabel_color}};
    const FloatRow size{"Size", &S::label_fontsize,
                        {&S::xlabel_fontsize, &S::ylabel_fontsize, &S::zlabel_fontsize},
                        1.0f, 96.0f, 0.2f, "%.1f px"};

    bool changed = false;
    const auto start = [&](const char* l) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(l);
        ImGui::PushID(l);
    };
    const auto cell = [&](int a) {
        ImGui::TableNextColumn();
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::PushID(a);
        ImGui::BeginDisabled(a >= 0 && a == locked);
    };
    const auto end_cell = [&] {
        ImGui::EndDisabled();
        ImGui::PopID();
    };
    const auto color_row = [&](const ColorRow& r) {
        start(r.label);
        cell(-1);
        changed |= color_swatch("##both", s.*r.shared);
        end_cell();
        for (int a = 0; a < axes; ++a) {
            cell(a);
            changed |= override_color("##own", s.*r.own[a], s.*r.shared);
            end_cell();
        }
        ImGui::PopID();
    };
    const auto float_row = [&](const FloatRow& r) {
        start(r.label);
        cell(-1);
        changed |= drag_float("##both", &(s.*r.shared), r.lo, r.hi, r.speed, r.fmt);
        end_cell();
        for (int a = 0; a < axes; ++a) {
            cell(a);
            if (r.own[a]) changed |= override_float("##own", s.*r.own[a], s.*r.shared, r.lo, r.hi, r.speed, r.fmt);
            end_cell();
        }
        ImGui::PopID();
    };
    if (!polar) {
        color_row(mark);
        float_row(len);
        float_row(width);
        if (minor) float_row(minor_len);
    }
    color_row(label);
    float_row(size);
    if (!is3d && !polar) {
        start("Rotation");
        ImGui::TableNextColumn(); // No shared setting.
        for (int a = 0; a < 2; ++a) {
            cell(a);
            float& angle = a == 0 ? s.xtick_rotation : s.ytick_rotation;
            changed |= drag_float("##angle", &angle, -360.0f, 360.0f, 0.5f, "%.1f deg");
            end_cell();
        }
        ImGui::PopID();
    }
    ImGui::EndTable();
    return changed;
}

// Seeding from the selected slot, one owner at a time. Each state
// pulls when its user next runs: seed_* when the Selection generation moved,
// the per-frame follows otherwise.

// The Cosmetic inspector's per-slot fields. Takes the 2D snapshot; never call
// with a 3D cell.
// The other axes sharing `s`'s x (y) axis (`s` is in cell `slot`), as
// add_subplot() indices, a twin named after its cell ("2, 3, twin x, 4 twin
// y"); empty when it isn't shared.
std::string shared_with(const FigureSnapshot& fsnap, const RenderSnapshot& s, int slot, bool x) {
    const unsigned long long id = x ? s.xshare : s.yshare;
    std::string out;
    if (!id) return out;
    auto append = [&](const AxesSlot& cell, int layer, const RenderSnapshot& o) {
        if (&o == &s || (x ? o.xshare : o.yshare) != id) return;
        const char* twin = layer == kLayerTwinX ? "twin x" : layer == kLayerTwinY ? "twin y" : "";
        std::string name;
        if (cell.cell_id == slot) name = layer ? twin : "host";
        else name = std::to_string(cell.index) + (layer ? std::string(" ") + twin : std::string());
        if (!out.empty()) out += ", ";
        out += name;
    };
    for (const auto& fa : fsnap.axes) {
        if (fa.snap2d()) append(fa.slot, 0, *fa.snap2d());
        for (const auto& t : fa.twins) append(fa.slot, t.layer, t.snap);
    }
    return out;
}

void seed_cosmetic(CosmeticState& c, const RenderSnapshot& sn) {
    std::snprintf(c.title_buf,  sizeof(c.title_buf),  "%s", sn.title.c_str());
    std::snprintf(c.xtitle_buf, sizeof(c.xtitle_buf), "%s", sn.xtitle.c_str());
    std::snprintf(c.ytitle_buf, sizeof(c.ytitle_buf), "%s", sn.ytitle.c_str());
    c.grid_local = sn.grid_enabled;
    c.xticks_scratch = sn.xticks_override.value_or(std::vector<Tick>{});
    c.yticks_scratch = sn.yticks_override.value_or(std::vector<Tick>{});
    c.xscale_local = sn.xscale;
    c.yscale_local = sn.yscale;
    std::snprintf(c.xfmt_buf, sizeof(c.xfmt_buf), "%s", sn.xtick_format.c_str());
    std::snprintf(c.yfmt_buf, sizeof(c.yfmt_buf), "%s", sn.ytick_format.c_str());
    c.xfmt_bad = c.yfmt_bad = false;
    c.aspect2d_local = sn.aspect;
    c.aspect_mode = sn.aspect.ratio == 0.0 ? 0 : sn.aspect.ratio == 1.0 ? 1 : 2;
    c.axes_style_local = sn.axes_style;
    c.origin_x_scratch = sn.axes_style.origin_x.value_or(0.0);
    c.origin_y_scratch = sn.axes_style.origin_y.value_or(0.0);
    c.grid_opts_local  = sn.grid_opts;
    c.legend_enabled_local = sn.legend_enabled;
    c.legend_local     = sn.legend_opts;
    c.colorbar_local   = sn.colorbar_opts;
}

// A polar axes: its objects' look, then its θ grids, r ticks and r format in
// the X and Y fields.
void seed_cosmetic(CosmeticState& c, const RenderSnapshotPolar& sn) {
    seed_cosmetic(c, sn.objects);
    c.xticks_scratch = sn.style.thetagrids_override.value_or(std::vector<Tick>{});
    c.yticks_scratch = sn.style.rticks_override.value_or(std::vector<Tick>{});
    std::snprintf(c.yfmt_buf, sizeof(c.yfmt_buf), "%s", sn.style.rtick_format.c_str());
}

// The 3D counterpart: the shared fields and the 3D-only ones.
void seed_cosmetic(CosmeticState& c, const RenderSnapshot3D& sn) {
    std::snprintf(c.title_buf,  sizeof(c.title_buf),  "%s", sn.title.c_str());
    std::snprintf(c.xtitle_buf, sizeof(c.xtitle_buf), "%s", sn.xtitle.c_str());
    std::snprintf(c.ytitle_buf, sizeof(c.ytitle_buf), "%s", sn.ytitle.c_str());
    std::snprintf(c.ztitle_buf, sizeof(c.ztitle_buf), "%s", sn.ztitle.c_str());
    c.grid_local = sn.grid_enabled;
    c.xticks_scratch = sn.xticks_override.value_or(std::vector<Tick>{});
    c.yticks_scratch = sn.yticks_override.value_or(std::vector<Tick>{});
    c.zticks_scratch = sn.zticks_override.value_or(std::vector<Tick>{});
    c.xscale_local = sn.xscale;
    c.yscale_local = sn.yscale;
    c.zscale_local = sn.zscale;
    std::snprintf(c.xfmt_buf, sizeof(c.xfmt_buf), "%s", sn.xtick_format.c_str());
    std::snprintf(c.yfmt_buf, sizeof(c.yfmt_buf), "%s", sn.ytick_format.c_str());
    std::snprintf(c.zfmt_buf, sizeof(c.zfmt_buf), "%s", sn.ztick_format.c_str());
    c.xfmt_bad = c.yfmt_bad = c.zfmt_bad = false;
    c.axes_style_local = sn.axes_style;
    c.origin_x_scratch = sn.axes_style.origin_x.value_or(0.0);
    c.origin_y_scratch = sn.axes_style.origin_y.value_or(0.0);
    c.origin_z_scratch = sn.axes_style.origin_z.value_or(0.0);
    c.grid_opts_local  = sn.grid_opts;
    c.legend_enabled_local = sn.legend_enabled;
    c.legend_local     = sn.legend_opts;
    c.colorbar_local   = sn.colorbar_opts;
    c.box3d_local      = sn.box_style;
    c.aspect_local     = sn.aspect;
}

// The shared slot view: limits, and in 3D the camera.
void seed_slot_view(SlotViewState& v, const RenderSnapshot& sn) {
    v.xauto_local = sn.xlim_auto; v.xmin_local = sn.xmin; v.xmax_local = sn.xmax;
    v.yauto_local = sn.ylim_auto; v.ymin_local = sn.ymin; v.ymax_local = sn.ymax;
    v.limit_stamps_local = sn.limit_stamps;
}

void seed_slot_view(SlotViewState& v, const RenderSnapshot3D& sn) {
    v.xauto_local = sn.xlim_auto; v.xmin_local = sn.xmin; v.xmax_local = sn.xmax;
    v.yauto_local = sn.ylim_auto; v.ymin_local = sn.ymin; v.ymax_local = sn.ymax;
    v.zauto_local = sn.zlim_auto; v.zmin_local = sn.zmin; v.zmax_local = sn.zmax;
    v.limit_stamps_local = sn.limit_stamps;
    v.camera_local       = sn.camera;
    v.camera_stamp_local = sn.camera_stamp;
}

void sync_scene(DataPanelState& d, const RenderSnapshot3D& sn, bool reset) {
    const auto old_size = d.planes_local.size();
    d.planes_local.resize(sn.planes.size());
    d.plane_sheets_local.resize(sn.planes.size());
    for (std::size_t i = 0; i < sn.planes.size(); ++i) {
        const auto& p = sn.planes[i];
        auto& local = d.planes_local[i];
        const bool changed = reset || local.seed.id != p.id || (!p.id && old_size != sn.planes.size());
        if (changed || local.seed.opts != p.placement_stamp || local.seed.refresh != p.refresh_stamp) {
            local.orient = p.orient;
            local.offset = p.offset;
            local.opts = p.opts;
        } else if (local.seed.zorder != p.zorder_stamp) {
            local.opts.zorder = p.opts.zorder;
        }
        local.seed = {p.id, p.placement_stamp, p.refresh_stamp, 0, p.zorder_stamp};
        sync_sheet(d.plane_sheets_local[i], p.sheet, changed);
    }

    SyncAppearance copy{d.scene_seeds, reset};
    copy(d.bars3d_local, sn.bars3d);
    copy(d.surfaces_local, sn.surfaces);
    copy(d.scatter3d_local, sn.scatter3d);
    copy(d.line3d_local, sn.lines3d);
    copy(d.surface_tri_local, sn.surface_tri);
    copy(d.isosurfaces_local, sn.isosurfaces);
    copy(d.volumes_local, sn.volumes);
    copy(d.isosurface_tets_local, sn.isosurface_tets);
    copy(d.texts_local, sn.texts);
    copy(d.quiver3d_local, sn.quivers3d);
}

// For axes on "auto", the limit fields track the resolved limits every frame
// (the snapshot only has declared defaults). Dragging a field clears `auto`,
// after which the declared value is correct. No view = no frame drawn (the
// headless panel test, or a figure no plot view shows): declared values.
void track_resolved_limits(SlotViewState& v, const PlotViewInfo* view, int slot,
                           bool xauto, bool yauto, bool zauto) {
    const DrawnLimits* r = view ? view->resolved_for(slot) : nullptr;
    if (!r) return;
    if (xauto) { v.xmin_local = r->xmin; v.xmax_local = r->xmax; }
    if (yauto) { v.ymin_local = r->ymin; v.ymax_local = r->ymax; }
    if (zauto && r->is_3d) { v.zmin_local = r->zmin; v.zmax_local = r->zmax; }
}

// Figure-level: seeded once, not on slot change (would discard an edit).
void sync_figure_from_snapshot(CosmeticState& c, const FigureSnapshot& fsnap) {
    if (!c.suptitle_synced || c.figure_legend_stamp != fsnap.stamps.legend) {
        c.figure_legend = fsnap.legend;
        c.figure_legend_stamp = fsnap.stamps.legend;
    }
    // Undo and panel imports publish new snapshots without caller setter stamps.
    if (c.suptitle_synced && c.title_generation == fsnap.generation) return;
    auto sync = [](auto& fields, const std::string& text, const auto& opts) {
        if (fields.text != text) {
            fields.text = text;
            ++fields.text_id; // discard ImGui's active buffer on an external replacement
        }
        fields.opts = opts;
    };
    const auto& t = fsnap.shared_titles;
    sync(c.suptitle, fsnap.suptitle, fsnap.suptitle_opts);
    sync(c.supxtitle, t.x, t.x_opts);
    sync(c.supytitle, t.y, t.y_opts);
    c.title_generation = fsnap.generation;
    c.suptitle_synced = true;
}

// Same once-only rule, with its own flag.
void sync_layout_from_snapshot(CosmeticState& c, const FigureSnapshot& fsnap) {
    if (c.layout_synced) return;
    c.margins_local = fsnap.margins;
    c.background_local = fsnap.background;
    c.layout_synced = true;
}

// The Cosmetic inspector's own pull.
void pull_cosmetic(CosmeticState& c, const Selection& sel, const FigureAxesSnapshot& fa) {
    if (c.synced_generation == sel.generation) return;
    if (const RenderSnapshotPolar* p = fa.snappolar()) seed_cosmetic(c, *p);
    else if (fa.snap2d()) seed_cosmetic(c, *selected_layer(sel, fa));
    else visit_cell(fa, [&](const auto& sn) { seed_cosmetic(c, sn); });
    c.synced_generation = sel.generation;
}

// What the Cosmetic helpers below reach: its own state, the shared slot view
// (already pulled), and the plot view if one shows the figure.
struct CosmeticRefs {
    CosmeticState&       cosmetic;
    SlotViewState&       slot_view;
    const PlotViewInfo*  view;
};

// A "position | label | remove" table for a tick override; true on change.
bool draw_tick_table(const char* table_id, std::vector<Tick>& scratch) {
    bool changed = false;
    int remove_i = -1;
    if (ImGui::BeginTable(table_id, 3, ImGuiTableFlags_SizingStretchProp)) {
        for (int i = 0; i < static_cast<int>(scratch.size()); ++i) {
            ImGui::PushID(i);
            ImGui::TableNextColumn();
            ImGui::SetNextItemWidth(-FLT_MIN);
            double pos = scratch[i].value;
            if (ImGui::InputDouble("##pos", &pos, 0.0, 0.0, "%.4g") && std::isfinite(pos)) {
                scratch[i].set_position(pos);
                changed = true;
            }

            ImGui::TableNextColumn();
            char lbuf[64];
            std::snprintf(lbuf, sizeof(lbuf), "%s", scratch[i].label.c_str());
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::InputText("##label", lbuf, sizeof(lbuf))) {
                // Typed, so a tick format no longer replaces it.
                scratch[i].label = lbuf;
                scratch[i].auto_label = false;
                changed = true;
            }

            ImGui::TableNextColumn();
            if (ImGui::SmallButton("x")) remove_i = i;
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (remove_i >= 0) {
        scratch.erase(scratch.begin() + remove_i);
        changed = true;
    }
    ImGui::PushID(table_id);
    if (ImGui::SmallButton("+ tick")) { scratch.push_back({0.0, "0", true}); changed = true; }
    ImGui::SameLine();
    if (ImGui::SmallButton("Clear (auto)") && !scratch.empty()) { scratch.clear(); changed = true; }
    ImGui::PopID();
    return changed;
}

void draw_secondary(const detail::SecondaryData& edge, const AxesStyle& host,
                    CosmeticState::SecondaryFields& fields, FigureEditBox& box, int idx) {
    if (!section(edge.x ? "Secondary X (top)" : "Secondary Y (right)")) return;
    ImGui::PushID(static_cast<int>(edge.id));
    SecondaryEdit edit(edge);
    auto look = edge.style;
    bool changed = false;
    if (begin_field_table("fields")) {
        field_row("Visible");
        bool visible = edge.visible;
        if (ImGui::Checkbox("##visible", &visible)) edit.visible = visible;
        field_row("Title");
        auto title = edge.title;
        if (text_field("##title", title, fields.title, sizeof(fields.title))) edit.title = title;
        field_row("Font");
        changed |= font_combo("##font", look.font_path);
        field_row("Format");
        auto fmt = edge.format;
        const bool bad = ImGui::GetActiveID() == ImGui::GetID("##format") && fields.format[0]
                         && !tick_format_ok(fields.format);
        if (bad) ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.55f, 0.15f, 0.15f, 1.0f));
        if (text_field("##format", fmt, fields.format, sizeof(fields.format)) && (fmt.empty() || tick_format_ok(fmt)))
            edit.format = fmt;
        if (bad) ImGui::PopStyleColor();
        field_row("Tick count");
        int count = edge.count;
        if (ImGui::InputInt("##count", &count) && count > 0) edit.count = count;
        field_row("Rotation");
        changed |= drag_float("##rotation", &look.tick_rotation, -360, 360, 1, "%.1f deg");
        field_row("Minor ticks");
        changed |= auto_on_off_combo("##minor", look.minor_ticks);
        end_field_table();
    }
    if (begin_field_table("look", 2)) {
        field_row("Title");
        changed |= color_swatch("##titlecol", look.title_color);
        field_next("Size");
        changed |= drag_float("##titlesize", &look.title_fontsize, 1, 96, 0.2f, "%.1f px");
        field_row("Spine");
        changed |= ImGui::Checkbox("##on", &look.spine.on);
        field_next("Color");
        const auto& spine = edge.x ? host.spines.top : host.spines.right;
        changed |= override_color("##spine", look.spine.color, spine.color.value_or(host.spine_color), "the host");
        field_row("Width");
        changed |= override_float("##width", look.spine_linewidth, host.spine_linewidth, 0, 10, 0.05f, "%.2f px", "the host");
        field_next("Ticks");
        changed |= ImGui::Checkbox("##ticks", &look.show_ticks);
        field_row("Mark");
        changed |= color_swatch("##mark", look.tick_color);
        field_next("Width");
        changed |= drag_float("##markwidth", &look.tick_linewidth, 0, 10, 0.05f, "%.2f px");
        field_row("Length");
        changed |= drag_float("##length", &look.tick_length, 0, 50, 0.1f, "%.1f px");
        field_next("Minor");
        changed |= drag_float("##minorlen", &look.minor_tick_length, 0, 50, 0.1f, "%.1f px");
        field_row("Labels");
        changed |= ImGui::Checkbox("##labels", &look.show_tick_labels);
        field_next("Color");
        changed |= color_swatch("##labelcol", look.label_color);
        field_row("Size");
        changed |= drag_float("##labelsize", &look.label_fontsize, 1, 96, 0.2f, "%.1f px");
        end_field_table();
    }
    if (changed) edit.style = std::move(look);
    auto ticks = edge.ticks.value_or(std::vector<Tick>{});
    if (draw_tick_table("positions", ticks)) edit.ticks = std::move(ticks);
    if (!edit.empty()) box.update(idx, [&](AxesEdit& e) { merge_secondary(e.secondary, edit); });
    ImGui::PopID();
}

// Figure title controls shared by the 2D and 3D panels.
template<class Options>
void draw_title_fields(const char* label, CosmeticState::TitleFields<Options>& fields, FigureEditBox& edit_box,
                       std::optional<std::string> FigureEdits::*text, std::optional<Options> FigureEdits::*style) {
    ImGui::SeparatorText(label);
    ImGui::PushID(label);
    auto& opts = fields.opts;
    auto push = [&]{ edit_box.update_figure([&](FigureEdits& f){ f.*style = opts; }); };

    // Three tables (the middle row has two pairs); matching first columns.
    if (begin_field_table("suptxt")) {
        field_row(label);
        ImGui::PushID(static_cast<int>(fields.text_id));
        auto resize = [](ImGuiInputTextCallbackData* data) {
            auto& value = *static_cast<std::string*>(data->UserData);
            value.resize(static_cast<std::size_t>(data->BufTextLen));
            data->Buf = value.data();
            return 0;
        };
        if (ImGui::InputText("##suptitle", fields.text.data(), fields.text.size() + 1,
                             ImGuiInputTextFlags_CallbackResize, resize, &fields.text))
            edit_box.update_figure([&](FigureEdits& f){ f.*text = fields.text; });
        ImGui::PopID();
        field_row("Font");
        if (font_combo("##supfont", opts.font_path)) push();
        end_field_table();
    }
    if (begin_field_table("supcs", 2)) {
        field_row("Color");
        if (color_swatch("##supcol", opts.color)) push();
        field_next("Size");
        if (drag_float("##supsz", &opts.fontsize, 1.0f, 96.0f, 0.2f, "%.1f px")) push();
        end_field_table();
    }
    if (begin_field_table("supal")) {
        field_row("Align");
        if (halign_combo("##supalign", opts.align)) push();
        field_row("Offset");
        split_begin(2);
        if (drag_float("##supox", &opts.offset_x, -2000.0f, 2000.0f, 0.5f, "x %.0f px")) push();
        split_next();
        if (drag_float("##supoy", &opts.offset_y, -2000.0f, 2000.0f, 0.5f, "y %.0f px")) push();
        split_end();
        end_field_table();
    }
    ImGui::PopID();
}

// Margins and gaps: figure-level, shared by both panels (under "Layout").
// Decoration space is measured from text, so there is no control for it.
void draw_layout_fields(CosmeticRefs& st, const FigureSnapshot& fsnap,
                        FigureEditBox& edit_box, int idx) {
    auto push_margins = [&]{ edit_box.update_figure([&](FigureEdits& f){ f.margins = st.cosmetic.margins_local; }); };
    const auto gap_field = [&](bool column) {
        const auto fraction = column ? fsnap.spacing.width : fsnap.spacing.height;
        const float pixels = column ? fsnap.col_gap : fsnap.row_gap;
        float value = fraction.value_or(pixels);
        const char* format = column ? (fraction ? "wspace %.3f" : "col %.0f px")
                                    : (fraction ? "hspace %.3f" : "row %.0f px");
        ImGui::BeginDisabled((column ? fsnap.grid_cols : fsnap.grid_rows) <= 1);
        if (drag_float(column ? "##gapc" : "##gapr", &value, 0.0f, 2000.0f, fraction ? 0.005f : 0.5f, format))
            edit_box.update_figure([&](FigureEdits& f) {
                (column ? f.col_gap : f.row_gap) = fraction ? pixels : value;
                auto& relative = column ? f.spacing.width : f.spacing.height;
                relative = fraction ? std::optional{value} : std::nullopt;
            });
        ImGui::EndDisabled();
    };

    // Split rows: each value names its side; the row label carries the unit.
    if (begin_field_table("margins")) {
        field_row("Margin px");
        split_begin(4);
        if (drag_float("##marl", &st.cosmetic.margins_local.left, 0.0f, 2000.0f, 0.5f, "L %.0f")) push_margins();
        split_next();
        if (drag_float("##marr", &st.cosmetic.margins_local.right, 0.0f, 2000.0f, 0.5f, "R %.0f")) push_margins();
        split_next();
        if (drag_float("##mart", &st.cosmetic.margins_local.top, 0.0f, 2000.0f, 0.5f, "T %.0f")) push_margins();
        split_next();
        if (drag_float("##marb", &st.cosmetic.margins_local.bottom, 0.0f, 2000.0f, 0.5f, "B %.0f")) push_margins();
        split_end();
        end_field_table();
    }
    if (begin_field_table("figbg")) {
        field_row("Background");
        if (color_swatch("##figbg", st.cosmetic.background_local))
            edit_box.update_figure([&](FigureEdits& f){ f.background = st.cosmetic.background_local; });
        end_field_table();
    }

    // A sparse grid can have gaps even when it contains just one axes.
    if (begin_field_table("gaps")) {
        field_row("Gap");
        split_begin(2);
        gap_field(true);
        split_next();
        gap_field(false);
        split_end();
        end_field_table();
    }

    // Grid weights, read from the snapshot every frame (they are journaled, so
    // no local copy is needed). Boundary drags edit the same values.
    const int grid_rows = fsnap.grid_rows;
    const int grid_cols = fsnap.grid_cols;
    auto ratio_row = [&](const char* id, const char* label, int n, bool cols) {
        if (n <= 1) return;
        std::vector<float> w = grid_weights(cols ? fsnap.col_ratios : fsnap.row_ratios, n);
        if (!begin_field_table(id)) return;
        field_row(label);
        split_begin(n);
        bool changed = false;
        for (int k = 0; k < n; ++k) {
            if (k > 0) split_next();
            ImGui::PushID(k);
            changed |= drag_float("##w", &w[static_cast<std::size_t>(k)], 0.05f, 100.0f, 0.01f, "%.2f");
            ImGui::PopID();
        }
        split_end();
        end_field_table();
        if (changed)
            edit_box.update_figure([&](FigureEdits& f) {
                if (cols) f.col_ratios = w; else f.row_ratios = w;
            });
    };
    ratio_row("colratios", "Col ratio", grid_cols, true);
    ratio_row("rowratios", "Row ratio", grid_rows, false);

    // A twin edits its host's cell. Like the ratios, read the latest patch
    // each frame so undo, imports and explicit setters need no local mirror.
    if (const auto* a = fsnap.find_cell(idx); a && begin_field_table("cell_layout")) {
        CellEdit edit;
        int z = a->slot.cell_zorder;
        field_row("Cell zorder");
        if (ImGui::InputInt("##cell_zorder", &z, 0, 0)) edit.zorder = z;
        if (a->slot.rect) {
            AxesRect r = *a->slot.rect;
            field_row("Left / bottom");
            split_begin(2);
            bool changed = drag_double("##left", &r.left, 0.001f, "%.6g");
            split_next();
            changed |= drag_double("##bottom", &r.bottom, 0.001f, "%.6g");
            split_end();
            field_row("Width / height");
            split_begin(2);
            changed |= drag_double("##width", &r.width, 0.001f, "%.6g");
            split_next();
            changed |= drag_double("##height", &r.height, 0.001f, "%.6g");
            split_end();
            if (changed && valid_axes_rect(r)) edit.rect = r;
        }
        end_field_table();
        if (edit.rect || edit.zorder) {
            FigureEdits f;
            f.cells.emplace_back(idx, edit);
            edit_box.push(std::move(f));
        }
    }

    // Read-only: the selected axes' resulting plot frame, laid out from the
    // stored measurements.
    const int live_w = st.view ? st.view->plot_w : 0;
    const int live_h = st.view ? st.view->plot_h : 0;
    if (live_w > 0 && live_h > 0) {
        const FigureLayout fl = compute_figure_layout(fsnap, *on_screen_measure(st.view, fsnap),
                                                      live_w, live_h);
        for (const auto& c : fl.cells) {
            if (c.slot.cell_id != idx) continue;
            ImGui::TextDisabled("Frame %.0f x %.0f at (%.0f, %.0f)",
                                static_cast<double>(c.frame.w), static_cast<double>(c.frame.h),
                                static_cast<double>(c.frame.x), static_cast<double>(c.frame.y));
            ImGui::TextDisabled("Reserved L%.0f R%.0f T%.0f B%.0f",
                                static_cast<double>(c.reserved.left),
                                static_cast<double>(c.reserved.right),
                                static_cast<double>(c.reserved.top),
                                static_cast<double>(c.reserved.bottom));
            break;
        }
    }
}

template <class Push>
void draw_legend_fields(LegendOptions& opts, bool& enabled, Push push_legend);

// The Figure group, shared by both panels; closed by default.
void draw_figure_group(CosmeticRefs& st, const FigureSnapshot& fsnap,
                       FigureEditBox& edit_box, int idx) {
    if (!section("Figure")) return;
    draw_title_fields("Suptitle", st.cosmetic.suptitle, edit_box, &FigureEdits::suptitle, &FigureEdits::suptitle_opts);
    draw_title_fields("Shared x title", st.cosmetic.supxtitle, edit_box, &FigureEdits::supxtitle, &FigureEdits::supxtitle_opts);
    draw_title_fields("Shared y title", st.cosmetic.supytitle, edit_box, &FigureEdits::supytitle, &FigureEdits::supytitle_opts);
    ImGui::SeparatorText("Figure legend");
    ImGui::PushID("figureLegend");
    auto& legend = st.cosmetic.figure_legend;
    draw_legend_fields(legend.opts, legend.enabled, [&] {
        edit_box.update_figure([&](FigureEdits& f) { f.legend = legend; });
    });
    ImGui::PopID();
    ImGui::SeparatorText("Layout");
    draw_layout_fields(st, fsnap, edit_box, idx);
}

template <class Push>
void draw_legend_fields(LegendOptions& opts, bool& enabled, Push push_legend) {
    if (ImGui::Checkbox("Show##legend", &enabled)) push_legend();
    ImGui::BeginDisabled(!enabled);
    if (begin_field_table("legtitle")) {
        field_row("Columns");
        if (ImGui::InputInt("##legcols", &opts.ncols)) {
            opts.ncols = std::max(0, opts.ncols);
            push_legend();
        }
        field_row("Title");
        char title[256];
        std::snprintf(title, sizeof(title), "%s", opts.title.c_str());
        if (ImGui::InputText("##legtitle", title, sizeof(title))) {
            opts.title = title;
            push_legend();
        }
        field_row("Title size");
        float size = opts.title_fontsize.value_or(opts.fontsize);
        if (drag_float("##legtsz", &size, 1.0f, 96.0f, 0.2f, "%.1f px")) {
            opts.title_fontsize = size;
            push_legend();
        }
        field_row("Title color");
        auto color = opts.title_color.value_or(opts.text_color);
        if (color_swatch("##legtcol", color)) {
            opts.title_color = color;
            push_legend();
        }
        if (ImGui::SmallButton("Inherit text style")) {
            opts.title_fontsize.reset();
            opts.title_color.reset();
            push_legend();
        }
        end_field_table();
    }
    if (begin_field_table("legtext", 2)) {
        field_row("Text");
        if (color_swatch("##legtextcol", opts.text_color)) push_legend();
        field_next("Size");
        if (drag_float("##legsz", &opts.fontsize, 1.0f, 96.0f, 0.2f, "%.1f px")) push_legend();
        end_field_table();
    }
    if (begin_field_table("legpos")) {
        field_row("Font");
        if (font_combo("##legfont", opts.font_path)) push_legend();
        field_row("Anchor");
        if (legend_anchor_combo("##leganchor", opts.anchor)) {
            opts.anchor_x.reset();
            opts.anchor_y.reset();
            push_legend();
        }
        field_row("Margin");
        if (drag_float("##legmargin", &opts.margin, 0.0f, 400.0f, 0.5f, "%.0f px")) push_legend();
        field_row("Offset");
        split_begin(2);
        if (drag_float("##legox", &opts.offset_x, -400.0f, 400.0f, 0.5f, "x %.0f px")) push_legend();
        split_next();
        if (drag_float("##legoy", &opts.offset_y, -400.0f, 400.0f, 0.5f, "y %.0f px")) push_legend();
        split_end();
        end_field_table();
    }
    if (ImGui::Checkbox("Frame##legendframe", &opts.frameon)) push_legend();
    ImGui::BeginDisabled(!opts.frameon);
    if (begin_field_table("legendframe", 3)) {
        field_row("Fill");
        if (color_swatch("##legfill", opts.frame_color)) push_legend();
        field_next("Border");
        if (color_swatch("##legborder", opts.border_color)) push_legend();
        field_next("Width");
        if (drag_float("##legbw", &opts.border_linewidth, 0.0f, 6.0f, 0.02f, "%.2f px")) push_legend();
        end_field_table();
    }
    ImGui::EndDisabled();
    ImGui::EndDisabled();

}

template <typename Edit, typename Push>
void draw_legend_colorbar_group(CosmeticRefs& st, bool has_colorbar, Push&& push) {
    if (!section("Legend & colorbar")) return;
    ImGui::SeparatorText("Legend");
    draw_legend_fields(st.cosmetic.legend_local, st.cosmetic.legend_enabled_local, [&] {
        push([&](Edit& e) {
            e.legend_enabled = st.cosmetic.legend_enabled_local;
            e.legend_opts = st.cosmetic.legend_local;
        });
    });
    auto push_colorbar = [&]{ push([&](Edit& e){ e.colorbar_opts = st.cosmetic.colorbar_local; }); };
    ImGui::SeparatorText("Colorbar");
    // Colorbars are requested per plot object; these cosmetics style every bar.
    if (!has_colorbar)
        ImGui::TextDisabled("No colorbar on this axis.");
    if (begin_field_table("cbtext", 2)) {
        field_row("Text");
        if (color_swatch("##cbtextcol", st.cosmetic.colorbar_local.text_color)) push_colorbar();
        field_next("Size");
        if (drag_float("##cbsz", &st.cosmetic.colorbar_local.fontsize, 1.0f, 96.0f, 0.2f, "%.1f px")) push_colorbar();
        end_field_table();
    }
    if (begin_field_table("cbfont")) {
        field_row("Font");
        if (font_combo("##cbfont", st.cosmetic.colorbar_local.font_path)) push_colorbar();
        end_field_table();
    }
    if (begin_field_table("cbborder", 2)) {
        field_row("Border");
        if (color_swatch("##cbborder", st.cosmetic.colorbar_local.border_color)) push_colorbar();
        field_next("Width");
        if (drag_float("##cbbw", &st.cosmetic.colorbar_local.border_linewidth, 0.0f, 6.0f, 0.02f, "%.2f px")) push_colorbar();
        end_field_table();
    }
    if (begin_field_table("cbanchor")) {
        field_row("Anchor");
        if (colorbar_anchor_combo("##cbanchor", st.cosmetic.colorbar_local.anchor)) push_colorbar();
        end_field_table();
    }
    if (begin_field_table("cbsize", 2)) {
        field_row("Bar");
        if (drag_float("##cbwidth", &st.cosmetic.colorbar_local.width, 1.0f, 200.0f, 0.5f, "%.0f px")) push_colorbar();
        field_next("Margin");
        if (drag_float("##cbmargin", &st.cosmetic.colorbar_local.margin, 0.0f, 400.0f, 0.5f, "%.0f px")) push_colorbar();
        end_field_table();
    }
    if (begin_field_table("cboffset")) {
        field_row("Offset");
        split_begin(2);
        if (drag_float("##cbox", &st.cosmetic.colorbar_local.offset_x, -400.0f, 400.0f, 0.5f, "x %.0f px")) push_colorbar();
        split_next();
        if (drag_float("##cboy", &st.cosmetic.colorbar_local.offset_y, -400.0f, 400.0f, 0.5f, "y %.0f px")) push_colorbar();
        split_end();
        end_field_table();
    }
}

// The Cosmetic panel for a 3D slot (separate from 2D: nearly every section
// differs).
void draw_cosmetic_3d(CosmeticRefs& st, const RenderSnapshot3D& sn,
                      const FigureSnapshot& fsnap, FigureEditBox& edit_box, int idx) {
    auto& sty = st.cosmetic.axes_style_local;

    auto push_style  = [&]{ edit_box.update3d(idx, [&](AxesEdit3D& e){ e.axes_style = sty; }); };
    auto push_grid   = [&]{ edit_box.update3d(idx, [&](AxesEdit3D& e){ e.grid_opts  = st.cosmetic.grid_opts_local; }); };
    auto push_camera = [&]{ st.slot_view.camera_local = clamp_camera(st.slot_view.camera_local);
                            edit_box.update3d(idx, [&](AxesEdit3D& e){
                                e.camera = st.slot_view.camera_local;
                                e.camera_seen = sn.camera_stamp;
                            }); };
    auto push_box    = [&]{ edit_box.update3d(idx, [&](AxesEdit3D& e){ e.box_style = st.cosmetic.box3d_local; }); };
    // Clamped: Axes3D::set_box_aspect() rejects non-positive sides. Like the
    // setter, back to Aspect3D::Auto (one edit, so one undo restores both).
    auto push_aspect = [&]{
        st.cosmetic.aspect_local.x = std::clamp(st.cosmetic.aspect_local.x, 0.05, 20.0);
        st.cosmetic.aspect_local.y = std::clamp(st.cosmetic.aspect_local.y, 0.05, 20.0);
        st.cosmetic.aspect_local.z = std::clamp(st.cosmetic.aspect_local.z, 0.05, 20.0);
        edit_box.update3d(idx, [&](AxesEdit3D& e){
            e.aspect = st.cosmetic.aspect_local;
            e.aspect_mode = Aspect3D::Auto;
        });
    };

    // Five groups:
    //   View   -- camera, box, grid
    //   Figure -- suptitle, layout
    //   Axis   -- titles, axis frame
    //   Ticks  -- limits (first), ticks and labels
    //   Legend & colorbar -- shared with 2D

    // ==== View ============================================================
    if (section("View", true)) {
        ImGui::SeparatorText("Camera");
        const bool persp = st.slot_view.camera_local.projection == Projection::Perspective;
        if (begin_field_table("cam3d", 2)) {
            field_row("Azim");
            if (drag_double("##azim", &st.slot_view.camera_local.azimuth, 0.25f, "%.1f deg")) push_camera();
            field_next("Elev");
            if (drag_double("##elev", &st.slot_view.camera_local.elevation, 0.25f, "%.1f deg")) push_camera();
            // FOV only under perspective.
            field_row("Zoom");
            if (drag_double("##zoom3d", &st.slot_view.camera_local.zoom, 0.005f, "%.2fx")) push_camera();
            if (persp) {
                field_next("FOV");
                if (drag_double("##fov3d", &st.slot_view.camera_local.fov, 0.1f, "%.0f deg")) push_camera();
            }
            end_field_table();
        }
        if (begin_field_table("cam3dp")) {
            field_row("Projection");
            if (projection_combo("##proj3d", st.slot_view.camera_local.projection)) push_camera();
            end_field_table();
        }
        // No distance control: the box is fitted every frame, and under
        // perspective fov determines the eye distance; zoom magnifies.
        ImGui::TextDisabled("Target %.2f, %.2f, %.2f",
                            st.slot_view.camera_local.target.x, st.slot_view.camera_local.target.y,
                            st.slot_view.camera_local.target.z);
        if (persp)
            ImGui::TextDisabled("Wider fov = closer camera. The box fills the cell either way.");
        if (ImGui::SmallButton("Reset view")) {
            st.slot_view.camera_local = sn.default_camera;
            edit_box.update3d(idx, [&](AxesEdit3D& e){
                e.camera = st.slot_view.camera_local;
                e.camera_seen = sn.camera_stamp;
            });
        }
        ImGui::SameLine();
        ImGui::TextDisabled("(or double-click the plot)");
        ImGui::TextDisabled(persp
            ? "Navigate: drag to orbit, W/S dolly, AD/QE move, scroll to zoom."
            : "Navigate: drag to orbit, WASD/QE to move, scroll to zoom.");
        ImGui::SeparatorText("Box");
        if (begin_field_table("box3d")) {
            field_row("Aspect");
            split_begin(3);
            if (drag_double("##aspx", &st.cosmetic.aspect_local.x, 0.005f, "x %.2f")) push_aspect();
            split_next();
            if (drag_double("##aspy", &st.cosmetic.aspect_local.y, 0.005f, "y %.2f")) push_aspect();
            split_next();
            if (drag_double("##aspz", &st.cosmetic.aspect_local.z, 0.005f, "z %.2f")) push_aspect();
            split_end();
            // Axes3D::set_aspect(): Equal sizes the box from the limits; the
            // sides above are Auto's (and set_box_aspect() returns to it).
            field_row("Equal");
            {
                static const char* const kModes[] = {"Off", "x y z", "x y", "x z", "y z"};
                int m = static_cast<int>(sn.aspect_mode);
                if (ImGui::Combo("##aspmode", &m, kModes, IM_ARRAYSIZE(kModes)))
                    edit_box.update3d(idx, [&](AxesEdit3D& e){ e.aspect_mode = static_cast<Aspect3D>(m); });
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("One unit as long on the named axes (a decade on log); the limits stay.");
            }
            field_row("Margin");
            if (drag_float("##boxmargin", &st.cosmetic.box3d_local.margin, 0.0f, 0.45f, 0.001f, "%.3f")) push_box();
            end_field_table();
        }
        // Chosen, not measured: 3D label positions depend on the camera fit.
        ImGui::TextDisabled("Margin reserves room for labels, which move with the camera.");
        // Box3DStyle::pane_xy, ...: the camera picks which face is the back one.
        // Shown from the snapshot and sent as one pane changed over the pending
        // box (else the drawn one), so a newer set_box_visible() on another
        // pane is not overwritten by the selection-time copy.
        if (begin_field_table("panes3d", 3)) {
            auto pane = [&](const char* id, bool Box3DStyle::*f) {
                bool on = sn.box_style.*f;
                if (!ImGui::Checkbox(id, &on)) return;
                st.cosmetic.box3d_local.*f = on;
                edit_box.update3d(idx, [&](AxesEdit3D& e){
                    Box3DStyle b = e.box_style ? *e.box_style : sn.box_style;
                    b.*f = on;
                    e.box_style = b;
                });
            };
            field_row("Pane xy");
            pane("##panexy", &Box3DStyle::pane_xy);
            field_next("yz");
            pane("##paneyz", &Box3DStyle::pane_yz);
            field_next("zx");
            pane("##panezx", &Box3DStyle::pane_zx);
            end_field_table();
        }
        // Axes3D::set_xaxis_visible(), ...: line, ticks, labels, title, grid.
        if (begin_field_table("axes3don", 3)) {
            field_row("Axis x");
            bool x = sn.xaxis_on, y = sn.yaxis_on, z = sn.zaxis_on;
            if (ImGui::Checkbox("##xaxis3d", &x)) edit_box.update3d(idx, [&](AxesEdit3D& e){ e.xaxis_on = x; });
            field_next("y");
            if (ImGui::Checkbox("##yaxis3d", &y)) edit_box.update3d(idx, [&](AxesEdit3D& e){ e.yaxis_on = y; });
            field_next("z");
            if (ImGui::Checkbox("##zaxis3d", &z)) edit_box.update3d(idx, [&](AxesEdit3D& e){ e.zaxis_on = z; });
            end_field_table();
        }
        if (begin_field_table("boxcol", 2)) {
            field_row("Color");
            if (color_swatch("##panecol", st.cosmetic.box3d_local.pane_color)) push_box();
            field_next("Edge color");
            if (color_swatch("##paneedge", st.cosmetic.box3d_local.pane_edge_color)) push_box();
            end_field_table();
        }
        // "##grid3d" suffix avoids an id clash with a same-named header.
        if (ImGui::Checkbox("Grid##grid3d", &st.cosmetic.grid_local))
            edit_box.update3d(idx, [&](AxesEdit3D& e){ e.grid_enabled = st.cosmetic.grid_local; });
        ImGui::BeginDisabled(!st.cosmetic.grid_local);
        if (begin_field_table("grid3d", 3)) {
            field_row("Color");
            if (color_swatch("##gridcol3d", st.cosmetic.grid_opts_local.color)) push_grid();
            field_next("Style");
            if (linestyle_combo("##gridls3d", st.cosmetic.grid_opts_local.linestyle)) push_grid();
            field_next("Width");
            if (drag_float("##gridw3d", &st.cosmetic.grid_opts_local.linewidth, 0.1f, 10.0f, 0.05f, "%.2f px")) push_grid();
            // Lines at the minor ticks too (Axis > Ticks' Minor), in their own colour.
            field_row("Minor");
            if (ImGui::Checkbox("##gridminor3d", &st.cosmetic.grid_opts_local.minor)) push_grid();
            field_next("Color");
            ImGui::BeginDisabled(!st.cosmetic.grid_opts_local.minor);
            if (color_swatch("##gridmincol3d", st.cosmetic.grid_opts_local.minor_color)) push_grid();
            ImGui::EndDisabled();
            end_field_table();
        }
        ImGui::EndDisabled();
    }

    // ==== Figure ==========================================================
    // Shared with the 2D panel.
    draw_figure_group(st, fsnap, edit_box, idx);

    // ==== Axis ============================================================
    if (section("Axis", true)) {
        ImGui::SeparatorText("Titles");
        // Each title's text field, then its color and size on the next row
        // (separate tables; no column span).
        struct TitleUi {
            const char* label; const char* id;
            char* buf; std::size_t cap;
            std::optional<std::string> AxesEdit3D::*text;
            unsigned long long TitleStamps::*stamp;
            Color* color; float* size;
        };
        const TitleUi titles[4] = {
            { "Title",   "title",  st.cosmetic.title_buf,  sizeof(st.cosmetic.title_buf),  &AxesEdit3D::title, &TitleStamps::title,
              &sty.title_color,  &sty.title_fontsize },
            { "X title", "xtitle", st.cosmetic.xtitle_buf, sizeof(st.cosmetic.xtitle_buf), &AxesEdit3D::xtitle, &TitleStamps::xtitle,
              &sty.xtitle_color, &sty.xtitle_fontsize },
            { "Y title", "ytitle", st.cosmetic.ytitle_buf, sizeof(st.cosmetic.ytitle_buf), &AxesEdit3D::ytitle, &TitleStamps::ytitle,
              &sty.ytitle_color, &sty.ytitle_fontsize },
            { "Z title", "ztitle", st.cosmetic.ztitle_buf, sizeof(st.cosmetic.ztitle_buf), &AxesEdit3D::ztitle, &TitleStamps::ztitle,
              &sty.ztitle_color, &sty.ztitle_fontsize },
        };
        for (const TitleUi& t : titles) {
            ImGui::PushID(t.id);
            if (begin_field_table("text")) {
                field_row(t.label);
                if (ImGui::InputText("##text", t.buf, t.cap))
                    edit_box.update3d(idx, [&](AxesEdit3D& e){
                        e.*t.text = std::string(t.buf);
                        e.title_seen.*t.stamp = sn.title_stamps.*t.stamp;
                    });
                end_field_table();
            }
            if (begin_field_table("style", 2)) {
                field_row("Color");
                if (color_swatch("##color", *t.color)) push_style();
                field_next("Size");
                if (drag_float("##size", t.size, 1.0f, 96.0f, 0.2f, "%.1f px")) push_style();
                end_field_table();
            }
            ImGui::PopID();
        }
        if (begin_field_table("font3d")) {
            field_row("Font");
            if (font_combo("##axesfont3d", sty.font_path)) push_style();
            end_field_table();
        }
        ImGui::SeparatorText("Axis frame");
        if (begin_field_table("spine3d", 2)) {
            field_row("Color");
            if (color_swatch("##spinecol3d", sty.spine_color)) push_style();
            field_next("Width");
            if (drag_float("##spinew3d", &sty.spine_linewidth, 0.1f, 10.0f, 0.05f, "%.2f px")) push_style();
            end_field_table();
        }
        if (begin_field_table("framemargin3d")) {
            field_row("Margin");
            if (drag_float("##framemargin3d", &sty.frame_margin, 0.0f, 400.0f, 0.5f, "%.0f px")) push_style();
            end_field_table();
        }
        ImGui::SeparatorText("Axis position");
        {
            // Six placements (two coordinates per axis). Auto is the silhouette
            // edge; Low/High are fixed box faces.
            struct Pos3 {
                const char*   label;
                bool          row;    // starts a row, rather than continuing one
                AxisPosition* pos;
                const std::optional<double>* pin;   // what supersedes it
            };
            const Pos3 pos3[6] = {
                { "X at y", true,  &sty.xaxis_y, &sty.origin_y },
                { "and z",  false, &sty.xaxis_z, &sty.origin_z },
                { "Y at x", true,  &sty.yaxis_x, &sty.origin_x },
                { "and z",  false, &sty.yaxis_z, &sty.origin_z },
                { "Z at x", true,  &sty.zaxis_x, &sty.origin_x },
                { "and y",  false, &sty.zaxis_y, &sty.origin_y },
            };
            if (begin_field_table("axpos3d", 2)) {
                int id = 0;
                for (const Pos3& p : pos3) {
                    ImGui::PushID(id++);
                    if (p.row) field_row(p.label); else field_next(p.label);
                    // Greyed while its component is pinned.
                    ImGui::BeginDisabled(p.pin->has_value());
                    if (axis_position_combo("##pos", *p.pos, "Auto (camera)")) push_style();
                    ImGui::EndDisabled();
                    ImGui::PopID();
                }
                end_field_table();
            }

            // Three origin components (not six pins): x and z axes share the
            // same y.
            ImGui::TextDisabled("Origin components, which supersede the above.");
            struct Org {
                const char* label;
                std::optional<double>* pin;
                double* scratch;
                const double* lo;
                const double* hi;
            };
            const Org orgs[3] = {
                { "at x", &sty.origin_x, &st.cosmetic.origin_x_scratch, &st.slot_view.xmin_local, &st.slot_view.xmax_local },
                { "at y", &sty.origin_y, &st.cosmetic.origin_y_scratch, &st.slot_view.ymin_local, &st.slot_view.ymax_local },
                { "at z", &sty.origin_z, &st.cosmetic.origin_z_scratch, &st.slot_view.zmin_local, &st.slot_view.zmax_local },
            };
            if (begin_field_table("origin3d")) {
                for (const Org& o : orgs) {
                    ImGui::PushID(o.label);
                    field_row(o.label);
                    bool pinned = o.pin->has_value();
                    if (ImGui::Checkbox("##pin", &pinned)) {
                        if (pinned) *o.pin = *o.scratch;
                        else        o.pin->reset();
                        push_style();
                    }
                    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
                    ImGui::BeginDisabled(!pinned);
                    // The checkbox used the fill width; request it again.
                    ImGui::SetNextItemWidth(-FLT_MIN);
                    if (drag_double("##pinval", o.scratch, limit_drag_speed(*o.lo, *o.hi))) {
                        *o.pin = *o.scratch;
                        push_style();
                    }
                    ImGui::EndDisabled();
                    ImGui::PopID();
                }
                end_field_table();
            }
        }
        ImGui::TextDisabled("An Auto edge turns with the camera. Titles stay");
        ImGui::TextDisabled("on it even when the line moves inward.");
    }

    // ==== Ticks ===========================================================
    if (section("Ticks", true)) {
        ImGui::SeparatorText("Limits");
        struct AxisLim {
            const char* label;
            double* lo; double* hi;
            std::optional<double> AxesEdit3D::*lo_field;
            std::optional<double> AxesEdit3D::*hi_field;
            std::optional<bool>   AxesEdit3D::*auto_field;
        };
        const AxisLim axes[3] = {
            { "X", &st.slot_view.xmin_local, &st.slot_view.xmax_local,
              &AxesEdit3D::xmin, &AxesEdit3D::xmax, &AxesEdit3D::xlim_auto },
            { "Y", &st.slot_view.ymin_local, &st.slot_view.ymax_local,
              &AxesEdit3D::ymin, &AxesEdit3D::ymax, &AxesEdit3D::ylim_auto },
            { "Z", &st.slot_view.zmin_local, &st.slot_view.zmax_local,
              &AxesEdit3D::zmin, &AxesEdit3D::zmax, &AxesEdit3D::zlim_auto },
        };
        if (begin_field_table("lim3d")) {
            for (const AxisLim& a : axes) {
                ImGui::PushID(a.label);
                auto push = [&]{
                    // Refuse a degenerate pair, as Axes3D::set_xlim() does.
                    if (*a.lo == *a.hi) return;
                    edit_box.update3d(idx, [&](AxesEdit3D& e){
                        e.*a.lo_field = *a.lo;
                        e.*a.hi_field = *a.hi;
                        e.*a.auto_field = false;
                        e.lim_seen = sn.limit_stamps;
                    });
                };
                // Drag fields (Ctrl+click types an exact value).
                const float speed = limit_drag_speed(*a.lo, *a.hi);
                field_row(a.label);
                split_begin(2);
                if (drag_double("##lo", a.lo, speed)) push();
                split_next();
                if (drag_double("##hi", a.hi, speed)) push();
                split_end();
                ImGui::PopID();
            }
            end_field_table();
        }
        // Limits set the data range the box spans, not its size.
        ImGui::TextDisabled("Limits set the range the box spans.");
        ImGui::TextDisabled("Its size is under View: Box aspect and the camera.");

        // Per axis, as the 2D panel's Scale rows.
        ImGui::SeparatorText("Scale");
        {
            struct ScaleAxis3 {
                const char* id;
                AxisScale* scale;
                std::optional<AxisScale> AxesEdit3D::* field;
                char* fmt;
                std::size_t fmt_size;
                bool* bad;
                std::optional<std::string> AxesEdit3D::* fmt_field;
            };
            auto& c = st.cosmetic;
            const ScaleAxis3 scale_axes[3] = {
                {"X", &c.xscale_local, &AxesEdit3D::xscale, c.xfmt_buf, sizeof(c.xfmt_buf), &c.xfmt_bad,
                 &AxesEdit3D::xtick_format},
                {"Y", &c.yscale_local, &AxesEdit3D::yscale, c.yfmt_buf, sizeof(c.yfmt_buf), &c.yfmt_bad,
                 &AxesEdit3D::ytick_format},
                {"Z", &c.zscale_local, &AxesEdit3D::zscale, c.zfmt_buf, sizeof(c.zfmt_buf), &c.zfmt_bad,
                 &AxesEdit3D::ztick_format},
            };
            if (begin_field_table("scale3d", 2)) {
                for (const ScaleAxis3& a : scale_axes) {
                    ImGui::PushID(a.id);
                    auto push_scale = [&]{
                        const AxisScale v = *a.scale;
                        edit_box.update3d(idx, [&](AxesEdit3D& e){ e.*a.field = v; });
                    };
                    field_row(a.id);
                    if (scale_combo("##scale", a.scale->kind)) push_scale();
                    if (!a.scale->linear()) {
                        field_next("Base");
                        double b = a.scale->base;
                        if (drag_double("##base", &b, 0.05f, "%.4g") && std::isfinite(b) && b > 1.0) {
                            a.scale->base = b;
                            push_scale();
                        }
                        if (a.scale->kind == Scale::Symlog) {
                            field_row("Linear to");
                            double t = a.scale->linthresh;
                            if (drag_double("##linthresh", &t, 0.01f, "%.4g") && std::isfinite(t) && t > 0.0) {
                                a.scale->linthresh = t;
                                push_scale();
                            }
                        }
                    }
                    field_row("Format");
                    // As the 2D Format row: red while refused, sent once accepted.
                    if (*a.bad) ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.55f, 0.15f, 0.15f, 1.0f));
                    const bool typed = ImGui::InputTextWithHint("##fmt", "%g", a.fmt, a.fmt_size);
                    if (*a.bad) ImGui::PopStyleColor();
                    if (ImGui::IsItemHovered())
                        ImGui::SetTooltip("printf for one number: %%.2f, %%.0f%%%%, %%.1e ... Empty = the scale's default.");
                    if (typed) {
                        const std::string f = a.fmt;
                        *a.bad = !f.empty() && !tick_format_ok(f);
                        if (!*a.bad) edit_box.update3d(idx, [&](AxesEdit3D& e){ e.*a.fmt_field = f; });
                    }
                    ImGui::PopID();
                }
                end_field_table();
            }
        }
        ImGui::SeparatorText("Ticks & labels");
        // Per axis: marks and labels together (the grid stays).
        if (begin_field_table("tickshow3d", 3)) {
            field_row("Show X");
            if (ImGui::Checkbox("##showx3d", &sty.show_xticks)) push_style();
            field_next("Y");
            if (ImGui::Checkbox("##showy3d", &sty.show_yticks)) push_style();
            field_next("Z");
            if (ImGui::Checkbox("##showz3d", &sty.show_zticks)) push_style();
            // Unlabelled marks between the majors; Auto = on for log/symlog.
            field_row("Minor X");
            if (auto_on_off_combo("##minorx3d", sty.minor_xticks)) push_style();
            field_next("Y");
            if (auto_on_off_combo("##minory3d", sty.minor_yticks)) push_style();
            field_next("Z");
            if (auto_on_off_combo("##minorz3d", sty.minor_zticks)) push_style();
            end_field_table();
        }
        // The look: Both, then each axis' own.
        if (tick_look_table(sty, 3, -1, true, true)) push_style();
        // Tick tables choose which numbers show (labels are thinned per camera).
        ImGui::TextDisabled("Labels are thinned to fit the edge they sit on.");

        struct AxisTicks {
            const char* label; const char* id;
            std::vector<Tick>* scratch;
            std::optional<std::vector<Tick>> AxesEdit3D::*field;
        };
        const AxisTicks tt[3] = {
            { "X ticks", "xt3d", &st.cosmetic.xticks_scratch, &AxesEdit3D::xticks_override },
            { "Y ticks", "yt3d", &st.cosmetic.yticks_scratch, &AxesEdit3D::yticks_override },
            { "Z ticks", "zt3d", &st.cosmetic.zticks_scratch, &AxesEdit3D::zticks_override },
        };
        for (const AxisTicks& a : tt) {
            ImGui::TextDisabled("%s", a.label);
            if (draw_tick_table(a.id, *a.scratch))
                edit_box.update3d(idx, [&](AxesEdit3D& e){ e.*a.field = *a.scratch; });
        }
    }

    // Planes, bar grids and surfaces are edited in their Data-panel tabs.

    // ==== Legend & colorbar ===============================================
    // Shared with the 2D panel; styling is the axes'.
    draw_legend_colorbar_group<AxesEdit3D>(
        st, !find_colorbar_requests(sn).empty(),
        [&](auto&& fn){ edit_box.update3d(idx, fn); });
}

} // namespace

const AxesLayout* find_cell_at(const std::vector<AxesLayout>& layout, float x, float y) {
    if (const auto* frame = find_hint_cell(layout, x, y)) return frame;
    // Outside all frames, retain selection by the decorated subplot.
    const AxesLayout* hit = nullptr;
    for (const AxesLayout& al : layout) {
        const PlotRect& c = al.cell;
        if (x >= c.x && x < c.x + c.w && y >= c.y && y < c.y + c.h &&
            (!hit || hit->slot.paint_key() <= al.slot.paint_key())) hit = &al;
    }
    return hit;
}

namespace {

// An axis the program set since the limits were seeded (its stamp moved)
// re-seeds from the snapshot, so the Limits fields show what is drawn.
template <typename Snap>
void follow_program_limits(SlotViewState& v, const Snap& sn) {
    LimitStamps& have = v.limit_stamps_local;
    if (have.x != sn.limit_stamps.x) {
        v.xauto_local = sn.xlim_auto; v.xmin_local = sn.xmin; v.xmax_local = sn.xmax;
    }
    if (have.y != sn.limit_stamps.y) {
        v.yauto_local = sn.ylim_auto; v.ymin_local = sn.ymin; v.ymax_local = sn.ymax;
    }
    if constexpr (requires { sn.zmin; })
        if (have.z != sn.limit_stamps.z) {
            v.zauto_local = sn.zlim_auto; v.zmin_local = sn.zmin; v.zmax_local = sn.zmax;
        }
    have = sn.limit_stamps;
}

} // namespace

const FigureAxesSnapshot* normalize_selection(Selection& sel, const FigureSnapshot& fsnap) {
    if (fsnap.axes.empty()) {
        sel.select(0);
        return nullptr;
    }
    const FigureAxesSnapshot* fa = fsnap.find_cell(sel.slot);
    // Only the initial choice prefers grid position one, regardless of creation order.
    if (!sel.slot) {
        for (const auto& cell : fsnap.axes)
            if (cell.slot.index == 1) { fa = &cell; break; }
    }
    if (!fa) fa = &fsnap.axes.front();
    // Normalized: File > Resize and the Save dialog read selection.slot.
    sel.select(fa->slot.cell_id);
    // A twin that is gone (or a 3D cell) leaves the cell's own axes.
    if (sel.layer && (!fa->layer2d(sel.layer) || fa->slot.key(sel.layer) != sel.key()))
        sel.select_layer(0);
    return fa;
}

const RenderSnapshot* selected_layer(const Selection& sel, const FigureAxesSnapshot& fa) {
    const RenderSnapshot* s = fa.layer2d(sel.layer);
    return s ? s : fa.snap2d();
}

SlotViewState& slot_view(FigureContext& ctx) {
    SlotViewState& v = ctx.slot_view_state;
    const FigureAxesSnapshot* fa = normalize_selection(ctx.selection, ctx.snap);
    if (!fa) return v;
    // A twinned cell's: the selected layer's limits.
    const RenderSnapshot* layer = fa->snap2d() ? selected_layer(ctx.selection, *fa) : nullptr;
    if (v.synced_generation != ctx.selection.generation) {
        if (layer) seed_slot_view(v, *layer);
        else visit_cell(*fa, [&](const auto& sn) { seed_slot_view(v, sn); });
        v.synced_generation = ctx.selection.generation;
        return v;
    }
    if (layer) follow_program_limits(v, *layer);
    else visit_cell(*fa, [&](const auto& sn) { follow_program_limits(v, sn); });
    if (const RenderSnapshot3D* sn = fa->snap3d()) {
        // The program set the camera since it was seeded: follow it, or the next
        // drag would start from a view no longer on screen.
        if (v.camera_stamp_local != sn->camera_stamp) {
            v.camera_local = sn->camera;
            v.camera_stamp_local = sn->camera_stamp;
        }
    }
    return v;
}

void pull_data_panel(DataPanelState& d, const Selection& sel, const FigureAxesSnapshot& fa) {
    const bool reset = d.synced_generation != sel.generation;
    if (const RenderSnapshot3D* sn = fa.snap3d()) sync_scene(d, *sn, reset);
    else if (const RenderSnapshot* sn2 = selected_layer(sel, fa)) sync_sheet(d.sheet_local, *sn2, reset);
    d.synced_generation = sel.generation;
}

void push_figure_id(std::uint64_t figure_id) {
    // A process-wide counter: an int holds any id a run will reach.
    ImGui::PushID(static_cast<int>(figure_id));
}

PlotNavGate update_plot_selection(Selection& sel, PlotViewState& pv, const FigureSnapshot& fsnap,
                                  const std::vector<AxesLayout>& layout,
                                  const PlotPointer& in) {
    PlotNavGate gate;
    // Navigation pulls the shared slot view itself, after any change made here.
    const FigureAxesSnapshot* cur = normalize_selection(sel, fsnap);
    const int selected = cur ? cur->slot.cell_id : -1;
    // Pan and box zoom affect the whole cell. Even an unselected twin
    // must not inherit an old gesture when replaced during the drag.
    if (!cur || (pv.press_on_selected && (pv.press_key != sel.key()
            || pv.press_twin_x != cur->slot.twin_x || pv.press_twin_y != cur->slot.twin_y))) {
        pv.press_slot = -1;
        pv.press_on_selected = false;
        pv.box.active = false;
        pv.selected_by_last_click = false;
        if (!cur) return gate;
    }

    const AxesLayout* under = find_cell_at(layout, in.x, in.y);
    const int under_slot = under ? under->slot.cell_id : -1;

    if (in.pressed) {
        pv.press_key         = sel.key();
        pv.press_twin_x      = cur->slot.twin_x;
        pv.press_twin_y      = cur->slot.twin_y;
        pv.press_slot        = under_slot;
        pv.press_on_selected = under_slot == selected;
        // A double-click whose first click selected this cell doesn't reset it.
        gate.reset = in.double_clicked && pv.press_on_selected
                     && !pv.selected_by_last_click;
        pv.selected_by_last_click = false;
        // Shift at the press makes the whole drag a box zoom (2D, Navigate on).
        pv.box.active = pv.navigate_enabled && in.shift && pv.press_on_selected
                        && !gate.reset && cur->snap2d();
        pv.box.cancelled = false;
        pv.box.x0 = pv.box.x1 = in.x;
        pv.box.y0 = pv.box.y1 = in.y;
    }
    // Esc ends the box but not the press: the rest of the drag does nothing.
    if (pv.box.active && !(in.active || in.released)) pv.box.active = false;
    if (pv.box.active && in.escape) pv.box.cancelled = true;
    if (pv.box.active && !pv.box.cancelled) {
        pv.box.x1 = in.x;
        pv.box.y1 = in.y;
    }

    gate.box = pv.box.active && !pv.box.cancelled && in.active;
    gate.box_done = pv.box.active && !pv.box.cancelled && in.released;
    gate.drag = in.active && pv.press_on_selected && !pv.box.active;
    const bool over_selected = in.hovered && under_slot == selected;
    gate.wheel = over_selected;
    gate.keys  = over_selected || gate.drag;

    if (in.released) {
        // A click (not a drag) that ends in the cell it began in.
        if (!in.dragged && pv.press_slot >= 0 && under_slot == pv.press_slot
            && pv.press_slot != selected) {
            sel.select(pv.press_slot);
            pv.selected_by_last_click = true;
        }
        pv.press_slot        = -1;
        pv.press_on_selected = false;
        pv.box.active        = false;
    }
    return gate;
}

GridBoundary find_grid_boundary(const FigureSnapshot& fsnap, const GridTracks& t,
                                float x, float y, float tol) {
    const int cols = static_cast<int>(t.col_x.size());
    const int rows = static_cast<int>(t.row_y.size());
    // Whether a subplot covers both sides of boundary k at track `other`.
    auto crossed = [&](bool col_boundary, int k, int other) {
        for (const auto& fa : fsnap.axes) {
            const AxesSlot& s = fa.slot;
            if (s.is_free()) continue;
            if (col_boundary) {
                if (s.col0() < k && k <= s.col1() && s.row0() <= other && other <= s.row1())
                    return true;
            } else {
                if (s.row0() < k && k <= s.row1() && s.col0() <= other && other <= s.col1())
                    return true;
            }
        }
        return false;
    };
    // The track of the other axis containing `v`, or -1.
    auto track_at = [](const std::vector<float>& pos, const std::vector<float>& len, float v) {
        for (std::size_t i = 0; i < pos.size(); ++i)
            if (v >= pos[i] && v <= pos[i] + len[i]) return static_cast<int>(i);
        return -1;
    };

    for (int k = 1; k < cols; ++k) {
        const float lo = t.col_x[k - 1] + t.col_w[k - 1] - tol;
        const float hi = t.col_x[k] + tol;
        if (x < lo || x > hi) continue;
        const int r = track_at(t.row_y, t.row_h, y);
        if (r >= 0 && !crossed(true, k, r)) return { true, true, k };
    }
    for (int k = 1; k < rows; ++k) {
        const float lo = t.row_y[k - 1] + t.row_h[k - 1] - tol;
        const float hi = t.row_y[k] + tol;
        if (y < lo || y > hi) continue;
        const int c = track_at(t.col_x, t.col_w, x);
        if (c >= 0 && !crossed(false, k, c)) return { true, false, k };
    }
    return {};
}

GridDragOut update_grid_drag(PlotViewState& pv, const FigureSnapshot& fsnap,
                             const FigureLayout& layout, int, int,
                             const PlotPointer& in, float tol) {
    GridDragOut out;
    PlotViewState::GridDrag& g = pv.grid_drag;
    if (!pv.resize_grid) {
        g.active = false;
        return out;
    }
    if (g.grid_epoch != fsnap.grid_epoch) {
        g.active = false;
        g.grid_epoch = fsnap.grid_epoch;
    }
    const auto& t = layout.tracks;

    auto emit = [&](bool cols, const std::vector<float>& w) {
        if (cols) out.col_ratios = w; else out.row_ratios = w;
    };

    if (g.active) {
        out.owns = true;
        out.cursor_ew = g.cols;
        out.cursor_ns = !g.cols;
        // Split from the press state, respecting both tracks' minimums.
        const float d     = (g.cols ? in.x : in.y) - g.press;
        const float total = g.len_a + g.len_b;
        float a = g.len_a;
        if (g.min_a <= total - g.min_b)
            a = std::clamp(g.len_a + d, g.min_a, total - g.min_b);
        if (a != g.last_a && total > 0.0f
            && g.k > 0 && g.k < static_cast<int>(g.w0.size())) {
            std::vector<float> w = g.w0;
            const float wsum = g.w0[g.k - 1] + g.w0[g.k];
            w[g.k - 1] = wsum * a / total;
            w[g.k]     = wsum - w[g.k - 1];
            emit(g.cols, w);
            g.last_a = a;
        }
        if (in.released || !in.active) g.active = false;
        return out;
    }

    // Hovering or pressing: only while no other drag holds the button.
    if (!in.hovered || (in.active && !in.pressed)) return out;
    const GridBoundary b = find_grid_boundary(fsnap, t, in.x, in.y, tol);
    if (!b.found) return out;
    for (const auto& c : layout.cells) {
        const auto& f = c.frame;
        if (in.x >= f.x && in.x < f.x + f.w && in.y >= f.y && in.y < f.y + f.h) return out;
    }
    out.owns = true;
    out.cursor_ew = b.cols;
    out.cursor_ns = !b.cols;
    if (!in.pressed) return out;

    const int n = static_cast<int>(b.cols ? t.col_x.size() : t.row_y.size());
    std::vector<float> w0 = grid_weights(b.cols ? fsnap.col_ratios : fsnap.row_ratios, n);

    if (in.double_clicked) {
        const float half = (w0[b.k - 1] + w0[b.k]) * 0.5f;
        w0[b.k - 1] = w0[b.k] = half;
        emit(b.cols, w0);
        return out;
    }

    // Minimum track size: its single-track cells' reservations plus the
    // smallest frame (spans set no minimum).
    auto min_len = [&](int track) {
        float m = 0.0f;
        for (const CellLayout& c : layout.cells) {
            const AxesSlot& s = c.slot;
            if (s.is_free()) continue;
            if (b.cols && s.col0() == track && s.col1() == track)
                m = std::max(m, c.reserved.left + c.reserved.right);
            if (!b.cols && s.row0() == track && s.row1() == track)
                m = std::max(m, c.reserved.top + c.reserved.bottom);
        }
        return m + kMinFrameSize;
    };

    g.active = true;
    g.cols   = b.cols;
    g.k      = b.k;
    g.press  = b.cols ? in.x : in.y;
    g.w0     = std::move(w0);
    g.len_a  = b.cols ? t.col_w[b.k - 1] : t.row_h[b.k - 1];
    g.len_b  = b.cols ? t.col_w[b.k]     : t.row_h[b.k];
    g.min_a  = min_len(b.k - 1);
    g.min_b  = min_len(b.k);
    g.last_a = g.len_a;
    return out;
}

// Not file-local: the layout test drives it through a null-backend frame.
void draw_cosmetic_panel(FigureContext& ctx, CosmeticState& cosmetic) {
    const FigureSnapshot& fsnap = ctx.snap;
    FigureEditBox& edit_box = ctx.edits;

    // Navigate and Hints are in the Edit menu; this panel edits the selected
    // axes only.
    const FigureAxesSnapshot* cur = normalize_selection(ctx.selection, fsnap);
    if (!cur) {
        ImGui::TextDisabled("No axes yet.");
        return;
    }

    // The selection comes from the menu bar or a click. This panel's own fields
    // re-seed when it has moved; the shared slot view re-seeds on access.
    pull_cosmetic(cosmetic, ctx.selection, *cur);
    CosmeticRefs st{ cosmetic, slot_view(ctx), ctx.view };

    // Separate functions per kind; they share the Figure group.
    if (cosmetic.grid_epoch != fsnap.grid_epoch) {
        cosmetic.grid_epoch = fsnap.grid_epoch;
        cosmetic.suptitle_synced = cosmetic.layout_synced = false;
    }
    sync_figure_from_snapshot(st.cosmetic, fsnap);
    sync_layout_from_snapshot(st.cosmetic, fsnap);

    // An active input owns its own text even after the local buffer was
    // reseeded. Never reuse it for a replacement cell, even across clear().
    ImGui::PushID(ctx.selection.key());
    int idx = cur->slot.cell_id;

    if (const RenderSnapshot3D* cur3d = cur->snap3d()) {
        track_resolved_limits(st.slot_view, st.view, idx, cur3d->xlim_auto, cur3d->ylim_auto,
                              cur3d->zlim_auto);
        draw_cosmetic_3d(st, *cur3d, fsnap, edit_box, idx);
        ImGui::PopID();
        return;
    }

    // A twinned cell edits one layer at a time (the menu bar's layer_selector());
    // the cell's title, default frame style, legend and colorbars are edited on
    // its host.
    const RenderSnapshot* cur2d = selected_layer(ctx.selection, *cur);
    const int layer = ctx.selection.layer;
    const bool host = layer == 0;
    // A twin's shared axis is its host's (Axes::twinx()): 0 = x, 1 = y, -1 none.
    const int host_axis = layer == kLayerTwinX ? 0 : layer == kLayerTwinY ? 1 : -1;
    // Under a twin, this layer's twinned axis sits on a fixed frame edge.
    bool fixed_x = false, fixed_y = false;
    for (const TwinSnapshot& t : cur->twins) {
        fixed_y = fixed_y || (t.layer == kLayerTwinX && (host || layer == kLayerTwinX));
        fixed_x = fixed_x || (t.layer == kLayerTwinY && (host || layer == kLayerTwinY));
    }
    // Every edit below addresses the selected layer.
    idx = ctx.selection.key();
    track_resolved_limits(st.slot_view, st.view, idx, cur2d->xlim_auto, cur2d->ylim_auto, false);

    // Each group republishes its whole options struct on change.
    auto& sty = st.cosmetic.axes_style_local;
    auto push_style    = [&]{ edit_box.update(idx, [&](AxesEdit& e){ e.axes_style     = sty; }); };
    auto push_grid     = [&]{ edit_box.update(idx, [&](AxesEdit& e){ e.grid_opts      = st.cosmetic.grid_opts_local; }); };

    // Four groups, matching the 3D panel's names:
    //   Figure -- suptitle, layout
    //   Axis   -- titles, axis frame, grid
    //   Ticks  -- limits, ticks and labels
    //   Legend & colorbar

    // ==== Figure ==========================================================
    draw_figure_group(st, fsnap, edit_box, cur->slot.cell_id);

    // ==== Axis ============================================================
    if (section("Axis", true)) {
        ImGui::SeparatorText("Titles");
        // Each title's text, then its color and size on the next row.
        struct TitleUi {
            const char* label; const char* id;
            char* buf; std::size_t cap;
            std::optional<std::string> AxesEdit::*text;
            unsigned long long TitleStamps::*stamp;
            Color* color; float* size;
        };
        const TitleUi titles[3] = {
            { "Title",   "title",  st.cosmetic.title_buf,  sizeof(st.cosmetic.title_buf),  &AxesEdit::title, &TitleStamps::title,
              &sty.title_color,  &sty.title_fontsize },
            { "X title", "xtitle", st.cosmetic.xtitle_buf, sizeof(st.cosmetic.xtitle_buf), &AxesEdit::xtitle, &TitleStamps::xtitle,
              &sty.xtitle_color, &sty.xtitle_fontsize },
            { "Y title", "ytitle", st.cosmetic.ytitle_buf, sizeof(st.cosmetic.ytitle_buf), &AxesEdit::ytitle, &TitleStamps::ytitle,
              &sty.ytitle_color, &sty.ytitle_fontsize },
        };
        if (!host)
            ImGui::TextDisabled("Cell settings and the %s axis: see Host.", host_axis == 0 ? "x" : "y");
        for (const TitleUi& t : titles) {
            if (!host && t.text == &AxesEdit::title) continue;
            if ((host_axis == 0 && t.text == &AxesEdit::xtitle) || (host_axis == 1 && t.text == &AxesEdit::ytitle))
                continue;
            ImGui::PushID(t.id);
            if (begin_field_table("text")) {
                field_row(t.label);
                if (ImGui::InputText("##text", t.buf, t.cap))
                    edit_box.update(idx, [&](AxesEdit& e){
                        e.*t.text = std::string(t.buf);
                        e.title_seen.*t.stamp = cur2d->title_stamps.*t.stamp;
                    });
                end_field_table();
            }
            if (begin_field_table("style", 2)) {
                field_row("Color");
                if (color_swatch("##color", *t.color)) push_style();
                field_next("Size");
                if (drag_float("##size", t.size, 1.0f, 96.0f, 0.2f, "%.1f px")) push_style();
                end_field_table();
            }
            ImGui::PopID();
        }
        if (begin_field_table("font")) {
            field_row("Font");
            if (font_combo("##axesfont", sty.font_path)) push_style();
            end_field_table();
        }
        // A twin draws no frame of its own.
        if (host) ImGui::SeparatorText("Axis frame");
        if (host && begin_field_table("plotbg")) {
            field_row("Plot area");
            if (color_swatch("##plotbg", sty.background)) push_style();
            end_field_table();
        }
        if (host && begin_field_table("spine", 2)) {
            field_row("Color");
            if (color_swatch("##spinecol", sty.spine_color)) push_style();
            field_next("Width");
            if (drag_float("##spinew", &sty.spine_linewidth, 0.5f, 6.0f, 0.02f, "%.2f px")) push_style();
            end_field_table();
        }
        if (host && begin_field_table("framemargin")) {
            field_row("Margin");
            if (drag_float("##framemargin", &sty.frame_margin, 0.0f, 400.0f, 0.5f, "%.0f px")) push_style();
            end_field_table();
        }
        // Frame edges, independent of ticks. A polar frame is one outline.
        const bool polar = cur->snappolar() != nullptr;
        const auto spine_row = [&](const char* label, Spine& spine, Color fallback, const char* follows) {
            field_row(label);
            ImGui::PushID(label);
            if (ImGui::Checkbox("##on", &spine.on)) push_style();
            ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
            if (override_color("##color", spine.color, fallback, follows)) push_style();
            ImGui::PopID();
        };
        if (!host) ImGui::SeparatorText("Axis frame");
        if (!polar && begin_field_table("spines")) {
            if (host) {
                spine_row("Bottom", sty.spines.bottom, sty.spine_color, "the frame");
                spine_row("Left", sty.spines.left, sty.spine_color, "the frame");
                spine_row("Top", sty.spines.top, sty.spine_color, "the frame");
                spine_row("Right", sty.spines.right, sty.spine_color, "the frame");
            } else {
                const bool right = layer == kLayerTwinX;
                const auto edge = right ? &Spines::right : &Spines::top;
                const AxesStyle& h = cur->snap2d()->axes_style;
                const Spine& host_edge = h.spines.*edge;
                spine_row(right ? "Right" : "Top", sty.spines.*edge,
                          host_edge.color.value_or(h.spine_color), host_edge.color ? "the host edge" : "the frame");
            }
            end_field_table();
        }

        if (!polar) {
            ImGui::SeparatorText("Axis position");
            // One row per axis: its placement, then the origin component
            // ("X axis ... at y"). `scratch` survives un-ticking the pin.
            struct AxisPos {
                const char* label;
                const char* pin_label;
                AxisPosition* pos;
                std::optional<double>* pin;
                double* scratch;
                const double* lo;      // the limits of the coordinate the
                const double* hi;      // component is measured along
                bool fixed;            // on a fixed edge while twinned
                const char* why;
            };
            const AxisPos pos_axes[2] = {
                { "X axis", "at y", &sty.xaxis_y, &sty.origin_y, &st.cosmetic.origin_y_scratch,
                  &st.slot_view.ymin_local, &st.slot_view.ymax_local, fixed_x,
                  "Ignored while twinned: the host's x axis is at the bottom, the twin's at the top." },
                { "Y axis", "at x", &sty.yaxis_x, &sty.origin_x, &st.cosmetic.origin_x_scratch,
                  &st.slot_view.xmin_local, &st.slot_view.xmax_local, fixed_y,
                  "Ignored while twinned: the host's y axis is on the left, the twin's on the right." },
            };
            if (begin_field_table("axpos", 2)) {
                for (const AxisPos& a : pos_axes) {
                    ImGui::PushID(a.label);
                    field_row(a.label);
                    // Kept, and used again only if the twin goes.
                    ImGui::BeginDisabled(a.fixed);
                    // Greyed while pinned.
                    ImGui::BeginDisabled(a.pin->has_value());
                    if (axis_position_combo("##pos", *a.pos)) push_style();
                    ImGui::EndDisabled();

                    field_next(a.pin_label);
                    bool pinned = a.pin->has_value();
                    if (ImGui::Checkbox("##pin", &pinned)) {
                        if (pinned) *a.pin = *a.scratch;
                        else        a.pin->reset();
                        push_style();
                    }
                    ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
                    ImGui::BeginDisabled(!pinned);
                    // The checkbox used the fill width; request it again.
                    ImGui::SetNextItemWidth(-FLT_MIN);
                    if (drag_double("##pinval", a.scratch, limit_drag_speed(*a.lo, *a.hi))) {
                        *a.pin = *a.scratch;
                        push_style();
                    }
                    ImGui::EndDisabled();
                    ImGui::EndDisabled();
                    if (a.fixed && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                        ImGui::SetTooltip("%s", a.why);
                    ImGui::PopID();
                }
                end_field_table();
            }
        }
        ImGui::SeparatorText("Grid");
        // The ##suffix keeps it apart from the 3D panel's grid checkbox.
        if (ImGui::Checkbox("Grid##grid", &st.cosmetic.grid_local))
            edit_box.update(idx, [&](AxesEdit& e){ e.grid_enabled = st.cosmetic.grid_local; });
        ImGui::BeginDisabled(!st.cosmetic.grid_local);
        if (begin_field_table("grid", 3)) {
            field_row("Color");
            if (color_swatch("##gridcol", st.cosmetic.grid_opts_local.color)) push_grid();
            field_next("Style");
            if (linestyle_combo("##gridls", st.cosmetic.grid_opts_local.linestyle)) push_grid();
            field_next("Width");
            if (drag_float("##gridw", &st.cosmetic.grid_opts_local.linewidth, 0.1f, 6.0f, 0.02f, "%.2f px")) push_grid();
            // Lines at the minor ticks too (the Ticks section's Minor), in their own colour.
            field_row("Minor");
            if (ImGui::Checkbox("##gridminor", &st.cosmetic.grid_opts_local.minor)) push_grid();
            field_next("Color");
            ImGui::BeginDisabled(!st.cosmetic.grid_opts_local.minor);
            if (color_swatch("##gridmincol", st.cosmetic.grid_opts_local.minor_color)) push_grid();
            ImGui::EndDisabled();
            end_field_table();
        }
        ImGui::EndDisabled();
    }

    // ==== Ticks ===========================================================
    if (section("Ticks", true)) {
        // A polar axes (PolarAxes): θ's limits are the sector in degrees, r's
        // its r limits (PolarView); its ticks and r format are PolarStyle.
        const RenderSnapshotPolar* curp = cur->snappolar();
        const bool polar = curp != nullptr;
        // A view or style edit onto one already pushed this frame (each is whole).
        const auto push_view = [&](auto&& fn) {
            edit_box.update(idx, [&](AxesEdit& e) {
                PolarView v = e.polar_view.value_or(curp->view);
                fn(v);
                e.polar_view = v;
            });
        };
        const auto push_polar_style = [&](auto&& fn) {
            edit_box.update(idx, [&](AxesEdit& e) {
                PolarStyle s = e.polar_style.value_or(curp->style);
                fn(s);
                e.polar_style = s;
            });
        };
        ImGui::SeparatorText("Limits");
        struct AxisLim {
            const char* label;
            bool* autoscale; double* lo; double* hi;
            std::optional<double> AxesEdit::*lo_field;
            std::optional<double> AxesEdit::*hi_field;
            std::optional<bool>   AxesEdit::*auto_field;
        };
        const AxisLim axes[2] = {
            { "X", &st.slot_view.xauto_local, &st.slot_view.xmin_local, &st.slot_view.xmax_local,
              &AxesEdit::xmin, &AxesEdit::xmax, &AxesEdit::xlim_auto },
            { "Y", &st.slot_view.yauto_local, &st.slot_view.ymin_local, &st.slot_view.ymax_local,
              &AxesEdit::ymin, &AxesEdit::ymax, &AxesEdit::ylim_auto },
        };
        if (begin_field_table("lim")) {
            if (polar) {
                // As PolarAxes::set_thetalim() accepts it: lo < hi, span <= 360.
                PolarView p = curp->view;
                field_row("Theta");
                split_begin(2);
                bool changed = drag_double("##tmin", &p.thetamin, 1.0f, "%.0f\xC2\xB0");
                split_next();
                changed |= drag_double("##tmax", &p.thetamax, 1.0f, "%.0f\xC2\xB0");
                split_end();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("The sector drawn, degrees (at most 360 apart).");
                if (changed && std::isfinite(p.thetamin) && std::isfinite(p.thetamax) && p.thetamin < p.thetamax
                    && p.thetamax - p.thetamin <= 360.0)
                    push_view([&](PolarView& v) { v.thetamin = p.thetamin; v.thetamax = p.thetamax; });
                // r: Auto, then low and high, as drawn (polar_rlim()).
                const Range rl = polar_rlim(*curp);
                field_row("R");
                bool rauto = p.rauto;
                if (ImGui::Checkbox("Auto##r", &rauto))
                    push_view([&](PolarView& v) { v.rauto = rauto; v.rmin = rl.lo; v.rmax = rl.hi; });
                ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
                ImGui::BeginDisabled(rauto);
                double lo = rl.lo, hi = rl.hi;
                const float speed = limit_drag_speed(lo, hi);
                ImGui::SetNextItemWidth(-FLT_MIN);
                split_begin(2);
                bool rchanged = drag_double("##rlo", &lo, speed);
                split_next();
                rchanged |= drag_double("##rhi", &hi, speed);
                split_end();
                ImGui::EndDisabled();
                if (rchanged && std::isfinite(lo) && std::isfinite(hi) && lo != hi)
                    push_view([&](PolarView& v) { v.rauto = false; v.rmin = lo; v.rmax = hi; });
            }
            for (const AxisLim& a : axes) {
                if (polar) break;
                ImGui::PushID(a.label);
                // One row per axis: Auto, then low and high.
                field_row(a.label);
                if (ImGui::Checkbox("Auto", a.autoscale))
                    edit_box.update(idx, [&](AxesEdit& e){
                        e.*a.auto_field = *a.autoscale; e.lim_seen = cur2d->limit_stamps;
                    });
                ImGui::SameLine(0.0f, ImGui::GetStyle().ItemInnerSpacing.x);
                ImGui::BeginDisabled(*a.autoscale);
                const float speed = limit_drag_speed(*a.lo, *a.hi);
                // The checkbox used the fill width; request it again.
                ImGui::SetNextItemWidth(-FLT_MIN);
                split_begin(2);
                if (drag_double("##lo", a.lo, speed))
                    edit_box.update(idx, [&](AxesEdit& e){
                        e.*a.lo_field = *a.lo; e.*a.auto_field = false;
                        e.lim_seen = cur2d->limit_stamps;
                    });
                split_next();
                if (drag_double("##hi", a.hi, speed))
                    edit_box.update(idx, [&](AxesEdit& e){
                        e.*a.hi_field = *a.hi; e.*a.auto_field = false;
                        e.lim_seen = cur2d->limit_stamps;
                    });
                split_end();
                ImGui::EndDisabled();
                ImGui::PopID();
            }
            end_field_table();
        }
        // Axes::set_axis_visible(), this layer's own.
        if (begin_field_table("axison", polar ? 1 : 3)) {
            field_row("Axis");
            bool on = cur2d->axis_on;
            if (ImGui::Checkbox("##axison", &on))
                // As the setter: both axes with it.
                edit_box.update(idx, [&](AxesEdit& e) { e.axis_on = e.xaxis_on = e.yaxis_on = on; });
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Off hides the spines, ticks, axis titles, grid and background.");
            // Axes::set_xaxis_visible()/set_yaxis_visible(); a twin's shared
            // axis is the host's, so it shows its own only.
            ImGui::BeginDisabled(!cur2d->axis_on);
            if (!polar && layer != kLayerTwinX) {
                field_next("X");
                bool x = cur2d->xaxis_on;
                if (ImGui::Checkbox("##xaxison", &x))
                    edit_box.update(idx, [&](AxesEdit& e) { e.xaxis_on = x; });
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("Off hides this axis' spine, ticks, labels, title and grid lines.");
            }
            if (!polar && layer != kLayerTwinY) {
                field_next("Y");
                bool y = cur2d->yaxis_on;
                if (ImGui::Checkbox("##yaxison", &y))
                    edit_box.update(idx, [&](AxesEdit& e) { e.yaxis_on = y; });
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("Off hides this axis' spine, ticks, labels, title and grid lines.");
            }
            ImGui::EndDisabled();
            end_field_table();
        }
        // A polar axes' frame (PolarAxes): where θ = 0 sits and turns, and the
        // r labels' angle; the sector and r are the Limits above.
        if (polar && begin_field_table("polar", 2)) {
            PolarView p = curp->view;
            double rlabel = curp->style.rlabel_position;
            bool changed = false;
            field_row("Zero at");
            changed |= drag_double("##poloffset", &p.theta_offset, 0.5f, "%.1f\xC2\xB0");
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("The screen angle of theta = 0, counterclockwise from east.");
            field_next("Clockwise");
            bool cw = p.direction < 0;
            if (ImGui::Checkbox("##polcw", &cw)) {
                p.direction = cw ? -1 : 1;
                changed = true;
            }
            if (changed && std::isfinite(p.theta_offset))
                push_view([&](PolarView& v) { v.theta_offset = p.theta_offset; v.direction = p.direction; });
            field_row("R labels");
            if (drag_double("##polrlabel", &rlabel, 0.5f, "%.1f\xC2\xB0") && std::isfinite(rlabel))
                push_polar_style([&](PolarStyle& s) { s.rlabel_position = rlabel; });
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("The theta the r labels sit along.");
            end_field_table();
        }
        // Axes::set_aspect(), the cell's own axes' only: a twin draws in its
        // host's frame. A polar frame is round: no aspect.
        if (host && !polar && begin_field_table("aspect", 2)) {
            AxesAspect& asp = st.cosmetic.aspect2d_local;
            int& mode = st.cosmetic.aspect_mode;
            const auto push_aspect = [&] {
                edit_box.update(idx, [&](AxesEdit& e) { e.aspect = asp; });
            };
            field_row("Aspect");
            static const char* kModes[] = {"Auto", "Equal", "Ratio"};
            if (ImGui::Combo("##aspect", &mode, kModes, IM_ARRAYSIZE(kModes))) {
                asp.ratio = mode == 0 ? 0.0 : mode == 1 ? 1.0 : (asp.ratio > 0.0 ? asp.ratio : 1.0);
                push_aspect();
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("How long one y unit is drawn against one x unit.\n"
                                  "Equal keeps a circle round; Auto fills the frame.");
            field_next("Ratio");
            ImGui::BeginDisabled(mode != 2);
            if (drag_double("##aspratio", &asp.ratio, 0.01f, "%.3g")) {
                asp.ratio = std::clamp(asp.ratio, 0.01, 100.0);
                push_aspect();
            }
            ImGui::EndDisabled();
            field_row("Adjust");
            // Datalim widens an unshared axis (a twin shares one).
            const bool datalim_ok = !(cur2d->xshare && cur2d->yshare);
            ImGui::BeginDisabled(mode == 0);
            if (adjustable_combo("##adjustable", asp.adjustable, datalim_ok)) push_aspect();
            ImGui::EndDisabled();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip(datalim_ok ? "Box shrinks the frame; Datalim widens one axis' limits."
                                             : "Box shrinks the frame. Datalim needs an unshared axis,\n"
                                               "and both are shared here.");
            end_field_table();
        }
        // A shared axis' limits and scale are its group's (Axes::sharex()).
        for (const bool x : {true, false}) {
            const std::string with = shared_with(fsnap, *cur2d, cur->slot.cell_id, x);
            if (!with.empty())
                ImGui::TextDisabled("%s shared with %s", x ? "X" : "Y", with.c_str());
        }
        ImGui::SeparatorText("Ticks & labels");
        // Per axis: marks and labels together (the grid stays). A twin's
        // shared axis is its host's, greyed here.
        if (polar && begin_field_table("tickshow", 2)) {
            // Labels only: a polar frame draws no tick marks or minor ticks.
            field_row("Show Theta");
            if (ImGui::Checkbox("##showx", &sty.show_xticks)) push_style();
            field_next("Show R");
            if (ImGui::Checkbox("##showy", &sty.show_yticks)) push_style();
            end_field_table();
        }
        if (!polar && begin_field_table("tickshow", 2)) {
            const auto axis_cell = [&](int axis, const char* label, bool first) {
                if (first) field_row(label);
                else field_next(label);
                ImGui::BeginDisabled(axis == host_axis);
            };
            axis_cell(0, "Show X", true);
            if (ImGui::Checkbox("##showx", &sty.show_xticks)) push_style();
            ImGui::EndDisabled();
            axis_cell(1, "Show Y", false);
            if (ImGui::Checkbox("##showy", &sty.show_yticks)) push_style();
            ImGui::EndDisabled();
            // Unlabelled marks between the majors; Auto = on for log/symlog.
            axis_cell(0, "Minor X", true);
            if (auto_on_off_combo("##minorx", sty.minor_xticks)) push_style();
            ImGui::EndDisabled();
            axis_cell(1, "Minor Y", false);
            if (auto_on_off_combo("##minory", sty.minor_yticks)) push_style();
            ImGui::EndDisabled();
            // Tick labels only; Auto = hidden on an inner axes of a share group.
            axis_cell(0, "Labels X", true);
            if (auto_on_off_combo("##labelsx", sty.show_xtick_labels)) push_style();
            ImGui::EndDisabled();
            axis_cell(1, "Labels Y", false);
            if (auto_on_off_combo("##labelsy", sty.show_ytick_labels)) push_style();
            ImGui::EndDisabled();
            end_field_table();
        }
        // The look: Both, then each axis' own.
        if (tick_look_table(sty, 2, host_axis, !polar, false, polar)) push_style();

        // Scale and label format, per axis.
        ImGui::SeparatorText(polar ? "Format" : "Scale & format");
        {
            struct ScaleAxis {
                const char* id;
                AxisScale* scale;
                std::optional<AxisScale> AxesEdit::* field;
                char* fmt;
                std::size_t fmt_size;
                bool* bad;
                std::optional<std::string> AxesEdit::* fmt_field;
            };
            auto& c = st.cosmetic;
            ScaleAxis scale_axes[2] = {
                {"X", &c.xscale_local, &AxesEdit::xscale, c.xfmt_buf, sizeof(c.xfmt_buf),
                 &c.xfmt_bad, &AxesEdit::xtick_format},
                {"Y", &c.yscale_local, &AxesEdit::yscale, c.yfmt_buf, sizeof(c.yfmt_buf),
                 &c.yfmt_bad, &AxesEdit::ytick_format},
            };
            for (ScaleAxis& a : scale_axes) {
                // A polar θ is labelled in degrees ("45°"), its r linear.
                if (polar && a.id[0] == 'X') continue;
                // A twin's shared axis: its scale and format are the host's.
                if ((a.id[0] == 'X' ? 0 : 1) == host_axis) {
                    ImGui::TextDisabled("%s axis: see Host", a.id);
                    continue;
                }
                ImGui::PushID(a.id);
                ImGui::TextDisabled("%s axis", polar ? "R" : a.id);
                if (begin_field_table("scale", 2)) {
                    auto push_scale = [&]{
                        const AxisScale v = *a.scale;
                        edit_box.update(idx, [&](AxesEdit& e){ e.*a.field = v; });
                    };
                    if (!polar) {
                        field_row("Scale");
                        if (scale_combo("##scale", a.scale->kind)) push_scale();
                    }
                    if (!polar && !a.scale->linear()) {
                        field_row("Base");
                        double b = a.scale->base;
                        if (drag_double("##base", &b, 0.05f, "%.4g") && std::isfinite(b) && b > 1.0) {
                            a.scale->base = b;
                            push_scale();
                        }
                        if (a.scale->kind == Scale::Symlog) {
                            field_next("Linear to");
                            double t = a.scale->linthresh;
                            if (drag_double("##linthresh", &t, 0.01f, "%.4g") && std::isfinite(t) && t > 0.0) {
                                a.scale->linthresh = t;
                                push_scale();
                            }
                        }
                    }
                    field_row("Format");
                    // Red while the text is not one %f/%e/%g conversion; sent once it is.
                    if (*a.bad) ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0.55f, 0.15f, 0.15f, 1.0f));
                    const bool typed = ImGui::InputTextWithHint("##fmt", "%g", a.fmt, a.fmt_size);
                    if (*a.bad) ImGui::PopStyleColor();
                    if (ImGui::IsItemHovered())
                        ImGui::SetTooltip("printf for one number: %%.2f, %%.0f%%%%, %%.1e ... Empty = the scale's default.");
                    if (typed) {
                        const std::string f = a.fmt;
                        *a.bad = !f.empty() && !tick_format_ok(f);
                        if (*a.bad) {}
                        else if (polar) push_polar_style([&](PolarStyle& s) { s.rtick_format = f; });
                        else edit_box.update(idx, [&](AxesEdit& e){ e.*a.fmt_field = f; });
                    }
                    end_field_table();
                }
                ImGui::PopID();
            }
        }

        // Tick positions; a twin's shared axis takes the host's.
        if (host_axis != 0) {
            ImGui::TextDisabled(polar ? "Theta grids (degrees)" : "X ticks");
            if (draw_tick_table("xticks", st.cosmetic.xticks_scratch)) {
                const std::vector<Tick>& t = st.cosmetic.xticks_scratch;
                if (polar)
                    push_polar_style([&](PolarStyle& s) {
                        s.thetagrids_override = t.empty() ? std::nullopt : std::optional(t);
                    });
                else edit_box.update(idx, [&](AxesEdit& e){ e.xticks_override = t; });
            }
        }
        if (host_axis != 1) {
            ImGui::TextDisabled(polar ? "R ticks" : "Y ticks");
            if (draw_tick_table("yticks", st.cosmetic.yticks_scratch)) {
                const std::vector<Tick>& t = st.cosmetic.yticks_scratch;
                if (polar)
                    push_polar_style([&](PolarStyle& s) {
                        s.rticks_override = t.empty() ? std::nullopt : std::optional(t);
                    });
                else edit_box.update(idx, [&](AxesEdit& e){ e.yticks_override = t; });
            }
        }
    }

    // Secondary axes belong to the host, never to its twins.
    if (host && cur2d)
        for (const auto& edge : cur2d->secondary)
            draw_secondary(edge, cur2d->axes_style, edge.x ? cosmetic.secondary_x : cosmetic.secondary_y, edit_box, idx);

    // ==== Legend & colorbar ===============================================
    // Shared with the 3D panel; the cell's, so the host's (every layer's bars).
    if (host)
        draw_legend_colorbar_group<AxesEdit>(
            st, !cell_colorbar_requests(*cur).empty(),
            [&](auto&& fn){ edit_box.update(idx, fn); });
    ImGui::PopID();
}

namespace {

// The plot view's live size in logical pixels; 0 x 0 with none on screen.
void live_plot_size(const FigureContext& ctx, int& w, int& h) {
    w = ctx.view ? ctx.view->plot_w : 0;
    h = ctx.view ? ctx.view->plot_h : 0;
}

// Only grid-facing interfaces (frame sizing, display and style files) use positions.
int selected_grid_index(const FigureContext& ctx) {
    const auto* fa = ctx.snap.find_cell(ctx.selection.slot);
    return fa ? fa->slot.index : 1;
}

// The figure size for a frame of w x h on the selected slot, with the view's
// stored measure.
LayoutSize figure_size_for_selected_frame(const FigureContext& ctx, int w, int h) {
    return figure_size_for_frame(ctx.snap, *on_screen_measure(ctx.view, ctx.snap),
                                 selected_grid_index(ctx),
                                 static_cast<float>(w), static_cast<float>(h));
}

// The "Figure / Plot frame" selector and the size fields, shared by both
// dialogs; in PlotFrame mode the figure size is derived and shown.
void size_mode_fields(const FigureContext& ctx, SaveDialogState::SizeMode& mode,
                      int* w, int* h, const char* frame_hint) {
    int m = (mode == SaveDialogState::SizeMode::PlotFrame) ? 1 : 0;
    if (ImGui::RadioButton("Figure", &m, 0)) mode = SaveDialogState::SizeMode::Figure;
    ImGui::SameLine();
    const bool free = selected_grid_index(ctx) < 0;
    ImGui::BeginDisabled(free);
    if (ImGui::RadioButton("Plot frame", &m, 1)) mode = SaveDialogState::SizeMode::PlotFrame;
    ImGui::EndDisabled();
    if (free && !*frame_hint) {
        ImGui::TextDisabled("Plot-frame sizing is only available for grid axes.");
        return;
    }
    if (free) mode = SaveDialogState::SizeMode::Figure;

    ImGui::InputInt("Width",  w);
    ImGui::InputInt("Height", h);

    if (mode == SaveDialogState::SizeMode::PlotFrame) {
        if (*w > 0 && *h > 0) {
            const LayoutSize s = figure_size_for_selected_frame(ctx, *w, *h);
            ImGui::TextDisabled("Figure becomes %.0f x %.0f (axis %d)",
                                static_cast<double>(s.width), static_cast<double>(s.height),
                                selected_grid_index(ctx));
        }
        // A frame size only determines the axes it was asked about.
        if (ctx.snap.axes.size() > 1)
            ImGui::TextDisabled("Other subplots may differ (legend/colorbar).");
    } else {
        ImGui::TextDisabled("%s", frame_hint);
    }
}

// Whether the filename asks for SVG (the same test perform_save() uses).
bool save_path_is_svg(const char* path) {
    const std::string s = path ? path : "";
    const auto dot = s.rfind('.');
    if (dot == std::string::npos) return false;
    const std::string ext = s.substr(dot);
    return ext == ".svg" || ext == ".SVG";
}

bool scene_has_3d(const FigureSnapshot& fsnap) {
    for (const FigureAxesSnapshot& a : fsnap.axes)
        if (a.snap3d()) return true;
    return false;
}

} // namespace

void open_save_dialog(SaveDialogState& st, const FigureContext& ctx) {
    // Prefill with the live plot size.
    if (!st.open) live_plot_size(ctx, st.width, st.height);
    st.open = true;
}

void open_resize_dialog(ResizeDialogState& st, const FigureContext& ctx) {
    // Only grid axes can be resized by frame size.
    if (!st.open && selected_grid_index(ctx) >= 0) {
        int lw = 0, lh = 0;
        live_plot_size(ctx, lw, lh);
        if (lw > 0 && lh > 0) {
            const FigureLayout fl =
                compute_figure_layout(ctx.snap, *on_screen_measure(ctx.view, ctx.snap), lw, lh);
            for (const auto& c : fl.cells) {
                if (c.slot.cell_id != ctx.selection.slot) continue;
                st.frame_w = static_cast<int>(std::lround(c.frame.w));
                st.frame_h = static_cast<int>(std::lround(c.frame.h));
                break;
            }
        }
    }
    st.open = true;
}

std::optional<SaveRequest> resolve_save_request(const SaveDialogState& st,
                                                const FigureContext& ctx) {
    int lw = 0, lh = 0;
    live_plot_size(ctx, lw, lh);
    int sw = st.width  > 0 ? st.width  : lw;
    int sh = st.height > 0 ? st.height : lh;
    if (st.size_mode == SaveDialogState::SizeMode::PlotFrame && st.width > 0 && st.height > 0) {
        const LayoutSize s = figure_size_for_selected_frame(ctx, st.width, st.height);
        sw = static_cast<int>(std::lround(s.width));
        sh = static_cast<int>(std::lround(s.height));
    }
    if (sw <= 0 || sh <= 0) return std::nullopt;
    return SaveRequest{ .path = st.path_buf, .width = sw, .height = sh,
                        .max_splits = st.max_splits, .peel_layers = st.peel_layers,
                        .vectorize = st.vectorize };
}

std::optional<ResizeRequest> resolve_resize_request(const ResizeDialogState& st,
                                                    const FigureContext& ctx) {
    if (st.frame_w <= 0 || st.frame_h <= 0) return std::nullopt;
    const LayoutSize s = figure_size_for_selected_frame(ctx, st.frame_w, st.frame_h);
    const ResizeRequest r{ static_cast<int>(std::lround(s.width)),
                           static_cast<int>(std::lround(s.height)) };
    if (r.plot_w <= 0 || r.plot_h <= 0) return std::nullopt;
    return r;
}

// The warning raised by a knowingly misordered export (the file is already
// written) or a failed one (it is not). Shows the exporter's own sentence. The
// host's window is undocked rather than a popup, since it is raised outside
// any window scope.
void draw_save_warning(SaveDialogState& st) {
    if (st.warning.empty()) return;
    ImGui::TextWrapped(st.failed ? "The figure was not saved." : "The file was written with a warning.");
    ImGui::Spacing();
    ImGui::PushTextWrapPos(410.0f);
    ImGui::TextUnformatted(st.warning.c_str());
    ImGui::PopTextWrapPos();
    ImGui::Spacing();
    if (ImGui::Button("OK")) st.warning.clear();
}

std::optional<SaveRequest> draw_save_dialog(FigureContext& ctx, SaveDialogState& st) {
    if (!st.open) return std::nullopt;

    ImGui::InputText("File", st.path_buf, sizeof(st.path_buf));
    size_mode_fields(ctx, st.size_mode, &st.width, &st.height,
                     "<=0 uses the Plot panel's current size.");

    // Export bounds, only for the chosen format and only when the figure has
    // 3D (0 = automatic).
    if (scene_has_3d(ctx.snap)) {
        ImGui::Separator();
        if (save_path_is_svg(st.path_buf)) {
            ImGui::Checkbox("Vectorize 3D data", &st.vectorize);
            if (st.vectorize) {
                ImGui::InputInt("Max splits", &st.max_splits);
                if (st.max_splits < 0) st.max_splits = 0;
                ImGui::TextDisabled("0 = automatic (8 x polygons + 64).");
                ImGui::TextDisabled("Raise if a save reports it gave up.");
            }
        } else {
            ImGui::InputInt("Peel layers", &st.peel_layers);
            st.peel_layers = std::clamp(st.peel_layers, 0, 64);
            ImGui::TextDisabled("0 = automatic (8). Translucent layers a ray");
            ImGui::TextDisabled("may cross before the rest is dropped.");
        }
    }

    std::optional<SaveRequest> req;
    if (ImGui::Button("Save")) {
        req = resolve_save_request(st, ctx);
        st.open = false;
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel"))
        st.open = false;
    return req;
}

// Resizes the window so the selected subplot's frame gets the requested size.
std::optional<ResizeRequest> draw_resize_dialog(FigureContext& ctx, ResizeDialogState& st) {
    if (!st.open) return std::nullopt;

    // Always frame-driven (dragging the window edge resizes the figure).
    SaveDialogState::SizeMode mode = SaveDialogState::SizeMode::PlotFrame;
    size_mode_fields(ctx, mode, &st.frame_w, &st.frame_h, "");

    std::optional<ResizeRequest> req;
    ImGui::BeginDisabled(st.frame_w <= 0 || st.frame_h <= 0 || selected_grid_index(ctx) < 0);
    if (ImGui::Button("Apply")) {
        req = resolve_resize_request(st, ctx);
        st.open = false;
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Cancel"))
        st.open = false;
    return req;
}

// --- The style dialog -----------------------------------------------------------

namespace {

std::string style_cell_label(const StyleCell& c) {
    const auto name = c.index < 0 ? "Free " + std::to_string(c.cell_id) : "Axes " + std::to_string(c.index);
    return name + " (" + c.kind + ")";
}

std::optional<CellId> style_target(const FigureContext& ctx, CellId id) {
    if (id < 0) return std::nullopt;
    const auto* fa = ctx.snap.find_cell(id);
    if (!fa) throw std::invalid_argument("The selected axes is no longer in this figure.");
    return id;
}

void style_export(const FigureContext& ctx, StyleDialogState& st) {
    st.issues.clear();
    st.failed = true;
    try {
        const std::string text = snapshot_style_text(ctx.snap, st.with_state, style_target(ctx, st.cell));
        std::ofstream out{std::string(st.path_buf), std::ios::binary};
        if (!out) {
            st.message = std::string("Cannot open '") + st.path_buf + "' for writing.";
            return;
        }
        out << text;
        out.flush();
        if (!out) {
            st.message = std::string("Writing '") + st.path_buf + "' failed.";
            return;
        }
        st.failed = false;
        st.message = std::string("Wrote ") + st.path_buf + ".";
    } catch (const std::exception& e) {
        st.message = e.what();
    }
}

void style_import(FigureContext& ctx, StyleDialogState& st) {
    st.issues.clear();
    st.failed = true;
    try {
        std::ifstream in{std::string(st.path_buf), std::ios::binary};
        if (!in) {
            st.message = std::string("Cannot open '") + st.path_buf + "'.";
            return;
        }
        const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        StyleRead r = snapshot_style_edits(text, ctx.snap, style_target(ctx, st.cell));
        ctx.edits.push(std::move(r.edits));
        st.issues = std::move(r.issues);
        st.failed = false;
        st.message = st.issues.empty()
            ? std::string("Applied ") + st.path_buf + "."
            : std::string("Applied ") + st.path_buf + "; "
                  + std::to_string(st.issues.size()) + " skipped:";
    } catch (const std::exception& e) {
        st.message = e.what();
    }
}

} // namespace

void open_style_dialog(StyleDialogState& st, const FigureContext&, bool importing) {
    if (!st.open || st.importing != importing) {
        st.message.clear();
        st.issues.clear();
        st.failed = false;
        st.cell = -1;   // the whole figure; "One axes" starts on the selected one
    }
    st.importing = importing;
    st.open = true;
}

void draw_style_dialog(FigureContext& ctx, StyleDialogState& st) {
    if (!st.open) return;
    const std::vector<StyleCell> cells = snapshot_style_cells(ctx.snap);
    const bool imp = st.importing;

    ImGui::InputText("File", st.path_buf, sizeof(st.path_buf));

    // Scope: the whole figure (file), or one axes.
    int scope = st.cell >= 0 ? 1 : 0;
    ImGui::TextUnformatted("Scope");
    if (ImGui::RadioButton(imp ? "Whole file" : "Whole figure", &scope, 0)) st.cell = -1;
    ImGui::SameLine();
    ImGui::BeginDisabled(cells.empty());
    if (ImGui::RadioButton(imp ? "Into one axes" : "One axes", &scope, 1) && st.cell < 0) {
        st.cell = cells.empty() ? -1 : cells.front().cell_id;
        for (const StyleCell& c : cells)
            if (c.cell_id == ctx.selection.slot) st.cell = c.cell_id;
    }
    ImGui::EndDisabled();
    if (st.cell >= 0) {
        std::string cur = "Missing axes";
        for (const StyleCell& c : cells)
            if (c.cell_id == st.cell) cur = style_cell_label(c);
        if (ImGui::BeginCombo("Axes", cur.c_str())) {
            for (const StyleCell& c : cells)
                if (ImGui::Selectable(style_cell_label(c).c_str(), c.cell_id == st.cell))
                    st.cell = c.cell_id;
            ImGui::EndCombo();
        }
    }

    if (!imp) {
        int s = st.with_state ? 1 : 0;
        ImGui::TextUnformatted("Content");
        ImGui::RadioButton("Style", &s, 0);
        ImGui::SameLine();
        ImGui::RadioButton("State", &s, 1);
        st.with_state = s == 1;
        ImGui::TextDisabled(st.with_state
            ? "Style plus titles, limits, tick positions and cell layout."
            : "Looks only: options, scales, grid, legend, camera.");
    } else {
        ImGui::TextDisabled("Applies what the file holds; the rest stays as it is.");
    }

    if (ImGui::Button(imp ? "Import" : "Export")) {
        if (imp) style_import(ctx, st);
        else     style_export(ctx, st);
    }
    ImGui::SameLine();
    if (ImGui::Button("Close")) st.open = false;

    if (!st.message.empty()) {
        ImGui::Separator();
        ImGui::PushTextWrapPos(420.0f);
        ImGui::TextUnformatted(st.message.c_str());
        for (const std::string& i : st.issues) {
            ImGui::Bullet();
            ImGui::TextUnformatted(i.c_str());
        }
        ImGui::PopTextWrapPos();
    }
}

} // namespace sextant
