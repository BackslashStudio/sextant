// The panels: Cosmetic's groups, duplicate ids, selection, tabs. Part of
// sextant_layout_test; see layout_test.h.
#include "layout_test.h"
#include "window_link.h"
#include "figure_impl.h"
#include "widgets/panel_widgets.h"
#include "style_file.h"
#include "plot_data_view.h"
#include "renderer/surface_tri.h"
#include <clocale>

namespace lt {
    // The Cosmetic panel in a null-backend ImGui frame: a 3D slot must seed the
    // scratch state from the 3D snapshot and not take the 2D path.
    void test_cosmetic_panel_3d() {
        std::printf("\n[3D: the Cosmetic panel]\n");

        using namespace sextant;

        FigureSnapshot fs;
        RenderSnapshot3D rs;
        rs.title = "Box";
        rs.ztitle = "counts";
        rs.zmin = -4.0;
        rs.zmax = 9.0;
        rs.zlim_auto = false;
        rs.camera.azimuth = 17.0;
        rs.camera.zoom = 1.5;
        rs.default_camera.azimuth = -60.0;
        rs.aspect = BoxAspect{2.0, 1.0, 1.0};
        // Two planes with different placements, to show per-plane seeding.
        rs.planes = two_plane_snapshot().planes;
        rs.planes[1].opts.alpha = 0.25f;
        rs.planes[1].opts.visible = false;
        // A bar grid and a surface with distinct appearance, to show per-object
        // seeding.
        {
            Bar3DPlot b = bar3d_grid();
            b.opts.color = {1.0f, 0.0f, 0.0f, 1.0f};
            b.opts.shading = 0.9f;
            rs.bars3d.push_back(std::move(b));
            SurfacePlot sp = ripple_surface();
            sp.opts.colormap = true;
            sp.opts.alpha = 0.4f;
            sp.opts.edges = true;
            rs.surfaces.push_back(std::move(sp));
        }
        fs.axes.push_back({{1, 1, 1}, std::move(rs)});
        fs.generation = fs.data_generation = 1;

        ImGuiContext* ctx = ImGui::CreateContext();
        ImGui::SetCurrentContext(ctx);
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(1280.0f, 900.0f);
        io.DeltaTime = 1.0f / 60.0f;
        io.IniFilename = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.Fonts->AddFontDefault();

        FigureWindowState st;
        FigureEditBox box;
        std::size_t vertices = 0;
        for (int f = 0; f < 3; ++f) {
            if (f == 1) {
                ++fs.generation;
                fs.shared_titles.x = std::string(254, 'a') + "\xe2\x88\x92";
                fs.shared_titles.y_opts.fontsize = 31;
            }
            ImGui::NewFrame();
            ImGui::SetNextWindowSize(ImVec2(420.0f, 820.0f));
            draw_cosmetic_window(fs, box, st);
            check(st.cosmetic.supxtitle.text == fs.shared_titles.x &&
                  st.cosmetic.supytitle.opts.fontsize == fs.shared_titles.y_opts.fontsize,
                  "panel reads complete shared titles after unstamped import");
            ImGui::Render();
            vertices = 0;
            const ImDrawData* dd = ImGui::GetDrawData();
            for (int n = 0; n < dd->CmdListsCount; ++n)
                vertices += static_cast<std::size_t>(dd->CmdLists[n]->VtxBuffer.Size);
        }

        check(vertices > 0, "3D panel: the panel draws for a 3D slot");
        check(st.cosmetic.synced_generation == st.selection.generation &&
              st.slot_view.synced_generation == st.selection.generation,
              "3D panel: the panel pulled its own fields and the shared slot view");
        check(st.slot_view.camera_local.azimuth == 17.0 && st.slot_view.camera_local.zoom == 1.5,
              "3D panel: the camera is seeded from the 3D snapshot, not left at its default");
        check(st.slot_view.zmin_local == -4.0 && st.slot_view.zmax_local == 9.0,
              "3D panel: so is the third axis, which the 2D sync has no field for");
        check(std::string(st.cosmetic.ztitle_buf) == "counts",
              "3D panel: and the z title");
        check(st.cosmetic.aspect_local.x == 2.0, "3D panel: and the box aspect");

        // The per-object rows are the Data panel's own state: drawing
        // Cosmetic alone leaves them to that panel's pull.
        check(st.data.planes_local.empty() && st.data.bars3d_local.empty() &&
              st.data.synced_generation == kNeverSynced,
              "3D panel: Cosmetic alone does not seed the Data panel's scratch");
        pull_data_panel(st.data, st.selection, *normalize_selection(st.selection, fs));

        // Plane rows seeded positionally (the planes differ in every field shown).
        check(st.data.planes_local.size() == 2, "3D panel: one Planes row per plane");
        check(st.data.planes_local[0].orient == PlaneOrientation::XY &&
              st.data.planes_local[0].offset == 0.25 &&
              st.data.planes_local[0].opts.visible && st.data.planes_local[0].opts.alpha == 1.0f,
              "3D panel: the first row seeded from the first plane");
        check(st.data.planes_local[1].orient == PlaneOrientation::YZ &&
              st.data.planes_local[1].offset == 0.5 &&
              !st.data.planes_local[1].opts.visible && st.data.planes_local[1].opts.alpha == 0.25f,
              "3D panel: and the second from the second, not from the first again");

        // Bar and surface rows, seeded the same way.
        check(st.data.bars3d_local.size() == 1 && st.data.surfaces_local.size() == 1,
              "3D panel: one Bars row per bar3d grid, one Surfaces row per surface");
        check(st.data.bars3d_local[0].color->r == 1.0f && st.data.bars3d_local[0].shading == 0.9f,
              "3D panel: the Bars row is seeded from its own grid's options");
        check(st.data.surfaces_local[0].colormap && st.data.surfaces_local[0].alpha == 0.4f &&
              st.data.surfaces_local[0].edges,
              "3D panel: and the Surfaces row from its own surface's");

        check(!box.load_and_clear().has_value(),
              "3D panel: drawing it without touching anything pushes no edit");

        // An appearance edit round-trips without overwriting `hint_labels` (the
        // panel's options copy may have stale labels).
        {
            FigureSnapshot target = fs;
            RenderSnapshot3D* t3 = target.axes[0].snap3d();
            t3->surfaces[0].opts.hint_labels.assign(t3->surfaces[0].count(), "kept");
            t3->bars3d[0].opts.hint_labels.assign(t3->bars3d[0].count(), "kept");

            AxesEdit3D e;
            SurfaceOptions so = t3->surfaces[0].opts;
            so.alpha = 0.15f;
            so.hint_labels.clear(); // as a stale panel copy would be
            e.surfaces.push_back({0, so});
            Bar3DOptions bo = t3->bars3d[0].opts;
            bo.shading = 0.1f;
            bo.hint_labels.clear();
            e.bars3d.push_back({0, bo});

            // The same function both threads apply (figure_edits.h).
            apply_axes3d_edit(*t3, e);

            check(t3->surfaces[0].opts.alpha == 0.15f && t3->bars3d[0].opts.shading == 0.1f,
                  "3D panel: an appearance edit reaches the object it names");
            check(t3->surfaces[0].opts.hint_labels.size() == t3->surfaces[0].count() &&
                  t3->bars3d[0].opts.hint_labels.size() == t3->bars3d[0].count(),
                  "3D panel: and leaves hint_labels alone, because those are data and this lane is not");
        }

        // Limit fields show the resolved limits for axes on auto (the declared
        // ones stay 0..1), read from the plot view's PlotViewInfo; filled by
        // hand here since no frame runs.
        st.plot_info.resolved.clear();
        st.plot_info.resolved.push_back({1, true, 400.0, 600.0, -1.5, 1.5, 0.0, 21.0});
        // Force a re-seed, as a slot change would.
        st.cosmetic.synced_generation = st.slot_view.synced_generation = kNeverSynced;
        for (int f = 0; f < 2; ++f) {
            ImGui::NewFrame();
            ImGui::SetNextWindowSize(ImVec2(420.0f, 820.0f));
            draw_cosmetic_window(fs, box, st);
            ImGui::Render();
        }
        check(st.slot_view.xmin_local == 400.0 && st.slot_view.xmax_local == 600.0,
              "3D panel: an automatic axis shows the limits it resolved to, not its declared ones");
        check(st.slot_view.ymin_local == -1.5 && st.slot_view.ymax_local == 1.5,
              "3D panel: on every automatic axis");

        // ...and only for auto axes: explicit z limits must show as declared.
        check(st.slot_view.zmin_local == -4.0 && st.slot_view.zmax_local == 9.0,
              "3D panel: while an axis with explicit limits keeps them");

        ImGui::DestroyContext(ctx);
        ImGui::SetCurrentContext(nullptr);
    }

    // The Cosmetic panel's groups are CollapsingHeaders: each opened alone draws
    // more than all closed, and the old section names (now SeparatorText
    // sub-headings) change nothing when "opened". Shared by 2D and 3D: `tag`
    // prefixes check names, `groups` must open onto contents, `old` must not be
    // headers.
    void check_cosmetic_groups(const sextant::FigureSnapshot& fs, const char* tag,
                               std::initializer_list<const char *> groups,
                               std::initializer_list<const char *> old) {
        using namespace sextant;

        ImGuiContext* ctx = ImGui::CreateContext();
        ImGui::SetCurrentContext(ctx);
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(470.0f, 3040.0f);
        io.DeltaTime = 1.0f / 60.0f;
        io.IniFilename = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.Fonts->AddFontDefault();

        FigureWindowState st;
        FigureEditBox box;
        auto frame = [&] {
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            // Tall enough that no group's contents are clipped.
            ImGui::SetNextWindowSize(ImVec2(430.0f, 3000.0f));
            draw_cosmetic_window(fs, box, st);
            ImGui::Render();
            return ImGui::GetDrawData()->TotalVtxCount;
        };
        frame();
        frame();

        char name[160];
        auto label = [&](const char* what) {
            std::snprintf(name, sizeof(name), "%s groups: %s", tag, what);
            return name;
        };
        ImGuiWindow* w = ImGui::FindWindowByName("Cosmetic");
        check(w != nullptr, label("the panel window is called Cosmetic"));
        // All names closed, then `name` alone open (in the window's storage).
        auto only = [&](const char* group) {
            for (const char* g: groups) w->StateStorage.SetInt(panel_item_id(w, st.figure_id, g, st.selection.key()), 0);
            for (const char* o: old) w->StateStorage.SetInt(panel_item_id(w, st.figure_id, o, st.selection.key()), 0);
            if (group) w->StateStorage.SetInt(panel_item_id(w, st.figure_id, group, st.selection.key()), 1);
            frame();
            return frame();
        };

        if (w) {
            const int closed = only(nullptr);
            bool groups_open = true;
            for (const char* g: groups)
                if (only(g) <= closed) {
                    groups_open = false;
                    std::printf("    group \"%s\" drew nothing when opened\n", g);
                }
            check(groups_open, label("each group is a header over contents"));

            bool old_gone = true;
            for (const char* o: old)
                if (only(o) != closed) {
                    old_gone = false;
                    std::printf("    \"%s\" is still a header of its own\n", o);
                }
            check(old_gone, label("and none of the old section names is a header any more"));
        }

        ImGui::DestroyContext(ctx);
        ImGui::SetCurrentContext(nullptr);
    }

    void test_cosmetic_groups_3d() {
        std::printf("\n[3D Cosmetic panel: five groups]\n");

        using namespace sextant;

        FigureSnapshot fs;
        RenderSnapshot3D r;
        r.title = "Box";
        r.xtitle = "x";
        r.ytitle = "y";
        r.ztitle = "z";
        fs.axes.push_back({{1, 1, 1}, std::move(r)});
        fs.generation = fs.data_generation = 1;

        // "Legend & colorbar" is shared with 2D; "Legend" and "Colorbar" are
        // sub-headings.
        check_cosmetic_groups(fs, "3D", {
                                  "View", "Figure", "Axis", "Ticks",
                                  "Legend & colorbar"
                              },
                              {
                                  "Camera", "Box", "Text", "Limits", "Layout",
                                  "Ticks & labels", "Grid", "Axis frame",
                                  "Legend", "Colorbar"
                              });
    }

    // The 2D panel's groups: the 3D ones minus View, plus Legend & colorbar.
    void test_cosmetic_groups_2d() {
        std::printf("\n[2D Cosmetic panel: four groups]\n");

        const auto fs = one_line_snapshot({0.0, 1.0, 2.0}, {0.0, 1.0, 4.0});
        check_cosmetic_groups(fs, "2D", {"Figure", "Axis", "Ticks", "Legend & colorbar"},
                              {
                                  "Text", "Layout", "Limits", "Ticks & labels",
                                  "Grid", "Axis frame", "Legend", "Colorbar"
                              });
    }

    // Duplicate ImGui ids (two items sharing one activate together). ImGui reports
    // a conflict only for the hovered item, and closed headers submit nothing, so
    // open every section and sweep the cursor down the panel. Two frames per
    // position: the count is gathered in one frame and read in the next.
    IdConflictScan scan_panel_for_id_conflicts(
        const sextant::FigureSnapshot& fsnap,
        void (*draw)(const sextant::FigureSnapshot&, sextant::FigureEditBox&, sextant::FigureWindowState&),
        const char* window_name,
        std::initializer_list<const char *> sections) {
        // Tall enough to submit every section (clipped items aren't checked).
        constexpr float W = 430.0f, H = 3000.0f;

        ImGuiContext* ctx = ImGui::CreateContext();
        ImGui::SetCurrentContext(ctx);
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(W + 40.0f, H + 40.0f);
        io.DeltaTime = 1.0f / 60.0f;
        io.IniFilename = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.ConfigDebugHighlightIdConflicts = true;
        io.Fonts->AddFontDefault();

        sextant::FigureWindowState st;
        sextant::FigureEditBox box;

        auto frame = [&] {
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(ImVec2(W, H));
            draw(fsnap, box, st);
            ImGui::Render();
        };

        // Settle, then open every section (closed ones hide their widgets).
        frame();
        frame();
        // Written into the window's storage (TreeNodeSetOpen() needs a current
        // window, which is null between frames).
        if (ImGuiWindow* w = ImGui::FindWindowByName(window_name))
            for (const char* s: sections)
                w->StateStorage.SetInt(panel_item_id(w, st.figure_id, s, st.selection.key()), 1);

        IdConflictScan out;
        for (float y = 2.0f; y < H; y += 3.0f) {
            io.MousePos = ImVec2(W * 0.5f, y);
            frame();
            frame();
            ++out.probes;
            const ImGuiID id = ImGui::GetCurrentContext()->DebugDrawIdConflictsId;
            if (id != 0) {
                ++out.conflicts;
                if (out.first == 0) out.first = id;
            }
        }

        ImGui::DestroyContext(ctx);
        ImGui::SetCurrentContext(nullptr);
        return out;
    }

