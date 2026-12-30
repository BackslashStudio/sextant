// sextant_layout_test -- internal checks not reachable through
// <sextant/sextant.h>. Links sextant_static and includes src/ headers. One
// translation unit per subject; main.cpp calls them in order. This header
// holds the check counter and builders shared by more than one subject.
#pragma once

// Declarations only: nanovg.c already compiles stb_image's implementation.
#include "stb_image.h"

#include "edit_box.h"
#include "figure_edits.h"
#include "figure_export.h"
#include "renderer/data_renderer.h"
#include "renderer/gl_context.h"
#include "renderer/nvg_renderer.h"
#include "renderer/render_device.h"
#include "font_discovery.h"
#include "renderer/figure_layout.h"
#include "renderer/box3d.h"
#include "renderer/bar3d.h"
#include "renderer/plane2d.h"
#include "renderer/surface.h"
#include "renderer/surface_tri.h"
#include "renderer/painter3d.h"
#include "colormaps.h"
#include "coord_transform3d.h"
#include "text_metrics.h"
#include "contour.h"
#include "hint.h"
#include "widgets/cell_shading.h"
#include "widgets/data_panel.h"
#include "widgets/panel.h"
#include "widgets/imgui_context.h"
#include <imgui_internal.h>   // ImGuiWindow, TreeNodeSetOpen, the id-conflict detector
#include "widgets/panel_state.h"
#include "widgets/figure_context.h"
#include "widgets/plot_view.h"

#include <sextant/sextant.h>

