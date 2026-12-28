#include "data_panel.h"
#include "../pie_geometry.h"
#include "panel.h"
#include "panel_state.h"
#include "figure_context.h"
#include "panel_widgets.h"
#include "volume_curve.h"
#include "../colormaps.h"
#include "../color_norm.h"
#include "../contour_plot.h"
#include "../edit_box.h"
#include "../figure_edits.h"
#include "../plot_data_view.h"
#include "../renderer/marker_shape.h"
#include "../renderer/surface_tri.h"
#include "../yaml_describe.h"
#include <imgui.h>
#include <imgui_internal.h>  // GetActiveID/GetInputTextState — not stable public API
#include <algorithm>
#include <cstdint>
#include <bit>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <functional>
#include <cstdlib>
#include <limits>
#include <numeric>
#include <optional>
#include <string>
#include <utility>

namespace sextant {
    std::vector<double> seed_norm_bounds(double lo, double hi) {
        if (!std::isfinite(lo) || !std::isfinite(hi)) return {0, 1};
        if (hi < lo) std::swap(lo, hi);
        if (lo == hi) {
            hi = lo + 1.0;
            // At a large constant even adding one can round back to lo.
            if (hi == lo) {
                if (lo > 0) lo = std::nextafter(lo, 0.0);
                else hi = std::nextafter(hi, 0.0);
            }
        }
        std::vector<double> bounds;
        const double span = hi - lo;
        for (int i = 0; i <= 5; ++i) {
            // Preserve the original rounding: multiply before dividing. Even a
            // finite span can overflow when scaled by the boundary index.
            double v = std::isfinite(span) ? lo + span * i / 5.0 : span;
            if (!std::isfinite(v)) v = std::lerp(lo, hi, i / 5.0);
            if (bounds.empty() || v > bounds.back()) bounds.push_back(v);
        }
        return bounds;
    }

    namespace {
        // Every table has a frozen gutter: row index and +/- row controls (a bar3d grid
        // adds its u coordinate).
        constexpr int kGutterCols = 2;
        constexpr int kBar3DGutterCols = 3;

        // Which of x/y/z a bar3d's u, v and standing directions are (named as the
        // tooltip names them).
        constexpr const char* kAxisName[3] = {"x", "y", "z"};

        // Where a table's edits go: AxesEdit::plot_ops for a 2D axes, AxesEdit3D's for
        // a plane with the plane index stamped on. One sink so no push site forgets
        // the plane.
        using OpSink = std::function<void(PlotDataOp)>;

        // BeginTable asserts columns < 512 (compiled out under NDEBUG), so clamp here:
        // 509 matrix columns per page after the gutter.
        constexpr int kMaxGridCols = IMGUI_TABLE_MAX_COLUMNS - 1 - kGutterCols;

        // One editable numeric cell, re-seeded from the snapshot every frame (safe:
        // the active InputText keeps its own buffer). Commits on Enter or focus loss,
        // not per keystroke (each edit copies the snapshot). Returns true and writes
        // *out on the commit frame. `shade` (< 0 = none) tints the frame background,
        // since the input widget covers the cell background.
        bool edit_cell(double current, const char* display_fmt, const char* edit_fmt,
                       double* out, float shade) {
            const ImGuiID cid = ImGui::GetID("##c");
            const bool active = ImGui::GetActiveID() == cid;

            const bool shaded = shade >= 0.0f;
            if (shaded) {
                ImGui::PushStyleColor(ImGuiCol_FrameBg, shade_color(shade));
                // Hover/active nudge the value's color toward white.
                ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, shade_highlight(shade, 0.22f));
                ImGui::PushStyleColor(ImGuiCol_FrameBgActive, shade_highlight(shade, 0.40f));
                ImGui::PushStyleColor(ImGuiCol_Text, shade_text_color());
            }

            // Edit at round-trip precision, or the display format ("%.4g") would be
            // committed back.
            double v = current;
            ImGui::SetNextItemWidth(-FLT_MIN);
            const bool changed = ImGui::InputDouble("##c", &v, 0.0, 0.0,
                                                    active ? edit_fmt : display_fmt);

            // Activation happens inside the call above, so the buffer was seeded at
            // display precision; ask ImGui to re-read it next frame (WIP #2890 path).
            if (ImGui::IsItemActivated())
                if (ImGuiInputTextState* s = ImGui::GetInputTextState(cid))
                    s->ReloadUserBufAndSelectAll();

            // Pop before returning; IsItem*() below only reads recorded state.
            if (shaded) ImGui::PopStyleColor(4);

            if (changed && ImGui::IsItemDeactivatedAfterEdit()) {
                *out = v;
                return true;
            }
            return false;
        }

        // A "low [====] high" strip of the shading ramp, drawn inline.
        void shade_legend() {
            ImGui::TextDisabled("low");
            ImGui::SameLine(0.0f, 4.0f);

            constexpr int kSteps = 16;
            constexpr float kWidth = 64.0f;
            const float h = ImGui::GetTextLineHeight();
            const ImVec2 p = ImGui::GetCursorScreenPos();
            ImDrawList* dl = ImGui::GetWindowDrawList();
            for (int i = 0; i < kSteps; ++i) {
                const float t0 = static_cast<float>(i) / kSteps;
                const float t1 = static_cast<float>(i + 1) / kSteps;
                dl->AddRectFilled(ImVec2(p.x + kWidth * t0, p.y),
                                  ImVec2(p.x + kWidth * t1, p.y + h),
                                  shade_color((t0 + t1) * 0.5f));
            }
            ImGui::Dummy(ImVec2(kWidth, h));

            ImGui::SameLine(0.0f, 4.0f);
            ImGui::TextDisabled("high");
        }