    void test_panel_id_conflicts() {
        std::printf("\n[Cosmetic panel: no duplicate widget ids]\n");

        using namespace sextant;

        // Every group of both panels, listed explicitly so a new one without a
        // line here is noticed.
        const std::initializer_list<const char *> sections = {
            "View", "Figure", "Axis", "Ticks", "Secondary X (top)", "Secondary Y (right)", "Legend & colorbar",
        };

        FigureSnapshot fs3;
        RenderSnapshot3D r3;
        r3.title = "Box";
        r3.xtitle = "x";
        r3.ytitle = "y";
        r3.ztitle = "z";
        // Two planes, so per-plane rows (e.g. two "Visible" checkboxes) are
        // covered.
        r3.planes = two_plane_snapshot().planes;
        fs3.axes.push_back({{1, 1, 1}, std::move(r3)});
        fs3.generation = fs3.data_generation = 1;

        const IdConflictScan s3 = scan_panel_for_id_conflicts(
            fs3, &draw_cosmetic_window, "Cosmetic", sections);
        check(s3.conflicts == 0,
              "3D panel: no two widgets share an id (a checkbox labelled like its own header would)");
        if (s3.conflicts)
            std::printf("    3D: %d of %d cursor positions reported a conflict, first id %u\n",
                        s3.conflicts, s3.probes, static_cast<unsigned>(s3.first));

        // The 2D panel through the same scan, including both secondary edges.
        auto fs2 = one_line_snapshot({0.0, 1.0, 2.0}, {0.0, 1.0, 4.0});
        for (bool x : {true, false})
            fs2.axes[0].snap2d()->secondary.emplace_back(AxisTransform::affine(2, 1), x, true);
        const IdConflictScan s2 = scan_panel_for_id_conflicts(
            fs2, &draw_cosmetic_window, "Cosmetic", sections);
        check(s2.conflicts == 0, "2D panel: likewise");
        if (s2.conflicts)
            std::printf("    2D: %d of %d cursor positions reported a conflict, first id %u\n",
                        s2.conflicts, s2.probes, static_cast<unsigned>(s2.first));

        // Every per-axis override set, so each swatch and drag
        // submits its "Follow ..." menu, including the host spine rows.
        {
            const auto set_all = [](AxesStyle& s) {
                s.xtick_color = s.ytick_color = s.ztick_color = Color::Red;
                s.xlabel_color = s.ylabel_color = s.zlabel_color = Color::Blue;
                s.xtick_length = s.ytick_length = s.ztick_length = 6.0f;
                s.xtick_linewidth = s.ytick_linewidth = s.ztick_linewidth = 2.0f;
                s.minor_xtick_length = s.minor_ytick_length = 3.0f;
                s.xlabel_fontsize = s.ylabel_fontsize = s.zlabel_fontsize = 12.0f;
                s.spines.bottom.color = s.spines.top.color = Color::Green;
                s.spines.left.color = s.spines.right.color = Color::Purple;
            };
            auto fo = one_line_snapshot({0.0, 1.0, 2.0}, {0.0, 1.0, 4.0});
            set_all(fo.axes[0].snap2d()->axes_style);
            fo.axes[0].slot.twin_x = -2;
            fo.axes[0].slot.twin_y = -3;
            fo.axes[0].twins.push_back({kLayerTwinX, *fo.axes[0].snap2d()});
            fo.axes[0].twins.push_back({kLayerTwinY, *fo.axes[0].snap2d()});
            const IdConflictScan so = scan_panel_for_id_conflicts(fo, &draw_cosmetic_window, "Cosmetic", sections);
            check(so.conflicts == 0, "2D panel: with every per-axis and spine override set");
            if (so.conflicts)
                std::printf("    2D overrides: %d of %d cursor positions reported a conflict, first id %u\n",
                            so.conflicts, so.probes, static_cast<unsigned>(so.first));

            FigureSnapshot f3o = fs3;
            set_all(f3o.axes[0].snap3d()->axes_style);
            const IdConflictScan s3o = scan_panel_for_id_conflicts(f3o, &draw_cosmetic_window, "Cosmetic", sections);
            check(s3o.conflicts == 0, "3D panel: likewise with every override set");
            if (s3o.conflicts)
                std::printf("    3D overrides: %d of %d cursor positions reported a conflict, first id %u\n",
                            s3o.conflicts, s3o.probes, static_cast<unsigned>(s3o.first));
        }

        // A right-click on a set override opens its own "Follow ..." menu. A
        // ColorEdit4 leaves no item id behind (it ends in a group), so a menu
        // keyed on the last item gave every swatch one popup, id 0, holding
        // every swatch's item at once.
        {
            ImGuiContext* ictx = ImGui::CreateContext();
            ImGui::SetCurrentContext(ictx);
            ImGuiIO& io = ImGui::GetIO();
            io.DisplaySize = ImVec2(400.0f, 300.0f);
            io.DeltaTime = 1.0f / 60.0f;
            io.IniFilename = nullptr;
            io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
            io.Fonts->AddFontDefault();
            std::optional<Color> a = Color::Red, b = Color::Blue;
            std::optional<float> f = 3.0f;
            ImVec2 at{};
            ImGuiID menu_a = 0, menu_b = 0, menu_f = 0;
            const auto frame = [&] {
                ImGui::NewFrame();
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
                ImGui::SetNextWindowSize(ImVec2(400.0f, 300.0f));
                ImGui::Begin("overrides", nullptr, ImGuiWindowFlags_NoDecoration);
                ImGui::PushID(0);
                override_color("##own", a, Color::Black);
                at = ImGui::GetItemRectMin();
                menu_a = ImGui::GetID("##own##follow");
                ImGui::PopID();
                ImGui::PushID(1);
                override_color("##own", b, Color::Black, "the frame");
                menu_b = ImGui::GetID("##own##follow");
                override_float("##len", f, 1.0f, 0.0f, 10.0f, 0.1f, "%.1f");
                menu_f = ImGui::GetID("##len##follow");
                ImGui::PopID();
                ImGui::End();
                ImGui::Render();
            };
            frame();
            io.AddMousePosEvent(at.x + 3.0f, at.y + 3.0f);
            frame();
            io.AddMouseButtonEvent(1, true);
            frame();
            io.AddMouseButtonEvent(1, false);
            frame();
            const bool own = ImGui::IsPopupOpen(menu_a, 0);
            const bool others = ImGui::IsPopupOpen(menu_b, 0) || ImGui::IsPopupOpen(menu_f, 0);
            const int open = ImGui::GetCurrentContext()->OpenPopupStack.Size;
            ImGui::DestroyContext(ictx);
            ImGui::SetCurrentContext(nullptr);
            check(own && !others && open == 1,
                  "overrides: a right-click opens that swatch's own Follow menu, no other");
        }

        // The Data panel over two planes that each hold a "line 0" (the "P0 "/
        // "P1 " prefixes and "##i" must keep tabs distinct).
        const IdConflictScan sd = scan_panel_for_id_conflicts(
            fs3, &draw_data_window, "Data", {});
        check(sd.conflicts == 0,
              "Data panel: two planes holding objects of the same name keep distinct ids");
        if (sd.conflicts)
            std::printf("    Data: %d of %d cursor positions reported a conflict, first id %u\n",
                        sd.conflicts, sd.probes, static_cast<unsigned>(sd.first));

        // With a bar3d grid selected: the grid table's frozen header rows and
        // gutter coordinates.
        FigureSnapshot fsb = fs3;
        fsb.axes[0].snap3d()->bars3d.push_back(bar3d_grid());
        const IdConflictScan sb = scan_panel_for_id_conflicts(
            fsb, &draw_data_window, "Data", {});
        check(sb.conflicts == 0,
              "Data panel: and a bar3d grid's own table, whose gutter and header rows are "
              "all new ids");
        if (sb.conflicts)
            std::printf("    bar3d: %d of %d cursor positions reported a conflict, first id %u\n",
                        sb.conflicts, sb.probes, static_cast<unsigned>(sb.first));

        // A surface alone, so its Appearance block is drawn.
        FigureSnapshot fss; {
            RenderSnapshot3D r;
            r.surfaces.push_back(ripple_surface());
            fss.axes.push_back({{1, 1, 1}, std::move(r)});
            fss.generation = fss.data_generation = 1;
        }
        const IdConflictScan ss = scan_panel_for_id_conflicts(
            fss, &draw_data_window, "Data", {});
        check(ss.conflicts == 0,
              "Data panel: and a surface's tab, with its Appearance block above the table");
        if (ss.conflicts)
            std::printf("    surface: %d of %d cursor positions reported a conflict, first id %u\n",
                        ss.conflicts, ss.probes, static_cast<unsigned>(ss.first));

        // A text tab: an annotation with an outlined box and its own
        // arrow colour, so every row of the form is drawn; in 2D and in 3D.
        {
            TextPlot tp;
            tp.content.text = "peak\nhere";
            tp.content.x = 1.0;
            tp.content.y = Pos::fraction(0.5);
            tp.content.arrow = true;
            tp.content.px = 2.0;
            tp.content.py = 3.0;
            tp.opts.text.edge_linewidth = 1.0f;
            tp.opts.text.edgecolor = Color::Red;
            tp.opts.arrow.color = Color::Blue;
            tp.id = 7;
            FigureSnapshot fst;
            RenderSnapshot r;
            r.texts.push_back(tp);
            fst.axes.push_back({{1, 1, 1}, std::move(r)});
            fst.generation = fst.data_generation = 1;
            const IdConflictScan st2 = scan_panel_for_id_conflicts(fst, &draw_data_window, "Data", {});
            FigureSnapshot fst3;
            RenderSnapshot3D r3t;
            tp.content.y = 0.5;
            tp.content.z = 0.5;
            tp.content.dx = 30.0;
            r3t.texts.push_back(tp);
            fst3.axes.push_back({{1, 1, 1}, std::move(r3t)});
            fst3.generation = fst3.data_generation = 1;
            const IdConflictScan st3 = scan_panel_for_id_conflicts(fst3, &draw_data_window, "Data", {});
            check(st2.conflicts == 0 && st3.conflicts == 0 && st2.probes > 0 && st3.probes > 0,
                  "Data panel: a text's tab (string, placement, box, arrow) in 2D and 3D");
            if (st2.conflicts || st3.conflicts)
                std::printf("    text: %d / %d conflicts, first id %u / %u\n", st2.conflicts, st3.conflicts,
                            static_cast<unsigned>(st2.first), static_cast<unsigned>(st3.first));
        }

        // A path alone, so its Appearance block is drawn and swept.
        FigureSnapshot fsl; {
            RenderSnapshot3D r;
            Line3DPlot l;
            l.x = std::vector<double>{0.0, 1.0, 2.0};
            l.y = std::vector<double>{0.0, 2.0, 1.0};
            l.z = std::vector<double>{0.0, 1.0, 3.0};
            l.colors = std::vector<double>{1.0, 2.0, 3.0}; // so vmin/vmax are drawn
            // Cap and box data, so every error-bar row is drawn.
            l.err.cap_lo[2] = std::vector<double>{0.1, 0.2, 0.3};
            l.err.box_lo[2] = std::vector<double>{0.1, 0.2, 0.3};
            r.lines3d.push_back(std::move(l));
            fsl.axes.push_back({{1, 1, 1}, std::move(r)});
            fsl.generation = fsl.data_generation = 1;
        }
        const IdConflictScan sl = scan_panel_for_id_conflicts(
            fsl, &draw_data_window, "Data", {});
        check(sl.conflicts == 0,
              "Data panel: and a path's tab, whose Appearance block is a stroke's controls "
              "rather than a marker's");
        if (sl.conflicts)
            std::printf("    line3d: %d of %d cursor positions reported a conflict, first id %u\n",
                        sl.conflicts, sl.probes, static_cast<unsigned>(sl.first));

        // Each 2D kind alone on a 2D axes, so its tab is selected and its whole
        // Appearance block is drawn: error bars with cap and box data, and for a
        // heatmap two contour levels (the level list is a table of its own).
        {
            const std::vector<double> x{0.0, 1.0, 2.0}, y{0.0, 1.0, 4.0}, e{0.1, 0.2, 0.3};
            ErrorBarStore err;
            err.y_cap_lo = e;
            err.y_box_lo = e;
            auto scan_2d = [&](const char* kind, auto add) {
                FigureSnapshot fk;
                RenderSnapshot r;
                add(r);
                fk.axes.push_back({{1, 1, 1}, std::move(r)});
                fk.generation = fk.data_generation = 1;
                const IdConflictScan sk = scan_panel_for_id_conflicts(
                    fk, &draw_data_window, "Data", {});
                check(sk.conflicts == 0,
                      (std::string("Data panel: and a 2D ") + kind
                       + "'s tab, with every Appearance control drawn").c_str());
                if (sk.conflicts)
                    std::printf("    %s: %d of %d cursor positions reported a conflict, first id %u\n",
                                kind, sk.conflicts, sk.probes, static_cast<unsigned>(sk.first));
            };
            scan_2d("line", [&](RenderSnapshot& r) {
                LinePlot p; p.x = x; p.y = y; p.err = err; r.lines.push_back(std::move(p));
            });
            scan_2d("scatter", [&](RenderSnapshot& r) {
                ScatterPlot p; p.x = x; p.y = y; p.err = err; r.scatters.push_back(std::move(p));
            });
            scan_2d("bar", [&](RenderSnapshot& r) {
                BarPlot p; p.centers = x; p.heights = y; p.err = err; r.bars.push_back(std::move(p));
            });
            scan_2d("scatter_z", [&](RenderSnapshot& r) {
                ScatterZPlot p; p.x = x; p.y = y; p.z = y; p.err = err;
                r.scatter_z.push_back(std::move(p));
            });
            scan_2d("heatmap", [&](RenderSnapshot& r) {
                HeatmapPlot p;
                p.data = std::vector<float>{0.0f, 1.0f, 2.0f, 3.0f};
                p.rows = p.cols = 2;
                p.opts.contours = {0.5, 1.5};
                p.opts.contour_labels = true;
                r.heatmaps.push_back(std::move(p));
            });
        }

        std::printf("  swept %d cursor positions per panel\n", s3.probes);
    }

    // Two figures' Cosmetic panels in one window, as an app with two graphs and
    // a docked inspector per graph would put them (scan_panel_for_id_conflicts()
    // shape). `same_id` draws both under one id: the positive control.
    void draw_two_cosmetics(const sextant::FigureSnapshot& fs, sextant::FigureEditBox& box,
                            sextant::FigureWindowState& st, bool same_id) {
        static sextant::FigureWindowState other;   // the second figure's state
        other.figure_id = same_id ? st.figure_id : st.figure_id + 1;
        sextant::FigureContext a = panel_ctx(fs, box, st);
        sextant::FigureContext b = panel_ctx(fs, box, other);
        ImGui::Begin("Cosmetic", nullptr, ImGuiWindowFlags_NoCollapse);
        sextant::push_figure_id(a.figure_id);
        sextant::draw_cosmetic_panel(a, st.cosmetic);
        ImGui::PopID();
        sextant::push_figure_id(b.figure_id);
        sextant::draw_cosmetic_panel(b, other.cosmetic);
        ImGui::PopID();
        ImGui::End();
    }
    void draw_two_cosmetics_own_ids(const sextant::FigureSnapshot& fs, sextant::FigureEditBox& box,
                                    sextant::FigureWindowState& st) {
        draw_two_cosmetics(fs, box, st, false);
    }
    void draw_two_cosmetics_one_id(const sextant::FigureSnapshot& fs, sextant::FigureEditBox& box,
                                   sextant::FigureWindowState& st) {
        draw_two_cosmetics(fs, box, st, true);
    }

    // the components draw into the caller's window under the figure's
    // id, take host-owned state, and re-seed by pulling the Selection generation.
    void test_figure_context() {
        std::printf("\n[FigureContext: host-owned state, per-state pulls, figure ids]\n");

        using namespace sextant;

        // Slot 1 is 2D, slot 2 is 3D with a distinct camera and title.
        FigureSnapshot fs = one_line_snapshot({0.0, 1.0, 2.0}, {0.0, 1.0, 4.0});
        fs.axes[0].slot = AxesSlot{1, 2, 1};
        fs.axes[0].snap2d()->title = "flat";
        {
            RenderSnapshot3D rs;
            rs.title = "box";
            rs.camera.azimuth = 71.0;
            rs.camera_stamp = 3;
            fs.axes.push_back({AxesSlot{1, 2, 2, 0, 2}, std::move(rs)});
        }
        fs.generation = fs.data_generation = 1;

        // ---- With no panel drawn at all (both inspectors hidden), a slot change
        // still re-seeds the slot view before navigation writes it.
        {
            Selection sel;
            SlotViewState sv;
            FigureEditBox box;
            FigureContext ctx{ fs, box, sel, sv, nullptr, 1 };
            check(slot_view(ctx).synced_generation == sel.generation,
                  "hidden panels: the slot view seeds on its first access");
            sel.select(2);   // a click, or the menu
            Camera3D cam = slot_view(ctx).camera_local;
            check(cam.azimuth == 71.0,
                  "hidden panels: after a slot change, an orbit starts from the new slot's camera");
            slot_view(ctx).camera_local = orbit_camera(cam, 10.0f, 0.0f);   // the drag
            const double dragged = slot_view(ctx).camera_local.azimuth;
            check(dragged != 71.0, "hidden panels: and the drag is kept across accesses");
            fs.axes[1].snap3d()->camera.azimuth = 5.0;
            fs.axes[1].snap3d()->camera_stamp = 4;
            check(slot_view(ctx).camera_local.azimuth == 5.0,
                  "hidden panels: a camera the program set since is followed on the next access");
            fs.axes[1].snap3d()->camera.azimuth = 71.0;
            fs.axes[1].snap3d()->camera_stamp = 3;
        }

        ImGuiContext* ictx = ImGui::CreateContext();
        ImGui::SetCurrentContext(ictx);
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(1280.0f, 900.0f);
        io.DeltaTime = 1.0f / 60.0f;
        io.IniFilename = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.Fonts->AddFontDefault();

        // ---- The inspector with state no FigureWindowState holds: a host's own.
        {
            Selection sel;
            SlotViewState sv;
            CosmeticState cosmetic;
            FigureEditBox box;
            FigureContext ctx{ fs, box, sel, sv, nullptr, 42 };
            auto draw = [&] {
                ImGui::NewFrame();
                ImGui::SetNextWindowSize(ImVec2(420.0f, 820.0f));
                ImGui::Begin("Host inspector");
                push_figure_id(ctx.figure_id);
                draw_cosmetic_panel(ctx, cosmetic);
                ImGui::PopID();
                ImGui::End();
                ImGui::Render();
            };
            draw();
            check(std::string(cosmetic.title_buf) == "flat" &&
                  cosmetic.synced_generation == sel.generation,
                  "host state: a standalone CosmeticState seeds from the selected slot");
            sel.select(2);
            check(std::string(cosmetic.title_buf) == "flat",
                  "host state: a selection change alone touches no inspector state");
            draw();
            check(std::string(cosmetic.title_buf) == "box" &&
                  cosmetic.synced_generation == sel.generation &&
                  sv.camera_local.azimuth == 71.0,
                  "host state: its next draw re-seeds it, and the shared slot view, from the new slot");
            ImGuiWindow* w = ImGui::FindWindowByName("Host inspector");
            check(w != nullptr, "host state: the inspector drew into the host's own window");
        }
        ImGui::DestroyContext(ictx);

        // ---- Two figures in one window: their own ids keep every widget apart.
        const std::initializer_list<const char *> sections = {
            "View", "Figure", "Axis", "Ticks", "Legend & colorbar",
        };
        const auto fs2 = one_line_snapshot({0.0, 1.0, 2.0}, {0.0, 1.0, 4.0});
        const IdConflictScan own = scan_panel_for_id_conflicts(
            fs2, &draw_two_cosmetics_own_ids, "Cosmetic", sections);
        check(own.conflicts == 0,
              "figure ids: two figures' Cosmetic panels in one window share no widget id");
        if (own.conflicts)
            std::printf("    %d of %d cursor positions reported a conflict, first id %u\n",
                        own.conflicts, own.probes, static_cast<unsigned>(own.first));
        const IdConflictScan one = scan_panel_for_id_conflicts(
            fs2, &draw_two_cosmetics_one_id, "Cosmetic", sections);
        check(one.conflicts > 0,
              "figure ids: (control) drawn under one id, the scan does report conflicts");
    }