#include "nanovg.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <optional>
#include <sstream>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace lt {
    // ---------------------------------------------------------------------------
    // The tally, shared by every .cpp and reported by main.cpp.
    // ---------------------------------------------------------------------------
    extern int g_checks;
    extern int g_failures;

    void check(bool ok, const std::string& what);

    // ---------------------------------------------------------------------------
    // Builders shared by more than one subject file.
    // ---------------------------------------------------------------------------

    // A one-line figure built directly (not via the public API), so tests can set
    // what layout keys on: font sizes, titles, tick overrides.
    sextant::FigureSnapshot make_snapshot(int rows, int cols, int n_cells,
                                          double x_scale = 1.0, double y_scale = 1.0);

    // what the window's shell hands the components, over a test's
    // FigureWindowState; and the inspectors in their windows, as the shell draws
    // them (window opened, figure id pushed).
    sextant::FigureContext panel_ctx(const sextant::FigureSnapshot& fs, sextant::FigureEditBox& box,
                                     sextant::FigureWindowState& st);
    void draw_cosmetic_window(const sextant::FigureSnapshot& fs, sextant::FigureEditBox& box,
                              sextant::FigureWindowState& st);
    void draw_data_window(const sextant::FigureSnapshot& fs, sextant::FigureEditBox& box,
                          sextant::FigureWindowState& st);

    // The shared slot view after a pull: what a component reads or writes first.
    sextant::SlotViewState& pulled_slot_view(const sextant::FigureSnapshot& fs,
                                             sextant::FigureWindowState& st);

    // The id an item labelled `label` gets directly inside panel window `w`, under
    // the figure id the shell pushes (for opening sections through window storage).
    ImGuiID panel_item_id(ImGuiWindow* w, std::uint64_t figure_id, const char* label, int key = 0);

    // One 2D axes holding one line, in the public snapshot shape (for panel tests).
    sextant::FigureSnapshot one_line_snapshot(const std::vector<double>& x,
                                              const std::vector<double>& y);

    // Reads the first axes-background rect (the frame) out of an SVG.
    bool read_first_svg_frame(const std::string& path, sextant::PlotRect& out);

    // Index extent by default ([0,cols] x [0,rows], as imshow()); `xr`/`yr`
    // override it.
    sextant::HeatmapPlot make_heatmap(int rows, int cols,
                                      const std::function<float(int, int)>& f,
                                      sextant::HeatmapOptions opts,
                                      std::optional<sextant::Range> xr = std::nullopt,
                                      std::optional<sextant::Range> yr = std::nullopt);

    // One empty 3D axes in a grid, with the camera the caller wants.
    sextant::FigureSnapshot make_snapshot3d(int rows, int cols, int index,
                                            sextant::Camera3D cam = {});

    bool near_px(float a, float b, float tol = 1e-3f);

    // ---------------------------------------------------------------------------
    // Comparing rendered pictures.
    // ---------------------------------------------------------------------------

    // GL_RENDERER of a hidden context, read once.
    const std::string& gl_renderer();

    // False on Apple's software renderer (the macOS CI runner), which does not
    // repeat an export exactly: a simple scene had 2 pixels off
    // by one level between identical exports, a depth-peeled one hundreds.
    bool renderer_repeats_exactly();

    // Pixels differing between two PNG files and the largest channel delta
    // among them; px is -1 if either is unreadable or the sizes differ.
    struct PixelDiff {
        int px = -1, worst = 0, w = 0, h = 0;
        int first_x = -1, first_y = -1; // first differing pixel, row-major
    };
    PixelDiff png_pixel_diff(const std::string& a_png, const std::string& b_png);

    // Two PNG files show the same picture: byte-identical, or, where the
    // renderer does not repeat itself, at most 0.1% of pixels off by at most 8
    // levels -- a real change moves far more, or by far more.
    bool same_picture(const std::string& a_png, const std::string& b_png);

    // Two rasters rendered in this process show the same picture: identical
    // where the renderer repeats itself, else at most 1% of pixels off by any
    // amount -- Apple's software renderer (the macOS CI runner) moves a few
    // pixels between two draws of one figure, up to ~50 levels in a
    // depth-peeled 3D scene (scene3d.cpp); a real difference moves far more.
    // The one way layout_test compares two rendered rasters: never compare
    // RgbaImage::pixels with == (CI's grep step rejects it). On a mismatch it
    // prints how many pixels differ and by how much, unless `quiet` (a control
    // that expects one).
    bool same_render(const sextant::RgbaImage& a, const sextant::RgbaImage& b, bool quiet = false);

    // The check that two renders differ: never !same_render, whose 1% allowance on
    // the software renderer swallows a small real change (a few tick labels). Any
    // pixel off where the renderer repeats itself, else at least 0.025% of pixels
    // off by more than 64 levels: its repeat noise stays under ~50 levels, and the
    // smallest real change checked (4 tick labels in 480x400) moves 261 such pixels.
    bool render_differs(const sextant::RgbaImage& a, const sextant::RgbaImage& b);

    // A plane carrying one heatmap, built directly.
    sextant::PlaneSnapshot make_plane(sextant::PlaneOrientation o, double offset,
                                      std::vector<float> data, int rows, int cols,
                                      sextant::Range xr, sextant::Range yr,
                                      sextant::HeatmapOptions ho = {});

    // Two planes, each with one line and one heatmap.
    sextant::RenderSnapshot3D two_plane_snapshot();

    // A grid of bars with distinct heights, u and v (bar3d hit-test and edit
    // checks).
    sextant::Bar3DPlot bar3d_grid();

    // A 3x3 sheet with a label per sample -- the surface counterpart of bar3d_grid().
    sextant::SurfacePlot ripple_surface();

    // ---------------------------------------------------------------------------
    // The suite, in main.cpp's order; one group per source file.
    // ---------------------------------------------------------------------------

    // text_metrics.cpp
    void test_text_metrics();

    void test_missing_font_fallback();

    void test_concurrent_measurement();

    void test_free_cells(); // free_cells.cpp

    // layout.cpp
    void test_font_size_drives_layout();

    void test_absent_decorations_cost_nothing();

    void test_wide_tick_labels();

    void test_zero_tick();
    void test_reversed_ticks();

    void test_grid_alignment();

    void test_margins();

    void test_degenerate_sizes();

    void test_legend_and_colorbar_carve();

    void test_multiple_colorbars();

    void test_colorbar_labels();

    void test_show_legend_and_new_keys();

    void test_png_svg_frame_agreement();

    void test_layout_cost();

    void test_figure_edit_lane();

    void test_public_margins_api();

    // frame_size.cpp
    void test_frame_size_round_trip();

    void test_frame_size_responds_to_layout();

    void test_public_frame_resize();

    void test_subplot_spans();

    // placement.cpp
    void test_extended_frame();

    void test_legend_anchors();
    void test_legend_layout();
    void test_figure_decorations();

    void test_colorbar_anchors();

    void test_placement_grid();

    void test_frame_size_round_trip_anchors();

    void test_placement_rendered();

    // stored_layout.cpp
    void test_stored_measure();

    void test_stored_inverse();

    void test_layout_store();

    void test_navigation_edits();

    void test_stored_export();

    // grid_ratios.cpp
    void test_grid_ratio_layout();

    void test_grid_ratio_inverse();

    void test_grid_ratio_api();

    void test_grid_ratio_journal();

    void test_grid_boundary_drag();

    // draw_order.cpp
    void test_draw_order_2d();

    void test_draw_order_plane();

    void test_draw_order_keys_and_hint();

    // zorder.cpp
    void test_zorder_order();
    void test_zorder_render();
    void test_zorder_api();
    void test_zorder_edit();

    // errorbar2d.cpp
    void test_errorbar_api();

    void test_errorbar_data();

    void test_errorbar_whisker_shape();

    void test_errorbar_rendered();

    void test_errorbar_hint_and_rows();

    // line2d.cpp
    void test_line_loop_segments();

    void test_line_loop_rendered();

    // axis_position.cpp
    void test_axis_placement();

    void test_axis_position_layout();

    void test_axis_origin_and_limits();

    void test_axis_position_rendered();

    void test_axis_placement3d();

    void test_axis_position_3d_plan();

    void test_axis_origin_3d_limits();

    // errorbar3d.cpp
    void test_errorbar3d_api();

    void test_errorbar3d_data();

    void test_errorbar3d_geometry();

    void test_errorbar3d_rendered();

    // contour.cpp
    void test_contour_tracing();

    void test_contour_planning();

    void test_contour_cache();

    // heatmap.cpp
    void test_heatmap_extent();

    void test_heatmap_extent_render();

    void test_heatmap_limits();

    // color.cpp
    void test_color_from_hex();
    void test_color_cycle();
    void test_colormap_registry();
    void test_colormap_cyclic();

    // axes3d.cpp
    void test_axes3d_projection();

    void test_axes3d_box_plan();
    void test_axes3d_visibility();

    void test_axes3d_limits_rescale_not_resize();

    void test_axes3d_coexistence();

    void test_axes3d_public_api();

    void test_annotation_invariance();

    void test_axes3d_render();

    // camera3d.cpp
    void test_camera_navigation();

    void test_camera_fit_and_pan();

    void test_perspective_projection();

    void test_perspective_near_clipping();

    void test_camera_edit_lane();

    // bar3d.cpp
    void test_bar3d_clip_matrix();

    void test_bar3d_ingest();

    void test_bar3d_faces();

    void test_bar3d_painter_order();

    void test_bar3d_hints();

    void test_bar3d_data_panel();

    // surface3d.cpp
    void test_surface_ingest();

    void test_surface_draw_order();

    void test_surface_colorbar();

    void test_surface_legend_key();

    void test_surface_render();

    void test_surface_data_panel();

    void test_surface_hints();

    // line3d.cpp
    void test_line3d_ingest();

    void test_line3d_render();

    void test_line3d_svg_order();

    void test_line3d_legend_and_colorbar();

    void test_line3d_hints_and_panel();

    // surface_tri.cpp
    void test_surface_tri_ingest();

    void test_surface_tri_render();

    void test_surface_tri_svg();

    void test_surface_tri_legend_and_colorbar();

    void test_surface_tri_hints_and_panel();

    void test_delaunay();

    // isosurface.cpp
    void test_isosurface();
    void test_isosurface_windowed();

    // volume.cpp
    void test_volume();

    // scatter3d.cpp
    void test_scatter3d_ingest();

    void test_scatter3d_render();

    void test_scatter3d_svg_order();

    void test_scatter3d_legend_and_colorbar();

    void test_scatter3d_hints();

    void test_scatter3d_data_panel();

    // plane2d.cpp
    void test_plane2d_ingest();

    void test_plane_raster();

    void test_plane2d_geometry();

    void test_plane2d_decoration_hoist();

    void test_axes3d_colorbar_style();

    // plane2d_render.cpp
    sextant::RgbaImage svg_image(const std::string& svg, std::size_t from = 0);

    // Read a gradient and locate the shape it paints in the SVG.
    namespace svg_probe {
        struct Grad {
            std::string id;
            float x1 = 0, y1 = 0, x2 = 0, y2 = 0;
            std::vector<std::array<float, 4>> stops; // offset, r, g, b
            std::size_t end = 0;
        };
        std::vector<Grad> gradients(const std::string& svg, const std::string& prefix);
        int max_diff(const unsigned char* p, int r, int g, int b);
    }
    bool plane_image_matches(sextant::FigureSnapshot fs, int w, int h);
    void test_plane2d_render();

    void test_plane2d_composite();

    void test_plane2d_kinds();

    void test_plane2d_legend_and_contours();

    // plane2d_panel.cpp
    void test_plane2d_edit_journal();

    void test_plane2d_data_tables();

    void test_plane2d_hints();

    void test_plane2d_visibility();

    // scene3d.cpp
    void test_wide_coordinates3d();

    void test_surface_shading_cache();
    void test_box_aspect_geometry_cache();

    void test_scene3d_order();

    void test_depth_peel_order();

    void test_png_peel_option();

    // peel_grazing.cpp
    void test_peel_transparent_layers();

    // scene3d_svg.cpp
    void test_svg_modes();
    void test_scene3d_svg_order();

    void test_scene3d_svg_wireframe();

    void test_export_budget();

    void test_painter3d();

    // cell_shading.cpp
    void test_cell_shading_ramp();

    void test_cell_shading_range();

    void test_cell_shading_cache();

    void test_data_panel_shading();

    // panel.cpp
    void test_cosmetic_panel_3d();

    void test_cosmetic_groups_3d();

    void test_cosmetic_groups_2d();

    void test_panel_id_conflicts();

    void test_figure_context();

    void test_subplot_selection();

    void test_data_panel_object_tabs();

    void test_plot_style_lane();

    void test_panel_axis_position();
    void test_panel_spines();

    void test_panel_axis_position_3d();

    void test_panel_dpi_scale();

    // Duplicate widget ids in a panel window, swept with the cursor (panel.cpp).
    struct IdConflictScan {
        int probes = 0;
        int conflicts = 0;
        ImGuiID first = 0;
    };

    IdConflictScan scan_panel_for_id_conflicts(
        const sextant::FigureSnapshot& fsnap,
        void (*draw)(const sextant::FigureSnapshot&, sextant::FigureEditBox&, sextant::FigureWindowState&),
        const char* window_name,
        std::initializer_list<const char *> sections);

    // dialogs.cpp
    void test_dialog_requests();

    void test_perform_save();

    void test_dialogs_drawn();

    // render_device.cpp
    void test_render_device_host_context();

    void test_render_device_two_figures();

    void test_render_device_caller_target();

    // plot_view.cpp
    void test_axes_layouts();

    void test_plot_view_draw();

    void test_plot_view_two_figures();

    // nav_history.cpp
    void test_box_zoom();

    void test_nav_history();

    void test_box_zoom_view();

    // window_shell.cpp
    void test_panel_imgui_setup();

    void test_figure_window_shell();

    // headless_export.cpp
    void test_headless_context();

    void test_headless_export();
    void test_svg_window_close();

    // PNG dpi: output pixels scale, the layout does not.
    void test_png_dpi();

    // messages.cpp
    void test_message_handler();

    // Before anything else raises the once-per-process broker warning.
    void test_message_handler_broker();
    void test_message_handler_show();

    // memory_export.cpp
    void test_memory_export();

    void test_memory_export_windowed();

    // window_broker.cpp
    void test_window_broker();

    void test_window_broker_pump();

    // window_input.cpp
    void test_window_input_queue();

    void test_window_input_requests();

    // read_back.cpp
    void test_read_back_2d();

    void test_read_back_3d();

    void test_title_journal();

    void test_camera_journal();

    void test_set_data_2d();

    void test_set_data_3d();

    void test_set_data_keep_aligned();

    void test_set_errorbar();
    void test_set_options();

    void test_data_op_stamps();

    void test_limit_journal();

    void test_style_journal();

    // figure_impl.cpp
    void test_figure_impl_access();
    void test_host_frame();

    // object_id.cpp
    void test_object_ids();

    // undo.cpp
    void test_undo();

    // background.cpp
    void test_background();

    // ticks_hidden.cpp
    void test_ticks_hidden();

    // scale.cpp
    void test_scale();

    // scale3d.cpp (the per-kind tests run in their kind's group)
    void test_scale3d_api();
    void test_scale3d_transform();
    void test_scale3d_limits();
    void test_scale3d_ticks();
    void test_scale3d_edit();
    void test_scatter3d_log();
    void test_line3d_log();
    void test_surface3d_log();
    void test_surface_tri_log();
    void test_bar3d_log();
    void test_errorbar3d_log();
    void test_quiver3d_log();
    void test_plane2d_log();
    void test_plane2d_log_contents();
    void test_scale3d_drops();
    void test_scale3d_minor();
    void test_scale3d_format();

    // axis_options.cpp
    void test_axis_options();

    // share.cpp
    void test_share();

    // twin.cpp
    void test_twin();
    // secondary_axis.cpp
    void test_secondary_axis();
    void test_cell_identity();

    // tick_style.cpp
    void test_tick_style();
    void test_spines();

    // yaml_io.cpp
    void test_yaml_io();
    void test_style_file();

    // aspect.cpp
    void test_aspect();

    // axis_off.cpp
    void test_axis_off();
    void test_pie();
    // polar.cpp
    void test_polar();
    // polar_kinds.cpp
    void test_polar_kinds();
    // polar_area.cpp
    void test_polar_area();

    // polar_gpu.cpp
    void test_polar_gpu();

    // edge_markers.cpp
    void test_edge_markers();
    void test_marker_shapes();
    void test_line_markers();
    void test_bound_panel();
    void test_marker_sizes();

    // alpha.cpp
    void test_alpha();

    // heatmap_rgb.cpp
    void test_heatmap_rgb();

    // heatmap_scale.cpp
    void test_heatmap_scale();

    // heatmap_tri.cpp
    void test_heatmap_tri();

    // color_norm.cpp
    void test_color_norm();

    // boundary_norm.cpp
    void test_boundary_norm();

    // contour_kind.cpp
    void test_contour_kind();

    // quiver3d.cpp
    void test_quiver3d();

    // norm3d.cpp
    void test_surface3d_norm();
    void test_surface_tri_norm();
    void test_scatter3d_norm();
    void test_line3d_norm();
    void test_scene3d_svg_norm();
    void test_norm3d_paths();

    // line_steps.cpp
    void test_line_steps();
    void test_line_steps_rendered();

    // bar_widths.cpp
    void test_bar_widths();

    // bar_orient.cpp
    void test_bar_orientation();
    void test_bar_orientation_rendered();
    void test_derived();

    // reference_lines.cpp
    void test_reference_lines();
    void test_reference_lines_rendered();
    void test_axline_sloped();
    void test_axline_sloped_rendered();
    void test_plane_axspan();

    // fill_between.cpp
    void test_fill_between();
    void test_bar_stack();
    void test_fill_between_rendered();

    // shapes.cpp
    void test_shape_geometry();
    void test_shapes_api();
    void test_shapes_rendered();
    void test_shapes_plane_rendered();
    void test_shapes_pick();
    void test_shapes_panel();
    void test_shapes_review_fixes();

    // quiver.cpp
    void test_quiver();
    void test_quiver_rendered();

    // pick_area.cpp
    void test_pick_areas();

    // visible.cpp
    void test_visible();

    // text.cpp
    void test_text();

    // rich_text.cpp
    void test_rich_text();
    // math_layout.cpp
    void test_math_layout();

    // describe.cpp
    void test_describe();

    // window_wait.cpp -- last: it opens real windows
    void test_wait_closed();
    void test_wait_failed_show();

    void test_run_until_closed();

    void test_frame_stats_any_thread();

    // events.cpp
    void test_event_channel();
    void test_event_key_names();
    void test_plot_events();
    void test_pick_events();
    void test_plot_events_in_panel();
    void test_event_delivery();
} // namespace lt