        // x / y / z (or center / height) columns, one row per point.
        void draw_vector_table(const PlotDataTable& t, const char* fmt, int slot_idx,
                               unsigned long long data_generation,
                               const OpSink& push_op, DataPanelState& st) {
            const int ncols = static_cast<int>(t.columns.size());
            std::size_t rows = 0;
            for (const auto& c: t.columns) rows = std::max(rows, c.count);

            ImGui::Text("%zu %s", rows, rows == 1 ? "point" : "points");
            const bool bound = st.is_bound(t.id);

            // Structural edits are applied after EndTable() (mid-table changes would
            // shift the clipper's rows). At most one per frame.
            std::optional<PlotRowEdit> row_edit;

            constexpr ImGuiTableFlags kFlags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg
                                               | ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY
                                               | ImGuiTableFlags_Resizable;
            // Index and row controls form a frozen left gutter so they stay reachable
            // when columns overflow. Fixed-row tables (meshes) keep only the index.
            const int gutter = t.rows_fixed ? 1 : kGutterCols;
            if (!ImGui::BeginTable("##vec", ncols + gutter, kFlags)) return;

            // Freezing columns requires ScrollX.
            ImGui::TableSetupScrollFreeze(gutter, 1);
            ImGui::TableSetupColumn("#", ImGuiTableColumnFlags_WidthFixed, 44.0f);
            if (!t.rows_fixed)
                ImGui::TableSetupColumn("+/-", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoResize,
                                        46.0f);
            for (const auto& c: t.columns)
                ImGui::TableSetupColumn(c.name, ImGuiTableColumnFlags_WidthFixed, 96.0f);
            ImGui::TableHeadersRow();

            // A setter cancels active text instead of committing it to the new
            // field. Keep the table itself stable so its widths and scroll survive.
            const auto revision = std::to_string(t.data_stamp);
            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(rows));
            while (clipper.Step()) {
                for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; ++r) {
                    ImGui::TableNextRow();
                    if (ImGui::TableSetColumnIndex(0))
                        ImGui::Text("%d", r);

                    if (!t.rows_fixed && ImGui::TableSetColumnIndex(1)) {
                        // Scoped under a string before the row index, so the "x" button
                        // doesn't collide with the "x" column header's ID.
                        ImGui::PushID("rowctl");
                        ImGui::PushID(r);
                        ImGui::BeginDisabled(bound);
                        if (ImGui::SmallButton("+"))
                            row_edit = PlotRowEdit{
                                PlotRowEdit::Op::Insert, t.kind, t.plot_index,
                                static_cast<std::size_t>(r) + 1
                            };
                        if (ImGui::IsItemHovered())
                            ImGui::SetTooltip("Insert a point below row %d", r);
                        ImGui::SameLine(0.0f, 2.0f);
                        if (ImGui::SmallButton("x"))
                            row_edit = PlotRowEdit{
                                PlotRowEdit::Op::Remove, t.kind, t.plot_index,
                                static_cast<std::size_t>(r)
                            };
                        if (ImGui::IsItemHovered())
                            ImGui::SetTooltip("Remove row %d", r);
                        ImGui::EndDisabled();
                        ImGui::PopID();
                        ImGui::PopID();
                    }

                    ImGui::PushID(revision.c_str());
                    ImGui::PushID(r);
                    for (int c = 0; c < ncols; ++c) {
                        if (!ImGui::TableSetColumnIndex(c + gutter)) continue;
                        const DataColumn& col = t.columns[c];
                        if (static_cast<std::size_t>(r) >= col.count) continue;
                        // Each column against its own (cached) min/max.
                        const float shade = st.shade_cells
                                                ? st.cell_shading.column(data_generation, slot_idx, t.plane_index,
                                                                         t.kind, t.plot_index, c,
                                                                         col.values, col.count)
                                                .norm(col.values[r])
                                                : -1.0f;
                        // TableBeginCell pushes no ID; avoid "##c" collisions.
                        ImGui::PushID(c);
                        double nv;
                        if (edit_cell(col.values[r], fmt, "%.17g", &nv, shade))
                            push_op(PlotCellEdit{
                                t.kind, t.plot_index, col.edit_column >= 0 ? col.edit_column : c,
                                static_cast<std::size_t>(r), nv
                            });
                        ImGui::PopID();
                    }
                    ImGui::PopID();
                    ImGui::PopID();
                }
            }
            ImGui::EndTable();

            // Append outside the table (an empty table has no row for a "+").
            if (!t.rows_fixed) {
                ImGui::BeginDisabled(bound);
                if (ImGui::SmallButton("+ point"))
                    row_edit = PlotRowEdit{PlotRowEdit::Op::Insert, t.kind, t.plot_index, rows};
                ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::TextDisabled("%s", bound ? "points follow the source" : "new points copy the row above");
            }

            if (row_edit) push_op(*row_edit);
        }

        // Heatmap table follows the sample grid, not the raster: rows x, columns y.
        void draw_heatmap_grid(const PlotDataTable& t, const char* fmt, int slot_idx,
                               unsigned long long data_generation,
                               const OpSink& push_op, DataPanelState& st) {
            const HeatmapPlot& hp = *t.heatmap;
            const int nx = hp.cols, ny = hp.rows;
            if (nx <= 0 || ny <= 0 || hp.data.empty()) {
                ImGui::TextDisabled("Empty matrix.");
                return;
            }
            // An image's pixels are colours, not values: described, not edited.
            if (!hp.colormapped()) {
                ImGui::Text("%d x %d (nx x ny), %s", nx, ny, hp.channels == 4 ? "RGBA" : "RGB");
                ImGui::TextDisabled("Origin: %s", hp.opts.origin.c_str());
                ImGui::TextDisabled("Extent: x %g .. %g, y %g .. %g", hp.xrange.lo, hp.xrange.hi,
                                    hp.yrange.lo, hp.yrange.hi);
                ImGui::TextDisabled("Pixels are not edited here; set_heatmap_data() replaces them.");
                return;
            }

            // Deferred like draw_vector_table's row_edit; one per frame.
            std::optional<MatrixLineEdit> line_edit;

            ImGui::Text("%d rows (x) x %d columns (y)", nx, ny);
            // One range for the whole matrix (the data's, not vmin/vmax); shown.
            if (st.shade_cells) {
                const ValueRange& vr = st.cell_shading.matrix(data_generation, slot_idx,
                                                              t.plane_index, t.plot_index,
                                                              hp.data);
                ImGui::SameLine();
                if (vr.valid) ImGui::TextDisabled("| shaded over %g .. %g", vr.lo, vr.hi);
                else ImGui::TextDisabled("| nothing finite to shade");
            }
            ImGui::TextDisabled("%s", hp.mesh() ? "Column 0 starts at the first y edge."
                                      : hp.opts.origin == "upper" ? "Column 0 is drawn at the top."
                                                                  : "Column 0 is drawn at the bottom.");
            // Name the extent, since cell coordinates aren't visible in the grid.
            if (hp.mesh())
                ImGui::TextDisabled("Extent: x %g .. %g, y %g .. %g (cells of any size, from edges)",
                                    hp.xrange.lo, hp.xrange.hi, hp.yrange.lo, hp.yrange.hi);
            else
                ImGui::TextDisabled("Extent: x %g .. %g, y %g .. %g (cell %g x %g)",
                                    hp.xrange.lo, hp.xrange.hi, hp.yrange.lo, hp.yrange.hi,
                                    hp.cell_w(), hp.cell_h());

            int first = 0;
            if (ny > kMaxGridCols) {
                st.grid_col_offset = std::clamp(st.grid_col_offset, 0, ny - kMaxGridCols);
                ImGui::SetNextItemWidth(160.0f);
                ImGui::InputInt("First column", &st.grid_col_offset);
                st.grid_col_offset = std::clamp(st.grid_col_offset, 0, ny - kMaxGridCols);
                first = st.grid_col_offset;
                ImGui::SameLine();
                ImGui::TextDisabled("showing %d..%d", first, first + kMaxGridCols - 1);
            }
            const int shown = std::min(ny - first, kMaxGridCols);

            constexpr ImGuiTableFlags kFlags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg
                                               | ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY;
            if (!ImGui::BeginTable("##grid", shown + kGutterCols, kFlags)) return;

            // Two frozen header rows: indices and per-column insert/remove buttons.
            ImGui::TableSetupScrollFreeze(kGutterCols, 2);
            ImGui::TableSetupColumn("r\\c", ImGuiTableColumnFlags_WidthFixed, 44.0f);
            ImGui::TableSetupColumn("+/-", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoResize, 46.0f);
            for (int c = 0; c < shown; ++c) {
                char head[16];
                std::snprintf(head, sizeof(head), "%d", first + c);
                ImGui::TableSetupColumn(head, ImGuiTableColumnFlags_WidthFixed, 84.0f);
            }
            ImGui::TableHeadersRow();

            // A heatmap_rec()'s shape is fixed by its edges, a bound one's by its
            // source: no insert or remove.
            const bool bound = st.is_bound(t.id);
            const bool fixed = hp.mesh() || bound;
            // Column controls, before the clipper (a frozen row); "colctl" keeps ids
            // distinct.
            ImGui::TableNextRow();
            ImGui::PushID("colctl");
            ImGui::BeginDisabled(fixed);
            for (int c = 0; c < shown; ++c) {
                if (!ImGui::TableSetColumnIndex(c + kGutterCols)) continue;
                const int abs_c = first + c;
                ImGui::PushID(abs_c);
                if (ImGui::SmallButton("+"))
                    line_edit = MatrixLineEdit{
                        MatrixLineEdit::Op::Insert, MatrixLineEdit::Axis::Col,
                        t.plot_index, static_cast<std::size_t>(abs_c) + 1
                    };
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Insert a column after %d", abs_c);
                ImGui::SameLine(0.0f, 2.0f);
                ImGui::BeginDisabled(ny <= 1);
                if (ImGui::SmallButton("x"))
                    line_edit = MatrixLineEdit{
                        MatrixLineEdit::Op::Remove, MatrixLineEdit::Axis::Col,
                        t.plot_index, static_cast<std::size_t>(abs_c)
                    };
                ImGui::EndDisabled();
                // AllowWhenDisabled, so the disabled button's tooltip still shows.
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                    if (bound) ImGui::SetTooltip("Bound: its columns follow the source");
                    else if (fixed) ImGui::SetTooltip("A heatmap_rec()'s columns are fixed by its edges");
                    else if (ny <= 1) ImGui::SetTooltip("A matrix cannot lose its last column");
                    else ImGui::SetTooltip("Remove column %d", abs_c);
                }
                ImGui::PopID();
            }
            ImGui::PopID();
            ImGui::EndDisabled();

            ImGuiListClipper clipper;
            clipper.Begin(nx);
            while (clipper.Step()) {
                for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; ++r) {
                    ImGui::TableNextRow();
                    if (ImGui::TableSetColumnIndex(0))
                        ImGui::Text("%d", r);

                    if (ImGui::TableSetColumnIndex(1)) {
                        ImGui::PushID("rowctl");
                        ImGui::PushID(r);
                        ImGui::BeginDisabled(fixed);
                        if (ImGui::SmallButton("+"))
                            line_edit = MatrixLineEdit{
                                MatrixLineEdit::Op::Insert, MatrixLineEdit::Axis::Row,
                                t.plot_index, static_cast<std::size_t>(r) + 1
                            };
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Insert a row below %d", r);
                        ImGui::SameLine(0.0f, 2.0f);
                        ImGui::BeginDisabled(nx <= 1);
                        if (ImGui::SmallButton("x"))
                            line_edit = MatrixLineEdit{
                                MatrixLineEdit::Op::Remove, MatrixLineEdit::Axis::Row,
                                t.plot_index, static_cast<std::size_t>(r)
                            };
                        ImGui::EndDisabled();
                        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                            if (bound) ImGui::SetTooltip("Bound: its rows follow the source");
                            else if (fixed) ImGui::SetTooltip("A heatmap_rec()'s rows are fixed by its edges");
                            else if (nx <= 1) ImGui::SetTooltip("A matrix cannot lose its last row");
                            else ImGui::SetTooltip("Remove row %d", r);
                        }
                        ImGui::EndDisabled();
                        ImGui::PopID();
                        ImGui::PopID();
                    }

                    for (int c = 0; c < shown; ++c) {
                        // Off-screen columns are skipped, keeping wide pages cheap.
                        if (!ImGui::TableSetColumnIndex(c + kGutterCols)) continue;
                        const std::size_t idx = hp.index(r, first + c);
                        if (idx >= hp.data.size()) continue;
                        // One range for the whole matrix.
                        const float shade = st.shade_cells
                                                ? st.cell_shading.matrix(data_generation, slot_idx,
                                                                         t.plane_index, t.plot_index, hp.data)
                                                .norm(static_cast<double>(hp.data[idx]))
                                                : -1.0f;
                        ImGui::PushID(r);
                        ImGui::PushID(first + c);
                        double nv;
                        // "%.9g" round-trips a float.
                        if (edit_cell(static_cast<double>(hp.data[idx]), fmt, "%.9g", &nv, shade))
                            push_op(PlotCellEdit{t.kind, t.plot_index, 0, idx, nv});
                        ImGui::PopID();
                        ImGui::PopID();
                    }
                }
            }
            ImGui::EndTable();

            // Append an edge line below the table (no in-table anchor).
            ImGui::BeginDisabled(fixed);
            if (ImGui::SmallButton("+ row"))
                line_edit = MatrixLineEdit{
                    MatrixLineEdit::Op::Insert, MatrixLineEdit::Axis::Row,
                    t.plot_index, static_cast<std::size_t>(nx)
                };
            ImGui::SameLine();
            if (ImGui::SmallButton("+ column"))
                line_edit = MatrixLineEdit{
                    MatrixLineEdit::Op::Insert, MatrixLineEdit::Axis::Col,
                    t.plot_index, static_cast<std::size_t>(ny)
                };
            ImGui::SameLine();
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::TextDisabled("%s", bound   ? "its shape follows the source"
                                      : fixed ? "a heatmap_rec() keeps its shape"
                                              : "new lines copy the previous one");

            if (line_edit && !fixed) push_op(*line_edit);
        }

        // A grid with coordinates: a |u| x |v| matrix of heights (or bar bases) with
        // u and v editable in the headers, so the cell under "u = 400, v = 1.5" is the
        // bar the tooltip calls x=400, y=1.5. Serves bar3d and surface; only
        // footprints and bases differ.
        void draw_grid_table(const PlotDataTable& t, const char* fmt, int slot_idx,
                             unsigned long long data_generation,
                             const OpSink& push_op, DataPanelState& st) {
            const Bar3DPlot* b = t.bars3d;
            const SurfacePlot* s = t.surface;
            if (!b && !s) return;

            const PlotKind kind = b ? PlotKind::Bar3D : PlotKind::Surface;
            const CowVec<double>& gu = b ? b->u : s->u;
            const CowVec<double>& gv = b ? b->v : s->v;
            const CowVec<double>& primary = b ? b->heights : s->heights;
            const PlaneOrientation orient = b ? b->orient : s->orient;

            // Minimum grid lines: a bar grid can be one wide; a surface needs two
            // (as Axes3D::surface() requires).
            const std::size_t min_lines = b ? 1u : 2u;

            const std::size_t nu = gu.size(), nv = gv.size();
            if (nu == 0 || nv == 0 || primary.size() != nu * nv) {
                ImGui::TextDisabled("Empty grid.");
                return;
            }
            const Axis3Map m = axis_map(orient);

            // Deferred like the other tables' structural edits.
            std::optional<MatrixLineEdit> line_edit;

            ImGui::Text(b ? "%zu x %zu bars" : "%zu x %zu samples", nu, nv);
            ImGui::SameLine();
            ImGui::TextDisabled(b
                                    ? "| u = %s, v = %s, standing along %s"
                                    : "| u = %s, v = %s, rising along %s",
                                kAxisName[m.u], kAxisName[m.v], kAxisName[m.h]);
            if (s)
                ImGui::TextDisabled("%zu x %zu cells are drawn between them -- a surface is made of "
                                    "the gaps, so the grid cannot go below 2 x 2.",
                                    s->cell_rows(), s->cell_cols());

            // Heights/bases selector, only when the plot has per-bar bases.
            const bool has_bases = b && b->bottoms.size() == nu * nv;
            if (!has_bases) st.bar3d_show_bases = false;
            if (has_bases) {
                ImGui::TextDisabled("Cells:");
                ImGui::SameLine();
                if (ImGui::RadioButton("heights", !st.bar3d_show_bases)) st.bar3d_show_bases = false;
                ImGui::SameLine();
                if (ImGui::RadioButton("bases", st.bar3d_show_bases)) st.bar3d_show_bases = true;
            } else if (b) {
                ImGui::TextDisabled("Every bar stands on %g (one base for the plot, "
                                    "Bar3DOptions::bottom).", b->opts.bottom);
            }
            const bool bases = has_bases && st.bar3d_show_bases;
            const CowVec<double>& cells = bases ? b->bottoms : primary;
            // PlotCellEdit::column, also this matrix's shading-cache key.
            const int cell_col = bases ? 3 : 2;

            if (st.shade_cells) {
                const ValueRange& vr = st.cell_shading.column(data_generation, slot_idx,
                                                              t.plane_index, kind,
                                                              t.plot_index, cell_col,
                                                              cells.data(), cells.size());
                if (vr.valid) ImGui::TextDisabled("shaded over %g .. %g", vr.lo, vr.hi);
                else ImGui::TextDisabled("nothing finite to shade");
            }

            int first = 0;
            const int ncols = static_cast<int>(nv);
            if (ncols > kMaxGridCols) {
                st.grid_col_offset = std::clamp(st.grid_col_offset, 0, ncols - kMaxGridCols);
                ImGui::SetNextItemWidth(160.0f);
                ImGui::InputInt("First v", &st.grid_col_offset);
                st.grid_col_offset = std::clamp(st.grid_col_offset, 0, ncols - kMaxGridCols);
                first = st.grid_col_offset;
                ImGui::SameLine();
                ImGui::TextDisabled("showing %d..%d", first, first + kMaxGridCols - 1);
            }
            const int shown = std::min(ncols - first, kMaxGridCols);

            constexpr ImGuiTableFlags kFlags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg
                                               | ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY;
            if (!ImGui::BeginTable("##grid", shown + kBar3DGutterCols, kFlags)) return;

            // Three frozen header rows: v indices, per-column buttons, then v values
            // (directly above the cells they label).
            ImGui::TableSetupScrollFreeze(kBar3DGutterCols, 3);
            ImGui::TableSetupColumn("i\\j", ImGuiTableColumnFlags_WidthFixed, 44.0f);
            ImGui::TableSetupColumn("+/-", ImGuiTableColumnFlags_WidthFixed | ImGuiTableColumnFlags_NoResize, 46.0f);
            ImGui::TableSetupColumn("u", ImGuiTableColumnFlags_WidthFixed, 88.0f);
            for (int c = 0; c < shown; ++c) {
                char head[16];
                std::snprintf(head, sizeof(head), "%d", first + c);
                ImGui::TableSetupColumn(head, ImGuiTableColumnFlags_WidthFixed, 88.0f);
            }
            ImGui::TableHeadersRow();

            // Column controls on their own frozen row ("colctl" ids).
            ImGui::TableNextRow();
            ImGui::PushID("colctl");
            for (int c = 0; c < shown; ++c) {
                if (!ImGui::TableSetColumnIndex(c + kBar3DGutterCols)) continue;
                const int abs_c = first + c;
                ImGui::PushID(abs_c);
                if (ImGui::SmallButton("+"))
                    line_edit = MatrixLineEdit{
                        MatrixLineEdit::Op::Insert, MatrixLineEdit::Axis::Col,
                        t.plot_index, static_cast<std::size_t>(abs_c) + 1,
                        -1, kind
                    };
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Insert a v line after %d", abs_c);
                ImGui::SameLine(0.0f, 2.0f);
                ImGui::BeginDisabled(nv <= min_lines);
                if (ImGui::SmallButton("x"))
                    line_edit = MatrixLineEdit{
                        MatrixLineEdit::Op::Remove, MatrixLineEdit::Axis::Col,
                        t.plot_index, static_cast<std::size_t>(abs_c),
                        -1, kind
                    };
                ImGui::EndDisabled();
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                    if (nv <= min_lines)
                        ImGui::SetTooltip(b
                                              ? "A grid cannot lose its last v line"
                                              : "A surface needs at least two v lines to have a cell");
                    else ImGui::SetTooltip("Remove v line %d", abs_c);
                }
                ImGui::PopID();
            }
            ImGui::PopID();

            // The v coordinates, editable, above their columns.
            ImGui::TableNextRow();
            ImGui::PushID("vrow");
            if (ImGui::TableSetColumnIndex(2)) ImGui::TextDisabled("v");
            for (int c = 0; c < shown; ++c) {
                if (!ImGui::TableSetColumnIndex(c + kBar3DGutterCols)) continue;
                const int abs_c = first + c;
                const float shade = st.shade_cells
                                        ? st.cell_shading.column(data_generation, slot_idx, t.plane_index,
                                                                 kind, t.plot_index, 1,
                                                                 gv.data(), nv)
                                        .norm(gv[static_cast<std::size_t>(abs_c)])
                                        : -1.0f;
                ImGui::PushID(abs_c);
                double val;
                if (edit_cell(gv[static_cast<std::size_t>(abs_c)], fmt, "%.17g", &val, shade))
                    push_op(PlotCellEdit{
                        kind, t.plot_index, 1,
                        static_cast<std::size_t>(abs_c), val
                    });
                ImGui::PopID();
            }
            ImGui::PopID();

            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(nu));
            while (clipper.Step()) {
                for (int r = clipper.DisplayStart; r < clipper.DisplayEnd; ++r) {
                    ImGui::TableNextRow();
                    if (ImGui::TableSetColumnIndex(0))
                        ImGui::Text("%d", r);

                    if (ImGui::TableSetColumnIndex(1)) {
                        ImGui::PushID("rowctl");
                        ImGui::PushID(r);
                        if (ImGui::SmallButton("+"))
                            line_edit = MatrixLineEdit{
                                MatrixLineEdit::Op::Insert, MatrixLineEdit::Axis::Row,
                                t.plot_index, static_cast<std::size_t>(r) + 1,
                                -1, kind
                            };
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Insert a u line below %d", r);
                        ImGui::SameLine(0.0f, 2.0f);
                        ImGui::BeginDisabled(nu <= min_lines);
                        if (ImGui::SmallButton("x"))
                            line_edit = MatrixLineEdit{
                                MatrixLineEdit::Op::Remove, MatrixLineEdit::Axis::Row,
                                t.plot_index, static_cast<std::size_t>(r),
                                -1, kind
                            };
                        ImGui::EndDisabled();
                        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                            if (nu <= min_lines)
                                ImGui::SetTooltip(b
                                                      ? "A grid cannot lose its last u line"
                                                      : "A surface needs at least two u lines to have a cell");
                            else ImGui::SetTooltip("Remove u line %d", r);
                        }
                        ImGui::PopID();
                        ImGui::PopID();
                    }

                    // The u coordinate, in the gutter.
                    if (ImGui::TableSetColumnIndex(2)) {
                        const float shade = st.shade_cells
                                                ? st.cell_shading.column(data_generation, slot_idx, t.plane_index,
                                                                         kind, t.plot_index, 0,
                                                                         gu.data(), nu)
                                                .norm(gu[static_cast<std::size_t>(r)])
                                                : -1.0f;
                        ImGui::PushID("ucol");
                        ImGui::PushID(r);
                        double val;
                        if (edit_cell(gu[static_cast<std::size_t>(r)], fmt, "%.17g", &val, shade))
                            push_op(PlotCellEdit{
                                kind, t.plot_index, 0,
                                static_cast<std::size_t>(r), val
                            });
                        ImGui::PopID();
                        ImGui::PopID();
                    }

                    for (int c = 0; c < shown; ++c) {
                        if (!ImGui::TableSetColumnIndex(c + kBar3DGutterCols)) continue;
                        const std::size_t idx = static_cast<std::size_t>(r) * nv
                                                + static_cast<std::size_t>(first + c);
                        if (idx >= cells.size()) continue;
                        // One range for the whole matrix.
                        const float shade = st.shade_cells
                                                ? st.cell_shading.column(data_generation, slot_idx, t.plane_index,
                                                                         kind, t.plot_index, cell_col,
                                                                         cells.data(), cells.size())
                                                .norm(cells[idx])
                                                : -1.0f;
                        ImGui::PushID(r);
                        ImGui::PushID(first + c);
                        double val;
                        if (edit_cell(cells[idx], fmt, "%.17g", &val, shade))
                            push_op(PlotCellEdit{kind, t.plot_index, cell_col, idx, val});
                        ImGui::PopID();
                        ImGui::PopID();
                    }
                }
            }
            ImGui::EndTable();

            // Append an edge line below the table (no in-table anchor).
            if (ImGui::SmallButton("+ u line"))
                line_edit = MatrixLineEdit{
                    MatrixLineEdit::Op::Insert, MatrixLineEdit::Axis::Row,
                    t.plot_index, nu, -1, kind
                };
            ImGui::SameLine();
            if (ImGui::SmallButton("+ v line"))
                line_edit = MatrixLineEdit{
                    MatrixLineEdit::Op::Insert, MatrixLineEdit::Axis::Col,
                    t.plot_index, nv, -1, kind
                };
            ImGui::SameLine();
            ImGui::TextDisabled("new lines sit between their neighbours; their values copy the previous line");

            if (line_edit) push_op(*line_edit);
        }

        // ---- Per-object controls -------------------------------------------------
        // An object with a tab is edited in that tab only. These edit DataPanelState's
        // scratch copies and publish on the AxesEdit3D appearance lane;
        // pull_data_panel() keeps the copies current.

        template<class Opts, class Push>
        void zorder_row(Opts& o, Push&& push);

        // A plane's tab: placement and visibility (its objects have their own tabs).
        void draw_plane_tab(DataPanelState& st, const RenderSnapshot3D& sn, FigureEditBox& edit_box,
                            int idx, int pi, int objects) {
            if (pi < 0 || pi >= static_cast<int>(st.planes_local.size()) ||
                pi >= static_cast<int>(sn.planes.size()))
                return;
            DataPanelState::PlaneUi& p = st.planes_local[static_cast<std::size_t>(pi)];

            // Merged into the pending entry for this plane, so a drag doesn't append
            // one entry per frame.
            auto push_plane = [&] {
                edit_box.update3d(idx, [&](AxesEdit3D& e) {
                    for (auto& pe: e.planes)
                        if (pe.plane_index == pi) {
                            pe.orient = p.orient;
                            pe.offset = p.offset;
                            pe.opts = p.opts;
                            return;
                        }
                    e.planes.push_back({pi, p.orient, p.offset, p.opts});
                });
            };

            ImGui::TextDisabled("%s", plane_group_label(sn.planes[static_cast<std::size_t>(pi)], pi).c_str());
            ImGui::Separator();

            if (ImGui::Checkbox("Visible", &p.opts.visible)) push_plane();
            zorder_row(p.opts, push_plane);
            if (begin_field_table("plane")) {
                field_row("Facing");
                static const char* kOrients[] = {"XY", "YZ", "ZX"};
                int o = static_cast<int>(p.orient);
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (ImGui::Combo("##orient", &o, kOrients, IM_ARRAYSIZE(kOrients))) {
                    p.orient = static_cast<PlaneOrientation>(o);
                    push_plane();
                }
                field_row("Offset");
                if (drag_double("##planeoff", &p.offset, 0.005f, "%.4g")) push_plane();
                field_row("Alpha");
                if (drag_float("##planealpha", &p.opts.alpha, 0.0f, 1.0f, 0.005f, "%.2f"))
                    push_plane();
                end_field_table();
            }
            // Offset can change the box limits; hiding changes only the drawing.
            ImGui::TextDisabled("Offset is in the units of the axis the plane faces.");
            ImGui::TextDisabled("Hiding a plane leaves the limits, colorbar and legend as they are.");
            ImGui::Spacing();
            if (objects == 0)
                ImGui::TextDisabled("Nothing is plotted on this plane yet.");
            else
                ImGui::TextDisabled("Its %d object%s: the P%d tabs that follow.",
                                    objects, objects == 1 ? "" : "s", pi);

            // No `show_axis` control: Plane2DOptions has no such field.
        }

        // Sends a 2D plot object's whole options struct.
        template<class Opts>
        void push_plot_style(FigureEditBox& box, int idx, bool is3d,
                             int plane_index, int plot_index, const Opts& o) {
            auto merge = [&](std::vector<PlotStyleEdit>& v) {
                coalesce_plot_style(v, {plot_index, plane_index, o});
            };
            if (is3d) box.update3d(idx, [&](AxesEdit3D& e) { merge(e.plot_styles); });
            else box.update(idx, [&](AxesEdit& e) { merge(e.plot_styles); });
        }

        // The object's `visible`, first in its Appearance block. Unlike a plane's,
        // it takes the object out of the limits and the keys too, so say so.
        template<class Push>
        void visible_toggle(bool& visible, Push&& push) {
            if (ImGui::Checkbox("Visible##objvis", &visible)) push();
            if (!visible)
                ImGui::TextDisabled("Hidden: not drawn, keyed or hovered, and out of the auto limits.");
        }

        // The object's `zorder`, beside Visible: higher paints over lower, equal
        // ones in call order (2D) or depth order (3D).
        template<class Opts, class Push>
        void zorder_row(Opts& o, Push&& push) {
            if constexpr (requires { o.zorder; }) {
                if (begin_field_table("objz")) {
                    field_row("Z-order");
                    // ImGui adds the drag delta before clamping. Keep that sum wider than int.
                    constexpr ImS64 lo = std::numeric_limits<int>::min();
                    constexpr ImS64 hi = std::numeric_limits<int>::max();
                    ImS64 z = o.zorder;
                    if (ImGui::DragScalar("##objz", ImGuiDataType_S64, &z, 0.1f, &lo, &hi, nullptr,
                                          ImGuiSliderFlags_AlwaysClamp) && z != o.zorder) {
                        o.zorder = static_cast<int>(z);
                        push();
                    }
                    end_field_table();
                }
            }
        }

        // The name (legend key and colorbar title), and the legend-key switch for
        // kinds that have one. One shared name buffer, see text_field().
        template<class Opts, class Push>
        void name_and_key(DataPanelState& st, Opts& o, Push&& push) {
            if (begin_field_table("plotname")) {
                field_row("Name");
                if (text_field("##plotname", o.name, st.name_buf, sizeof st.name_buf)) push();
                end_field_table();
            }
            if constexpr (requires { o.show_legend; }) {
                if (ImGui::Checkbox("Legend key##plotleg", &o.show_legend)) push();
                // A key needs both the switch and a name; say which is missing.
                if (o.show_legend && o.name.empty())
                    ImGui::TextDisabled("No name, so no key is drawn.");
            }
        }

        // Error-bar style (2D ErrorBarOptions or 3D ErrorBar3DOptions), drawn only
        // for a series that has error bars. `fallback` is what an unset color
        // resolves to; cap and box rows only show for data that draws them.
        template<class EB, class Push>
        void errorbar_style(EB& eb, Color fallback, bool has_cap, bool has_box, Push&& push) {
            constexpr bool k3d = std::is_same_v<EB, ErrorBar3DOptions>;
            ImGui::SeparatorText("Error bars");
            bool own = eb.color.has_value();
            if (ImGui::Checkbox("Own colour##ebown", &own)) {
                eb.color = own ? std::optional<Color>(fallback) : std::nullopt;
                push();
            }
            if (begin_field_table("errbar")) {
                if (eb.color) {
                    field_row("Color");
                    if (color_swatch("##ebcol", *eb.color)) push();
                }
                field_row("Line width");
                if (drag_float("##ebw", &eb.linewidth, 0.0f, 10.0f, 0.05f, "%.2f px")) push();
                if (has_cap) {
                    field_row("Cap size");
                    if (drag_float("##ebcap", &eb.capsize, 0.0f, 50.0f, 0.1f, "%.1f px")) push();
                    field_row("Cap style");
                    if (capstyle_combo("##ebcs", eb.capstyle)) push();
                }
                if (has_box) {
                    field_row("Box width");
                    if (drag_float("##ebbw", &eb.boxwidth, 0.0f, 100.0f, 0.1f, "%.1f px")) push();
                    field_row("Box alpha");
                    if (drag_float("##ebba", &eb.box_alpha, 0.0f, 1.0f, 0.005f, "%.2f")) push();
                    if constexpr (!k3d) {
                        if (has_cap) {
                            field_row("From box");
                            if (ImGui::Checkbox("##ebfrombox", &eb.whisker_from_box)) push();
                        }
                        field_row("Box line");
                        if (drag_float("##ebline", &eb.box_line, 0.0f, 10.0f, 0.05f, "%.2f px")) push();
                        field_row("Line color");
                        bool custom = eb.box_line_color.has_value();
                        if (ImGui::Checkbox("Own##eblineown", &custom)) {
                            eb.box_line_color = custom ? std::optional<Color>(eb.color.value_or(fallback)) : std::nullopt;
                            push();
                        }
                        if (eb.box_line_color) {
                            ImGui::SameLine();
                            if (color_swatch("##eblinecol", *eb.box_line_color)) push();
                        }
                    }
                }
                end_field_table();
            }
            if constexpr (k3d)
                ImGui::TextDisabled("Lengths are pixels at the box centre; width 0 hides the bars.");
        }

        // A bar width in data units, over the snapshot's resolved value (an op, not
        // an options field). Held in st.width_held while dragged; speed scales with
        // the value. True with *out set on a change; never below 0.
        bool width_drag(DataPanelState& st, const char* id, double snap, double* out) {
            // Only the active drag touches the shared st.width_held; an inactive
            // one drawn after it (bar3d's u then v) must not overwrite it.
            const bool active = ImGui::GetActiveID() == ImGui::GetID(id);
            double v = active ? st.width_held : snap;
            const float speed = static_cast<float>(std::max(std::abs(v), 1e-9) * 0.005);
            const bool changed = drag_double(id, &v, speed, "%.4g");
            v = std::max(0.0, v);
            // Activation happens inside the call: hold from that frame on.
            if (ImGui::IsItemActive()) st.width_held = v;
            if (!changed) return false;
            *out = v;
            return true;
        }

        bool has_cap(const ErrorBarStore& e) { return e.has_x_cap() || e.has_y_cap(); }
        bool has_box(const ErrorBarStore& e) { return e.has_x_box() || e.has_y_box(); }
        bool has_cap(const ErrorBar3DStore& e) { return e.has_cap(0) || e.has_cap(1) || e.has_cap(2); }
        bool has_box(const ErrorBar3DStore& e) { return e.any_box(); }

        template<class Push>
        void line_style(DataPanelState& st, LineOptions& o, const LinePlot& p, bool on_plane, Push&& push) {
            name_and_key(st, o, push);
            if (ImGui::Checkbox("Close the loop##lineloop", &o.loop)) push();
            if (begin_field_table("line")) {
                field_row("Color");
                if (color_swatch("##lcol", *o.color)) push();
                field_row("Alpha");
                if (drag_float("##lalpha", &o.alpha, 0.0f, 1.0f, 0.005f, "%.2f")) push();
                field_row("Width");
                if (drag_float("##lwidth", &o.linewidth, 0.1f, 20.0f, 0.05f, "%.2f px")) push();
                field_row("Style");
                if (linestyle_combo("##lstyle", o.linestyle)) push();
                field_row("Draw style");
                if (drawstyle_combo("##ldraw", o.drawstyle)) push();
                field_row("Marker");
                if (marker_combo("##lmark", o.marker)) push();
                if (o.marker != MarkerStyle::None) {
                    field_row("Marker size");
                    if (drag_float("##lmsize", &o.markersize, 1.0f, 100.0f, 0.2f, "%.1f px")) push();
                }
                end_field_table();
            }
            if (on_plane) ImGui::TextDisabled("SVG export draws a plane's lines solid (the window dashes them).");
            if (!p.err.empty()) errorbar_style(o.errorbar, *o.color, has_cap(p.err), has_box(p.err), push);
        }

        // A marker's outline: whether the marker is filled (unticked = hollow), width,
        // and its own colour or the fill's. `fallback` is what an unset colour
        // resolves to when the box is ticked. A line marker has no outline: the width
        // is its stroke's instead.
        template<class Push>
        void marker_outline(MarkerStyle marker, bool& filled, std::optional<Color>& edgecolor,
                            float& edge_linewidth, Color fallback, Push&& push) {
            if (is_line_marker(marker)) {
                ImGui::SeparatorText("Stroke");
                if (begin_field_table("outline")) {
                    field_row("Width");
                    if (drag_float("##moutw", &edge_linewidth, 0.0f, 20.0f, 0.05f,
                                   edge_linewidth > 0.0f ? "%.2f px" : "default (1.5 px)")) push();
                    end_field_table();
                }
                return;
            }
            ImGui::SeparatorText("Outline");
            if (ImGui::Checkbox("Filled##moutfill", &filled)) push();
            if (begin_field_table("outline")) {
                field_row("Width");
                if (drag_float("##moutw", &edge_linewidth, 0.0f, 20.0f, 0.05f, "%.2f px")) push();
                end_field_table();
            }
            if (edge_linewidth <= 0.0f) return;
            bool own = edgecolor.has_value();
            if (ImGui::Checkbox("Own colour##moutown", &own)) {
                edgecolor = own ? std::optional<Color>(fallback) : std::nullopt;
                push();
            }
            if (edgecolor && begin_field_table("outline2")) {
                field_row("Color");
                if (color_swatch("##moutcol", *edgecolor)) push();
                end_field_table();
            }
        }

        template<class Push>
        void scatter_style(DataPanelState& st, ScatterOptions& o, const ScatterPlot& p, Push&& push) {
            name_and_key(st, o, push);
            if (begin_field_table("scatter")) {
                field_row("Marker");
                if (marker_combo("##smark", o.marker)) push();
                field_row("Size");
                if (!p.sizes.empty()) ImGui::TextDisabled("per point (the size column)");
                else if (drag_float("##ssize", &o.size, 1.0f, 100.0f, 0.2f, "%.1f px")) push();
                field_row("Color");
                if (color_swatch("##scol", *o.color)) push();
                field_row("Alpha");
                if (drag_float("##salpha", &o.alpha, 0.0f, 1.0f, 0.005f, "%.2f")) push();
                end_field_table();
            }
            marker_outline(o.marker, o.filled, o.edgecolor, o.edge_linewidth, *o.color, push);
            if (!p.err.empty()) errorbar_style(o.errorbar, *o.color, has_cap(p.err), has_box(p.err), push);
        }

        // A boundary list as the panel's text: comma-separated, each value with
        // the fewest digits that read back exactly. The last list's text is kept,
        // since the panel asks every frame and a list may have 16384 values.
        const std::string& bounds_text(const std::vector<double>& b) {
            thread_local std::vector<double> last;
            thread_local std::string text;
            // By bits: 0.0 == -0.0, but their texts differ.
            const auto bits = [](double v) { return std::bit_cast<std::uint64_t>(v); };
            if (!std::ranges::equal(b, last, {}, bits, bits)) {
                std::string s;
                for (std::size_t i = 0; i < b.size(); ++i) {
                    if (i) s += ", ";
                    s += yaml::detail::format_fp(b[i]);
                }
                text = std::move(s);
                last = b;
            }
            return text;
        }

        // The text back to a list: numbers separated by commas or spaces;
        // nothing when a token isn't a number.
        std::optional<std::vector<double>> parse_bounds(const std::string& text) {
            constexpr const char* kSeparators = " ,\t";
            std::vector<double> out;
            for (std::size_t at = text.find_first_not_of(kSeparators); at != std::string::npos;) {
                const std::size_t end = std::min(text.find_first_of(kSeparators, at), text.size());
                double v = 0.0;
                if (!yaml::detail::parse_fp(text.substr(at, end - at), v)) return std::nullopt;
                out.push_back(v);
                at = text.find_first_not_of(kSeparators, end);
            }
            return out;
        }

        // A text field over a string of any length. True on Enter, and only if
        // the text differs from what the field held when it was activated.
        bool input_text_edited(const char* id, std::string& text) {
            const auto resize = [](ImGuiInputTextCallbackData* data) {
                if (data->EventFlag == ImGuiInputTextFlags_CallbackResize) {
                    auto& s = *static_cast<std::string*>(data->UserData);
                    s.resize(static_cast<std::size_t>(data->BufTextLen));
                    data->Buf = s.data();
                }
                return 0;
            };
            if (!ImGui::InputText(id, text.data(), text.size() + 1,
                                  ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackResize,
                                  resize, &text))
                return false;
            const ImGuiInputTextState* s = ImGui::GetInputTextState(ImGui::GetItemID());
            return !s || text != s->TextToRevertTo.Data;
        }

        // The colour norm, inside a field table after vmin/vmax: its kind, a
        // two-slope centre (picking two-slope with a centre that doesn't fit puts
        // it midway) and a boundary list (picking boundaries without a usable
        // one seeds up to six even boundaries over vmin..vmax; the list is text,
        // applied on Enter, kept when it isn't usable). One that doesn't fit
        // draws as linear, which a note says.
        // `lo`..`hi`: the range the norm works over (vmin/vmax, or a 3D
        // field's resolved range when they are equal).
        template<class O, class Push>
        void norm_rows(const char* id, O& o, Push& push, double lo_range, double hi_range,
                       const VolumeField* automatic = nullptr) {
            field_row("Norm");
            static const char* kNorms[] = {"linear", "log", "two-slope", "boundaries"};
            int k = static_cast<int>(o.norm.kind);
            ImGui::PushID(id);
            if (ImGui::Combo("##norm", &k, kNorms, IM_ARRAYSIZE(kNorms))) {
                o.norm.kind = static_cast<ColorNorm::Kind>(k);
                if (automatic) {
                    const auto& range = o.norm.kind == ColorNorm::Kind::Log ? automatic->positive : automatic->linear;
                    lo_range = range.lo;
                    hi_range = range.hi;
                }
                if (o.norm.kind == ColorNorm::Kind::TwoSlope && !norm_fits(o.norm, lo_range, hi_range))
                    o.norm.center = 0.5f * static_cast<float>(lo_range + hi_range);
                if (o.norm.kind == ColorNorm::Kind::Boundaries && !norm_bounds_ok(o.norm.bounds))
                    o.norm.bounds = seed_norm_bounds(lo_range, hi_range);
                push();
            }
            if (o.norm.kind == ColorNorm::Kind::TwoSlope) {
                field_row("Centre");
                if (drag_float("##ncentre", &o.norm.center, -FLT_MAX, FLT_MAX, 0.01f, "%.4g")) push();
            }
            if (o.norm.kind == ColorNorm::Kind::Boundaries) {
                field_row("Bounds");
                // Re-seeded every frame; the active field keeps its own buffer.
                std::string text = bounds_text(o.norm.bounds);
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (input_text_edited("##nbounds", text)) {
                    const auto b = parse_bounds(text);
                    if (b && norm_bounds_ok(*b)) {
                        o.norm.bounds = *b;
                        push();
                    }
                }
                field_row("");
                ImGui::TextDisabled("increasing, comma-separated; Enter applies");
                field_row("");
                ImGui::TextDisabled("vmin/vmax unused");
            }
            if (!norm_fits(o.norm, lo_range, hi_range)) {
                field_row("");
                ImGui::TextDisabled(o.norm.kind == ColorNorm::Kind::Log          ? "needs vmin, vmax > 0: drawn linear"
                                    : o.norm.kind == ColorNorm::Kind::Boundaries ? "bounds not usable: drawn linear"
                                                                                 : "centre not inside: drawn linear");
            }
            ImGui::PopID();
        }
        template<class O, class Push>
        void norm_rows(const char* id, O& o, Push& push) {
            norm_rows(id, o, push, o.vmin, o.vmax);
        }
        // A 3D colormapped kind's norm rows, over the range `range(*p, o, lo, hi)`
        // resolves (o.vmin/vmax without the snapshot's plot).
        template<class O, class Push, class P, class Range>
        void norm_rows_3d(const char* id, O& o, Push& push, const P* p, Range range) {
            double lo = o.vmin, hi = o.vmax;
            if (p) range(*p, o, lo, hi);
            norm_rows(id, o, push, lo, hi);
        }

        template<class Push>
        void scatter_z_style(DataPanelState& st, ScatterZOptions& o, const ScatterZPlot& p, Push&& push) {
            name_and_key(st, o, push);
            if (ImGui::Checkbox("Colorbar##plotcb", &o.colorbar)) push();
            if (begin_field_table("scatterz")) {
                field_row("Marker");
                if (marker_combo("##zmark", o.marker)) push();
                field_row("Size");
                if (!p.sizes.empty()) ImGui::TextDisabled("per point (the size column)");
                else if (drag_float("##zsize", &o.size, 1.0f, 100.0f, 0.2f, "%.1f px")) push();
                field_row("Colormap");
                if (colormap_combo("##zcmap", o.cmap)) push();
                field_row("vmin");
                if (drag_float("##zvmin", &o.vmin, -FLT_MAX, FLT_MAX, 0.01f, "%.4g")) push();
                field_row("vmax");
                if (drag_float("##zvmax", &o.vmax, -FLT_MAX, FLT_MAX, 0.01f, "%.4g")) push();
                norm_rows("zn", o, push);
                field_row("Alpha");
                if (drag_float("##zalpha", &o.alpha, 0.0f, 1.0f, 0.005f, "%.2f")) push();
                end_field_table();
            }
            marker_outline(o.marker, o.filled, o.edgecolor, o.edge_linewidth, Color::Black, push);
            if (!p.err.empty()) errorbar_style(o.errorbar, Color::Black, has_cap(p.err), has_box(p.err), push);
        }

        template<class Push>
        void bar_style(DataPanelState& st, BarOptions& o, const BarPlot& p, int pi,
                       const OpSink& sink, Push&& push) {
            name_and_key(st, o, push);
            if (begin_field_table("bar")) {
                field_row("Orientation");
                if (orientation_combo("##borient", o.orientation)) push();
                field_row("Color");
                if (p.colors.empty()) {
                    if (color_swatch("##bcol", *o.color)) push();
                } else ImGui::TextDisabled("Per-bar colors");
                field_row("Alpha");
                if (drag_float("##balpha", &o.alpha, 0.0f, 1.0f, 0.005f, "%.2f")) push();
                // BarOptions::width is a fraction resolved to data units at
                // plotting; the resolved width is what is edited (a data op).
                field_row("Bar width");
                if (p.widths.empty()) {
                    double w = 0.0;
                    if (width_drag(st, "##bwidth", p.bar_width, &w)) sink(BarWidthEdit{pi, w});
                } else ImGui::TextDisabled("Per-bar (see data)");
                field_row("Edge");
                if (color_swatch("##becol", o.edgecolor)) push();
                field_row("Edge width");
                if (drag_float("##bew", &o.linewidth, 0.0f, 10.0f, 0.05f, "%.2f px")) push();
                end_field_table();
            }
            if (!p.err.empty()) errorbar_style(o.errorbar, o.edgecolor, has_cap(p.err), has_box(p.err), push);
        }

        // Where a reference line or span runs along the frame, as fractions of it.
        template<class Push>
        void frame_fractions(double& from, double& to, Push&& push) {
            field_row("From");
            if (drag_double("##rfrom", &from, 0.005f, "%.3f")) push();
            field_row("To");
            if (drag_double("##rto", &to, 0.005f, "%.3f")) push();
        }

        // `sloped`: a line through points, infinite: no orientation, from or to.
        template<class Push>
        void axline_style(DataPanelState& st, AxLineOptions& o, bool sloped, Push&& push) {
            name_and_key(st, o, push);
            if (begin_field_table("axline")) {
                if (!sloped) {
                    field_row("Orientation");
                    if (orientation_combo("##aorient", o.orientation)) push();
                }
                field_row("Color");
                if (color_swatch("##acol", *o.color)) push();
                field_row("Alpha");
                if (drag_float("##aalpha", &o.alpha, 0.0f, 1.0f, 0.005f, "%.2f")) push();
                field_row("Width");
                if (drag_float("##awidth", &o.linewidth, 0.1f, 20.0f, 0.05f, "%.2f px")) push();
                field_row("Style");
                if (linestyle_combo("##astyle", o.linestyle)) push();
                if (!sloped) frame_fractions(o.from, o.to, push);
                end_field_table();
            }
            if (!sloped) ImGui::TextDisabled("From and to are fractions of the frame (0 = left/bottom).");
        }

        // A filled shape's look: colour and alpha (and a polygon's space), then the
        // outline as a fill's.
        template<class Opts, class Push>
        void patch_style(DataPanelState& st, Opts& o, const char* id, Push&& push) {
            name_and_key(st, o, push);
            if (begin_field_table(id)) {
                if constexpr (requires { o.space; }) {
                    static const char* kSpaces[] = {"data", "fraction", "pixels"};
                    field_row("Vertices in");
                    int cur = static_cast<int>(o.space);
                    if (ImGui::Combo("##pspace", &cur, kSpaces, 3)) {
                        o.space = static_cast<Coords>(cur);
                        push();
                    }
                }
                field_row("Color");
                if (color_swatch("##pcol", *o.color)) push();
                field_row("Alpha");
                if (drag_float("##palpha", &o.alpha, 0.0f, 1.0f, 0.005f, "%.2f")) push();
                end_field_table();
            }
            ImGui::SeparatorText("Outline");
            if (begin_field_table("patchedge")) {
                field_row("Width");
                if (drag_float("##pew", &o.linewidth, 0.0f, 10.0f, 0.05f, "%.2f px")) push();
                end_field_table();
            }
            if (o.linewidth <= 0.0f) return;
            bool own = o.edgecolor.has_value();
            if (ImGui::Checkbox("Own colour##peown", &own)) {
                o.edgecolor = own ? std::optional<Color>(*o.color) : std::nullopt;
                push();
            }
            if (begin_field_table("patchedge2")) {
                if (o.edgecolor) {
                    field_row("Color");
                    if (color_swatch("##pecol", *o.edgecolor)) push();
                }
                field_row("Style");
                if (linestyle_combo("##pestyle", o.linestyle)) push();
                end_field_table();
            }
        }

        template<class Push>
        void axspan_style(DataPanelState& st, AxSpanOptions& o, Push&& push) {
            name_and_key(st, o, push);
            if (begin_field_table("axspan")) {
                field_row("Orientation");
                if (orientation_combo("##sorient", o.orientation)) push();
                field_row("Color");
                if (color_swatch("##spcol", *o.color)) push();
                field_row("Alpha");
                if (drag_float("##spalpha", &o.alpha, 0.0f, 1.0f, 0.005f, "%.2f")) push();
                frame_fractions(o.from, o.to, push);
                end_field_table();
            }
            ImGui::TextDisabled("From and to are fractions of the frame (0 = left/bottom).");
            ImGui::SeparatorText("Outline");
            if (begin_field_table("spanedge")) {
                field_row("Width");
                if (drag_float("##spew", &o.linewidth, 0.0f, 10.0f, 0.05f, "%.2f px")) push();
                end_field_table();
            }
            if (o.linewidth <= 0.0f) return;
            bool own = o.edgecolor.has_value();
            if (ImGui::Checkbox("Own colour##spown", &own)) {
                o.edgecolor = own ? std::optional<Color>(*o.color) : std::nullopt;
                push();
            }
            if (o.edgecolor && begin_field_table("spanedge2")) {
                field_row("Color");
                if (color_swatch("##specol", *o.edgecolor)) push();
                end_field_table();
            }
        }

        // A stack's style: its layers' colors (named as their columns), then
        // the opacity and outline they share.
        template<class Push>
        void stack_style(DataPanelState& st, StackOptions& o, Push&& push) {
            name_and_key(st, o, push);
            if (begin_field_table("stack")) {
                field_row("Orientation");
                if (orientation_combo("##sorient", o.orientation)) push();
                for (std::size_t k = 0; k < o.colors.size(); ++k) {
                    const std::string label = k < o.names.size() && !o.names[k].empty()
                                                  ? o.names[k] : "y" + std::to_string(k);
                    field_row(label.c_str());
                    ImGui::PushID(static_cast<int>(k));
                    if (color_swatch("##scol", o.colors[k])) push();
                    ImGui::PopID();
                }
                field_row("Alpha");
                if (drag_float("##salpha", &o.alpha, 0.0f, 1.0f, 0.005f, "%.2f")) push();
                field_row("Draw style");
                if (drawstyle_combo("##sdraw", o.drawstyle)) push();
                end_field_table();
            }
            ImGui::SeparatorText("Outline");
            if (begin_field_table("stackedge")) {
                field_row("Width");
                if (drag_float("##sew", &o.linewidth, 0.0f, 10.0f, 0.05f, "%.2f px")) push();
                end_field_table();
            }
            if (o.linewidth <= 0.0f) return;
            bool own = o.edgecolor.has_value();
            if (ImGui::Checkbox("Own colour##seown", &own)) {
                o.edgecolor = own ? std::optional<Color>(o.colors.empty() ? Color::Black : o.colors[0]) : std::nullopt;
                push();
            }
            if (begin_field_table("stackedge2")) {
                if (o.edgecolor) {
                    field_row("Color");
                    if (color_swatch("##secol", *o.edgecolor)) push();
                }
                field_row("Style");
                if (linestyle_combo("##sestyle", o.linestyle)) push();
                end_field_table();
            }
        }

        // A bar stack's width stays a fraction of the spacing (a style edit,
        // re-resolved at every restack), unlike a bar's resolved width.
        template<class Push>
        void bar_stack_style(DataPanelState& st, BarStackOptions& o, Push&& push) {
            name_and_key(st, o, push);
            if (begin_field_table("barstack")) {
                field_row("Orientation");
                if (orientation_combo("##bsorient", o.orientation)) push();
                for (std::size_t k = 0; k < o.colors.size(); ++k) {
                    const std::string label = k < o.names.size() && !o.names[k].empty()
                                                  ? o.names[k] : "y" + std::to_string(k);
                    field_row(label.c_str());
                    ImGui::PushID(static_cast<int>(k));
                    if (color_swatch("##bscol", o.colors[k])) push();
                    ImGui::PopID();
                }
                field_row("Alpha");
                if (drag_float("##bsalpha", &o.alpha, 0.0f, 1.0f, 0.005f, "%.2f")) push();
                field_row("Bar width");
                if (drag_float("##bswidth", &o.width, 0.0f, 1.0f, 0.005f, "%.2f")) push();
                field_row("Edge");
                if (color_swatch("##bsecol", o.edgecolor)) push();
                field_row("Edge width");
                if (drag_float("##bsew", &o.linewidth, 0.0f, 10.0f, 0.05f, "%.2f px")) push();
                end_field_table();
            }
        }

        template<class Push>
        void fill_style(DataPanelState& st, FillOptions& o, Push&& push) {
            name_and_key(st, o, push);
            if (ImGui::Checkbox("Run on to crossings##fillinterp", &o.interpolate)) push();
            if (begin_field_table("fill")) {
                field_row("Orientation");
                if (orientation_combo("##forient", o.orientation)) push();
                field_row("Color");
                if (color_swatch("##fcol", *o.color)) push();
                field_row("Alpha");
                if (drag_float("##falpha", &o.alpha, 0.0f, 1.0f, 0.005f, "%.2f")) push();
                field_row("Draw style");
                if (drawstyle_combo("##fdraw", o.drawstyle)) push();
                end_field_table();
            }
            ImGui::TextDisabled("Crossings: a region ending at an excluded point runs on to where the curves cross.");
            ImGui::SeparatorText("Outline");
            if (begin_field_table("filledge")) {
                field_row("Width");
                if (drag_float("##few", &o.linewidth, 0.0f, 10.0f, 0.05f, "%.2f px")) push();
                end_field_table();
            }
            if (o.linewidth <= 0.0f) return;
            bool own = o.edgecolor.has_value();
            if (ImGui::Checkbox("Own colour##feown", &own)) {
                o.edgecolor = own ? std::optional<Color>(*o.color) : std::nullopt;
                push();
            }
            if (begin_field_table("filledge2")) {
                if (o.edgecolor) {
                    field_row("Color");
                    if (color_swatch("##fecol", *o.edgecolor)) push();
                }
                field_row("Style");
                if (linestyle_combo("##festyle", o.linestyle)) push();
                end_field_table();
            }
        }

        // A quiver's amp is always set (resolved at the call); kept > 0. A
        // colormapped one (`p` has c) shows its map instead of the color. 2D
        // (QuiverOptions) and 3D (Quiver3DOptions) alike.
        template<class O, class P, class Push>
        void quiver_style(DataPanelState& st, O& o, const P& p, Push&& push) {
            name_and_key(st, o, push);
            if (p.colormapped() && ImGui::Checkbox("Colorbar##qcb", &o.colorbar)) push();
            if (begin_field_table("quiver")) {
                if (p.colormapped()) {
                    field_row("Colormap");
                    if (colormap_combo("##qcmap", o.cmap)) push();
                    field_row("vmin");
                    if (drag_float("##qvmin", &o.vmin, -FLT_MAX, FLT_MAX, 0.01f, "%.4g")) push();
                    field_row("vmax");
                    if (drag_float("##qvmax", &o.vmax, -FLT_MAX, FLT_MAX, 0.01f, "%.4g")) push();
                    if constexpr (std::is_same_v<P, Quiver3DPlot>) {
                        double lo = 0.0, hi = 1.0;
                        quiver3d_value_range(p, o, lo, hi);
                        norm_rows("qn", o, push, lo, hi);
                    } else {
                        norm_rows("qn", o, push);
                    }
                } else {
                    field_row("Color");
                    if (color_swatch("##qcol", *o.color)) push();
                }
                field_row("Alpha");
                if (drag_float("##qalpha", &o.alpha, 0.0f, 1.0f, 0.005f, "%.2f")) push();
                field_row("Amp");
                double s = o.amp.value_or(1.0);
                if (drag_double("##qamp", &s, static_cast<float>(s * 0.005), "%.4g") && s > 0.0
                    && std::isfinite(s)) {
                    o.amp = s;
                    push();
                }
                field_row("Pivot");
                static const char* kPivots[] = {"Tail", "Middle", "Tip"};
                int pivot = static_cast<int>(o.pivot);
                if (ImGui::Combo("##qpivot", &pivot, kPivots, IM_ARRAYSIZE(kPivots))) {
                    o.pivot = static_cast<QuiverPivot>(pivot);
                    push();
                }
                end_field_table();
            }
            ImGui::TextDisabled("Amp: data units of arrow per unit of vector.");
            ImGui::SeparatorText("Shape");
            if (begin_field_table("quivershape")) {
                field_row("Width");
                if (drag_float("##qw", &o.width, 0.0f, 20.0f, 0.05f, "%.2f px")) push();
                field_row("Head width");
                if (drag_float("##qhw", &o.head_width, 0.0f, 50.0f, 0.1f, "%.1f px")) push();
                field_row("Head length");
                if (drag_float("##qhl", &o.head_length, 0.0f, 50.0f, 0.1f, "%.1f px")) push();
                end_field_table();
            }
        }

        // Contour levels, kept sorted and unique as the heatmap's ingest leaves
        // them. Each commits on Enter or focus loss (edit_cell()).
        template<class Push>
        void contour_levels(std::vector<double>& lv, float vmin, float vmax, Push&& push) {
            bool changed = false;
            int remove_k = -1;
            if (!lv.empty() && ImGui::BeginTable("##levels", 2, ImGuiTableFlags_SizingFixedFit)) {
                ImGui::TableSetupColumn("##lv", ImGuiTableColumnFlags_WidthStretch, 1.0f);
                ImGui::TableSetupColumn("##x", ImGuiTableColumnFlags_WidthFixed);
                for (int k = 0; k < static_cast<int>(lv.size()); ++k) {
                    ImGui::PushID(k);
                    ImGui::TableNextColumn();
                    double v = 0.0;
                    if (edit_cell(lv[static_cast<std::size_t>(k)], "%.4g", "%.17g", &v, -1.0f)
                        && std::isfinite(v)) {
                        lv[static_cast<std::size_t>(k)] = v;
                        changed = true;
                    }
                    ImGui::TableNextColumn();
                    if (ImGui::SmallButton("x")) remove_k = k;
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
            if (remove_k >= 0) {
                lv.erase(lv.begin() + remove_k);
                changed = true;
            }
            // A new level continues the last step, or starts mid-range.
            if (ImGui::SmallButton("+ level")) {
                const std::size_t n = lv.size();
                lv.push_back(n == 0 ? 0.5 * (static_cast<double>(vmin) + vmax)
                                    : lv[n - 1] + (n > 1 ? lv[n - 1] - lv[n - 2] : 1.0));
                changed = true;
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Clear##levels") && !lv.empty()) {
                lv.clear();
                changed = true;
            }
            if (!changed) return;
            std::sort(lv.begin(), lv.end());
            lv.erase(std::unique(lv.begin(), lv.end()), lv.end());
            push();
        }

        template<class Push>
        void heatmap_origin_row(HeatmapOptions& o, Push& push) {
            field_row("Origin");
            static const char* kOrigins[] = {"lower", "upper"};
            int oc = o.origin == "lower" ? 0 : 1;
            if (ImGui::Combo("##horigin", &oc, kOrigins, IM_ARRAYSIZE(kOrigins))) {
                o.origin = kOrigins[oc];
                push();
            }
        }

        // A pie: its name, slice colors, geometry, label and percent text, and outline.
        template<class Push>
        void pie_style(DataPanelState& st, PieOptions& o, Push&& push) {
            name_and_key(st, o, push);
            if (!o.colors.empty()) {
                ImGui::SeparatorText("Slice colors");
                ImGui::TextDisabled("Slice k takes color k, wrapping round.");
                for (std::size_t k = 0; k < o.colors.size(); ++k) {
                    ImGui::PushID(static_cast<int>(k));
                    if (k % 8 != 0) ImGui::SameLine();
                    if (color_swatch("##piecol", o.colors[k])) push();
                    ImGui::PopID();
                }
            }
            if (begin_field_table("piegeom")) {
                field_row("Alpha");
                if (drag_float("##piealpha", &o.alpha, 0.0f, 1.0f, 0.005f, "%.2f")) push();
                field_row("Start");
                if (drag_double("##piestart", &o.startangle, 0.5f, "%.1f deg")) push();
                field_row("Radius");
                if (drag_double("##pierad", &o.radius, 0.005f, "%.4g")) {
                    o.radius = std::max(o.radius, 1e-6);
                    o.inner = std::min(o.inner, o.radius * 0.999);
                    push();
                }
                field_row("Hole");
                if (drag_double("##pieinner", &o.inner, 0.005f, "%.4g")) {
                    o.inner = std::clamp(o.inner, 0.0, o.radius * 0.999);
                    push();
                }
                field_row("Center X");
                if (drag_double("##piecx", &o.cx, 0.01f, "%.4g")) push();
                field_row("Center Y");
                if (drag_double("##piecy", &o.cy, 0.01f, "%.4g")) push();
                end_field_table();
            }
            if (ImGui::Checkbox("Counter-clockwise##pieccw", &o.counterclock)) push();
            ImGui::SeparatorText("Labels");
            bool labels = o.labeldistance.has_value();
            if (ImGui::Checkbox("Beside the slices##pielab", &labels)) {
                o.labeldistance = labels ? std::optional<double>(1.1) : std::nullopt;
                push();
            }
            if (begin_field_table("pietext")) {
                if (o.labeldistance) {
                    field_row("Distance");
                    if (drag_double("##pield", &*o.labeldistance, 0.005f, "%.3g")) push();
                }
                field_row("Percent");
                char buf[64];
                std::snprintf(buf, sizeof buf, "%s", o.autopct.c_str());
                if (ImGui::InputText("##pieapct", buf, sizeof buf)) {
                    // Taken only when pie() would take it.
                    if (parse_autopct(buf)) {
                        o.autopct = buf;
                        push();
                    }
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("matplotlib's autopct, e.g. %%1.1f%%%%; empty = none");
                field_row("Pct dist.");
                if (drag_double("##piepd", &o.pctdistance, 0.005f, "%.3g")) push();
                field_row("Text");
                if (color_swatch("##pietc", o.textcolor)) push();
                end_field_table();
            }
            ImGui::SeparatorText("Outline");
            if (begin_field_table("pieedge")) {
                field_row("Width");
                if (drag_float("##pieew", &o.linewidth, 0.0f, 10.0f, 0.05f, "%.2f px")) push();
                end_field_table();
            }
            if (o.linewidth <= 0.0f) return;
            bool own = o.edgecolor.has_value();
            if (ImGui::Checkbox("Own colour##pieeown", &own)) {
                o.edgecolor = own ? std::optional<Color>(Color::White) : std::nullopt;
                push();
            }
            if (o.edgecolor && begin_field_table("pieedge2")) {
                field_row("Color");
                if (color_swatch("##pieecol", *o.edgecolor)) push();
                end_field_table();
            }
        }

        // A contour or contourf (`p` the snapshot's, for its resolved limits):
        // filled, levels (given, or a count of nice ones), colours through a
        // norm over vmin/vmax (auto: the first and last level), and the lines'
        // colour, width and labels.
        template<class Push>
        void contour_style(DataPanelState& st, ContourOptions& o, const ContourPlot& p, Push&& push) {
            name_and_key(st, o, push);
            if (ImGui::Checkbox("Filled##ctfill", &o.filled)) push();
            if (ImGui::Checkbox("Colorbar##plotcb", &o.colorbar)) push();
            const float gmin = p.geom ? p.geom->vmin : 0.0f, gmax = p.geom ? p.geom->vmax : 1.0f;

            ImGui::SeparatorText("Levels");
            ImGui::TextDisabled(o.levels.empty() ? "Nice values over z (count below); add one to give them."
                                                 : "Given, in z's units.");
            contour_levels(o.levels, gmin, gmax, push);
            if (o.levels.empty() && begin_field_table("ctcount")) {
                field_row("Count");
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (ImGui::DragInt("##ctn", &o.nlevels, 0.1f, 1, 100, "%d")) {
                    o.nlevels = std::clamp(o.nlevels, 1, 100);
                    push();
                }
                end_field_table();
            }

            if (begin_field_table("contour_colors")) {
                field_row("Colormap");
                if (colormap_combo("##ctcmap", o.cmap)) push();
                bool autol = !o.vmin && !o.vmax;
                field_row("Limits");
                if (ImGui::Checkbox("auto##ctauto", &autol)) {
                    if (autol) {
                        o.vmin.reset();
                        o.vmax.reset();
                    } else {
                        o.vmin = gmin;
                        o.vmax = gmax;
                    }
                    push();
                }
                if (!autol) {
                    float lo = o.vmin.value_or(gmin), hi = o.vmax.value_or(gmax);
                    field_row("vmin");
                    if (drag_float("##ctvmin", &lo, -FLT_MAX, FLT_MAX, 0.01f, "%.4g")) {
                        o.vmin = lo;
                        push();
                    }
                    field_row("vmax");
                    if (drag_float("##ctvmax", &hi, -FLT_MAX, FLT_MAX, 0.01f, "%.4g")) {
                        o.vmax = hi;
                        push();
                    }
                }
                // norm_rows() works on float limits: the resolved ones here.
                struct { float vmin, vmax; ColorNorm norm; } n{ o.vmin.value_or(gmin), o.vmax.value_or(gmax), o.norm };
                auto push_norm = [&] {
                    o.norm = n.norm;
                    push();
                };
                norm_rows("ctn", n, push_norm);
                end_field_table();
            }

            if (o.filled) return;
            ImGui::SeparatorText("Lines");
            bool single = o.line_color.has_value();
            if (ImGui::Checkbox("One colour##ctone", &single)) {
                if (single) o.line_color = Color::Black;
                else o.line_color.reset();
                push();
            }
            if (begin_field_table("contour_lines")) {
                if (o.line_color) {
                    field_row("Color");
                    if (color_swatch("##ctcol", *o.line_color)) push();
                }
                field_row("Width");
                if (drag_float("##ctw", &o.linewidth, 0.1f, 10.0f, 0.05f, "%.2f px")) push();
                end_field_table();
            }
            if (ImGui::Checkbox("Labels##ctlab", &o.labels)) push();
            ImGui::BeginDisabled(!o.labels);
            if (begin_field_table("contour_lab")) {
                field_row("Label size");
                if (drag_float("##ctfs", &o.fontsize, 1.0f, 96.0f, 0.2f, "%.1f px")) push();
                end_field_table();
            }
            ImGui::EndDisabled();
        }

        // A heatmap_tri: the colour side of a heatmap, nothing else.
        template<class Push>
        void heatmap_tri_style(DataPanelState& st, HeatmapTriOptions& o, Push&& push) {
            name_and_key(st, o, push);
            if (ImGui::Checkbox("Colorbar##plotcb", &o.colorbar)) push();
            if (begin_field_table("heatmap_tri")) {
                field_row("Colormap");
                if (colormap_combo("##tcmap", o.cmap)) push();
                field_row("vmin");
                if (drag_float("##tvmin", &o.vmin, -FLT_MAX, FLT_MAX, 0.01f, "%.4g")) push();
                field_row("vmax");
                if (drag_float("##tvmax", &o.vmax, -FLT_MAX, FLT_MAX, 0.01f, "%.4g")) push();
                norm_rows("tn", o, push);
                end_field_table();
            }
        }

        // An image (`colormapped` false) has its own colours: only its origin edits.
        // A heatmap_rec() (`mesh`) has no origin.
        template<class Push>
        void heatmap_style(DataPanelState& st, HeatmapOptions& o, bool colormapped, bool mesh, Push&& push) {
            if (!colormapped) {
                if (begin_field_table("image")) {
                    heatmap_origin_row(o, push);
                    end_field_table();
                }
                return;
            }
            name_and_key(st, o, push);
            if (ImGui::Checkbox("Colorbar##plotcb", &o.colorbar)) push();
            if (begin_field_table("heatmap")) {
                field_row("Colormap");
                if (colormap_combo("##hcmap", o.cmap)) push();
                field_row("vmin");
                if (drag_float("##hvmin", &o.vmin, -FLT_MAX, FLT_MAX, 0.01f, "%.4g")) push();
                field_row("vmax");
                if (drag_float("##hvmax", &o.vmax, -FLT_MAX, FLT_MAX, 0.01f, "%.4g")) push();
                norm_rows("hn", o, push);
                if (!mesh) heatmap_origin_row(o, push);
                end_field_table();
            }
            ImGui::SeparatorText("Contours");
            ImGui::TextDisabled("Levels are in data units, not the vmin/vmax scale.");
            contour_levels(o.contours, o.vmin, o.vmax, push);
            ImGui::BeginDisabled(o.contours.empty());
            if (begin_field_table("contour")) {
                field_row("Color");
                if (color_swatch("##ccol", o.contour_color)) push();
                field_row("Width");
                if (drag_float("##cw", &o.contour_linewidth, 0.1f, 10.0f, 0.05f, "%.2f px")) push();
                end_field_table();
            }
            if (ImGui::Checkbox("Labels##contourlab", &o.contour_labels)) push();
            ImGui::BeginDisabled(!o.contour_labels);
            if (begin_field_table("contourlab")) {
                field_row("Label size");
                if (drag_float("##cfs", &o.contour_fontsize, 1.0f, 96.0f, 0.2f, "%.1f px")) push();
                end_field_table();
            }
            ImGui::EndDisabled();
            ImGui::EndDisabled();
        }

        // A 2D plot object's appearance, above its table, from the sheet's scratch
        // copy (DataPanelState::SheetStyles); the snapshot supplies the error-bar data.
        void draw_plot_appearance(DataPanelState& st, const RenderSnapshot& sheet, const PlotDataTable& t,
                                  FigureEditBox& edit_box, int idx, bool is3d, const OpSink& sink) {
            const int pi = t.plot_index;
            if (pi < 0) return;
            const std::size_t i = static_cast<std::size_t>(pi);
            const bool on_plane = t.plane_index >= 0;
            DataPanelState::SheetStyles* ss = nullptr;
            if (!on_plane) ss = &st.sheet_local;
            else if (static_cast<std::size_t>(t.plane_index) < st.plane_sheets_local.size())
                ss = &st.plane_sheets_local[static_cast<std::size_t>(t.plane_index)];
            if (!ss) return;

            // Scratch and snapshot both hold object i, else nothing is drawn (a
            // count change re-seeds the scratch next frame).
            auto both = [i](const auto& local, const auto& plots) {
                return i < local.size() && i < plots.size();
            };
            switch (t.kind) {
                case PlotKind::Line:     if (!both(ss->lines, sheet.lines)) return; break;
                case PlotKind::Scatter:  if (!both(ss->scatters, sheet.scatters)) return; break;
                case PlotKind::Bar:      if (!both(ss->bars, sheet.bars)) return; break;
                case PlotKind::Heatmap:  if (!both(ss->heatmaps, sheet.heatmaps)) return; break;
                case PlotKind::ScatterZ: if (!both(ss->scatter_z, sheet.scatter_z)) return; break;
                case PlotKind::AxLine:   if (!both(ss->axlines, sheet.axlines)) return; break;
                case PlotKind::AxSpan:   if (!both(ss->axspans, sheet.axspans)) return; break;
                case PlotKind::Fill:     if (!both(ss->fills, sheet.fills)) return; break;
                case PlotKind::Quiver:   if (!both(ss->quivers, sheet.quivers)) return; break;
                case PlotKind::Poly:     if (!both(ss->polys, sheet.polys)) return; break;
                case PlotKind::Circle:   if (!both(ss->circles, sheet.circles)) return; break;
                case PlotKind::Wedge:    if (!both(ss->wedges, sheet.wedges)) return; break;
                case PlotKind::HeatmapTri: if (!both(ss->heatmap_tris, sheet.heatmap_tris)) return; break;
                case PlotKind::Contour:  if (!both(ss->contours, sheet.contours)) return; break;
                case PlotKind::Pie:      if (!both(ss->pies, sheet.pies)) return; break;
                case PlotKind::Stack:    if (!both(ss->stacks, sheet.stacks)) return; break;
                case PlotKind::BarStack: if (!both(ss->bar_stacks, sheet.bar_stacks)) return; break;
                default: return; // the 3D kinds have blocks of their own
            }
            if (!section("Appearance", true)) return;

            auto push_of = [&](const auto& o) {
                return [&, p = &o] { push_plot_style(edit_box, idx, is3d, t.plane_index, pi, *p); };
            };
            with_kind(*ss, t.kind, [&](auto& v) {
                visible_toggle(visible_flag(v[i]), push_of(v[i]));
                zorder_row(v[i], push_of(v[i]));
                return true;
            }, false);
            switch (t.kind) {
                case PlotKind::Line:
                    line_style(st, ss->lines[i], sheet.lines[i], on_plane, push_of(ss->lines[i]));
                    break;
                case PlotKind::Scatter:
                    scatter_style(st, ss->scatters[i], sheet.scatters[i], push_of(ss->scatters[i]));
                    break;
                case PlotKind::Bar:
                    bar_style(st, ss->bars[i], sheet.bars[i], pi, sink, push_of(ss->bars[i]));
                    break;
                case PlotKind::Heatmap:
                    heatmap_style(st, ss->heatmaps[i], sheet.heatmaps[i].colormapped(), sheet.heatmaps[i].mesh(), push_of(ss->heatmaps[i]));
                    break;
                case PlotKind::ScatterZ:
                    scatter_z_style(st, ss->scatter_z[i], sheet.scatter_z[i], push_of(ss->scatter_z[i]));
                    break;
                case PlotKind::AxLine:
                    axline_style(st, ss->axlines[i], sheet.axlines[i].sloped(), push_of(ss->axlines[i]));
                    break;
                case PlotKind::AxSpan:
                    axspan_style(st, ss->axspans[i], push_of(ss->axspans[i]));
                    break;
                case PlotKind::Fill:
                    fill_style(st, ss->fills[i], push_of(ss->fills[i]));
                    break;
                case PlotKind::Quiver:
                    quiver_style(st, ss->quivers[i], sheet.quivers[i], push_of(ss->quivers[i]));
                    break;
                case PlotKind::Poly:
                    patch_style(st, ss->polys[i], "poly", push_of(ss->polys[i]));
                    break;
                case PlotKind::Circle:
                    patch_style(st, ss->circles[i], "circle", push_of(ss->circles[i]));
                    break;
                case PlotKind::Wedge:
                    patch_style(st, ss->wedges[i], "wedge", push_of(ss->wedges[i]));
                    break;
                case PlotKind::HeatmapTri:
                    heatmap_tri_style(st, ss->heatmap_tris[i], push_of(ss->heatmap_tris[i]));
                    break;
                case PlotKind::Contour:
                    contour_style(st, ss->contours[i], sheet.contours[i], push_of(ss->contours[i]));
                    break;
                case PlotKind::Pie:
                    pie_style(st, ss->pies[i], push_of(ss->pies[i]));
                    break;
                case PlotKind::Stack:
                    stack_style(st, ss->stacks[i], push_of(ss->stacks[i]));
                    break;
                case PlotKind::BarStack:
                    bar_stack_style(st, ss->bar_stacks[i], push_of(ss->bar_stacks[i]));
                    break;
                default: break;
            }
            ImGui::Separator();
        }

        // A bar3d grid's appearance, above its table.
        // `b` is the snapshot's grid (its resolved widths and bases).
        void draw_bar3d_appearance(DataPanelState& st, FigureEditBox& edit_box, int idx, int bi,
                                   const Bar3DPlot* b, const OpSink& sink) {
            const bool per_bar_bases = b && !b->bottoms.empty();
            if (bi < 0 || bi >= static_cast<int>(st.bars3d_local.size())) return;
            if (!section("Appearance", true)) return;
            Bar3DOptions& o = st.bars3d_local[static_cast<std::size_t>(bi)];
            auto push_bar = [&] {
                edit_box.update3d(idx, [&](AxesEdit3D& e) {
                    for (auto& be: e.bars3d)
                        if (be.plot_index == bi) {
                            be.opts = o;
                            return;
                        }
                    e.bars3d.push_back({bi, o});
                });
            };
            visible_toggle(o.visible, push_bar);
            zorder_row(o, push_bar);
            if (begin_field_table("bar3dname")) {
                field_row("Name");
                if (text_field("##b3dname", o.name, st.name_buf, sizeof st.name_buf)) push_bar();
                end_field_table();
            }
            if (ImGui::Checkbox("Legend key##b3dlg", &o.show_legend)) push_bar();
            if (begin_field_table("bar3d")) {
                field_row("Color");
                if (color_swatch("##bcol", *o.color)) push_bar();
                field_row("Alpha");
                if (drag_float("##balpha", &o.alpha, 0.0f, 1.0f, 0.005f, "%.2f")) push_bar();
                field_row("Shading");
                if (drag_float("##bshade", &o.shading, 0.0f, 1.0f, 0.005f, "%.2f")) push_bar();
                ImGui::BeginDisabled(per_bar_bases);
                field_row("Base");
                if (drag_double("##bbase", &o.bottom, 0.01f, "%.4g")) push_bar();
                ImGui::EndDisabled();
                // Width/depth fractions are resolved to data units at plotting;
                // the resolved footprint is what is edited (a data op).
                if (b) {
                    double w = 0.0;
                    field_row("Width u");
                    if (width_drag(st, "##bwu", b->u_width, &w))
                        sink(BarWidthEdit{bi, w, -1, PlotKind::Bar3D, 0});
                    field_row("Width v");
                    if (width_drag(st, "##bwv", b->v_width, &w))
                        sink(BarWidthEdit{bi, w, -1, PlotKind::Bar3D, 1});
                }
                end_field_table();
            }
            if (per_bar_bases) ImGui::TextDisabled("Each bar has its own base (the table's bases).");
            if (ImGui::Checkbox("Edges", &o.edges)) push_bar();
            ImGui::BeginDisabled(!o.edges);
            if (begin_field_table("bar3de")) {
                field_row("Color");
                if (color_swatch("##becol", o.edgecolor)) push_bar();
                field_row("Width");
                if (drag_float("##bew", &o.edge_linewidth, 0.1f, 10.0f, 0.05f, "%.2f px")) push_bar();
                end_field_table();
            }
            ImGui::EndDisabled();
            ImGui::TextDisabled("Edge width is pixels at the box centre; it thins with distance.");
            ImGui::Separator();
        }

        // A surface's appearance, above its table.
        void draw_surface_appearance(DataPanelState& st, FigureEditBox& edit_box, int idx, int si,
                                     const SurfacePlot* p) {
            if (si < 0 || si >= static_cast<int>(st.surfaces_local.size())) return;
            if (!section("Appearance", true)) return;
            SurfaceOptions& o = st.surfaces_local[static_cast<std::size_t>(si)];
            auto push_surf = [&] {
                edit_box.update3d(idx, [&](AxesEdit3D& e) {
                    for (auto& se: e.surfaces)
                        if (se.plot_index == si) {
                            se.opts = o;
                            return;
                        }
                    e.surfaces.push_back({si, o});
                });
            };
            visible_toggle(o.visible, push_surf);
            zorder_row(o, push_surf);
            // One name: the colorbar title with `colormap`, else the legend key.
            if (begin_field_table("surfname")) {
                field_row("Name");
                if (text_field("##surfname", o.name, st.name_buf, sizeof st.name_buf)) push_surf();
                end_field_table();
            }
            if (ImGui::Checkbox("Legend key##surflg", &o.show_legend)) push_surf();
            if (o.colormap && o.show_legend)
                ImGui::TextDisabled("Coloured by height, so no key is drawn.");
            if (ImGui::Checkbox("Colour by height", &o.colormap)) push_surf();
            if (ImGui::Checkbox("Colorbar##surfcb", &o.colorbar)) push_surf();
            if (!o.colormap && o.colorbar)
                ImGui::TextDisabled("Flat colour, so no bar is drawn.");
            if (begin_field_table("surf")) {
                if (!o.colormap) {
                    field_row("Color");
                    if (color_swatch("##scol", *o.color)) push_surf();
                } else {
                    field_row("Colormap");
                    if (colormap_combo("##scmap", o.cmap)) push_surf();
                    // Both or neither: an empty interval means "the data's range".
                    field_row("vmin");
                    if (drag_float("##svmin", &o.vmin, -FLT_MAX, FLT_MAX, 0.01f, "%.4g")) push_surf();
                    field_row("vmax");
                    if (drag_float("##svmax", &o.vmax, -FLT_MAX, FLT_MAX, 0.01f, "%.4g")) push_surf();
                    norm_rows_3d("sn", o, push_surf, p, [](const SurfacePlot& q, const SurfaceOptions& oo, double& lo, double& hi) {
                        surface_value_range(q, oo, lo, hi);
                    });
                }
                field_row("Alpha");
                if (drag_float("##salpha", &o.alpha, 0.0f, 1.0f, 0.005f, "%.2f")) push_surf();
                field_row("Shading");
                if (drag_float("##sshade", &o.shading, 0.0f, 1.0f, 0.005f, "%.2f")) push_surf();
                end_field_table();
            }
            if (o.colormap && o.vmin == o.vmax)
                ImGui::TextDisabled("vmin == vmax: coloured over the surface's own range.");
            if (ImGui::Checkbox("Wireframe", &o.edges)) push_surf();
            ImGui::BeginDisabled(!o.edges);
            if (begin_field_table("surfe")) {
                field_row("Color");
                if (color_swatch("##secol", o.edgecolor)) push_surf();
                field_row("Width");
                if (drag_float("##sew", &o.edge_linewidth, 0.1f, 10.0f, 0.05f, "%.2f px")) push_surf();
                end_field_table();
            }
            ImGui::EndDisabled();
            ImGui::TextDisabled("The wireframe is the sample grid, not a spacing of its own.");
            ImGui::Separator();
        }

        // A cloud's appearance, above its table (including the marker shape).
        // `p` is the snapshot's cloud (its error-bar data); null draws no error-bar block.
        void draw_scatter3d_appearance(DataPanelState& st, FigureEditBox& edit_box, int idx, int ci,
                                       const Scatter3DPlot* p) {
            if (ci < 0 || ci >= static_cast<int>(st.scatter3d_local.size())) return;
            if (!section("Appearance", true)) return;
            Scatter3DOptions& o = st.scatter3d_local[static_cast<std::size_t>(ci)];
            auto push_cloud = [&] {
                edit_box.update3d(idx, [&](AxesEdit3D& e) {
                    for (auto& ce: e.scatter3d)
                        if (ce.plot_index == ci) {
                            ce.opts = o;
                            return;
                        }
                    e.scatter3d.push_back({ci, o});
                });
            };
            visible_toggle(o.visible, push_cloud);
            zorder_row(o, push_cloud);
            // One name for the colorbar and the legend key.
            if (begin_field_table("cloudname")) {
                field_row("Name");
                if (text_field("##cloudname", o.name, st.name_buf, sizeof st.name_buf))
                    push_cloud();
                end_field_table();
            }
            if (ImGui::Checkbox("Legend key##cloudlg", &o.show_legend)) push_cloud();
            if (ImGui::Checkbox("Colorbar##cloudcb", &o.colorbar)) push_cloud();
            if (begin_field_table("cloud")) {
                field_row("Marker");
                if (marker_combo("##cmark", o.marker)) push_cloud();
                field_row("Size");
                if (p && !p->sizes.empty()) ImGui::TextDisabled("per point (the size column)");
                else if (drag_float("##csize", &o.size, 1.0f, 100.0f, 0.2f, "%.1f px")) push_cloud();
                field_row("Color");
                if (color_swatch("##ccol", *o.color)) push_cloud();
                field_row("Alpha");
                if (drag_float("##calpha", &o.alpha, 0.0f, 1.0f, 0.005f, "%.2f")) push_cloud();
                field_row("Depth shade");
                if (drag_float("##cshade", &o.depthshade, 0.0f, 1.0f, 0.005f, "%.2f")) push_cloud();
                end_field_table();
            }
            marker_outline(o.marker, o.filled, o.edgecolor, o.edge_linewidth, *o.color, push_cloud);
            // vmin/vmax only with `colors`, both or neither (empty = data range).
            if (begin_field_table("cloudv")) {
                field_row("Colormap");
                if (colormap_combo("##ccmap", o.cmap)) push_cloud();
                field_row("vmin");
                if (drag_float("##cvmin", &o.vmin, -FLT_MAX, FLT_MAX, 0.01f, "%.4g")) push_cloud();
                field_row("vmax");
                if (drag_float("##cvmax", &o.vmax, -FLT_MAX, FLT_MAX, 0.01f, "%.4g")) push_cloud();
                norm_rows_3d("cn", o, push_cloud, p, [](const Scatter3DPlot& q, const Scatter3DOptions& oo, double& lo, double& hi) {
                    scatter3d_value_range(q, oo, lo, hi);
                });
                end_field_table();
            }
            if (o.vmin == o.vmax)
                ImGui::TextDisabled("vmin == vmax: coloured over the series' own range.");
            ImGui::TextDisabled("Color applies when the series has no 'c' column; the colormap "
                "overrides it when it has.");
            if (p && !p->err.empty())
                errorbar_style(o.errorbar, p->colormapped() ? Color::Black : *o.color,
                               has_cap(p->err), has_box(p->err), push_cloud);
            ImGui::Separator();
        }

        // A path's appearance: stroke width and `loop` instead of marker fields. No
        // line style (Line3DOptions has none). `p` as for a cloud.
        void draw_line3d_appearance(DataPanelState& st, FigureEditBox& edit_box, int idx, int li,
                                    const Line3DPlot* p) {
            if (li < 0 || li >= static_cast<int>(st.line3d_local.size())) return;
            if (!section("Appearance", true)) return;
            Line3DOptions& o = st.line3d_local[static_cast<std::size_t>(li)];
            auto push_path = [&] {
                edit_box.update3d(idx, [&](AxesEdit3D& e) {
                    for (auto& le: e.lines3d)
                        if (le.plot_index == li) {
                            le.opts = o;
                            return;
                        }
                    e.lines3d.push_back({li, o});
                });
            };
            visible_toggle(o.visible, push_path);
            zorder_row(o, push_path);
            if (begin_field_table("pathname")) {
                field_row("Name");
                if (text_field("##pathname", o.name, st.name_buf, sizeof st.name_buf))
                    push_path();
                end_field_table();
            }
            if (ImGui::Checkbox("Legend key##pathlg", &o.show_legend)) push_path();
            if (ImGui::Checkbox("Colorbar##pathcb", &o.colorbar)) push_path();
            if (ImGui::Checkbox("Close the loop##pathloop", &o.loop)) push_path();
            if (begin_field_table("path")) {
                field_row("Color");
                if (color_swatch("##pcol", *o.color)) push_path();
                field_row("Width");
                // Pixels at the box centre; thinner with distance.
                if (drag_float("##pwidth", &o.linewidth, 0.1f, 20.0f, 0.05f, "%.2f px"))
                    push_path();
                field_row("Alpha");
                if (drag_float("##palpha", &o.alpha, 0.0f, 1.0f, 0.005f, "%.2f")) push_path();
                field_row("Depth shade");
                if (drag_float("##pshade", &o.depthshade, 0.0f, 1.0f, 0.005f, "%.2f")) push_path();
                end_field_table();
            }
            if (begin_field_table("pathv")) {
                field_row("Colormap");
                if (colormap_combo("##pcmap", o.cmap)) push_path();
                field_row("vmin");
                if (drag_float("##pvmin", &o.vmin, -FLT_MAX, FLT_MAX, 0.01f, "%.4g")) push_path();
                field_row("vmax");
                if (drag_float("##pvmax", &o.vmax, -FLT_MAX, FLT_MAX, 0.01f, "%.4g")) push_path();
                norm_rows_3d("pn", o, push_path, p, [](const Line3DPlot& q, const Line3DOptions& oo, double& lo, double& hi) {
                    line3d_value_range(q, oo, lo, hi);
                });
                end_field_table();
            }
            if (o.vmin == o.vmax)
                ImGui::TextDisabled("vmin == vmax: coloured over the series' own range.");
            ImGui::TextDisabled("Color applies when the series has no 'c' column; the colormap "
                "overrides it when it has.");
            if (p && !p->err.empty())
                errorbar_style(o.errorbar, p->colormapped() ? Color::Black : *o.color,
                               has_cap(p->err), has_box(p->err), push_path);
            ImGui::Separator();
        }

        // A 3D quiver's appearance: the 2D quiver's block, then the depth shade.
        // `p` is the snapshot's field (null: nothing to show).
        void draw_quiver3d_appearance(DataPanelState& st, FigureEditBox& edit_box, int idx, int qi,
                                      const Quiver3DPlot* p) {
            if (qi < 0 || qi >= static_cast<int>(st.quiver3d_local.size()) || !p) return;
            if (!section("Appearance", true)) return;
            Quiver3DOptions& o = st.quiver3d_local[static_cast<std::size_t>(qi)];
            auto push_field = [&] {
                edit_box.update3d(idx, [&](AxesEdit3D& e) {
                    for (auto& qe: e.quivers3d)
                        if (qe.plot_index == qi) {
                            qe.opts = o;
                            return;
                        }
                    e.quivers3d.push_back({qi, o});
                });
            };
            visible_toggle(o.visible, push_field);
            zorder_row(o, push_field);
            quiver_style(st, o, *p, push_field);
            if (begin_field_table("quiver3d")) {
                field_row("Depth shade");
                if (drag_float("##qshade", &o.depthshade, 0.0f, 1.0f, 0.005f, "%.2f")) push_field();
                end_field_table();
            }
            if (p->colormapped() && o.vmin == o.vmax)
                ImGui::TextDisabled("vmin == vmax: coloured over the arrows' own range.");
            ImGui::TextDisabled("Sizes are pixels at the box centre; thinner with distance.");
            ImGui::Separator();
        }

        // A mesh's appearance: as a surface without "Colour by height" (a mesh is
        // colormapped by having `colors`); vmin/vmax always shown.
        void draw_surface_tri_appearance(DataPanelState& st, FigureEditBox& edit_box,
                                         int idx, int mi,
                                         const SurfaceTriPlot* p) {
            if (mi < 0 || mi >= static_cast<int>(st.surface_tri_local.size())) return;
            if (!section("Appearance", true)) return;
            SurfaceTriOptions& o = st.surface_tri_local[static_cast<std::size_t>(mi)];
            auto push_mesh = [&] {
                edit_box.update3d(idx, [&](AxesEdit3D& e) {
                    for (auto& me: e.surface_tri)
                        if (me.plot_index == mi) {
                            me.opts = o;
                            return;
                        }
                    e.surface_tri.push_back({mi, o});
                });
            };
            visible_toggle(o.visible, push_mesh);
            zorder_row(o, push_mesh);
            // One name: the colorbar title when colormapped, else the legend key.
            if (begin_field_table("meshname")) {
                field_row("Name");
                if (text_field("##meshname", o.name, st.name_buf, sizeof st.name_buf))
                    push_mesh();
                end_field_table();
            }
            if (ImGui::Checkbox("Legend key##meshlg", &o.show_legend)) push_mesh();
            if (ImGui::Checkbox("Colorbar##meshcb", &o.colorbar)) push_mesh();
            if (begin_field_table("mesh")) {
                field_row("Color");
                if (color_swatch("##mcol", *o.color)) push_mesh();
                field_row("Alpha");
                if (drag_float("##malpha", &o.alpha, 0.0f, 1.0f, 0.005f, "%.2f")) push_mesh();
                field_row("Shading");
                if (drag_float("##mshade", &o.shading, 0.0f, 1.0f, 0.005f, "%.2f")) push_mesh();
                end_field_table();
            }
            if (begin_field_table("meshv")) {
                field_row("Colormap");
                if (colormap_combo("##mcmap", o.cmap)) push_mesh();
                field_row("vmin");
                if (drag_float("##mvmin", &o.vmin, -FLT_MAX, FLT_MAX, 0.01f, "%.4g")) push_mesh();
                field_row("vmax");
                if (drag_float("##mvmax", &o.vmax, -FLT_MAX, FLT_MAX, 0.01f, "%.4g")) push_mesh();
                norm_rows_3d("mn", o, push_mesh, p, [](const SurfaceTriPlot& q, const SurfaceTriOptions& oo, double& lo, double& hi) {
                    surface_tri_value_range(q, oo, lo, hi);
                });
                end_field_table();
            }
            if (o.vmin == o.vmax)
                ImGui::TextDisabled("vmin == vmax: coloured over the mesh's own range.");
            if (ImGui::Checkbox("Wireframe##meshw", &o.edges)) push_mesh();
            ImGui::BeginDisabled(!o.edges);
            if (begin_field_table("meshe")) {
                field_row("Color");
                if (color_swatch("##mecol", o.edgecolor)) push_mesh();
                field_row("Width");
                if (drag_float("##mew", &o.edge_linewidth, 0.1f, 10.0f, 0.05f, "%.2f px")) push_mesh();
                end_field_table();
            }
            ImGui::EndDisabled();
            ImGui::TextDisabled("Color applies when the mesh has no 'c' column; the colormap "
                "overrides it when it has.");
            ImGui::Separator();
        }

        // Bisect the widest unoccupied interval. Include either field endpoint
        // if it is the only representable value left on that side.
        std::optional<double> new_level(const CowVec<double>& levels, double lo, double hi) {
            double left = lo, widest = -1;
            std::optional<double> result;
            auto gap = [&](double right) {
                if (right < left || right - left <= widest) return;
                widest = right - left;
                result = std::midpoint(left, right);
            };
            for (double level : levels) {
                if (level < lo) continue;
                if (level > hi) break;
                gap(std::nextafter(level, -INFINITY));
                left = std::nextafter(level, INFINITY);
            }
            gap(hi);
            return result;
        }

        // ImGui limits double sliders to half the numeric range. A unit slider
        // works even across both finite extremes. For levels closer than a pixel,
        // right-click to inspect or enter a double at round-trip precision.
        bool level_slider(double& level, double lo, double hi) {
            const double scale = std::isinf(hi - lo) ? 0.5 : 1.0;
            const double v = std::clamp(level, lo, hi);
            float t = hi > lo ? static_cast<float>((v * scale - lo * scale) / (hi * scale - lo * scale)) : 0;
            char label[48];
            std::snprintf(label, sizeof label, "%.6g", level);
            ImGui::SetNextItemWidth(-ImGui::GetFontSize() * 5);
            if (ImGui::SliderFloat("##level", &t, 0, 1, label,
                                   ImGuiSliderFlags_NoInput | ImGuiSliderFlags_NoRoundToFormat)) {
                level = std::lerp(lo, hi, static_cast<double>(t));
                return true;
            }
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("%.17g (right-click to edit)", level);
            if (!ImGui::BeginPopupContextItem("exact")) return false;
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14);
            const bool enter = ImGui::InputDouble("##value", &level, 0, 0, "%.17g", ImGuiInputTextFlags_EnterReturnsTrue);
            if (enter) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
            return enter && std::isfinite(level);
        }

        void draw_levels(const IsosurfacePlot& p, PlotKind kind, int index, const OpSink& sink) {
            auto replace = [&](std::vector<double> next) {
                sink(IsosurfaceLevelsEdit{index, std::move(next), -1, kind});
            };
            const auto& range = isosurface_field_range(p);
            const auto& levels = p.levels;
            const auto add = range.found ? new_level(levels, range.lo, range.hi) : std::nullopt;
            // A setter replaces the selection: do not let an active slider,
            // popup or button retarget the same row. Panel drags keep the revision.
            ImGui::PushID(std::to_string(p.levels_revision()).c_str());
            ImGui::SeparatorText("Levels");
            ImGui::TextDisabled("Sliders stop short of adjacent levels.");
            for (std::size_t i = 0; i < levels.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                const double lo = range.lo, hi = range.hi;
                const double lower = i ? std::max(lo, std::nextafter(levels[i - 1], INFINITY)) : lo;
                const double upper = i + 1 < levels.size() ? std::min(hi, std::nextafter(levels[i + 1], -INFINITY)) : hi;
                double value = levels[i];
                const bool enabled = range.found && lower <= upper && lo < hi;
                ImGui::BeginDisabled(!enabled);
                if (level_slider(value, lo, hi) && enabled) {
                    value = std::clamp(value, lower, upper);
                    if (value != levels[i]) {
                        auto next = levels.get();
                        next[i] = value;
                        replace(std::move(next));
                    }
                }
                ImGui::EndDisabled();
                ImGui::SameLine();
                ImGui::BeginDisabled(levels.size() == 1);
                if (ImGui::Button("Remove")) {
                    auto next = levels.get();
                    next.erase(next.begin() + static_cast<std::ptrdiff_t>(i));
                    replace(std::move(next));
                }
                ImGui::EndDisabled();
                ImGui::PopID();
            }
            ImGui::BeginDisabled(!add);
            if (ImGui::Button("Add level") && add) {
                auto next = levels.get();
                next.insert(std::lower_bound(next.begin(), next.end(), *add), *add);
                replace(std::move(next));
            }
            ImGui::EndDisabled();
            ImGui::PopID();
        }

        template <class Plot>
        void draw_isosurface_summary(const Plot& p) {
            if constexpr (requires { p.tets; }) {
                if (!section("Topology", true)) return;
                ImGui::Text("Tetrahedra: %zu", p.tets.size() / 4);
            } else {
                ImGui::Text("Grid: %zu x %zu x %zu", p.x.size(), p.y.size(), p.z.size());
            }
            const auto& range = isosurface_field_range(p);
            if (range.found) ImGui::Text("Value range: %.6g to %.6g", range.lo, range.hi);
            else ImGui::TextDisabled("No finite values");
            const auto drawn = object_shown(p) ? isosurface_levels(p) : std::vector<IsosurfaceLevel>{};
            auto it = drawn.begin();
            for (double level : p.levels) {
                if (it != drawn.end() && it->level == level) {
                    const auto faces = it->mesh->face_count();
                    ImGui::Text("%.6g: %zu %s", level, faces, faces == 1 ? "triangle" : "triangles");
                    ++it;
                } else {
                    ImGui::TextDisabled("%.6g: 0 triangles drawn (%s)", level, object_shown(p) ? "masked" : "hidden");
                }
            }
        }

        template <class Plot>
        void draw_isosurface_tab(DataPanelState& st, FigureEditBox& edit_box, int idx, int index,
                                 const Plot& p, const OpSink& sink) {
            draw_isosurface_summary(p);
            if (!section("Appearance", true)) return;
            constexpr bool tet = requires { p.tets; };
            auto& local = tet ? st.isosurface_tets_local : st.isosurfaces_local;
            auto& o = local[static_cast<std::size_t>(index)];
            auto push = [&] {
                edit_box.update3d(idx, [&](AxesEdit3D& e) {
                    auto& edits = tet ? e.isosurface_tets : e.isosurfaces;
                    for (auto er = edits.rbegin(); er != edits.rend(); ++er)
                        if (er->plot_index == index) {
                            er->opts = o;
                            return;
                        }
                    edits.push_back({index, o});
                });
            };
            visible_toggle(o.visible, push);
            zorder_row(o, push);
            name_and_key(st, o, push);
            if (ImGui::Checkbox("Colour by level", &o.colormap)) push();
            if (o.colormap && o.show_legend && !o.name.empty())
                ImGui::TextDisabled("Coloured by level, so no key is drawn.");
            if (ImGui::Checkbox("Colorbar", &o.colorbar)) push();
            if (!o.colormap && o.colorbar) ImGui::TextDisabled("Flat colour, so no bar is drawn.");
            if (begin_field_table("iso")) {
                if (!o.colormap) {
                    field_row("Color");
                    if (color_swatch("##color", *o.color)) push();
                } else {
                    field_row("Colormap");
                    if (colormap_combo("##cmap", o.cmap)) push();
                    field_row("vmin");
                    if (drag_float("##vmin", &o.vmin, -FLT_MAX, FLT_MAX, 0.01f, "%.4g")) push();
                    field_row("vmax");
                    if (drag_float("##vmax", &o.vmax, -FLT_MAX, FLT_MAX, 0.01f, "%.4g")) push();
                    const auto vc = isosurface_coloring(p, o);
                    norm_rows("ison", o, push, vc.vmin, vc.vmax);
                }
                field_row("Alpha");
                if (drag_float("##alpha", &o.alpha, 0.0f, 1.0f, 0.005f, "%.2f")) push();
                field_row("Shading");
                if (drag_float("##shade", &o.shading, 0.0f, 1.0f, 0.005f, "%.2f")) push();
                end_field_table();
            }
            if (o.colormap && o.vmin == o.vmax)
                ImGui::TextDisabled("vmin == vmax: coloured over the field's own range.");
            draw_levels(p, tet ? PlotKind::IsosurfaceTet : PlotKind::Isosurface, index, sink);
        }

        void draw_opacity_graph(const VolumePlot& p, const VolumeOptions& o, const ValueColoring& vc,
                                const volume_curve::Points& points, ImVec2 origin, ImVec2 size, float radius) {
            auto* draw = ImGui::GetWindowDrawList();
            auto xy = [&](double t, float a) {
                return ImVec2(origin.x + size.x * static_cast<float>(t), origin.y + size.y * (1 - a));
            };
            draw->AddRectFilled(origin, xy(1, 0), ImGui::GetColorU32(ImGuiCol_FrameBg));
            const auto bars = volume_curve::bars(p, vc);
            const auto peak = std::max(1u, std::ranges::max(bars));
            const auto* colors = colormaps::get(o.cmap);
            for (std::size_t i = 0; i < bars.size(); ++i) {
                const double x = static_cast<double>(i) / bars.size();
                const double end = static_cast<double>(i + 1) / bars.size();
                const auto* c = colors + 4 * volume_curve::bar_color_index(vc, o.cmap, (x + end) / 2);
                const float h = static_cast<float>(bars[i]) / static_cast<float>(peak);
                draw->AddRectFilled(xy(x, h), xy(end, 0), IM_COL32(c[0], c[1], c[2], 180));
                draw->AddRectFilled(xy(x, 0), xy(end, -radius / size.y), IM_COL32(c[0], c[1], c[2], 255));
            }
            draw->AddLine(xy(0, 0.5f), xy(1, 0.5f), ImGui::GetColorU32(ImGuiCol_Border));
            const auto ink = ImGui::GetColorU32(ImGuiCol_Text);
            const auto line = volume_curve::visible_curve(points, vc);
            for (std::size_t i = 1; i < line.size(); ++i) {
                const auto& a = line[i - 1];
                const auto& b = line[i];
                draw->AddLine(xy(a.value, a.alpha), xy(b.value, b.alpha), ink, radius * 0.45f);
            }
            for (const auto& point : points) {
                const double t = volume_curve::position(vc, point.value);
                if (!(t >= 0 && t <= 1)) continue;
                const auto center = xy(t, point.alpha);
                draw->AddCircleFilled(center, radius, ink);
                draw->AddCircleFilled(center, radius * 0.6f, ImGui::GetColorU32(ImGuiCol_WindowBg));
            }
        }

        bool opacity_editor(DataPanelState& st, const VolumePlot& p, VolumeOptions& o) {
            using namespace volume_curve;
            const auto vc = volume_coloring(p, o);
            ImGui::SeparatorText("Opacity");
            ImGui::TextWrapped("Drag a point. Double-click to add. Right-click to edit or remove.");
            ImGui::BeginDisabled(o.opacity.empty());
            const bool reset = ImGui::Button("Reset");
            ImGui::EndDisabled();
            if (reset) o.opacity.clear();
            // The two virtual handles become explicit only on a successful edit.
            Points automatic;
            if (o.opacity.empty()) automatic = ramp(vc);
            auto& points = o.opacity.empty() ? automatic : o.opacity;
            int open = -1;
            ImGui::SameLine();
            ImGui::SetNextItemWidth(-FLT_MIN);
            // The list also reaches coincident, clipped and log-masked handles.
            if (ImGui::BeginCombo("##points", o.opacity.empty() ? "Default ramp" : "Edit points")) {
                ImGuiListClipper clipper;
                clipper.Begin(static_cast<int>(points.size()));
                while (clipper.Step()) {
                    for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
                        const auto point = points[static_cast<std::size_t>(i)];
                        char label[80];
                        std::snprintf(label, sizeof label, "%.17g : %.9g", point.value, point.alpha);
                        ImGui::PushID(i);
                        if (ImGui::Selectable(label)) open = i;
                        ImGui::PopID();
                    }
                }
                ImGui::EndCombo();
            }
            ImGui::Text("%.5g to %.5g", value_at(vc, 0), value_at(vc, 1));
            const float radius = ImGui::GetFontSize() * 0.35f;
            const ImVec2 extent(std::max(ImGui::GetContentRegionAvail().x, 3 * radius), 7 * ImGui::GetFrameHeight());
            ImGui::InvisibleButton("##curve", extent);
            const auto top = ImGui::GetItemRectMin();
            const ImVec2 origin(top.x + radius, top.y + radius), size(extent.x - 2 * radius, extent.y - 2 * radius);
            draw_opacity_graph(p, o, vc, points, origin, size, radius);
            const auto mouse = ImGui::GetMousePos();
            const double x = (mouse.x - origin.x) / size.x;
            const float y = 1 - (mouse.y - origin.y) / size.y;
            bool changed = false;
            if (ImGui::IsItemHovered()) {
                const int index = hit(points, vc, x, y, 1.5f * radius / size.x, 1.5f * radius / size.y);
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) st.opacity_drag = index;
                if (ImGui::IsMouseClicked(ImGuiMouseButton_Right)) open = index;
                if (index >= 0) {
                    const auto point = points[static_cast<std::size_t>(index)];
                    ImGui::SetTooltip("Value %.17g\nAlpha %.9g", point.value, point.alpha);
                } else if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                    changed = insert(points, {value_at(vc, x), std::clamp(y, 0.f, 1.f)});
                }
            }
            if (ImGui::IsItemActive() && st.opacity_drag >= 0 && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
                changed = move_point(points, static_cast<std::size_t>(st.opacity_drag), {value_at(vc, x), y});
            if (open >= 0) {
                st.opacity_popup = open;
                st.opacity_input = points[static_cast<std::size_t>(open)];
                ImGui::OpenPopup("Edit opacity");
            }
            if (ImGui::BeginPopup("Edit opacity")) {
                auto& input = st.opacity_input;
                ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14);
                bool enter = ImGui::InputDouble("Value", &input.value, 0, 0, "%.17g", ImGuiInputTextFlags_EnterReturnsTrue);
                ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14);
                enter |= ImGui::InputFloat("Alpha", &input.alpha, 0, 0, "%.9g", ImGuiInputTextFlags_EnterReturnsTrue);
                const auto i = static_cast<std::size_t>(st.opacity_popup);
                if (ImGui::Button("Apply") || enter) {
                    changed = move_point(points, i, input);
                    ImGui::CloseCurrentPopup();
                }
                if (ImGui::Button("Remove")) {
                    changed = remove_point(points, i);
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndPopup();
            }
            if (changed && &points == &automatic) o.opacity = std::move(automatic);
            return reset || changed;
        }

        void draw_volume_tab(DataPanelState& st, FigureEditBox& edit_box, int idx, int index, const VolumePlot& p) {
            ImGui::Text("Grid: %zu x %zu x %zu", p.x.size(), p.y.size(), p.z.size());
            auto axis = [](const char* label, const CowVec<double>& v) {
                const auto [lo, hi] = std::minmax(v[0], v[v.size() - 1]);
                ImGui::Text("%s: %.6g to %.6g", label, lo, hi);
            };
            axis("x", p.x);
            axis("y", p.y);
            axis("z", p.z);
            const auto& range = volume_field_range(p);
            if (range.found) ImGui::Text("Value range: %.6g to %.6g", range.lo, range.hi);
            else ImGui::TextDisabled("No finite values");
            if (!section("Appearance", true)) return;
            auto& o = st.volumes_local[static_cast<std::size_t>(index)];
            bool changed = false;
            auto push = [&] { changed = true; };
            visible_toggle(o.visible, push);
            zorder_row(o, push);
            name_and_key(st, o, push);
            if (ImGui::Checkbox("Colorbar", &o.colorbar)) push();
            if (begin_field_table("volume")) {
                field_row("Colormap");
                if (colormap_combo("##cmap", o.cmap)) push();
                field_row("vmin");
                if (drag_float("##vmin", &o.vmin, -FLT_MAX, FLT_MAX, 0.01f, "%.4g")) push();
                field_row("vmax");
                if (drag_float("##vmax", &o.vmax, -FLT_MAX, FLT_MAX, 0.01f, "%.4g")) push();
                const auto vc = volume_coloring(p, o);
                norm_rows("vn", o, push, vc.vmin, vc.vmax, o.vmin == o.vmax ? p.field.get() : nullptr);
                field_row("Alpha");
                if (drag_float("##alpha", &o.alpha, 0.0f, 1.0f, 0.005f, "%.2f")) push();
                field_row("Opacity\ndepth");
                float depth = o.opacity_depth;
                if (drag_float("##depth", &depth, FLT_MIN, FLT_MAX, 0.001f, "%.4g") && valid_opacity_depth(depth)) {
                    o.opacity_depth = depth;
                    push();
                }
                end_field_table();
            }
            if (o.vmin == o.vmax && o.norm.kind != ColorNorm::Kind::Boundaries)
                ImGui::TextWrapped("vmin == vmax: using the field's range.");
            // A data setter can move the automatic handles without changing the options.
            ImGui::PushID(std::to_string(p.data_stamp).c_str());
            ImGui::PushID(std::to_string(p.opts_stamp).c_str());
            ImGui::PushID(std::to_string(p.refresh_stamp).c_str());
            if (opacity_editor(st, p, o)) push();
            ImGui::PopID();
            ImGui::PopID();
            ImGui::PopID();
            if (changed) edit_box.update3d(idx, [&](AxesEdit3D& e) { e.volumes.push_back({index, o}); });
        }

        // A mesh's topology, read only (editing it would re-mesh). Shown so the face
        // count can be checked. `face(f, a, b, c)` names face f's vertices.
        template <class Face>
        void draw_topology(std::size_t faces, std::size_t verts, Face face) {
            if (!section("Topology", false)) return;
            ImGui::Text("%zu faces over %zu vertices", faces, verts);
            ImGui::TextDisabled("Read only: an index names a vertex, so editing one "
                "re-meshes rather than moves anything.");
            constexpr ImGuiTableFlags kFlags = ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg
                                               | ImGuiTableFlags_ScrollY;
            // Fixed height, leaving the rest for the vertex table.
            if (!ImGui::BeginTable("##topo", 4, kFlags, ImVec2(0.0f, 120.0f))) return;
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("face", ImGuiTableColumnFlags_WidthFixed, 44.0f);
            ImGui::TableSetupColumn("a", ImGuiTableColumnFlags_WidthFixed, 56.0f);
            ImGui::TableSetupColumn("b", ImGuiTableColumnFlags_WidthFixed, 56.0f);
            ImGui::TableSetupColumn("c", ImGuiTableColumnFlags_WidthFixed, 56.0f);
            ImGui::TableHeadersRow();
            ImGuiListClipper clipper;
            clipper.Begin(static_cast<int>(faces));
            while (clipper.Step()) {
                for (int f = clipper.DisplayStart; f < clipper.DisplayEnd; ++f) {
                    std::size_t a = 0, b = 0, c = 0;
                    face(static_cast<std::size_t>(f), a, b, c);
                    ImGui::TableNextRow();
                    if (ImGui::TableSetColumnIndex(0)) ImGui::Text("%d", f);
                    if (ImGui::TableSetColumnIndex(1)) ImGui::Text("%zu", a);
                    if (ImGui::TableSetColumnIndex(2)) ImGui::Text("%zu", b);
                    if (ImGui::TableSetColumnIndex(3)) ImGui::Text("%zu", c);
                }
            }
            ImGui::EndTable();
            ImGui::Separator();
        }

        // A surface_tri's or a heatmap_tri's.
        void draw_mesh_topology(const PlotDataTable& t) {
            if (t.mesh) {
                const SurfaceTriPlot& m = *t.mesh;
                draw_topology(m.face_count(), m.count(), [&m](std::size_t f, std::size_t& a, std::size_t& b,
                                                               std::size_t& c) { m.face_verts(f, a, b, c); });
            } else if (t.heatmap_tri) {
                const HeatmapTriPlot& p = *t.heatmap_tri;
                draw_topology(p.tri.size() / 3, p.x.size(), [&p](std::size_t f, std::size_t& a, std::size_t& b,
                                                                   std::size_t& c) {
                    a = p.tri[3 * f];
                    b = p.tri[3 * f + 1];
                    c = p.tri[3 * f + 2];
                });
            }
        }

        // ---- Texts ---------------------------------------------------------------

        // A multi-line string field; `buf` is re-seeded from `s` while inactive.
        bool text_area(const char* id, std::string& s, char* buf, std::size_t n) {
            if (ImGui::GetActiveID() != ImGui::GetID(id))
                std::snprintf(buf, n, "%s", s.c_str());
            if (ImGui::InputTextMultiline(id, buf, n, ImVec2(-FLT_MIN, ImGui::GetTextLineHeight() * 3.5f))) {
                s = buf;
                return true;
            }
            return false;
        }

        // A combo over an enum's values in declaration order.
        template<class E, std::size_t N>
        bool enum_combo(const char* label, E& v, const char* const (&names)[N]) {
            int cur = static_cast<int>(v);
            if (ImGui::Combo(label, &cur, names, static_cast<int>(N))) {
                v = static_cast<E>(cur);
                return true;
            }
            return false;
        }

        // A position coordinate: its value and, in 2D, what it is measured in.
        bool pos_field(const char* id, Pos& p, bool with_space) {
            static const char* kSpaces[] = {"data", "fraction", "pixels"};
            const float speed = p.space == Coords::Fraction ? 0.002f
                                  : p.space == Coords::Pixels   ? 0.5f
                                  : static_cast<float>(std::max(std::abs(p.v), 1.0) * 0.005);
            bool changed = false;
            if (with_space) split_begin(2);
            ImGui::PushID(id);
            changed |= drag_double("##v", &p.v, speed, "%.4g");
            if (with_space) {
                split_next();
                changed |= enum_combo("##space", p.space, kSpaces);
                split_end();
            }
            ImGui::PopID();
            return changed;
        }

        // Sends one whole-numbers op for an object that is a form, not a table: a
        // second change in the same frame replaces the pending op for that object.
        template<class Edit>
        void push_form_op(FigureEditBox& edit_box, int idx, bool is3d, const PlotDataTable& t, Edit op) {
            op.plot_index = t.plot_index;
            op.plane_index = t.plane_index;
            op.seen = t.data_stamp;
            auto merge = [&](std::vector<PlotDataOp>& ops) {
                if (!ops.empty())
                    if (auto* last = std::get_if<Edit>(&ops.back()))
                        if (last->plot_index == op.plot_index && last->plane_index == op.plane_index
                            && last->kind == op.kind) {
                            last->data = op.data;
                            return;
                        }
                ops.push_back(op);
            };
            if (is3d) edit_box.update3d(idx, [&](AxesEdit3D& e) { merge(e.plot_ops); });
            else edit_box.update(idx, [&](AxesEdit& e) { merge(e.plot_ops); });
        }

        // A circle's or wedge's tab: its centre, radius, and a wedge's angles and
        // hole, each Pos with the space it is measured in. While a field is
        // active it edits DataPanelState::shape_local; the snapshot is read
        // otherwise, so a set_shape_*_data() or an undo shows.
        void draw_shape_form(DataPanelState& st, FigureEditBox& edit_box, int idx, bool is3d,
                             const PlotDataTable& t) {
            if (t.plot_index < 0 || (!t.circle && !t.wedge)) return;
            if (!ImGui::IsAnyItemActive()) {
                if (t.circle) st.shape_local = WedgeData{t.circle->cx, t.circle->cy, t.circle->r};
                else st.shape_local = WedgeData{t.wedge->cx, t.wedge->cy, t.wedge->r, t.wedge->theta1,
                                                t.wedge->theta2, t.wedge->inner};
            }
            WedgeData& d = st.shape_local;
            const auto push = [&] {
                ShapeDataEdit op;
                op.data = d;
                op.kind = t.circle ? PlotKind::Circle : PlotKind::Wedge;
                push_form_op(edit_box, idx, is3d, t, op);
            };
            if (begin_field_table("shapeform")) {
                field_row("Center X");
                if (pos_field("scx", d.cx, true)) push();
                field_row("Center Y");
                if (pos_field("scy", d.cy, true)) push();
                field_row("Radius");
                if (pos_field("sr", d.r, true)) push();
                if (t.wedge) {
                    field_row("From");
                    if (drag_double("##sth1", &d.theta1, 0.5f, "%.1f deg")) push();
                    field_row("To");
                    if (drag_double("##sth2", &d.theta2, 0.5f, "%.1f deg")) push();
                    field_row("Hole");
                    if (drag_double("##sinner", &d.inner, static_cast<float>(std::max(d.r.v, 1.0) * 0.005), "%.4g"))
                        push();
                }
                end_field_table();
            }
            ImGui::TextDisabled("A radius in data units needs a centre in data units; a fraction one is of the shorter side.");
            if (t.wedge) ImGui::TextDisabled("Angles run counter-clockwise from +x; the hole is in the radius' units, below it.");
        }

        // A pie's tab: one row per slice (value, label, explode), with a row added
        // or removed as one PieDataEdit. While a field is active it edits
        // DataPanelState::pie_local; the snapshot is read otherwise.
        void draw_pie_form(DataPanelState& st, FigureEditBox& edit_box, int idx, bool is3d,
                           const PlotDataTable& t) {
            if (t.plot_index < 0 || !t.pie) return;
            if (!ImGui::IsAnyItemActive())
                st.pie_local = PieData{t.pie->values.get(), t.pie->labels, t.pie->explode};
            PieData& d = st.pie_local;
            const std::size_t n = d.values.size();
            // Labels and explode one per value once any row is edited.
            d.labels.resize(n);
            d.explode.resize(n, 0.0);
            const auto push = [&] {
                PieDataEdit op;
                op.data = d;
                const bool any_label = std::any_of(d.labels.begin(), d.labels.end(),
                                                   [](const std::string& l) { return !l.empty(); });
                const bool any_explode = std::any_of(d.explode.begin(), d.explode.end(),
                                                     [](double x) { return x != 0.0; });
                if (!any_label) op.data.labels.clear();
                if (!any_explode) op.data.explode.clear();
                push_form_op(edit_box, idx, is3d, t, op);
            };
            std::optional<std::size_t> remove;
            if (ImGui::BeginTable("pietable", 4, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg
                                                     | ImGuiTableFlags_SizingStretchProp)) {
                ImGui::TableSetupColumn("value");
                ImGui::TableSetupColumn("label", ImGuiTableColumnFlags_WidthStretch, 1.5f);
                ImGui::TableSetupColumn("explode");
                ImGui::TableSetupColumn("##rm", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFrameHeight());
                ImGui::TableHeadersRow();
                for (std::size_t k = 0; k < n; ++k) {
                    ImGui::PushID(static_cast<int>(k));
                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::SetNextItemWidth(-FLT_MIN);
                    if (drag_double("##pv", &d.values[k], static_cast<float>(std::max(d.values[k], 1.0) * 0.005))) {
                        d.values[k] = std::max(d.values[k], 0.0);
                        push();
                    }
                    ImGui::TableNextColumn();
                    ImGui::SetNextItemWidth(-FLT_MIN);
                    char buf[256];
                    std::snprintf(buf, sizeof buf, "%s", d.labels[k].c_str());
                    if (ImGui::InputText("##pl", buf, sizeof buf)) {
                        d.labels[k] = buf;
                        push();
                    }
                    ImGui::TableNextColumn();
                    ImGui::SetNextItemWidth(-FLT_MIN);
                    if (drag_double("##pe", &d.explode[k], 0.005f, "%.3g")) {
                        d.explode[k] = std::max(d.explode[k], 0.0);
                        push();
                    }
                    ImGui::TableNextColumn();
                    ImGui::BeginDisabled(n <= 1);
                    if (ImGui::SmallButton("x")) remove = k;
                    ImGui::EndDisabled();
                    ImGui::PopID();
                }
                ImGui::EndTable();
            }
            if (remove) {
                d.values.erase(d.values.begin() + static_cast<std::ptrdiff_t>(*remove));
                d.labels.erase(d.labels.begin() + static_cast<std::ptrdiff_t>(*remove));
                d.explode.erase(d.explode.begin() + static_cast<std::ptrdiff_t>(*remove));
                push();
            }
            if (ImGui::Button("Add slice##pieadd")) {
                d.values.push_back(n ? d.values.back() : 1.0);
                d.labels.emplace_back();
                d.explode.push_back(0.0);
                push();
            }
            ImGui::TextDisabled("Values are shares of their sum; explode is a fraction of the radius.");
        }

        // A sloped reference line's tab: through a point with a slope, or through
        // two points; points in data units draw the line of the data (it bends
        // on a log axis), frame positions a straight line on screen.
        void draw_axline_form(DataPanelState& st, FigureEditBox& edit_box, int idx, bool is3d,
                              const PlotDataTable& t) {
            if (t.plot_index < 0 || !t.sloped_axline) return;
            if (!ImGui::IsAnyItemActive()) {
                const AxLinePlot& p = *t.sloped_axline;
                st.axline_local = AxLineData{p.value, p.mode, p.x, p.y, p.x2, p.y2, p.slope};
            }
            AxLineData& d = st.axline_local;
            const auto push = [&] {
                AxLineDataEdit op;
                op.data = d;
                push_form_op(edit_box, idx, is3d, t, op);
            };
            static const char* kModes[] = {"Point and slope", "Two points"};
            int mode = d.mode == AxLineMode::TwoPoints ? 1 : 0;
            if (ImGui::Combo("##almode", &mode, kModes, 2)) {
                if (mode == 1 && d.mode != AxLineMode::TwoPoints) {
                    // The second point one unit along the slope, in the first's spaces.
                    d.x2 = d.x; d.y2 = d.y;
                    d.x2.v += 1.0;
                    d.y2.v += d.slope;
                    d.mode = AxLineMode::TwoPoints;
                } else if (mode == 0 && d.mode != AxLineMode::PointSlope) {
                    const bool same = d.x.space == d.x2.space && d.y.space == d.y2.space && d.x2.v != d.x.v;
                    d.slope = same ? (d.y2.v - d.y.v) / (d.x2.v - d.x.v) : 1.0;
                    d.mode = AxLineMode::PointSlope;
                }
                push();
            }
            if (begin_field_table("axlineform")) {
                field_row(d.mode == AxLineMode::TwoPoints ? "Point 1 X" : "Point X");
                if (pos_field("alx", d.x, true)) push();
                field_row(d.mode == AxLineMode::TwoPoints ? "Point 1 Y" : "Point Y");
                if (pos_field("aly", d.y, true)) push();
                if (d.mode == AxLineMode::TwoPoints) {
                    field_row("Point 2 X");
                    if (pos_field("alx2", d.x2, true)) push();
                    field_row("Point 2 Y");
                    if (pos_field("aly2", d.y2, true)) push();
                } else {
                    field_row("Slope");
                    if (drag_double("##alslope", &d.slope, static_cast<float>(std::max(std::abs(d.slope), 0.1) * 0.01), "%.4g"))
                        push();
                }
                end_field_table();
            }
            ImGui::TextDisabled("Points in data units: the line of the data. Frame positions: a straight line on screen.");
        }

        // A text's tab: its string and placement (a data op, journaled), then its
        // look. While a field is active it edits DataPanelState::text_local; the
        // snapshot is read otherwise, so a set_text_data() or an undo shows.
        void draw_text_tab(DataPanelState& st, FigureEditBox& edit_box, int idx, bool is3d,
                           const PlotDataTable& t) {
            const int pi = t.plot_index;
            if (!t.text || pi < 0) return;
            if (!ImGui::IsAnyItemActive()) st.text_local = t.text->content;
            TextContent& c = st.text_local;

            // One op per frame at most: a drag's frames replace the pending one.
            auto push_content = [&] {
                TextDataEdit op{pi, c};
                op.seen = t.data_stamp;
                auto merge = [&](std::vector<PlotDataOp>& ops) {
                    if (!ops.empty())
                        if (auto* last = std::get_if<TextDataEdit>(&ops.back()))
                            if (last->plot_index == pi && last->plane_index < 0) {
                                last->content = c;
                                return;
                            }
                    ops.push_back(op);
                };
                if (is3d) edit_box.update3d(idx, [&](AxesEdit3D& e) { merge(e.plot_ops); });
                else edit_box.update(idx, [&](AxesEdit& e) { merge(e.plot_ops); });
            };

            ImGui::TextUnformatted("Text");
            if (text_area("##textstr", c.text, st.text_buf, sizeof st.text_buf)) push_content();

            const bool in_frame = is3d && c.x.space == Coords::Fraction;
            if (begin_field_table("textpos")) {
                if (!is3d && t.polar) {
                    // Both in one space (a polar text never mixes them): a
                    // space picked on one moves the other with it.
                    field_row("Theta");
                    const Coords sx = c.x.space, sy = c.y.space;
                    const bool cx = pos_field("tx", c.x, true);
                    if (c.x.space != sx) c.y.space = c.x.space;
                    field_row("R");
                    const bool cy = pos_field("ty", c.y, true);
                    if (c.y.space != sy) c.x.space = c.y.space;
                    if (cx || cy) push_content();
                } else if (!is3d) {
                    field_row("X");
                    if (pos_field("tx", c.x, true)) push_content();
                    field_row("Y");
                    if (pos_field("ty", c.y, true)) push_content();
                } else if (in_frame) {
                    field_row("X (frame)");
                    if (pos_field("tx", c.x, false)) push_content();
                    field_row("Y (frame)");
                    if (pos_field("ty", c.y, false)) push_content();
                } else {
                    field_row(c.arrow ? "Point X" : "X");
                    if (pos_field("tx", c.x, false)) push_content();
                    field_row(c.arrow ? "Point Y" : "Y");
                    if (pos_field("ty", c.y, false)) push_content();
                    field_row(c.arrow ? "Point Z" : "Z");
                    if (drag_double("##tz", &c.z, static_cast<float>(std::max(std::abs(c.z), 1.0) * 0.005)))
                        push_content();
                }
                end_field_table();
            }
            if (!is3d) {
                if (ImGui::Checkbox("Arrow##textarrow", &c.arrow)) {
                    // A new arrow points at the text's own data position.
                    if (c.arrow && c.px == 0.0 && c.py == 0.0) {
                        c.px = c.x.space == Coords::Data ? c.x.v : 0.0;
                        c.py = c.y.space == Coords::Data ? c.y.v : 0.0;
                    }
                    push_content();
                }
                if (c.arrow && begin_field_table("textpoint")) {
                    field_row(t.polar ? "Point theta" : "Point X");
                    if (drag_double("##tpx", &c.px, static_cast<float>(std::max(std::abs(c.px), 1.0) * 0.005)))
                        push_content();
                    field_row(t.polar ? "Point r" : "Point Y");
                    if (drag_double("##tpy", &c.py, static_cast<float>(std::max(std::abs(c.py), 1.0) * 0.005)))
                        push_content();
                    end_field_table();
                }
            } else if (c.arrow && begin_field_table("textoff")) {
                field_row("Offset X");
                if (drag_double("##tdx", &c.dx, 0.5f, "%.1f px")) push_content();
                field_row("Offset Y");
                if (drag_double("##tdy", &c.dy, 0.5f, "%.1f px")) push_content();
                end_field_table();
            }
            if (!is3d)
                ImGui::TextDisabled("Hidden while a data coordinate (or the arrow's point) is out of view.");
            else if (!in_frame)
                ImGui::TextDisabled("Hidden while the point is outside the limits or behind the camera.");
            ImGui::Separator();

            // Appearance, from the scratch copy seeded by pull_data_panel().
            std::vector<TextStyle>& styles = is3d ? st.texts_local : st.sheet_local.texts;
            if (static_cast<std::size_t>(pi) >= styles.size()) return;
            if (!section("Appearance", true)) return;
            TextStyle& s = styles[static_cast<std::size_t>(pi)];
            auto push_style = [&] {
                if (!is3d) {
                    push_plot_style(edit_box, idx, false, -1, pi, s);
                    return;
                }
                edit_box.update3d(idx, [&](AxesEdit3D& e) {
                    for (auto& te: e.texts)
                        if (te.plot_index == pi) {
                            te.opts = s;
                            return;
                        }
                    e.texts.push_back({pi, s});
                });
            };
            static const char* kVAligns[] = {"Top", "Center", "Baseline", "Bottom"};
            TextOptions& o = s.text;
            if (ImGui::Checkbox("Visible##textvis", &o.visible)) push_style();
            if (is3d) zorder_row(o, push_style);
            if (begin_field_table("textstyle")) {
                field_row("Font");
                ImGui::SetNextItemWidth(-FLT_MIN);
                if (font_combo("##tfont", o.font_path)) push_style();
                field_row("Size");
                if (drag_float("##tsize", &o.fontsize, 1.0f, 200.0f, 0.1f, "%.1f px")) push_style();
                field_row("Color");
                if (color_swatch("##tcol", o.color)) push_style();
                field_row("Alpha");
                if (drag_float("##talpha", &o.alpha, 0.0f, 1.0f, 0.005f, "%.2f")) push_style();
                field_row("Align");
                split_begin(2);
                if (halign_combo("##tha", o.ha)) push_style();
                split_next();
                if (enum_combo("##tva", o.va, kVAligns)) push_style();
                split_end();
                field_row("Rotation");
                if (drag_float("##trot", &o.rotation, -360.0f, 360.0f, 0.5f, "%.1f deg")) push_style();
                field_row("Nudge");
                split_begin(2);
                if (drag_float("##tdxo", &o.dx, -2000.0f, 2000.0f, 0.5f, "x %.1f")) push_style();
                split_next();
                if (drag_float("##tdyo", &o.dy, -2000.0f, 2000.0f, 0.5f, "y %.1f")) push_style();
                split_end();
                field_row("Line spacing");
                if (drag_float("##tls", &o.linespacing, 0.5f, 4.0f, 0.01f, "%.2f")) push_style();
                end_field_table();
            }
            if (ImGui::Checkbox("Clip to the frame##tclip", &o.clip_to_frame)) push_style();
            if (ImGui::Checkbox("Math in $...$##tmath", &o.parse_math)) push_style();

            ImGui::SeparatorText("Box");
            if (begin_field_table("textbox")) {
                field_row("Fill");
                if (color_swatch("##tbg", o.background)) push_style();
                field_row("Outline");
                if (drag_float("##tbw", &o.edge_linewidth, 0.0f, 20.0f, 0.05f, "%.2f px")) push_style();
                field_row("Pad");
                if (drag_float("##tpad", &o.pad, 0.0f, 100.0f, 0.1f, "%.1f px")) push_style();
                end_field_table();
            }
            bool own_edge = o.edgecolor.has_value();
            if (o.edge_linewidth > 0.0f && ImGui::Checkbox("Own outline colour##tbown", &own_edge)) {
                o.edgecolor = own_edge ? std::optional<Color>(o.color) : std::nullopt;
                push_style();
            }
            if (o.edge_linewidth > 0.0f && o.edgecolor && begin_field_table("textboxe")) {
                field_row("Outline color");
                if (color_swatch("##tbcol", *o.edgecolor)) push_style();
                end_field_table();
            }
            ImGui::TextDisabled("Fill alpha 0 and outline 0 draw no box.");

            if (!c.arrow) return;
            static const char* kHeads[] = {"None", "Open", "Filled", "Bar"};
            ArrowOptions& a = s.arrow;
            ImGui::SeparatorText("Arrow");
            if (begin_field_table("textarrow")) {
                field_row("Head");
                if (enum_combo("##ahead", a.head, kHeads)) push_style();
                field_row("Tail");
                if (enum_combo("##atail", a.tail, kHeads)) push_style();
                field_row("Head size");
                split_begin(2);
                if (drag_float("##ahl", &a.head_length, 0.0f, 100.0f, 0.1f, "long %.1f")) push_style();
                split_next();
                if (drag_float("##ahw", &a.head_width, 0.0f, 100.0f, 0.1f, "wide %.1f")) push_style();
                split_end();
                field_row("Width");
                if (drag_float("##aw", &a.linewidth, 0.0f, 20.0f, 0.05f, "%.2f px")) push_style();
                field_row("Style");
                if (linestyle_combo("##als", a.linestyle)) push_style();
                field_row("Gaps");
                split_begin(2);
                if (drag_float("##agt", &a.gap_text, 0.0f, 200.0f, 0.1f, "text %.1f")) push_style();
                split_next();
                if (drag_float("##agp", &a.gap_point, 0.0f, 200.0f, 0.1f, "point %.1f")) push_style();
                split_end();
                field_row("Arc");
                if (drag_float("##aarc", &a.arc, -2.0f, 2.0f, 0.005f, "%.3f")) push_style();
                end_field_table();
            }
            bool own_arrow = a.color.has_value();
            if (ImGui::Checkbox("Own arrow colour##aown", &own_arrow)) {
                a.color = own_arrow ? std::optional<Color>(o.color) : std::nullopt;
                push_style();
            }
            if (a.color && begin_field_table("textarrowc")) {
                field_row("Arrow color");
                if (color_swatch("##acol", *a.color)) push_style();
                end_field_table();
            }
        }

        // The table's display controls (notation, precision, shading), between an
        // object's Appearance block and its table. Display-only; nothing reaches
        // the plot. Returns the format for this frame's cells.
        const char* draw_table_format(DataPanelState& st, char* fmt_buf, std::size_t n) {
            static const char* kNotations[] = {"General", "Fixed", "Scientific"};
            int notation = static_cast<int>(st.value_format.notation);
            ImGui::SetNextItemWidth(130.0f);
            if (ImGui::Combo("Notation", &notation, kNotations, IM_ARRAYSIZE(kNotations)))
                st.value_format.notation = static_cast<ValueFormat::Notation>(notation);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(130.0f);
            ImGui::SliderInt("Precision", &st.value_format.precision, 0, 17);

            const char* fmt = format_spec(st.value_format, fmt_buf, n);
            ImGui::SameLine();
            ImGui::TextDisabled("(%s)", fmt);

            ImGui::Checkbox("Shade cells", &st.shade_cells);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Tint each cell by where its value falls between the\n"
                    "low and high of its own column (light blue to light red).\n"
                    "A heatmap shades against the whole matrix instead,\n"
                    "over the data's own range rather than vmin/vmax.");
            if (st.shade_cells) {
                // A strip of the ramp (ranges are per column, so no numbers).
                ImGui::SameLine(0.0f, 12.0f);
                shade_legend();
            }
            ImGui::Separator();
            return fmt;
        }
    } // namespace

    std::vector<DataPanelTab> data_panel_tabs(const std::vector<PlotDataTable>& tables,
                                              std::size_t plane_count) {
        std::vector<DataPanelTab> out;
        out.reserve(tables.size() + plane_count);
        const int np = static_cast<int>(plane_count);
        int next_plane = 0;
        // Emit tabs for planes up to p that haven't had one (so empty planes get a
        // tab too, in order).
        auto planes_through = [&](int p) {
            for (; next_plane <= p && next_plane < np; ++next_plane)
                out.push_back({-1, next_plane});
        };
        for (std::size_t i = 0; i < tables.size(); ++i) {
            const int p = tables[i].plane_index;
            if (p >= 0) planes_through(p);
            out.push_back({static_cast<int>(i), p});
        }
        planes_through(np - 1);
        return out;
    }

    std::vector<BoundCellEdit> draw_data_panel(FigureContext& ctx, DataPanelState& st) {
        std::vector<BoundCellEdit> requests;
        const FigureSnapshot& fsnap = ctx.snap;
        FigureEditBox& edit_box = ctx.edits;

        const FigureAxesSnapshot* cur = normalize_selection(ctx.selection, fsnap);
        if (!cur) {
            ImGui::TextDisabled("No axes yet.");
            return requests;
        }

        // A twinned cell lists one layer's objects at a time (Axes::twinx()),
        // the one the menu bar's layer_selector() chose.
        // This panel's tabs edit its own scratch copies: re-seeded when the
        // selection moved or the object counts changed.
        pull_data_panel(st, ctx.selection, *cur);
        const int idx = cur->snap2d() ? ctx.selection.key() : cur->slot.cell_id;

        // A 3D slot contributes its planes' objects and its own 3D objects
        // (plane index -1).
        const RenderSnapshot* cur2d = cur->snap2d() ? selected_layer(ctx.selection, *cur) : nullptr;
        const RenderSnapshot3D* cur3d = cur->snap3d();
        if (cur3d && cur3d->volumes.empty() && cur3d->isosurfaces.empty() && cur3d->isosurface_tets.empty()
            && cur3d->planes.empty() && cur3d->bars3d.empty() && cur3d->surfaces.empty()
            && cur3d->scatter3d.empty() && cur3d->lines3d.empty()
            && cur3d->surface_tri.empty() && cur3d->texts.empty() && cur3d->quivers3d.empty()) {
            ImGui::TextDisabled("3D axes: no plot data.");
            return requests;
        }

        // Display format, shared by every cell (the widgets are drawn per tab,
        // just above its table: draw_table_format()).
        char fmt_buf[16];
        const char* fmt = format_spec(st.value_format, fmt_buf, sizeof(fmt_buf));

        const RenderSnapshotPolar* curp = cur->snappolar();
        const auto tables = curp    ? collect_plot_data_tables(*curp)
                            : cur2d ? collect_plot_data_tables(*cur2d)
                                    : collect_plot_data_tables(*cur3d);
        // A 3D slot with a plane always has something to show (the plane's tab).
        const std::size_t nplanes = cur3d ? cur3d->planes.size() : 0;
        if (tables.empty() && nplanes == 0) {
            ImGui::TextDisabled("This axes has no plot objects.");
            return requests;
        }
        // Do not carry an active editor over to the next selection.
        ImGui::PushID(idx);
        const std::vector<DataPanelTab> tabs = data_panel_tabs(tables, nplanes);

        // One op sink per table. The lane depends on the slot's kind, not the
        // plane index (a 3D axes' own objects use plane -1 too).
        const bool is3d = (cur3d != nullptr);
        auto sink_for = [&edit_box, idx, is3d, &st, &requests](const PlotDataTable& t,
                                                              unsigned long long seen) -> OpSink {
            // A bound object's cell edits go back to the host; its structural
            // edits (the controls are disabled) are dropped; the rest apply.
            if (st.is_bound(t.id)) {
                return [&edit_box, idx, is3d, &requests, id = t.id, plane_index = t.plane_index, seen](PlotDataOp op) {
                    if (const auto* c = std::get_if<PlotCellEdit>(&op)) {
                        requests.push_back({id, c->kind, c->column, c->element, c->value, plane_index});
                        return;
                    }
                    if (std::holds_alternative<PlotRowEdit>(op) || std::holds_alternative<MatrixLineEdit>(op))
                        return;
                    std::visit([plane_index, seen, is3d](auto& o) {
                        if (is3d) o.plane_index = plane_index;
                        o.seen = seen;
                    }, op);
                    if (is3d) edit_box.update3d(idx, [&](AxesEdit3D& e) { e.plot_ops.push_back(std::move(op)); });
                    else edit_box.update(idx, [&](AxesEdit& e) { e.plot_ops.push_back(std::move(op)); });
                };
            }
            if (!is3d)
                return [&edit_box, idx, seen](PlotDataOp op) {
                    std::visit([seen](auto& o) { o.seen = seen; }, op);
                    edit_box.update(idx, [&](AxesEdit& e) { e.plot_ops.push_back(std::move(op)); });
                };
            return [&edit_box, idx, plane_index = t.plane_index, seen](PlotDataOp op) {
                // The plane index and stamp are set here, in one place.
                std::visit([plane_index, seen](auto& o) {
                    o.plane_index = plane_index;
                    o.seen = seen;
                }, op);
                edit_box.update3d(idx, [&](AxesEdit3D& e) { e.plot_ops.push_back(std::move(op)); });
            };
        };

        // Include the slot in the ID stack so tabs don't leak across subplots.
        ImGui::PushID(idx);
        if (ImGui::BeginTabBar("##plots", ImGuiTabBarFlags_FittingPolicyScroll)) {
            for (const DataPanelTab& tb: tabs) {
                if (tb.table < 0) {
                    // "###plane": apart from an object labelled "P0", and keyed by
                    // the plane's id where it has one, so the open tab stays on
                    // its plane when one before it is removed.
                    const ObjectId pid = static_cast<std::size_t>(tb.plane) < cur3d->planes.size()
                                             ? cur3d->planes[static_cast<std::size_t>(tb.plane)].id : 0;
                    const std::string tab = "P" + std::to_string(tb.plane) + "###plane"
                                            + (pid != 0 ? "i" + std::to_string(pid)
                                                        : std::to_string(tb.plane));
                    if (ImGui::BeginTabItem(tab.c_str())) {
                        const auto objects = std::count_if(tables.begin(), tables.end(),
                                                           [&](const PlotDataTable& t) {
                                                               return t.plane_index == tb.plane;
                                                           });
                        draw_plane_tab(st, *cur3d, edit_box, idx, tb.plane,
                                       static_cast<int>(objects));
                        ImGui::EndTabItem();
                    }
                    continue;
                }
                const std::size_t i = static_cast<std::size_t>(tb.table);
                const PlotDataTable& t = tables[i];
                // A plane's objects are prefixed ("P1 heatmap 0") rather than
                // nested in a second tab bar.
                const std::string name = t.plane_index >= 0
                                             ? "P" + std::to_string(t.plane_index) + " " + t.label
                                             : t.label;
                // "###": the ID leaves the name out, so it survives a rename (with
                // "##" each keystroke in the Name field re-IDs the tab and its
                // widgets, dropping the field's focus). It is the object's id where
                // it has one, so the open tab follows its object when objects
                // before it go or move; else the table index.
                const std::string tab = name + "###"
                                        + (t.id != 0 ? "i" + std::to_string(t.id) : std::to_string(i));
                if (ImGui::BeginTabItem(tab.c_str())) {
                    if (!t.group.empty()) {
                        ImGui::TextDisabled("%s", t.group.c_str());
                        ImGui::Separator();
                    }
                    if (st.is_bound(t.id)) {
                        ImGui::TextColored(ImVec4(0.35f, 0.65f, 1.0f, 1.0f), "%s", st.bound_note.c_str());
                        ImGui::Separator();
                    }
                    // The snapshot's 3D object, where a block reads its data.
                    auto obj = [&](const auto& v) {
                        const std::size_t k = static_cast<std::size_t>(t.plot_index);
                        return cur3d && t.plot_index >= 0 && k < v.size() ? &v[k] : nullptr;
                    };
                    const OpSink sink = sink_for(t, t.data_stamp);
                    if (t.kind == PlotKind::Volume) {
                        draw_volume_tab(st, edit_box, idx, t.plot_index, *obj(cur3d->volumes));
                        ImGui::EndTabItem();
                        continue;
                    }
                    if (t.kind == PlotKind::Isosurface) {
                        draw_isosurface_tab(st, edit_box, idx, t.plot_index, *obj(cur3d->isosurfaces), sink);
                        ImGui::EndTabItem();
                        continue;
                    }
                    if (t.text) {
                        // A form, not a table.
                        draw_text_tab(st, edit_box, idx, is3d, t);
                        ImGui::EndTabItem();
                        continue;
                    }
                    // Appearance above the data (tables take the remaining height).
                    if (t.kind == PlotKind::Bar3D)
                        draw_bar3d_appearance(st, edit_box, idx, t.plot_index,
                                              cur3d ? obj(cur3d->bars3d) : nullptr, sink);
                    else if (t.kind == PlotKind::Surface)
                        draw_surface_appearance(st, edit_box, idx, t.plot_index,
                                                cur3d ? obj(cur3d->surfaces) : nullptr);
                    else if (t.kind == PlotKind::Scatter3D)
                        draw_scatter3d_appearance(st, edit_box, idx, t.plot_index,
                                                  cur3d ? obj(cur3d->scatter3d) : nullptr);
                    else if (t.kind == PlotKind::Line3D)
                        draw_line3d_appearance(st, edit_box, idx, t.plot_index,
                                               cur3d ? obj(cur3d->lines3d) : nullptr);
                    else if (t.kind == PlotKind::SurfaceTri)
                        draw_surface_tri_appearance(st, edit_box, idx, t.plot_index,
                                                    cur3d ? obj(cur3d->surface_tri) : nullptr);
                    else if (t.kind == PlotKind::IsosurfaceTet) {
                        const auto& p = *obj(cur3d->isosurface_tets);
                        // Level setters supersede slider edits, not point edits.
                        draw_isosurface_tab(st, edit_box, idx, t.plot_index, p, sink_for(t, p.levels_revision()));
                    } else if (t.kind == PlotKind::Quiver3D)
                        draw_quiver3d_appearance(st, edit_box, idx, t.plot_index,
                                                 cur3d ? obj(cur3d->quivers3d) : nullptr);
                    else {
                        // A 2D kind on an axes or a plane; the sheet carries its
                        // options.
                        const RenderSnapshot* sheet =
                                t.plane_index < 0
                                    ? cur2d
                                    : (cur3d && static_cast<std::size_t>(t.plane_index) < cur3d->planes.size()
                                           ? &cur3d->planes[static_cast<std::size_t>(t.plane_index)].sheet
                                           : nullptr);
                        if (sheet) draw_plot_appearance(st, *sheet, t, edit_box, idx, is3d, sink);
                    }
                    if (t.pie) {
                        draw_pie_form(st, edit_box, idx, is3d, t);
                        ImGui::EndTabItem();
                        continue;
                    }
                    if (t.circle || t.wedge || t.sloped_axline) {
                        // A form over the object's numbers, not a table.
                        if (t.sloped_axline) draw_axline_form(st, edit_box, idx, is3d, t);
                        else draw_shape_form(st, edit_box, idx, is3d, t);
                        ImGui::EndTabItem();
                        continue;
                    }
                    fmt = draw_table_format(st, fmt_buf, sizeof fmt_buf);
                    if (t.mesh || t.heatmap_tri) draw_mesh_topology(t);
                    if (t.is_grid())
                        draw_grid_table(t, fmt, idx, fsnap.data_generation, sink, st);
                    else if (t.heatmap)
                        draw_heatmap_grid(t, fmt, idx, fsnap.data_generation, sink, st);
                    else
                        draw_vector_table(t, fmt, idx, fsnap.data_generation, sink, st);
                    ImGui::EndTabItem();
                }
            }
            ImGui::EndTabBar();
        }
        ImGui::PopID();
        ImGui::PopID();
        return requests;
    }
} // namespace sextant