    // Click-to-select and the navigation gate, driven through
    // update_plot_selection() frame by frame (no window, no ImGui).
    void test_subplot_selection() {
        std::printf("\n[subplot selection: menu combo + click-to-select]\n");

        using namespace sextant;

        // Slot 1 is 2D, slot 2 is 3D with a distinct camera, so wrong seeding shows.
        FigureSnapshot fs = one_line_snapshot({0.0, 1.0, 2.0}, {0.0, 1.0, 4.0});
        fs.axes[0].slot = AxesSlot{1, 2, 1}; {
            RenderSnapshot3D rs;
            rs.title = "box";
            rs.camera.azimuth = 71.0;
            rs.camera.zoom = 2.5;
            rs.default_camera = rs.camera;
            fs.axes.push_back({AxesSlot{1, 2, 2, 0, 2}, std::move(rs)});
        }

        // ---- The cell rect contains the frame.
        const FigureLayout fl = compute_figure_layout(fs, 800, 400);
        check(fl.cells.size() == 2, "select: one cell per axes");
        std::vector<AxesLayout> layout;
        for (const CellLayout& c: fl.cells) {
            const PlotRect& r = c.cell;
            check(c.frame.x >= r.x && c.frame.y >= r.y &&
                  c.frame.x + c.frame.w <= r.x + r.w + 1e-3f &&
                  c.frame.y + c.frame.h <= r.y + r.h + 1e-3f,
                  "select: the frame lies inside the cell it was carved from");
            layout.push_back({
                c.slot, c.tr,
                c.box3d ? std::optional<Projector3D>(c.box3d->proj) : std::nullopt,
                c.cell
            });
        }
        check(layout[0].cell.x + layout[0].cell.w <= layout[1].cell.x,
              "select: the two cells of a 1x2 grid do not overlap");

        const PlotRect c1 = layout[0].cell, c2 = layout[1].cell;
        // Inside the cell but outside the frame (tick label/title area) still
        // counts.
        const float in1x = c1.x + 2.0f, in1y = c1.y + 2.0f;
        const float in2x = c2.x + c2.w - 2.0f, in2y = c2.y + c2.h - 2.0f;
        check(find_cell_at(layout, in1x, in1y) == &layout[0] &&
              find_cell_at(layout, in2x, in2y) == &layout[1],
              "select: a point in a cell's decorations finds that cell, not just its frame");
        check(find_cell_at(layout, c1.x - 1.0f, in1y) == nullptr &&
              find_cell_at(layout, in1x, c1.y + c1.h + 1.0f) == nullptr,
              "select: a margin belongs to no cell");

        // Cells never overlap (spans are checked in test_subplot_spans()).

        FigureWindowState st;
        auto frame = [&](float x, float y, auto&& set) {
            PlotPointer in;
            in.x = x;
            in.y = y;
            in.hovered = true;
            set(in);
            return update_plot_selection(st.selection, st.plot, fs, layout, in);
        };
        auto idle = [](PlotPointer&) {
        };
        auto press = [](PlotPointer& p) { p.pressed = p.active = true; };
        auto dpress = [](PlotPointer& p) { p.pressed = p.active = p.double_clicked = true; };
        auto hold = [](PlotPointer& p) { p.active = true; };
        auto release = [](PlotPointer& p) { p.released = true; };
        auto drop = [](PlotPointer& p) { p.released = p.dragged = true; };

        // ---- The first frame normalizes the selection with no panel drawn, and the
        // slot view seeds on its first pull (what navigation does before a write).
        frame(in1x, in1y, idle);
        check(st.selection.slot == 1, "select: the selection is normalized before any panel draws");
        check(pulled_slot_view(fs, st).synced_generation == st.selection.generation,
              "select: and the slot view seeds on its first pull, with no panel drawn");

        // Removing the captured axes must retire both pan and box zoom,
        // whether selection falls to the other slot or a same-position replacement.
        // Navigation also moves unselected twins: replace each with the host still selected.
        for (int layer : {0, kLayerTwinX, kLayerTwinY}) for (bool box : {false, true}) {
            auto before = fs;
            auto& slot = before.axes.front().slot;
            if (layer == kLayerTwinX) slot.twin_x = -2;
            if (layer == kLayerTwinY) slot.twin_y = -2;
            Selection sel;
            PlotViewState pv;
            pv.navigate_enabled = true;
            PlotPointer input;
            input.x = in1x;
            input.y = in1y;
            input.pressed = input.active = true;
            input.shift = box;
            auto capture = update_plot_selection(sel, pv, before, layout, input);
            check(box ? capture.box : capture.drag, "select: capture on the original cell");
            input.pressed = false;
            const auto held = update_plot_selection(sel, pv, before, layout, input);
            check(box ? held.box : held.drag, "select: unchanged layers keep the gesture");
            auto after = before;
            if (layer == kLayerTwinX) after.axes.front().slot.twin_x = -3;
            else if (layer == kLayerTwinY) after.axes.front().slot.twin_y = -3;
            else if (box) after.axes.front().slot.cell_id = 3;
            else after.axes.erase(after.axes.begin());
            const auto move = update_plot_selection(sel, pv, after, layout, input);
            input.active = false;
            input.released = input.dragged = true;
            const auto end = update_plot_selection(sel, pv, after, layout, input);
            check(!move.drag && !move.box && !end.box_done && sel.slot == (layer ? 1 : box ? 3 : 2),
                  "select: a gesture cannot outlive its target");
        }

        // ---- Hovering the other cell lets nothing through to navigation.
        PlotNavGate g = frame(in2x, in2y, idle);
        check(!g.wheel && !g.keys, "select: the wheel and keys ignore an unselected cell");
        g = frame(in1x, in1y, idle);
        check(g.wheel && g.keys, "select: and act over the selected one, decorations included");

        // ---- A drag starting on an unselected cell neither navigates nor selects.
        g = frame(in2x, in2y, press);
        check(!g.drag && st.selection.slot == 1,
              "select: a press on an unselected cell does not select it yet");
        g = frame(in2x - 30.0f, in2y, hold);
        check(!g.drag, "select: nor does the drag after it navigate anything");
        frame(in2x - 30.0f, in2y, drop);
        check(st.selection.slot == 1, "select: and ending a drag is not a click");

        // ---- Pressed on one cell, released on the other: nothing.
        frame(in2x, in2y, press);
        frame(in1x, in1y, release);
        check(st.selection.slot == 1,
              "select: a press released over a different cell selects neither");

        // ---- A click selects on release and re-seeds (the 3D camera).
        frame(in2x, in2y, press);
        check(st.selection.slot == 1, "select: still not on the press");
        frame(in2x, in2y, release);
        check(st.selection.slot == 2, "select: a click selects on its release");
        {
            const SlotViewState& sv = pulled_slot_view(fs, st);
            check(sv.camera_local.azimuth == 71.0 && sv.camera_local.zoom == 2.5,
                  "select: and the camera navigation starts from is the new slot's own");
        }

        // ---- The double-click completing a selecting click doesn't reset...
        g = frame(in2x, in2y, dpress);
        check(!g.reset, "select: a double-click whose first click selected does not reset");
        check(g.drag, "select: but the cell is selected now, so the press may navigate");
        frame(in2x, in2y, release);

        // ...but one on an already-selected cell does.
        frame(in2x, in2y, press);
        frame(in2x, in2y, release);
        g = frame(in2x, in2y, dpress);
        check(g.reset, "select: a double-click on the already-selected cell resets it");
        frame(in2x, in2y, release);

        // ---- A drag on the selected cell navigates, even leaving it.
        frame(in2x, in2y, press);
        g = frame(in1x, in1y, hold);
        check(g.drag && g.keys && !g.wheel,
              "select: a drag begun on the selected cell keeps it when the cursor leaves");
        frame(in1x, in1y, drop);
        check(st.selection.slot == 2, "select: and does not select where it ends");

        // ---- Selection::select() (the menu) moves the generation as a click does,
        // and the slot view re-seeds from the new slot on its next pull.
        {
            const std::uint64_t g0 = st.selection.generation;
            st.selection.select(1);
            check(st.selection.slot == 1 && st.selection.generation == g0 + 1,
                  "select: select() moves the selection and bumps the generation");
            st.selection.select(1);
            check(st.selection.generation == g0 + 1, "select: re-selecting the same slot does not");
            const SlotViewState& sv1 = pulled_slot_view(fs, st);
            check(sv1.synced_generation == st.selection.generation &&
                  sv1.xmin_local == fs.axes[0].snap2d()->xmin &&
                  sv1.ymax_local == fs.axes[0].snap2d()->ymax,
                  "select: the next pull re-seeds the slot view from the new slot");
            st.selection.select(2);
            check(pulled_slot_view(fs, st).camera_local.azimuth == 71.0,
                  "select: in either direction");
        }

        // ---- A nonexistent selection is normalized to the first slot.
        FigureWindowState st2;
        st2.selection.slot = 7;
        const FigureAxesSnapshot* norm = normalize_selection(st2.selection, fs);
        check(norm && norm->slot.index == 1 && st2.selection.slot == 1,
              "select: a missing slot falls back to the first one");
        check(st2.selection.generation == 1, "select: and normalizing counts as a change");
        check(!normalize_selection(st2.selection, FigureSnapshot{}), "select: and no axes is no slot");
    }

    // Keep the same tabs open across program changes. Like the widgets, push
    // whole options from scratch, stamped over the snapshot *now* on screen.
    static void test_data_panel_resync() {
        using namespace sextant;
        auto fig = Figure::create();
        auto ax = fig->add_subplot(1, 2, 1);
        auto scene = fig->add_subplot3d(1, 2, 2);
        auto plane = scene->plane(PlaneOrientation::XY, 0.5);
        const std::vector<double> x{0, 1};
        ax->line(x, x, {.hint_labels = {"left", "right"}});
        plane->line(x, x);
        scene->line3d(x, x, x, {.hint_labels = {"near", "far"}});
        const auto line = ax->last_object();
        ax->line(x, x);   // a different tab with an edit in flight
        auto& fi = detail::FigureAccess::impl(*fig);
        DataPanelState a, b;
        Selection sel;
        auto draw = [&] {
            const auto snap = fi.snapshot_box.load();
            fi.edit_box.set_drawn(snap);
            pull_data_panel(a, sel, snap->axes[0]);
            pull_data_panel(b, sel, snap->axes[1]);
        };
        auto pull = [&] {
            fi.apply_edits_and_publish();
            draw();
        };
        pull();
        // clear() after a deep copy would retain the allocation for every point.
        check(a.sheet_local.lines[0].hint_labels.capacity() == 0 && b.line3d_local[0].hint_labels.capacity() == 0
              && fi.snapshot_box.load()->find2d(1)->lines[0].opts.hint_labels == std::vector<std::string>{"left", "right"}
              && fi.snapshot_box.load()->find3d(2)->lines3d[0].opts.hint_labels == std::vector<std::string>{"near", "far"},
              "Data: seeding 2D and 3D appearance never allocates for the snapshot's labels");
        auto edit = [&](float red) {
            const Color color{red, 0, 0, 1};
            a.sheet_local.lines[0].color = color;
            b.plane_sheets_local[0].lines[0].color = color;
            b.line3d_local[0].color = color;
            fi.edit_box.update(1, [&](AxesEdit& e) {
                e.plot_styles.push_back({0, -1, a.sheet_local.lines[0]});
            });
            fi.edit_box.update3d(2, [&](AxesEdit3D& e) {
                e.plot_styles.push_back({0, 0, b.plane_sheets_local[0].lines[0]});
                e.lines3d.push_back({0, b.line3d_local[0]});
                auto& p = b.planes_local[0];
                p.opts.visible = !p.opts.visible;
                e.planes.push_back({0, p.orient, p.offset, p.opts});
            });
            pull();
        };
        a.sheet_local.lines[1].linewidth = 12;
        a.sheet_local.lines[0].linewidth = 6;   // one drag delta ahead of the snapshot
        ax->set_zorder(line, -4);
        plane->set_zorder(plane->last_object(), 7);
        scene->set_zorder(scene->last_object(), -9);
        scene->set_zorder(scene->last_plane(), 11);
        pull();
        check(a.sheet_local.lines[0].zorder == -4 && b.plane_sheets_local[0].lines[0].zorder == 7
              && b.line3d_local[0].zorder == -9 && b.planes_local[0].opts.zorder == 11,
              "Data: zorder follows the program on axes, sheet, scene and plane");
        edit(0.25f);
        check(ax->zorder(line) == -4 && plane->zorder(plane->last_object()) == 7
              && scene->zorder(scene->last_object()) == -9 && scene->zorder(scene->last_plane()) == 11
              && ax->line_options(0).linewidth == 6 && a.sheet_local.lines[1].linewidth == 12,
              "Data: colour keeps each zorder and a drag on that tab or another");

        ax->set_line_visible(0, false);
        plane->set_line_visible(0, false).set_alpha(0.5f).set_offset(0.75);
        scene->set_line3d_visible(0, false);
        pull();
        check(!a.sheet_local.lines[0].visible && !b.plane_sheets_local[0].lines[0].visible
              && !b.line3d_local[0].visible && b.planes_local[0].offset == 0.75 && b.planes_local[0].opts.alpha == 0.5f,
              "Data: tabs show setter visibility and plane placement");
        edit(0.5f);
        check(!ax->line_visible(0) && !plane->line_visible(0) && !scene->line3d_visible(0)
              && plane->offset() == 0.75 && fi.snapshot_box.load()->find3d(2)->planes[0].opts.alpha == 0.5f,
              "Data: a later edit keeps visibility and plane placement");

        auto widths = [&](float w) {
            return a.sheet_local.lines[0].linewidth == w && b.plane_sheets_local[0].lines[0].linewidth == w + 1
                && b.line3d_local[0].linewidth == w + 2;
        };
        ax->set_line_options(0, {.linewidth = 3});
        plane->set_line_options(0, {.linewidth = 4});
        scene->set_line3d_options(0, {.linewidth = 5});
        pull();
        check(widths(3), "Data: whole-options setters refresh all three tabs");
        const std::string style = "sextant_style: 1\naxes:\n  - cell: 1\n    kind: axes\n"
            "    plots:\n      line:\n        - linewidth: 7\n  - cell: 2\n    kind: axes3d\n"
            "    planes:\n      - offset: 0.25\n        plots:\n          line:\n            - linewidth: 8\n"
            "    line3d:\n      - linewidth: 9\n";
        // An edit already made on the older snapshot must not undo the import either.
        fi.edit_box.update(1, [&](AxesEdit& e) {
            e.plot_styles.push_back({0, -1, a.sheet_local.lines[0]});
        });
        const auto issues = fig->apply_style_yaml(style);
        pull();
        check(issues.empty() && widths(7) && b.planes_local[0].offset == 0.25,
              "Data: imported widths and offset reach the open tabs");
        edit(0.75f);
        auto kept = [&] {
            return ax->line_options(0).linewidth == 7 && plane->line_options(0).linewidth == 8
                && scene->line3d_options(0).linewidth == 9 && plane->offset() == 0.25;
        };
        check(kept() && ax->line_options(0).color->r == 0.75f && plane->line_options(0).color->r == 0.75f
              && scene->line3d_options(0).color->r == 0.75f,
              "Data: colour applies without reverting an import");

        ax->set_line_options(0, {.linewidth = 3});
        plane->set_line_options(0, {.linewidth = 4}).set_offset(0);
        scene->set_line3d_options(0, {.linewidth = 5});
        pull();
        auto file = snapshot_style_edits(style, *fi.snapshot_box.load());
        fi.edit_box.push(std::move(file.edits));
        FigureEdits undo;
        fi.apply_panel_edits_to_snapshot(&undo);
        draw();
        check(widths(7) && b.planes_local[0].offset == 0.25, "Data: window import refreshes scratch before replay");
        const auto redo = fi.apply_edits(undo);
        draw();
        const bool restored = widths(3) && b.planes_local[0].offset == 0;
        fi.apply_edits(redo);
        draw();
        check(restored && widths(7) && b.planes_local[0].offset == 0.25, "Data: tabs follow import undo and redo");
        edit(1);
        check(kept() && scene->line3d_options(0).color->r == 1, "Data: colour keeps a window import");

        // Ordinary forward edits stay one drag delta behind the tab. Their
        // inverses (including redo) must instead pull the host's value back.
        a.sheet_local.lines[0].linewidth = 10;
        b.plane_sheets_local[0].lines[0].linewidth = 11;
        b.line3d_local[0].linewidth = 12;
        b.planes_local[0].offset = 0.5;
        fi.edit_box.update(1, [&](AxesEdit& e) {
            e.plot_styles.push_back({0, -1, a.sheet_local.lines[0]});
        });
        fi.edit_box.update3d(2, [&](AxesEdit3D& e) {
            e.plot_styles.push_back({0, 0, b.plane_sheets_local[0].lines[0]});
            e.lines3d.push_back({0, b.line3d_local[0]});
            e.planes.push_back({0, {}, 0.5, {}});
        });
        FigureEdits back;
        fi.apply_panel_edits_to_snapshot(&back);
        a.sheet_local.lines[0].linewidth = 13;
        draw();
        check(a.sheet_local.lines[0].linewidth == 13, "Data: a forward patch leaves the next drag delta intact");
        const auto again = fi.apply_edits(back);
        draw();
        check(widths(7) && b.planes_local[0].offset == 0.25, "Data: ordinary undo refreshes all four tabs");
        edit(0.5f);
        check(kept() && ax->line_options(0).color->r == 0.5f, "Data: an unrelated edit keeps an ordinary undo");
        fi.apply_edits(again);
        draw();
        check(widths(10) && b.planes_local[0].offset == 0.5, "Data: ordinary redo refreshes all four tabs");
        pull();

        const std::vector<std::vector<double>> layers{x, x};
        const std::vector<double> z{0, 1, 1, 2};
        ax->stack(x, layers).contour(x, x, z);
        plane->bar_stack(x, layers);
        pull();
        a.sheet_local.stacks[0].alpha = 0.5f;
        a.sheet_local.contours[0].linewidth = 4;
        b.plane_sheets_local[0].bar_stacks[0].alpha = 0.25f;
        fi.edit_box.update(1, [&](AxesEdit& e) {
            e.plot_styles.push_back({0, -1, a.sheet_local.stacks[0]});
            e.plot_styles.push_back({0, -1, a.sheet_local.contours[0]});
        });
        fi.edit_box.update3d(2, [&](AxesEdit3D& e) {
            e.plot_styles.push_back({0, 0, b.plane_sheets_local[0].bar_stacks[0]});
        });
        FigureEdits undo_layers;
        fi.apply_panel_edits_to_snapshot(&undo_layers);
        ax->set_stack_data(0, x, std::vector{x, x, x});
        plane->set_bar_stack_data(0, x, std::vector<std::vector<double>>{x});
        ax->set_contour_data(0, ContourData{x, x, z, {0.5, 1.5}, true});
        pull();
        check(a.sheet_local.stacks[0].colors.size() == 3 && b.plane_sheets_local[0].bar_stacks[0].colors.size() == 1,
              "Data: layer-count changes refresh the per-layer styles");
        check(a.sheet_local.contours[0].filled && a.sheet_local.contours[0].levels == std::vector<double>{0.5, 1.5},
              "Data: a new contour grid can also replace levels and filling");
        const auto snap = fi.snapshot_box.load();
        check(snap->find2d(1)->stacks[0].opts.alpha == 0.5f, "Data: adding a layer keeps a pending stack alpha");
        check(snap->find3d(2)->planes[0].sheet.bar_stacks[0].opts.alpha == 0.25f,
              "Data: dropping a layer keeps a pending bar stack alpha");
        check(ax->contour_options(0).linewidth == 4, "Data: new levels keep a pending contour width");

        auto change_bands = [&] {
            auto& opts = a.sheet_local.contours[0];
            opts.filled = false;
            opts.levels = {1};
            opts.linewidth = 6;
            fi.edit_box.update(1, [&](AxesEdit& e) { e.plot_styles.push_back({0, -1, opts}); });
            fi.apply_panel_edits_to_snapshot();
        };
        change_bands();
        ax->set_contour_data(0, ContourData{x, x, z, {0.5, 1.5}, true});
        pull();
        const auto bands = ax->contour_options(0);
        check(bands.filled && bands.levels == std::vector<double>{0.5, 1.5} && bands.linewidth == 6
              && a.sheet_local.contours[0].filled && a.sheet_local.contours[0].levels == bands.levels,
              "Data: explicitly repeating the live bands overrides only the pending bands and refreshes the tab");
        change_bands();
        a.sheet_local.contours[0].linewidth = 8;
        ax->set_contour_data(0, x, x, z);
        pull();
        check(!ax->contour_options(0).filled && ax->contour_options(0).levels == std::vector<double>{1}
              && a.sheet_local.contours[0].linewidth == 8, "Data: grid alone keeps pending bands and a drag");
        // New bands re-read only the bands: a width the journal has not
        // replayed yet stays in the tab, or the next edit would undo it.
        a.sheet_local.contours[0].linewidth = 9;
        ax->set_contour_data(0, ContourData{x, x, z, {0.25, 1.25}, true});
        pull();
        check(a.sheet_local.contours[0].levels == std::vector<double>{0.25, 1.25}
              && a.sheet_local.contours[0].filled && a.sheet_local.contours[0].linewidth == 9,
              "Data: new bands refresh only the bands in the tab");

        // The undo is older than the first layer-count change. Applying it
        // must refresh once, but replay must not mask a second data change.
        fi.apply_edits(undo_layers);
        draw();
        check(a.sheet_local.stacks[0].alpha == 1 && a.sheet_local.stacks[0].colors.size() == 3,
              "Data: undo after a layer change restores alpha, not the old layer count");
        ax->set_stack_data(0, x, layers);
        pull();
        check(a.sheet_local.stacks[0].colors.size() == 2 && a.sheet_local.stacks[0].alpha == 1,
              "Data: replaying an undo cannot hide a newer layer-count refresh");
        a.sheet_local.stacks[0].alpha = 0.75f;
        ax->set_stack_data(0, x, std::vector{x, x, x, x});
        pull();
        check(a.sheet_local.stacks[0].colors.size() == 4 && a.sheet_local.stacks[0].alpha == 0.75f,
              "Data: a layer-count change refreshes only the per-layer styles in the tab");
    }

    static void test_import_over_unpublished_data(bool data_first) {
        using namespace sextant;
        auto fig = Figure::create();
        auto ax = fig->add_subplot(1, 1, 1);
        const std::vector<double> x{0, 1}, z{0, 1, 1, 2};
        const std::vector<std::vector<double>> layers{x, x};
        ax->contour(x, x, z).stack(x, layers).bar_stack(x, layers);
        auto& fi = detail::FigureAccess::impl(*fig);
        DataPanelState panel;
        Selection sel;
        auto draw = [&] {
            auto snap = fi.snapshot_box.load();
            fi.edit_box.set_drawn(snap);
            pull_data_panel(panel, sel, snap->axes[0]);
        };
        fi.apply_edits_and_publish();
        draw();
        auto replace = [&] {
            ax->set_contour_data(0, ContourData{x, x, z, {0.5, 1.5}, true});
            ax->set_stack_data(0, x, std::vector{x, x, x});
            ax->set_bar_stack_data(0, x, std::vector{x, x, x});
        };
        if (data_first) replace();
        auto file = snapshot_style_edits("sextant_style: 1\naxes:\n  - cell: 1\n    kind: axes\n    plots:\n"
            "      contour:\n        - linewidth: 7\n      stack:\n        - alpha: 0.5\n"
            "      bar_stack:\n        - alpha: 0.25\n", *fi.snapshot_box.load());
        fi.edit_box.push(std::move(file.edits));
        fi.apply_panel_edits_to_snapshot();
        draw();
        auto& sheet = panel.sheet_local;
        auto& opts = sheet.contours[0];
        check(opts.linewidth == 7 && !opts.filled && sheet.stacks[0].alpha == 0.5f
              && sheet.bar_stacks[0].alpha == 0.25f, "Data: the import reaches scratch before caller replay");
        if (!data_first) replace();
        fi.apply_edits_and_publish();
        draw();
        check(opts.filled && opts.levels == std::vector<double>{0.5, 1.5} && opts.linewidth == 7
              && sheet.stacks[0].colors.size() == 3 && sheet.bar_stacks[0].colors.size() == 3,
              data_first ? "Data: a later import cannot mask unpublished bands or layer counts"
                         : "Data: new bands and layer counts reach scratch after an earlier import");
        opts.linewidth = 9;
        fi.edit_box.update(1, [&](AxesEdit& e) { e.plot_styles.push_back({0, -1, opts}); });
        fi.apply_edits_and_publish();
        const auto live = ax->contour_options(0);
        check(live.filled && live.levels == std::vector<double>{0.5, 1.5} && live.linewidth == 9,
              "Data: a width edit after import preserves the caller's bands");
    }

    static void test_import_drag_merge() {
        using namespace sextant;
        for (const bool rejected : {false, true}) {
            RenderSnapshot sequential;
            auto& line = sequential.lines.emplace_back();
            line.opts_stamp = 2;
            line.refresh_stamp = 1;
            auto merged = sequential;
            AxesEdit file, drag;
            auto& entry = file.plot_styles.emplace_back(PlotStyleEdit{0, -1, LineOptions{.linewidth = 7}});
            entry.opts_seen = rejected ? 1 : 2;
            entry.revision = {3, true};
            drag.plot_styles.push_back({0, -1, LineOptions{.linewidth = 9}});
            drag.plot_styles[0].opts_seen = 2;
            apply_axes_edit(sequential, file);
            apply_axes_edit(sequential, drag);
            merge_style_edits(file, drag);
            apply_axes_edit(merged, file);
            check(line.opts.linewidth == 9 && merged.lines[0].opts.linewidth == line.opts.linewidth
                  && line.refresh_stamp == (rejected ? 1ull : 3ull) && merged.lines[0].refresh_stamp == line.refresh_stamp,
                  rejected ? "Data: a rejected import cannot donate a refresh to a later drag"
                           : "Data: merging a drag keeps an accepted import's refresh");
        }
    }

    // A style that leans on an earlier one (a stack style of another color
    // count, an unset color or quiver amp) is kept after it, in the journal
    // and in a pending edit, so merged replay equals the edits in turn.
    static void test_partial_style_merge() {
        using namespace sextant;
        {
            RenderSnapshot sequential;
            auto& line = sequential.lines.emplace_back();
            line.opts.color = Color::Red;
            auto& q = sequential.quivers.emplace_back();
            q.opts.amp = 1.0;
            auto merged = sequential;
            AxesEdit panel, file;
            panel.plot_styles.push_back({0, -1, LineOptions{.color = Color::Blue}});
            panel.plot_styles.push_back({0, -1, QuiverOptions{.amp = 2.0}});
            file.plot_styles.push_back({0, -1, LineOptions{.linewidth = 3}});
            file.plot_styles.push_back({0, -1, QuiverOptions{.width = 3}});
            apply_axes_edit(sequential, panel);
            apply_axes_edit(sequential, file);
            merge_style_edits(panel, file);
            apply_axes_edit(merged, panel);
            const auto blue = [](const std::optional<Color>& c) {
                return c && c->r == Color::Blue.r && c->g == Color::Blue.g && c->b == Color::Blue.b;
            };
            check(blue(line.opts.color) && blue(merged.lines[0].opts.color) && merged.lines[0].opts.linewidth == 3,
                  "Data: a later style without a color keeps an earlier panel color on merge");
            check(q.opts.amp == 2.0 && merged.quivers[0].opts.amp == 2.0 && merged.quivers[0].opts.width == 3,
                  "Data: a later quiver style without amp keeps an earlier panel amp on merge");
        }
        {
            // Pending: an import of one color after a full stack style, then a
            // panel change. The panel's change must land last.
            std::vector<PlotStyleEdit> v;
            v.push_back({0, -1, StackOptions{.colors = {Color::Red, Color::Green}}});
            v.push_back({0, -1, StackOptions{.colors = {Color::Blue}, .alpha = 0.4f}});
            coalesce_plot_style(v, {0, -1, StackOptions{.colors = {Color::Red, Color::Green}, .alpha = 0.8f}});
            check(v.size() == 3 && std::get<StackOptions>(v.back().opts).alpha == 0.8f,
                  "Data: a panel style after a mismatched import is kept after it");
            coalesce_plot_style(v, {0, -1, StackOptions{.colors = {Color::Red, Color::Green}, .alpha = 0.6f}});
            check(v.size() == 3 && std::get<StackOptions>(v.back().opts).alpha == 0.6f,
                  "Data: and the next panel change coalesces with it");
        }
    }

    static void test_plane_placement_merge() {
        using namespace sextant;
        RenderSnapshot3D sequential;
        auto& plane = sequential.planes.emplace_back();
        plane.opts.alpha = 0.5f;
        plane.placement_stamp = 2;
        auto merged = sequential;
        AxesEdit3D stale, partial;
        stale.planes.push_back({0, {}, {}, Plane2DOptions{.alpha = 0.8f}, 1});
        partial.planes.push_back({0, {}, 0.75, {}, 2});
        apply_axes3d_edit(sequential, stale);
        apply_axes3d_edit(sequential, partial);
        merge_style_edits(stale, partial);
        apply_axes3d_edit(merged, stale);
        check(plane.opts.alpha == 0.5f && plane.offset == 0.75 && merged.planes[0].opts.alpha == plane.opts.alpha
              && merged.planes[0].offset == plane.offset,
              "Data: merging a later offset must not revive alpha rejected by a placement setter");
    }

    static void test_panel_norm_bounds() {
        using namespace sextant;
        check(seed_norm_bounds(0, 1) == std::vector<double>{0, 0.2, 0.4, 0.6, 0.8, 1} &&
              seed_norm_bounds(10, 0) == std::vector<double>{0, 2, 4, 6, 8, 10},
              "Norm: ordinary and reversed ranges keep their six default boundaries");
        std::vector<double> original;
        for (int i = 0; i <= 5; ++i) original.push_back(3.0 * i / 5.0);
        check(seed_norm_bounds(0, 3) == original,
              "Norm: [0, 3] multiplies before dividing, preserving the exact original boundaries");
        const auto wide = seed_norm_bounds(-1e308, 1e308);
        check(wide.size() == 6 && wide.front() == -1e308 && wide.back() == 1e308 && norm_bounds_ok(wide),
              "Norm: an overflowing span still gives six finite increasing boundaries");
        const double hi = std::nextafter(1.0, 2.0);
        const double largest = std::numeric_limits<double>::max();
        const auto scaled = seed_norm_bounds(0, largest);
        check(scaled.size() == 6 && scaled.back() == largest && norm_bounds_ok(scaled),
              "Norm: a finite span can still overflow when multiplied by the boundary index");
        check(seed_norm_bounds(1, hi) == std::vector<double>{1, hi} &&
              norm_bounds_ok(seed_norm_bounds(largest, largest)),
              "Norm: adjacent and constant extreme fields seed usable boundaries");
    }

    // The Bounds box of a boundary norm, driven by keys in the real Data window.
    static void test_panel_bounds_box() {
        using namespace sextant;
        std::vector<double> bounds;
        for (int i = 0; i < 500; ++i) bounds.push_back(1000.0 + i / 3.0);
        auto fig = Figure::create();
        auto ax = fig->add_subplot(1, 1, 1);
        const double data[]{1000, 1050, 1100, 1150};
        ax->heatmap(data, {0, 1}, {0, 1}, 2, 2, {.norm = ColorNorm::boundaries(bounds)});
        auto& fi = detail::FigureAccess::impl(*fig);
        FigureWindowState st;
        ImGuiContext* ctx = ImGui::CreateContext();
        ImGui::SetCurrentContext(ctx);
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(560, 900);
        io.IniFilename = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.Fonts->AddFontDefault();
        auto frame = [&] {
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(0, 0));
            ImGui::SetNextWindowSize(ImVec2(520, 860));
            draw_data_window(*fi.host_frame(), fi.edit_box, st);
            ImGui::Render();
        };
        // Activates the box with its text selected; its text, empty if it was not found.
        auto open = [&]() -> std::string {
            frame();
            frame();
            for (int i = 0; i < ctx->Tables.GetBufSize(); ++i) {
                const ImGuiID id = ImHashStr("##nbounds", 0, ImHashStr("hn", 0, ctx->Tables.GetByIndex(i)->ID));
                ImGui::ActivateItemByID(id);
                frame();
                if (ImGui::GetActiveID() != id) continue;
                frame();   // ImGui routes Enter to the box from the next frame on
                const auto* input = ImGui::GetInputTextState(id);
                return input ? input->TextA.Data : "";
            }
            return {};
        };
        auto key = [&](ImGuiKey k) {
            io.AddKeyEvent(k, true);
            frame();
            io.AddKeyEvent(k, false);
            frame();
        };
        auto now = [&] {
            fi.apply_edits_and_publish();
            return ax->heatmap_options(0).norm.bounds;
        };
        auto set = [&](const std::vector<double>& b) {
            ax->set_heatmap_options(0, {.norm = ColorNorm::boundaries(b)});
            fi.apply_edits_and_publish();
        };
        auto type = [&](const char* text) {
            io.AddInputCharactersUTF8(text);
            frame();
        };
        // The active box's text, empty if none is active.
        auto text = [&]() -> std::string {
            const ImGuiID id = ImGui::GetActiveID();
            const auto* input = id ? ImGui::GetInputTextState(id) : nullptr;
            return input ? input->TextA.Data : "";
        };
        // Presses Enter; true if it reached the box, which then closes.
        auto enter = [&] {
            const bool active = ImGui::GetActiveID() != 0;
            key(ImGuiKey_Enter);
            return active && ImGui::GetActiveID() == 0;
        };
        // Replaces the text of a box that shows `from`; the bounds after Enter,
        // empty if the text did not reach the box.
        auto retype = [&](const std::vector<double>& from, const char* typed) -> std::vector<double> {
            set(from);
            open();
            type(typed);
            const bool reached = text() == typed;
            return enter() && reached ? now() : std::vector<double>{};
        };

        const std::vector<double> fine{0.123456789012, 1.0 / 3.0, 1234567.875};
        set(fine);
        check(!open().empty() && enter() && !fi.edit_box.has_journal() && now() == fine,
              "Norm: Enter in an untouched Bounds box does not round the boundaries");

        set(bounds);
        const std::string shown = open();
        check(std::count(shown.begin(), shown.end(), ',') == 499,
              "Norm: the Bounds box shows every boundary of a long list");
        check(enter() && !fi.edit_box.has_journal() && now() == bounds,
              "Norm: Enter in an untouched Bounds box changes nothing");

        open();
        key(ImGuiKey_End);
        type(", 2000.5");
        auto longer = bounds;
        longer.push_back(2000.5);
        check(enter() && now() == longer, "Norm: a boundary typed at the end keeps the others exactly");

        const std::vector<double> plain{1, 2, 3};
        check(retype(plain, "0.1 0.25,1e3") == std::vector<double>{0.1, 0.25, 1000},
              "Norm: typed bounds apply on Enter");
        check(retype(plain, "3, 2, 1") == plain, "Norm: a list that isn't increasing is not applied");
        check(retype(plain, "+-1, 0, 1") == plain && retype(plain, "++1, 2, 4") == plain
              && retype(plain, "0x1p0, 0x1p2") == plain,
              "Norm: nor is one with a double sign or a hexadecimal number");

        // Typing alone commits nothing, nor does leaving the box without Enter.
        set(plain);
        open();
        type("4, 5, 6");
        check(text() == "4, 5, 6" && now() == plain, "Norm: typed bounds wait for Enter");
        key(ImGuiKey_Escape);
        check(ImGui::GetActiveID() == 0 && now() == plain, "Norm: Escape drops them");
        open();
        type("4, 5, 6");
        const bool typed = text() == "4, 5, 6";
        ImGui::ClearActiveID();
        frame();
        frame();
        check(typed && now() == plain, "Norm: and so does losing the focus");

        // The program sets other bounds while the untouched box is active.
        set(fine);
        const std::string before = open();
        set(plain);
        frame();
        check(!before.empty() && text() == before && enter() && now() == plain,
              "Norm: Enter in an untouched box does not bring back bounds the program replaced");

        set({0.0, 1.0});
        open();
        enter();
        set({-0.0, 1.0});
        check(open() == "-0, 1", "Norm: the box tells -0 from 0");
        enter();

        // A comma as the locale's decimal point.
        const std::string locale = std::setlocale(LC_NUMERIC, nullptr);
        bool comma = false;
        for (const char* name : {"de_DE.UTF-8", "de-DE", "en_DK.UTF-8"})
            if (!comma && std::setlocale(LC_NUMERIC, name)) comma = *std::localeconv()->decimal_point == ',';
        if (comma) {
            set({1.5, 8});
            const std::string shown_comma = open();
            key(ImGuiKey_End);
            type(", 9.5");
            check(shown_comma == "1.5, 8" && enter() && now() == std::vector<double>{1.5, 8, 9.5},
                  "Norm: bounds keep '.' as the decimal point in every locale");
        } else {
            std::printf("  (no locale with a decimal comma here: not checked)\n");
        }
        std::setlocale(LC_NUMERIC, locale.c_str());
        ImGui::DestroyContext(ctx);
    }

    static void test_isosurface_replay() {
        using namespace sextant;
        RenderSnapshot3D sequential;
        sequential.isosurfaces.emplace_back().opts.color = Color::Red;
        auto merged = sequential;
        AxesEdit3D panel, file;
        panel.isosurfaces.push_back({0, IsosurfaceOptions{.color = Color::Blue}});
        file.isosurfaces.push_back({0, IsosurfaceOptions{.alpha = 0.25f}});
        apply_axes3d_edit(sequential, panel);
        apply_axes3d_edit(sequential, file);
        merge_style_edits(panel, file);
        apply_axes3d_edit(merged, panel);
        const auto& expected = sequential.isosurfaces[0].opts;
        const auto& actual = merged.isosurfaces[0].opts;
        check(expected.color && expected.color->b == Color::Blue.b && expected.alpha == 0.25f &&
              actual.color && actual.color->b == expected.color->b &&
              actual.alpha == expected.alpha, "Levels: a partial import keeps the panel colour on replay");

        // Only adjacent replacements of the same selection may collapse.
        FigureEditBox box;
        auto send = [&](ObjectId id, unsigned long long seen, double value) {
            IsosurfaceLevelsEdit edit{0, std::vector<double>{value}};
            edit.id = id;
            edit.seen = seen;
            box.update3d(0, [&](AxesEdit3D& e) { e.plot_ops.push_back(edit); });
            box.load_and_clear_journaled();
        };
        send(1, 7, 1);
        send(1, 7, 2);
        send(2, 7, 3);
        send(1, 7, 4);
        send(1, 8, 5);
        const auto journal = box.take_journal();
        if (!journal || journal->per_axes.size() != 1) {
            check(false, "Levels: the journal contains the edited slot");
            return;
        }
        const auto& ops = journal->per_axes[0].second;
        check(ops.size() == 4 && std::get<IsosurfaceLevelsEdit>(ops[0]).levels[0] == 2 &&
              std::get<IsosurfaceLevelsEdit>(ops[1]).id == 2 &&
              std::get<IsosurfaceLevelsEdit>(ops[2]).seen == 7 && std::get<IsosurfaceLevelsEdit>(ops[3]).seen == 8,
              "Levels: journal never merges across another object or a setter");
    }

    static void test_isosurface_tet_table() {
        using namespace sextant;
        auto fig = Figure::create();
        auto ax = fig->add_subplot3d(1, 1, 1);
        const double x[]{0, 1, 0, 0}, y[]{0, 0, 1, 0}, z[]{0, 0, 0, 1};
        const double values[]{0, 0, 0, 2}, levels[]{1};
        const std::vector<std::uint32_t> tets{2, 0, 1, 3};
        ax->isosurface_tet(x, y, z, values, tets, levels);
        const auto frame = detail::FigureAccess::impl(*fig).host_frame();
        const auto& original = *frame->axes[0].snap3d();
        const auto tables = collect_plot_data_tables(original);
        check(tables.size() == 1 && tables[0].kind == PlotKind::IsosurfaceTet && tables[0].rows_fixed &&
              tables[0].columns.size() == 4 && tables[0].columns[3].values[3] == 2,
              "isosurface_tet: fixed point rows with a fourth value column");
        if (tables.empty()) return;
        auto edited = *frame;
        auto& dst = *edited.axes[0].snap3d();
        auto& p = dst.isosurface_tets[0];
        GLContext context({.width = 320, .height = 260, .title = "layout_test", .visible = false});
        RenderDevice device;
        DataRenderer renderer;
        const auto draw = [&] { return render_figure_rgba(device, renderer, edited, 320, 260); };
        const auto shown = draw();
        const auto before = isosurface_levels(p);
        check(before.size() == 1 && before[0].mesh->face_count() == 1 && isosurface_field_range(p).hi == 2,
              "isosurface_tet: the original field crosses the level once");
        const auto& t = tables[0];
        PlotCellEdit cell{t.kind, t.plot_index, 3, 3, 0.5};
        cell.id = t.id;
        cell.seen = t.data_stamp;
        AxesEdit3D edit, undo;
        edit.plot_ops.push_back(cell);
        apply_axes3d_edit(dst, edit, &undo);
        const auto after = isosurface_levels(p);
        check(isosurface_field_range(p).hi == 0.5 &&
              (after.empty() || after[0].mesh->face_count() == 0) && original.isosurface_tets[0].values[3] == 2,
              "isosurface_tet: a value edit re-extracts without changing the old snapshot");
        edited.data_generation = next_snapshot_generation();
        const auto hidden = draw();
        apply_axes3d_edit(dst, undo);
        edited.data_generation = next_snapshot_generation();
        check(render_differs(shown, hidden) && same_render(shown, draw()),
              "isosurface_tet: a warm renderer drops the edited sheet and draws it again on undo");
        const auto restored = isosurface_levels(p);
        check(p.values[3] == 2 && restored.size() == 1 && restored[0].mesh->face_count() == 1,
              "isosurface_tet: undo restores the value and sheet");
        // A cell commit and a change of levels can come from the same frame.
        // Only a program setter, not the other edit, should supersede either.
        auto& fi = detail::FigureAccess::impl(*fig);
        IsosurfaceLevelsEdit select{0, std::vector<double>{0.25}, -1, t.kind};
        select.seen = p.levels_revision();
        fi.edit_box.update3d(frame->axes[0].slot.cell_id, [&](AxesEdit3D& e) { e.plot_ops = {cell, select}; });
        FigureEdits inverse;
        const auto preview = fi.host_frame(&inverse);
        fi.apply_edits_and_publish();
        const auto committed = ax->isosurface_tet_data(0);
        check(preview->axes[0].snap3d()->isosurface_tets[0].levels[0] == 0.25 &&
              committed.values[3] == 0.5 && committed.levels[0] == 0.25,
              "isosurface_tet: cell and level edits from one frame both replay");
        fi.apply_edits(inverse);
        fi.apply_edits_and_publish();
        check(ax->isosurface_tet_data(0).values[3] == 2 && ax->isosurface_tet_data(0).levels[0] == 1,
              "isosurface_tet: undo restores both the point and level on the live axes");
        cell.column = 0;
        cell.seen = p.data_stamp;
        const auto meshes = p.meshes;
        check(apply_axes3d_data_op(dst, cell).has_value() && p.x[3] == 0.5 && p.tets.get() == tets &&
              p.meshes != meshes, "isosurface_tet: moving a point refreshes geometry but keeps explicit tets");
        cell.seen = p.data_stamp;
        cell.value = std::numeric_limits<double>::quiet_NaN();
        check(!apply_axes3d_data_op(dst, cell) && p.data_stamp == cell.seen && p.x[3] == 0.5,
              "isosurface_tet: non-finite positions are refused without invalidation");
    }

    static void test_isosurface_tet_input() {
        using namespace sextant;
        auto fig = Figure::create();
        auto ax = fig->add_subplot3d(1, 1, 1);
        const double x[]{0, 1, 0, 0}, y[]{0, 0, 1, 0}, z[]{0, 0, 0, 1};
        const double values[]{0, 0, 0, 23}, levels[]{1};
        ax->isosurface_tet(x, y, z, values, levels);
        auto& fi = detail::FigureAccess::impl(*fig);
        FigureWindowState st;
        ImGuiContext* ctx = ImGui::CreateContext();
        ImGui::SetCurrentContext(ctx);
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(560, 900);
        io.IniFilename = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.Fonts->AddFontDefault();
        auto frame = [&] {
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(0, 0));
            ImGui::SetNextWindowSize(ImVec2(520, 860));
            draw_data_window(*fi.host_frame(), fi.edit_box, st);
            ImGui::Render();
        };
        frame();
        frame();
        // Click the last row's value, using the table's actual layout.
        for (int i = 0; i < ctx->Tables.GetBufSize(); ++i) {
            const auto* table = ctx->Tables.GetByIndex(i);
            if (table->ColumnsCount == 5)
                io.MousePos = ImVec2(table->Columns[4].WorkMinX + 8, (table->RowPosY1 + table->RowPosY2) / 2);
        }
        for (bool replace : {false, true}) {
            io.MouseDown[0] = true;
            frame();
            io.MouseDown[0] = false;
            frame();
            io.AddInputCharactersUTF8(replace ? "55" : "42");
            frame();
            const auto* input = ImGui::GetInputTextState(ImGui::GetActiveID());
            check(input && std::string(input->TextA.Data) == (replace ? "55" : "42"),
                  "isosurface_tet: typed value is pending in the active point cell");
            if (replace) {
                const double next[]{0, 0, 0, 77};
                ax->set_isosurface_tet_data(0, x, y, z, next);
            }
            fi.apply_edits_and_publish();
            frame();
            io.AddKeyEvent(ImGuiKey_Enter, true);
            frame();
            io.AddKeyEvent(ImGuiKey_Enter, false);
            frame();
            fi.apply_edits_and_publish();
            check(ax->isosurface_tet_data(0).values[3] == (replace ? 77 : 42),
                  replace ? "isosurface_tet: Enter cannot commit old text over a replacement field"
                          : "isosurface_tet: publishing an unchanged field preserves the active edit");
        }
        ImGui::DestroyContext(ctx);
    }

    static void test_volume_editor() {
        using namespace sextant;
        auto fig = Figure::create();
        auto ax = fig->add_subplot3d(1, 1, 1);
        const double axis[]{0, 1}, values[]{1, 2, 4, 8, 16, 32, 64, 100};
        ax->volume(axis, axis, axis, values, {.norm = ColorNorm::log(), .name = "Density"});
        auto& fi = detail::FigureAccess::impl(*fig);
        const auto start = fi.host_frame();
        const auto tabs = collect_plot_data_tables(*start->axes[0].snap3d());
        check(tabs.size() == 1 && tabs[0].kind == PlotKind::Volume && tabs[0].id == ax->last_object() &&
              tabs[0].label == "Density" && tabs[0].columns.empty() && tabs[0].rows_fixed,
              "volume: a named tab with no editable cells");
        FigureWindowState st;
        auto* ctx = ImGui::CreateContext();
        ImGui::SetCurrentContext(ctx);
        auto& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(540, 900);
        io.IniFilename = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.Fonts->AddFontDefault();
        FigureEdits gesture;
        auto drain = [&] {
            FigureEdits delta;
            auto current = fi.host_frame(&delta);
            compose_inverse(gesture, delta);
            return current;
        };
        auto frame = [&](ImVec2 pos, bool left = false, bool right = false) {
            const auto current = drain();
            io.MousePos = pos;
            io.MouseDown[0] = left;
            io.MouseDown[1] = right;
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(0, 0));
            ImGui::SetNextWindowSize(ImVec2(500, 860));
            draw_data_window(*current, fi.edit_box, st);
            ImGui::Render();
        };
        frame({});
        frame({});
        // The canvas is the last item. Its centre is halfway along the log colorbar.
        const auto* w = ImGui::FindWindowByName("Data");
        const float h = ImGui::GetFrameHeight() * 7;
        const ImVec2 middle{w->Size.x / 2, w->DC.CursorMaxPos.y - h / 2};
        frame(middle, true);
        frame(middle);
        frame(middle, true);
        frame(middle);
        drain();
        fi.apply_edits_and_publish();
        const auto added = ax->volume_options(0).opacity;
        check(added.size() == 3 && std::abs(added[1].value - 10) < 0.5 && std::abs(added[1].alpha - 0.5f) < 0.02f,
              "volume: double-click materializes the ramp and adds a point at the mouse");
        gesture = {};
        frame(middle, true);
        const ImVec2 moved{middle.x + 55, middle.y - 32};
        frame({middle.x + 20, middle.y - 10}, true);
        frame(moved, true);
        frame(moved);
        drain();
        const auto journal = fi.edit_box.take_journal();
        check(journal && journal->styles3d.size() == 1 && journal->styles3d[0].second.volumes.size() == 1 &&
              journal->styles3d[0].second.volumes[0].opts && journal->styles3d[0].second.volumes[0].opts->opacity.size() == 3 &&
              journal->styles3d[0].second.volumes[0].opts->opacity[1].value > 15 &&
              journal->styles3d[0].second.volumes[0].opts->opacity[1].alpha > 0.7f,
              "volume: a drag journals one curve at the final position");
        const auto redo = fi.apply_edits(gesture);
        check(!gesture.empty() && fi.host_frame()->axes[0].snap3d()->volumes[0].opts.opacity == added,
              "volume: a single undo restores the pre-drag curve");
        fi.apply_edits(redo);
        frame(moved);
        frame(moved, false, true);
        frame(moved);
        frame(moved);
        if (!ctx->OpenPopupStack.empty() && ctx->OpenPopupStack.back().Window) {
            const auto* popup = ctx->OpenPopupStack.back().Window;
            const ImVec2 remove{popup->Pos.x + 20, popup->DC.CursorMaxPos.y - ImGui::GetFrameHeight() / 2};
            frame(remove, true);
            frame(remove);
        }
        drain();
        fi.apply_edits_and_publish();
        check(ax->volume_options(0).opacity == std::vector<VolumeOpacity>{{1, 0}, {100, 0.3f}},
              "volume: right-click Remove keeps the other points");

        // The automatic handles belong to this field, not its replacement.
        ax->set_volume_options(0, {.norm = ColorNorm::log()});
        fi.apply_edits_and_publish();
        frame({});
        const float radius = ImGui::GetFontSize() * 0.35f;
        const ImVec2 first{w->WorkRect.Min.x + radius, w->DC.CursorMaxPos.y - radius};
        frame(first, false, true);
        frame(first);
        frame(first);
        const auto* popup = ctx->OpenPopupStack.empty() ? nullptr : ctx->OpenPopupStack.back().Window;
        if (popup) {
            const ImVec2 remove{popup->Pos.x + 20, popup->DC.CursorMaxPos.y - ImGui::GetFrameHeight() / 2};
            ax->set_volume_data(0, std::vector<double>{2, 4, 8, 16, 32, 64, 100, 200});
            fi.apply_edits_and_publish();
            frame(remove);
            frame(remove, true);
            frame(remove);
        }
        drain();
        check(popup && !fi.edit_box.has_journal() && st.data.volumes_local[0].opacity.empty(),
              "volume: a data replacement cancels Remove on the old automatic ramp");
        fi.apply_edits_and_publish();

        // Click the second row of the appearance table and type into the real drag.
        frame({});
        ImVec2 vmin{};
        ImGuiID vmin_id = 0;
        for (int i = 0; i < ctx->Tables.GetBufSize(); ++i) {
            const auto* table = ctx->Tables.GetByIndex(i);
            if (table->CurrentRow != 5) continue;
            vmin = {table->Columns[1].WorkMinX + 10, table->OuterRect.Min.y +
                    (table->RowPosY1 - table->OuterRect.Min.y) * 0.3f};
            vmin_id = ImHashStr("##vmin", 0, table->ID);
        }
        io.ConfigDragClickToInputText = true;
        frame(vmin, true);
        frame(vmin);
        io.AddInputCharactersUTF8("nan");
        frame(vmin);
        const auto* input = ImGui::GetInputTextState(vmin_id);
        const bool typed = input && std::string(input->TextA.Data) == "nan";
        io.AddKeyEvent(ImGuiKey_Enter, true);
        frame(vmin);
        io.AddKeyEvent(ImGuiKey_Enter, false);
        frame(vmin);
        const auto after = drain();
        check(typed && !fi.edit_box.has_journal() && st.data.volumes_local[0].vmin == 0 &&
              after->axes[0].snap3d()->volumes[0].opts.vmin == 0,
              "volume: typing nan in vmin changes neither the drag nor the journal");
        ImGui::DestroyContext(ctx);
    }

    static void test_isosurface_slider() {
        using namespace sextant;
        auto fig = Figure::create();
        auto ax = fig->add_subplot3d(1, 1, 1);
        const double axis[]{-1, 1}, field[]{-2, 6, -2, 6, -2, 6, -2, 6};
        const std::vector<double> levels{1, 3};
        ax->isosurface(axis, axis, axis, field, levels, {.vmin = 1, .vmax = 3});
        auto& fi = detail::FigureAccess::impl(*fig);
        const auto start = fi.host_frame();
        const auto& original = start->axes[0].snap3d()->isosurfaces[0];
        const auto before = isosurface_levels(original);
        FigureWindowState st;
        ImGuiContext* ctx = ImGui::CreateContext();
        ImGui::SetCurrentContext(ctx);
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(560, 900);
        io.IniFilename = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.Fonts->AddFontDefault();
        FigureEdits gesture;
        auto drain = [&] {
            FigureEdits delta;
            auto snap = fi.host_frame(&delta);
            compose_inverse(gesture, delta);
            return snap;
        };
        // The last row is Add, immediately below the last slider and Remove.
        float add_y = 0, last_y = 0;
        auto drawn = before;
        auto frame = [&](float x, float y, bool down) {
            const auto current = drain();
            // The window renderer holds the drawn sheets through the panel pass.
            drawn = isosurface_levels(current->axes[0].snap3d()->isosurfaces[0]);
            io.MousePos = ImVec2(x, y);
            io.MouseDown[0] = down;
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(0, 0));
            ImGui::SetNextWindowSize(ImVec2(520, 860));
            draw_data_window(*current, fi.edit_box, st);
            add_y = ImGui::FindWindowByName("Data")->DC.CursorMaxPos.y - ImGui::GetFrameHeight() / 2;
            last_y = add_y - ImGui::GetFrameHeightWithSpacing();
            ImGui::Render();
        };
        auto click = [&](float x, float y) {
            gesture = {};
            frame(x, y, true);
            frame(x, y, false);
            drain();
            return gesture;
        };
        frame(0, 0, false);
        frame(0, 0, false);
        const auto add = click(25, add_y);
        fi.apply_edits_and_publish();
        const auto more = ax->isosurface_data(0).levels;
        check(!add.empty() && more.size() == 3 && more[0] >= -2 && more[2] <= 6 &&
              more[0] < more[1] && more[1] < more[2] && std::ranges::includes(more, levels),
              "Levels: Add inserts a distinct level in the field range");
        fi.apply_edits(add);
        fi.apply_edits_and_publish();
        const auto remove = click(470, last_y);
        fi.apply_edits_and_publish();
        check(!remove.empty() && ax->isosurface_data(0).levels == std::vector<double>{1},
              "Levels: Remove deletes the selected sheet");
        frame(0, 0, false);
        check(click(470, last_y).empty() && !fi.edit_box.has_journal(),
              "Levels: Remove is disabled for the sole remaining level");
        fi.apply_edits(remove);
        fi.apply_edits_and_publish();
        check(ax->isosurface_data(0).levels == levels, "Levels: undo restores the removed sheet");
        frame(0, 0, false);

        // A gesture spans many snapshots without a caller refresh. The colour
        // range ends at 3; only a slider over the field can reach 6.
        gesture = {};
        for (float x = 280; x <= 520; x += 20) frame(x, last_y, true);
        frame(520, last_y, false);
        const auto end = drain();
        const auto journal = fi.edit_box.take_journal();
        check(end->axes[0].snap3d()->isosurfaces[0].levels.get() == std::vector<double>{1, 6} &&
              journal && journal->per_axes.size() == 1 && journal->per_axes[0].second.size() == 1 &&
              std::get<IsosurfaceLevelsEdit>(journal->per_axes[0].second[0]).levels[1] == 6,
              "Levels: one journal entry retains the last frame at the field maximum");
        check(gesture.per_axes3d.size() == 1 && gesture.per_axes3d[0].second.plot_ops.size() == 1,
              "Levels: one inverse for a multi-frame drag");
        fi.apply_edits(gesture);
        check(fi.host_frame()->axes[0].snap3d()->isosurfaces[0].levels.get() == levels,
              "Levels: gesture undo restores the pre-drag selection");
        fi.apply_edits_and_publish();
        const auto count = original.meshes->extractions;
        const auto undo = click(10, last_y);
        const auto changed = fi.host_frame();
        const auto& edited = changed->axes[0].snap3d()->isosurfaces[0];
        const auto after = isosurface_levels(edited);
        const std::vector<double> clamped{1, std::nextafter(1.0, 3.0)};
        check(!undo.empty() && edited.levels.get() == clamped,
              "Levels: dragging through a neighbour stops one double short");
        check(edited.data_stamp == original.data_stamp && &edited.values.get() == &original.values.get() &&
              edited.meshes == original.meshes && edited.meshes->extractions == count + 1 && after.size() == 2 &&
              before[0].mesh == after[0].mesh && before[1].mesh != after[1].mesh,
              "Levels: only the moved sheet is extracted, without copying the field");
        fi.apply_edits_and_publish();
        check(ax->isosurface_data(0).levels == clamped, "Levels: slider edit replays on the live axes");
        auto redo = fi.apply_edits(undo);
        fi.apply_edits_and_publish();
        check(!redo.empty() && ax->isosurface_data(0).levels == levels, "Levels: undo restores both levels");
        fi.apply_edits(redo);
        const double newer[]{2};
        ax->set_isosurface_levels(0, newer);
        fi.apply_edits_and_publish();
        check(ax->isosurface_data(0).levels == std::vector<double>{2},
              "Levels: a later levels setter wins over a pending edit, even on the same field");

        ax->set_isosurface_levels(0, levels);
        fi.apply_edits_and_publish();
        frame(0, 0, false);
        frame(470, last_y, true);
        const std::vector<double> replacement{2, 4};
        ax->set_isosurface_levels(0, replacement);
        fi.apply_edits_and_publish();
        frame(470, last_y, false);
        fi.apply_edits_and_publish();
        check(ax->isosurface_data(0).levels == replacement,
              "Levels: a setter cancels a held Remove before release");

        const double a = 1, b = std::nextafter(a, 2.0);
        const double tight[]{a, b, a, b, a, b, a, b};
        const double full[]{a, b};
        ax->set_isosurface_data(0, axis, axis, axis, tight).set_isosurface_levels(0, full);
        fi.apply_edits_and_publish();
        frame(0, 0, false);
        check(click(25, add_y).empty() && click(10, last_y).empty() && !fi.edit_box.has_journal(),
              "Levels: adjacent doubles fill the range; neither Add nor dragging through can duplicate one");
        ImGui::DestroyContext(ctx);
        ImGui::SetCurrentContext(nullptr);
    }

    // A 3D object's controls live in its Data-panel tab: every plane gets a tab
    // (even empty, in order), each tab's edit reaches the right lane and index,
    // and scratch copies re-seed on an object-count change without the Cosmetic
    // panel.
    void test_data_panel_object_tabs() {
        std::printf("\n[Data panel: a 3D object's controls are in its own tab]\n");

        using namespace sextant;

        test_data_panel_resync();
        test_import_over_unpublished_data(true);
        test_import_over_unpublished_data(false);
        test_import_drag_merge();
        test_partial_style_merge();
        test_plane_placement_merge();
        test_panel_norm_bounds();
        test_panel_bounds_box();
        test_isosurface_replay();
        test_isosurface_tet_table();
        test_isosurface_tet_input();
        test_isosurface_slider();
        test_volume_editor();

        // ---- The tab list: a bar grid on the axes, nothing on plane 0, two
        // objects on plane 1, nothing on plane 2.
        {
            std::vector<PlotDataTable> tables(3);
            tables[0].kind = PlotKind::Bar3D;
            tables[0].plot_index = 0;
            tables[0].plane_index = -1;
            tables[1].kind = PlotKind::Line;
            tables[1].plot_index = 0;
            tables[1].plane_index = 1;
            tables[2].kind = PlotKind::Line;
            tables[2].plot_index = 1;
            tables[2].plane_index = 1;
            const auto tabs = data_panel_tabs(tables, 3);
            const bool ok = tabs.size() == 6
                            && tabs[0].table == 0 && tabs[0].plane == -1
                            && tabs[1].table == -1 && tabs[1].plane == 0
                            && tabs[2].table == -1 && tabs[2].plane == 1
                            && tabs[3].table == 1 && tabs[4].table == 2
                            && tabs[5].table == -1 && tabs[5].plane == 2;
            check(ok, "tabs: every plane has a tab, empty ones included, just before its own objects");
            check(data_panel_tabs(tables, 0).size() == 3 &&
                  data_panel_tabs({}, 0).empty(),
                  "tabs: and with no planes the list is the tables alone");
        }

        // Drives the Data panel alone, sweeping clicks until an appearance edit
        // matching `want` arrives. Popups are closed as they open.
        auto sweep_for = [](const FigureSnapshot& fs, FigureWindowState& st,
                            auto&& want) -> std::optional<AxesEdit3D> {
            ImGuiContext* ctx = ImGui::CreateContext();
            ImGui::SetCurrentContext(ctx);
            ImGuiIO& io = ImGui::GetIO();
            io.DisplaySize = ImVec2(560.0f, 900.0f);
            io.DeltaTime = 1.0f / 60.0f;
            io.IniFilename = nullptr;
            io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
            io.Fonts->AddFontDefault();

            FigureEditBox box;
            auto frame = [&] {
                ImGui::NewFrame();
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
                ImGui::SetNextWindowSize(ImVec2(520.0f, 860.0f));
                draw_data_window(fs, box, st);
                if (ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
                    ImGui::ClosePopupToLevel(0, false);
                ImGui::Render();
            };
            frame();
            frame();
            frame();

            std::optional<AxesEdit3D> got;
            // Below the format row (its combo opens a popup) and down through the
            // tab's controls.
            for (float y = 90.0f; y < 600.0f && !got; y += 4.0f) {
                for (float x = 8.0f; x < 400.0f && !got; x += 6.0f) {
                    io.MousePos = ImVec2(x, y);
                    io.MouseDown[0] = true;
                    frame();
                    io.MouseDown[0] = false;
                    frame();
                    auto e = box.load_and_clear();
                    if (!e || e->per_axes3d.empty()) continue;
                    if (want(e->per_axes3d[0].second)) got = e->per_axes3d[0].second;
                }
            }
            ImGui::DestroyContext(ctx);
            ImGui::SetCurrentContext(nullptr);
            return got;
        };
        auto wrap = [](RenderSnapshot3D r) {
            FigureSnapshot fs;
            fs.axes.push_back({{1, 1, 1}, std::move(r)});
            fs.generation = fs.data_generation = 1;
            return fs;
        };

        // ---- An empty plane: its own tab is the only one.
        {
            RenderSnapshot3D r;
            PlaneSnapshot pl;
            pl.orient = PlaneOrientation::YZ;
            pl.offset = 0.5;
            r.planes.push_back(std::move(pl));
            const FigureSnapshot fs = wrap(std::move(r));
            FigureWindowState st;
            const auto e = sweep_for(fs, st, [](const AxesEdit3D& a) { return !a.planes.empty(); });
            check(e.has_value(), "object tabs: an empty plane's tab has controls that edit it");
            check(e && e->planes[0].plane_index == 0 &&
                  e->planes[0].opts && !e->planes[0].opts->visible &&
                  e->planes[0].orient == PlaneOrientation::YZ && e->planes[0].offset == 0.5,
                  "object tabs: its Visible box reaches the plane lane, carrying the placement it had");
        }

        // ---- A bar grid's tab: Appearance on the bar lane, index 0.
        {
            RenderSnapshot3D r;
            r.bars3d.push_back(bar3d_grid());
            const FigureSnapshot fs = wrap(std::move(r));
            FigureWindowState st;
            const auto e = sweep_for(fs, st, [](const AxesEdit3D& a) { return !a.bars3d.empty(); });
            check(e && e->bars3d[0].plot_index == 0 && e->plot_ops.empty(),
                  "object tabs: a bar grid's Appearance block edits that grid on the appearance lane");
        }

        // ---- A surface's tab, likewise.
        {
            RenderSnapshot3D r;
            r.surfaces.push_back(ripple_surface());
            const FigureSnapshot fs = wrap(std::move(r));
            FigureWindowState st;
            const auto e = sweep_for(fs, st, [](const AxesEdit3D& a) { return !a.surfaces.empty(); });
            check(e && e->surfaces[0].plot_index == 0 && e->plot_ops.empty(),
                  "object tabs: and a surface's, on the surface lane");
        }

        // ---- A cloud's tab (Appearance over a vector table).
        {
            RenderSnapshot3D r;
            Scatter3DPlot c;
            c.x = std::vector<double>{1.0, 2.0, 3.0};
            c.y = std::vector<double>{4.0, 5.0, 6.0};
            c.z = std::vector<double>{7.0, 8.0, 9.0};
            r.scatter3d.push_back(std::move(c));
            const FigureSnapshot fs = wrap(std::move(r));
            FigureWindowState st;
            const auto e = sweep_for(fs, st, [](const AxesEdit3D& a) { return !a.scatter3d.empty(); });
            check(e && e->scatter3d[0].plot_index == 0 && e->plot_ops.empty(),
                  "object tabs: and a cloud's, on the scatter3d lane");
        }

        // ---- Scratch copies follow an object-count change (the Data panel's pull)
        // on their own.
        {
            RenderSnapshot3D r;
            Bar3DPlot red = bar3d_grid();
            red.opts.color = {1.0f, 0.0f, 0.0f, 1.0f};
            r.bars3d.push_back(red);
            FigureSnapshot fs = wrap(std::move(r));
            FigureWindowState st;
            pull_data_panel(st.data, st.selection, *normalize_selection(st.selection, fs));
            check(st.data.bars3d_local.size() == 1 && st.data.bars3d_local[0].color->r == 1.0f,
                  "object tabs: the copies are seeded from the snapshot");

            Bar3DPlot blue = bar3d_grid();
            blue.opts.color = {0.0f, 0.0f, 1.0f, 1.0f};
            RenderSnapshot3D* s3 = fs.axes[0].snap3d();
            s3->bars3d.insert(s3->bars3d.begin(), blue);
            PlaneSnapshot pl;
            s3->planes.push_back(pl);
            pull_data_panel(st.data, st.selection, *normalize_selection(st.selection, fs));
            check(st.data.bars3d_local.size() == 2 && st.data.bars3d_local[0].color->b == 1.0f &&
                  st.data.bars3d_local[1].color->r == 1.0f,
                  "object tabs: a grid inserted ahead re-seeds them, so index 0 is the new grid");
            check(st.data.planes_local.size() == 1,
                  "object tabs: and a plane added is picked up the same way");
        }
    }

    // HiDPI chrome scaling: apply_panel_style() runs every frame, and
    // ScaleAllSizes() multiplies in place, so it must rebuild from a default style.
    // Asserted by behaviour: the same scale twice gives the same style, and scaling
    // up then down returns exactly.
    void test_panel_dpi_scale() {
        std::printf("\n[panel: HiDPI chrome scaling]\n");

        using namespace sextant;

        ImGuiContext* ctx = ImGui::CreateContext();
        ImGui::SetCurrentContext(ctx);
        ImGui::GetIO().Fonts->AddFontDefault();

        // A sample of size fields.
        auto sample = [] {
            const ImGuiStyle& s = ImGui::GetStyle();
            return std::vector<float>{
                s.WindowPadding.x, s.WindowPadding.y, s.FramePadding.x, s.FramePadding.y,
                s.ItemSpacing.x, s.ItemSpacing.y, s.ItemInnerSpacing.x,
                s.IndentSpacing, s.ScrollbarSize, s.GrabMinSize,
                s.CellPadding.x, s.CellPadding.y, s.WindowMinSize.x,
                s.SeparatorTextPadding.x, s.FontScaleDpi,
            };
        };

        apply_panel_style(PanelTheme::Light, 1.0f);
        const std::vector<float> at_1x = sample();
        const ImVec4 light_bg = ImGui::GetStyle().Colors[ImGuiCol_WindowBg];

        apply_panel_style(PanelTheme::Light, 1.5f);
        const std::vector<float> at_15x = sample();

        check(ImGui::GetStyle().FontScaleDpi == 1.5f,
              "dpi: FontScaleDpi carries the scale exactly (this is what resizes the text)");
        check(at_1x.back() == 1.0f, "dpi: and is 1.0 at 100%");

        // Each is the truncated 1.5x of its unscaled value (ScaleAllSizes uses
        // ImTrunc: 3 -> 4, not 4.5).
        bool all_scaled = true;
        for (std::size_t i = 0; i + 1 < at_1x.size(); ++i)
            if (at_15x[i] != std::trunc(at_1x[i] * 1.5f)) {
                all_scaled = false;
                std::printf("    field %zu: %g at 1x -> %g at 1.5x, wanted %g\n",
                            i, static_cast<double>(at_1x[i]),
                            static_cast<double>(at_15x[i]),
                            static_cast<double>(std::trunc(at_1x[i] * 1.5f)));
            }
        check(all_scaled, "dpi: every sampled size field is trunc(1.5x) of its unscaled value");

        // A second call at the same scale changes nothing (no compounding).
        apply_panel_style(PanelTheme::Light, 1.5f);
        check(sample() == at_15x,
              "dpi: applying the same scale twice is the same style (no compounding)");

        // And back down.
        apply_panel_style(PanelTheme::Light, 1.0f);
        check(sample() == at_1x,
              "dpi: 1.5x then 1.0x returns exactly to the unscaled style");

        // Rescaling keeps the theme's colors.
        apply_panel_style(PanelTheme::Light, 1.5f);
        const ImVec4 light_bg_scaled = ImGui::GetStyle().Colors[ImGuiCol_WindowBg];
        apply_panel_style(PanelTheme::Dark, 1.5f);
        const ImVec4 dark_bg = ImGui::GetStyle().Colors[ImGuiCol_WindowBg];
        check(light_bg_scaled.x == light_bg.x && light_bg_scaled.y == light_bg.y &&
              light_bg_scaled.z == light_bg.z,
              "dpi: a rescale keeps the theme's own colours");
        check(dark_bg.x != light_bg.x || dark_bg.y != light_bg.y || dark_bg.z != light_bg.z,
              "dpi: and the theme still decides them (Dark differs from Light)");

        std::printf("  window padding %g -> %g, scrollbar %g -> %g, frame pad y %g -> %g\n",
                    static_cast<double>(at_1x[0]), static_cast<double>(at_15x[0]),
                    static_cast<double>(at_1x[8]), static_cast<double>(at_15x[8]),
                    static_cast<double>(at_1x[3]), static_cast<double>(at_15x[3]));

        // ---- Which scale the chrome is styled at.
        // Two platforms put the display's scale in different places, and the
        // panel must be scaled by it exactly once. As arithmetic, so the macOS
        // answer is checked here rather than assumed.
        check(chrome_scale_from(1.0f, 1.0f) == 1.0f,
              "dpi: a 100% display with no framebuffer scaling styles at 1.0");
        check(chrome_scale_from(1.5f, 1.0f) == 1.5f,
              "dpi: a 150% Windows display scales the window, so the chrome takes all of it");
        check(chrome_scale_from(2.0f, 2.0f) == 1.0f,
              "dpi: a Retina Mac scales the framebuffer instead, so the chrome takes none "
              "of it -- scaling by the content scale as well drew the panel 2x too big");
        check(chrome_scale_from(2.0f, 1.0f) == 2.0f,
              "dpi: and a 200% display that does not scale its framebuffer still takes all of it");
        check(chrome_scale_from(0.0f, 1.0f) == 1.0f && chrome_scale_from(1.5f, 0.0f) == 1.5f,
              "dpi: a scale nobody reported reads as 1");

        // The live link, and the half this platform owes. Both answers stated:
        // where the framebuffer carries no scaling the chrome scale *is* the
        // content scale, and where it carries all of it the chrome scale is 1.
        {
            GLContext gl({.width = 200, .height = 150, .title = "layout_test", .visible = false});
            const WindowLink& link = gl.link();
            check(link.chrome_scale() ==
                  chrome_scale_from(link.content_scale(), link.framebuffer_scale()),
                  "dpi: a window's chrome scale is that arithmetic over its own mirror");
            const bool fb_scales = link.framebuffer_scale() != 1.0f;
            check(fb_scales
                      ? link.chrome_scale() < link.content_scale()
                      : link.chrome_scale() == link.content_scale(),
                  "dpi: which is the content scale where the framebuffer is not scaled, "
                  "and less than it where it is");
            std::printf("  content %g, framebuffer %g -> chrome %g\n",
                        static_cast<double>(link.content_scale()),
                        static_cast<double>(link.framebuffer_scale()),
                        static_cast<double>(link.chrome_scale()));
        }

        ImGui::DestroyContext(ctx);
        ImGui::SetCurrentContext(nullptr);
    }

    // The per-object appearance lane (PlotStyleEdit) for 2D kinds, including on
    // planes. One body serves both thread sides (Axes::Impl and RenderSnapshot).
    void test_plot_style_lane() {
        std::printf("\n[the per-plot-object style lane]\n");

        using namespace sextant;

        // ---- A 2D target, addressed at the axes.
        {
            RenderSnapshot s;
            LinePlot lp;
            lp.x = CowVec<double>{std::vector<double>{0.0, 1.0}};
            lp.y = CowVec<double>{std::vector<double>{0.0, 1.0}};
            lp.opts.name = "series";
            lp.opts.hint_labels = {"a", "b"};
            s.lines.push_back(lp);

            HeatmapPlot hp;
            hp.rows = 2;
            hp.cols = 2;
            hp.data = CowVec<float>{std::vector<float>(4, 0.5f)};
            s.heatmaps.push_back(hp);

            LineOptions lo = s.lines[0].opts;
            lo.show_legend = false;
            lo.hint_labels.clear(); // a stale copy, as the panel's would be
            HeatmapOptions ho = s.heatmaps[0].opts;
            ho.colorbar = true;

            apply_plot_style_edits(s, {{0, -1, lo}, {0, -1, ho}});

            check(!s.lines[0].opts.show_legend && s.heatmaps[0].opts.colorbar,
                  "style lane: an edit reaches the object the variant names");
            check(s.lines[0].opts.name == "series",
                  "style lane: carrying the rest of the struct with it");
            check(s.lines[0].opts.hint_labels.size() == 2,
                  "style lane: but NOT hint_labels, which are data the table owns -- a stale "
                  "copy riding an appearance edit would silently revert them");

            // A stale index is skipped, not clamped.
            LineOptions gone = lo;
            gone.name = "should not appear";
            apply_plot_style_edits(s, {{7, -1, gone}});
            check(s.lines[0].opts.name == "series",
                  "style lane: an index naming no object is skipped, not clamped");

            // A plane-addressed edit doesn't apply to a 2D axes.
            LineOptions elsewhere = lo;
            elsewhere.name = "on a plane";
            apply_plot_style_edits(s, {{0, 1, elsewhere}});
            // Checked against the plane edit's own text, so failures don't cascade.
            check(s.lines[0].opts.name != "on a plane",
                  "style lane: a 2D target skips a plane-addressed edit");
        }

        // ---- A 3D target, addressed at a plane (plane -1 is skipped: 3D objects
        // have their own lanes).
        {
            RenderSnapshot3D r;
            PlaneSnapshot pl;
            LinePlot lp;
            lp.x = CowVec<double>{std::vector<double>{0.0, 1.0}};
            lp.y = CowVec<double>{std::vector<double>{0.0, 1.0}};
            lp.opts.name = "on the plane";
            pl.sheet.lines.push_back(lp);
            r.planes.push_back(std::move(pl));

            LineOptions lo = r.planes[0].sheet.lines[0].opts;
            lo.show_legend = false;
            AxesEdit3D e;
            e.plot_styles.push_back({0, 0, lo});
            const unsigned long long before = r.planes[0].style_generation;
            apply_axes3d_edit(r, e);
            check(!r.planes[0].sheet.lines[0].opts.show_legend,
                  "style lane: a plane-addressed edit reaches that plane's own object");
            // The plane's contents are a cached raster keyed on this, and a style
            // edit leaves data_generation alone.
            check(r.planes[0].style_generation != before,
                  "style lane: and bumps the plane's style_generation, so its raster redraws");

            // A plane that no longer exists is skipped, not clamped.
            AxesEdit3D stale;
            LineOptions relabel = lo;
            relabel.name = "nowhere";
            stale.plot_styles.push_back({0, 4, relabel});
            apply_axes3d_edit(r, stale);
            check(r.planes[0].sheet.lines[0].opts.name == "on the plane",
                  "style lane: and a plane index naming no plane is skipped");
        }

        // ---- Through a real FigureEditBox drain onto a published RenderSnapshot.
        {
            RenderSnapshot published;
            LinePlot lp;
            lp.x = CowVec<double>{std::vector<double>{0.0, 1.0}};
            lp.y = CowVec<double>{std::vector<double>{0.0, 1.0}};
            lp.opts.name = "series";
            published.lines.push_back(lp);

            LineOptions off;
            off.name = "series";
            off.show_legend = false;

            FigureEditBox box;
            box.update(1, [&](AxesEdit& e) { e.plot_styles.push_back({0, -1, off}); });
            auto drained = box.load_and_clear();
            check(drained && !drained->per_axes.empty(),
                  "style lane: the edit survives a FigureEditBox drain");

            if (drained && !drained->per_axes.empty()) {
                apply_plot_style_edits(published, drained->per_axes[0].second.plot_styles);
                check(!published.lines[0].opts.show_legend,
                      "style lane: and the render thread's snapshot takes it");
            }
        }

        // ---- The Data panel emits one: sweep clicks over the Appearance block.
        {
            FigureSnapshot fs = one_line_snapshot({0.0, 1.0, 2.0}, {0.0, 1.0, 4.0});
            fs.axes[0].snap2d()->lines[0].opts.name = "series";

            ImGuiContext* ctx = ImGui::CreateContext();
            ImGui::SetCurrentContext(ctx);
            ImGuiIO& io = ImGui::GetIO();
            io.DisplaySize = ImVec2(560.0f, 900.0f);
            io.DeltaTime = 1.0f / 60.0f;
            io.IniFilename = nullptr;
            io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
            io.Fonts->AddFontDefault();

            FigureWindowState st;
            FigureEditBox box;
            auto frame = [&] {
                ImGui::NewFrame();
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
                ImGui::SetNextWindowSize(ImVec2(520.0f, 860.0f));
                draw_data_window(fs, box, st);
                if (ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
                    ImGui::ClosePopupToLevel(0, false);
                ImGui::Render();
            };
            frame();
            frame();
            frame();

            // Find the Z-order row by dragging left, then reuse it at both int limits.
            const float double_click_time = io.MouseDoubleClickTime;
            io.MouseDoubleClickTime = 0.0f; // repeated drags must not enter text input
            auto drag = [&](float y, float dx) -> std::optional<int> {
                io.MousePos = ImVec2(280.0f, y);
                io.MouseDown[0] = true;
                frame();
                io.MousePos.x += dx;
                frame();
                io.MouseDown[0] = false;
                frame();
                auto e = box.load_and_clear();
                if (e && !e->per_axes.empty())
                    for (const auto& ps: e->per_axes[0].second.plot_styles)
                        if (const auto* o = std::get_if<LineOptions>(&ps.opts)) return o->zorder;
                return std::nullopt;
            };
            float row = 90.0f;
            for (; row < 400.0f; row += 4.0f)
                if (drag(row, -25.0f).value_or(0) < 0) break;
            check(row < 400.0f, "style lane: dragging Z-order left emits a negative zorder");
            auto at_limit = [&](int limit, int direction) {
                if (row >= 400.0f) return false;
                int& z = st.data.sheet_local.lines[0].zorder;
                z = limit - direction;
                const float dx = 25.0f * static_cast<float>(direction);
                // Overshoot by one, then push outward again. Only the first drag emits an edit.
                return drag(row, dx) == limit && z == limit && !drag(row, dx) && z == limit;
            };
            check(at_limit(std::numeric_limits<int>::max(), 1), "style lane: dragging right stops at INT_MAX");
            check(at_limit(std::numeric_limits<int>::min(), -1), "style lane: dragging left stops at INT_MIN");
            io.MouseDoubleClickTime = double_click_time;

            // Find the legend checkbox and the Name field (typed into; a click
            // alone emits nothing).
            // Each edit carries the whole scratch copy, so a typed name stays in
            // every later one: judge each field on its own.
            bool emitted = false, off = false, named = false;
            for (float y = 90.0f; y < 400.0f && !(off && named); y += 4.0f) {
                for (float x = 8.0f; x < 400.0f && !(off && named); x += 6.0f) {
                    io.MousePos = ImVec2(x, y);
                    io.MouseDown[0] = true;
                    frame();
                    io.MouseDown[0] = false;
                    frame();
                    // A click on a text field leaves it active; type into it.
                    io.AddInputCharacter(static_cast<unsigned>(0x5A)); // 'Z'
                    frame();
                    auto e = box.load_and_clear();
                    if (!e || e->per_axes.empty()) continue;
                    for (const auto& ps: e->per_axes[0].second.plot_styles)
                        if (const auto* o = std::get_if<LineOptions>(&ps.opts)) {
                            emitted = true;
                            if (o->name.find('Z') != std::string::npos) named = true;
                            if (!o->show_legend) off = true;
                        }
                }
            }
            ImGui::DestroyContext(ctx);
            ImGui::SetCurrentContext(nullptr);

            check(emitted, "style lane: the Data panel's Appearance block emits one");
            check(off, "style lane: and the legend checkbox is what it carries");
            check(named, "style lane: the Name field emits one too, carrying the typed label");
        }
    }

    // The Cosmetic panel's axis-position controls: scratch seeding for the
    // optional pins and each control's effect on the emitted AxesStyle. (Id
    // conflicts are covered by test_panel_id_conflicts().)
    void test_panel_axis_position() {
        std::printf("\n[Cosmetic panel: axis position]\n");

        using namespace sextant;

        // axis_position_combo()'s names must be in enum order.
        check(static_cast<int>(AxisPosition::Auto) == 0 &&
              static_cast<int>(AxisPosition::Low) == 1 &&
              static_cast<int>(AxisPosition::Mid) == 2 &&
              static_cast<int>(AxisPosition::High) == 3,
              "panel: AxisPosition is in the order the combo names it");

        auto run = [](const AxesStyle& seed, FigureWindowState& st) {
            FigureSnapshot fs = one_line_snapshot({0.0, 1.0, 2.0}, {0.0, 1.0, 4.0});
            fs.axes[0].snap2d()->axes_style = seed;

            ImGuiContext* ctx = ImGui::CreateContext();
            ImGui::SetCurrentContext(ctx);
            ImGuiIO& io = ImGui::GetIO();
            io.DisplaySize = ImVec2(480.0f, 3040.0f);
            io.DeltaTime = 1.0f / 60.0f;
            io.IniFilename = nullptr;
            io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
            io.Fonts->AddFontDefault();

            FigureEditBox box;
            auto frame = [&] {
                ImGui::NewFrame();
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
                ImGui::SetNextWindowSize(ImVec2(430.0f, 3000.0f));
                draw_cosmetic_window(fs, box, st);
                ImGui::Render();
            };
            frame();
            frame();
            ImGui::DestroyContext(ctx);
            ImGui::SetCurrentContext(nullptr);
        };

        // Seeding: an unset pin component seeds 0, not the previous subplot's.
        {
            AxesStyle seed;
            seed.xaxis_y = AxisPosition::Mid;
            seed.yaxis_x = AxisPosition::High;
            seed.origin_y = 3.5;
            seed.spines.top.on = false;

            FigureWindowState st;
            st.cosmetic.origin_x_scratch = 99.0; // a stale value the seed must overwrite
            run(seed, st);

            check(st.cosmetic.axes_style_local.xaxis_y == AxisPosition::Mid &&
                  st.cosmetic.axes_style_local.yaxis_x == AxisPosition::High &&
                  !st.cosmetic.axes_style_local.spines.top.on,
                  "panel: the placements and spine flags reach the panel's scratch");
            check(st.cosmetic.axes_style_local.origin_y.has_value() &&
                  *st.cosmetic.axes_style_local.origin_y == 3.5,
                  "panel: and so does a pinned origin component");
            check(near_px(static_cast<float>(st.cosmetic.origin_y_scratch), 3.5f),
                  "panel: the pin's drag box is seeded with the pinned value");
            check(st.cosmetic.origin_x_scratch == 0.0,
                  "panel: an unset component seeds 0, not the last subplot's number");
        }

        // Wiring: sweep the Axis group and identify each control by its effect on
        // the pushed AxesStyle.
        {
            FigureSnapshot fs = one_line_snapshot({0.0, 1.0, 2.0}, {0.0, 1.0, 4.0});

            ImGuiContext* ctx = ImGui::CreateContext();
            ImGui::SetCurrentContext(ctx);
            ImGuiIO& io = ImGui::GetIO();
            io.DisplaySize = ImVec2(480.0f, 3040.0f);
            io.DeltaTime = 1.0f / 60.0f;
            io.IniFilename = nullptr;
            io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
            io.Fonts->AddFontDefault();

            FigureWindowState st;
            FigureEditBox box;
            auto frame = [&] {
                ImGui::NewFrame();
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
                ImGui::SetNextWindowSize(ImVec2(430.0f, 3000.0f));
                draw_cosmetic_window(fs, box, st);
                // Close any combo popup so it doesn't cover later rows.
                if (ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
                    ImGui::ClosePopupToLevel(0, false);
                ImGui::Render();
            };
            frame();
            frame();
            // Re-open the sections before every probe (a click on a header closes
            // it).
            auto open_sections = [&] {
                if (ImGuiWindow* w = ImGui::FindWindowByName("Cosmetic"))
                    for (const char* s: {"Figure", "Axis", "Ticks", "Legend & colorbar"})
                        w->StateStorage.SetInt(panel_item_id(w, st.figure_id, s, st.selection.key()), 1);
            };
            open_sections();
            frame();
            frame();

            bool bottom_off = false, top_off = false, left_off = false, right_off = false;
            bool pinned_x = false, pinned_y = false;
            auto all_found = [&] {
                return bottom_off && top_off && left_off && right_off && pinned_x && pinned_y;
            };
            // 6 px steps across: checkboxes are ~19 px in ~107 px cells. The early
            // exit keeps it cheap.
            for (float y = 2.0f; y < 3000.0f && !all_found(); y += 4.0f) {
                for (float x = 8.0f; x < 420.0f && !all_found(); x += 6.0f) {
                    open_sections();
                    io.MousePos = ImVec2(x, y);
                    io.MouseDown[0] = true;
                    frame();
                    io.MouseDown[0] = false;
                    frame();
                    auto e = box.load_and_clear();
                    if (!e || e->per_axes.empty()) continue;
                    for (const auto& pa: e->per_axes) {
                        if (!pa.second.axes_style) continue;
                        const AxesStyle& s = *pa.second.axes_style;
                        if (!s.spines.bottom.on) bottom_off = true;
                        if (!s.spines.top.on) top_off = true;
                        if (!s.spines.left.on) left_off = true;
                        if (!s.spines.right.on) right_off = true;
                        if (s.origin_x) pinned_x = true;
                        if (s.origin_y) pinned_y = true;
                    }
                }
            }
            if (!all_found())
                std::printf("    reached: bottom=%d top=%d left=%d right=%d pin_x=%d pin_y=%d\n",
                            bottom_off, top_off, left_off, right_off, pinned_x, pinned_y);
            ImGui::DestroyContext(ctx);
            ImGui::SetCurrentContext(nullptr);

            check(bottom_off && top_off && left_off && right_off,
                  "panel: all four spine checkboxes are reachable and each clears its own edge");
            check(pinned_x && pinned_y,
                  "panel: both origin pins are reachable and each engages its own component");
        }
    }

    void test_panel_spines() {
        std::printf("\n[Cosmetic panel: spine rows and style replay]\n");
        using namespace sextant;
        constexpr Spine Spines::* edges[]{&Spines::bottom, &Spines::left, &Spines::top, &Spines::right};
        const char* names[]{"Bottom", "Left", "Top", "Right"};
        auto fig = Figure::create();
        auto host = fig->add_subplot(1, 1, 1);
        auto tx = host->twinx(), ty = host->twiny();
        host->set_axes_style({.spines = {.bottom = {.color = Color::Red}, .left = {.color = Color::Red},
                                        .top = {.color = Color::Red}, .right = {.color = Color::Red}}});
        tx->set_axes_style({.spines = {.right = {.color = Color::Blue}}});
        ty->set_axes_style({.spines = {.top = {.color = Color::Blue}}});
        auto& fi = detail::FigureAccess::impl(*fig);
        auto ctx = ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(480.0f, 3040.0f);
        io.DeltaTime = 1.0f / 60.0f;
        io.IniFilename = nullptr;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.Fonts->AddFontDefault();
        FigureWindowState st;
        const auto frame = [&] {
            const auto s = fi.host_frame();
            ImGui::NewFrame();
            ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
            ImGui::SetNextWindowSize(ImVec2(430.0f, 3000.0f));
            draw_cosmetic_window(*s, fi.edit_box, st);
            ImGui::Render();
        };
        const auto click = [&](float x, float y, int button) {
            io.AddMousePosEvent(x, y);
            frame();
            io.AddMouseButtonEvent(button, true);
            frame();
            io.AddMouseButtonEvent(button, false);
            frame();
            frame();
        };
        const auto style = [&](const FigureSnapshot& s) -> const AxesStyle& {
            return s.find2d(st.selection.key())->axes_style;
        };
        const auto edit_row = [&](int edge, int row, int rows) {
            const std::string label = std::string("panel: ") + (st.selection.layer ? "twin " : "host ") + names[edge];
            auto* win = ImGui::FindWindowByName("Cosmetic");
            auto* table = win ? ImGui::TableFindByID(panel_item_id(win, st.figure_id, "spines", st.selection.key())) : nullptr;
            check(table && table->CurrentRow + 1 == rows, label + " is in the spine table");
            if (!table || table->CurrentRow + 1 != rows) return;
            const float y = table->OuterRect.Min.y + table->OuterRect.GetHeight() * (float(row) + 0.5f) / float(rows);
            const float x = table->Columns[1].WorkMinX;
            const float square = win->FontRefSize + 2.0f * ImGui::GetStyle().FramePadding.y;
            click(x + square * 1.5f + ImGui::GetStyle().ItemInnerSpacing.x, y, 1);
            const auto& stack = ctx->OpenPopupStack;
            ImGuiWindow* popup = stack.empty() ? nullptr : stack.back().Window;
            check(popup != nullptr, label + " swatch opens its Follow menu");
            if (popup) {
                const ImVec2 center = popup->Rect().GetCenter();
                click(center.x, center.y, 0);
            }
            check(!(style(*fi.host_frame()).spines.*edges[edge]).color, label + " swatch clears its override");
            click(x + square * 0.5f, y, 0);
            check(!(style(*fi.host_frame()).spines.*edges[edge]).on, label + " checkbox disables its edge");
        };
        frame();
        frame();
        for (int layer : {kLayerTwinX, kLayerTwinY}) {
            st.selection.select_layer(layer, fi.slots[0].address().key(layer));
            frame();
            frame();
            const int edge = layer == kLayerTwinX ? 3 : 2;
            edit_row(edge, 0, 1);
            const auto preview = fi.host_frame();
            const Spine& own = preview->axes[0].snap2d()->axes_style.spines.*edges[edge];
            check(own.on && own.color && same_color(*own.color, Color::Red),
                  "panel: editing the twin edge leaves the corresponding host edge alone");
        }
        st.selection.select_layer(0);
        frame();
        frame();
        for (int i = 0; i < 4; ++i) edit_row(i, i, 4);
        ImGui::DestroyContext(ctx);
        ImGui::SetCurrentContext(nullptr);

        const FigureSnapshot before = fi.build_figure_snapshot();
        check(style(before).spines.bottom.on && before.find2d(before.axes[0].slot.twin_y)->axes_style.spines.top.on,
              "spine journal: panel preview has not changed the live styles");
        fi.apply_edits_and_publish();
        const auto replay = fi.build_figure_snapshot();
        bool host_replayed = true;
        for (auto edge : edges) {
            const Spine& e = replay.axes[0].snap2d()->axes_style.spines.*edge;
            host_replayed = host_replayed && !e.on && !e.color;
        }
        const auto& right = replay.find2d(replay.axes[0].slot.twin_x)->axes_style.spines.right;
        const auto& top = replay.find2d(replay.axes[0].slot.twin_y)->axes_style.spines.top;
        check(host_replayed && !right.on && !right.color && !top.on && !top.color,
              "spine journal: publishing replays both merged changes on each edited layer");
    }

    // The 3D half: six placements and three origin components.
    void test_panel_axis_position_3d() {
        std::printf("\n[3D Cosmetic panel: axis position]\n");

        using namespace sextant;

        auto make = [] {
            FigureSnapshot fs;
            RenderSnapshot3D r;
            r.title = "Box";
            r.xtitle = "x";
            r.ytitle = "y";
            r.ztitle = "z";
            fs.axes.push_back({{1, 1, 1}, std::move(r)});
            fs.generation = fs.data_generation = 1;
            return fs;
        };

        // Seeding, including z; stale scratch values are overwritten.
        {
            FigureSnapshot fs = make();
            AxesStyle& seed = fs.axes[0].snap3d()->axes_style;
            seed.xaxis_z = AxisPosition::High;
            seed.zaxis_y = AxisPosition::Mid;
            seed.origin_z = 2.5;

            ImGuiContext* ctx = ImGui::CreateContext();
            ImGui::SetCurrentContext(ctx);
            ImGuiIO& io = ImGui::GetIO();
            io.DisplaySize = ImVec2(480.0f, 3040.0f);
            io.DeltaTime = 1.0f / 60.0f;
            io.IniFilename = nullptr;
            io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
            io.Fonts->AddFontDefault();

            FigureWindowState st;
            st.cosmetic.origin_z_scratch = 99.0;
            FigureEditBox box;
            auto frame = [&] {
                ImGui::NewFrame();
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
                ImGui::SetNextWindowSize(ImVec2(430.0f, 3000.0f));
                draw_cosmetic_window(fs, box, st);
                ImGui::Render();
            };
            frame();
            frame();
            ImGui::DestroyContext(ctx);
            ImGui::SetCurrentContext(nullptr);

            check(st.cosmetic.axes_style_local.xaxis_z == AxisPosition::High &&
                  st.cosmetic.axes_style_local.zaxis_y == AxisPosition::Mid,
                  "3D panel: the z-involving placements reach the panel's scratch");
            check(near_px(static_cast<float>(st.cosmetic.origin_z_scratch), 2.5f),
                  "3D panel: and origin_z seeds its drag box");
        }

        // Wiring: sweep and identify by effect, re-opening sections per probe.
        {
            FigureSnapshot fs = make();

            ImGuiContext* ctx = ImGui::CreateContext();
            ImGui::SetCurrentContext(ctx);
            ImGuiIO& io = ImGui::GetIO();
            io.DisplaySize = ImVec2(480.0f, 3040.0f);
            io.DeltaTime = 1.0f / 60.0f;
            io.IniFilename = nullptr;
            io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
            io.Fonts->AddFontDefault();

            FigureWindowState st;
            FigureEditBox box;
            auto frame = [&] {
                ImGui::NewFrame();
                ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
                ImGui::SetNextWindowSize(ImVec2(430.0f, 3000.0f));
                draw_cosmetic_window(fs, box, st);
                if (ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
                    ImGui::ClosePopupToLevel(0, false);
                ImGui::Render();
            };
            frame();
            frame();
            auto open_sections = [&] {
                if (ImGuiWindow* w = ImGui::FindWindowByName("Cosmetic"))
                    for (const char* s: {"View", "Figure", "Axis", "Ticks", "Legend & colorbar"})
                        w->StateStorage.SetInt(panel_item_id(w, st.figure_id, s, st.selection.key()), 1);
            };
            open_sections();
            frame();
            frame();

            bool pin_x = false, pin_y = false, pin_z = false;
            auto all_found = [&] { return pin_x && pin_y && pin_z; };
            for (float y = 2.0f; y < 3000.0f && !all_found(); y += 4.0f) {
                for (float x = 8.0f; x < 420.0f && !all_found(); x += 6.0f) {
                    open_sections();
                    io.MousePos = ImVec2(x, y);
                    io.MouseDown[0] = true;
                    frame();
                    io.MouseDown[0] = false;
                    frame();
                    auto e = box.load_and_clear();
                    // 3D cosmetics travel in per_axes3d.
                    if (!e || e->per_axes3d.empty()) continue;
                    for (const auto& pa: e->per_axes3d) {
                        if (!pa.second.axes_style) continue;
                        const AxesStyle& s = *pa.second.axes_style;
                        if (s.origin_x) pin_x = true;
                        if (s.origin_y) pin_y = true;
                        if (s.origin_z) pin_z = true;
                    }
                }
            }
            if (!all_found())
                std::printf("    reached: pin_x=%d pin_y=%d pin_z=%d\n", pin_x, pin_y, pin_z);
            ImGui::DestroyContext(ctx);
            ImGui::SetCurrentContext(nullptr);

            check(pin_x && pin_y && pin_z,
                  "3D panel: all three origin pins are reachable and each engages its own component");
        }
    }
} // namespace lt
