// sextant_layout_test entry point; the checks live in the subject .cpp files.
//
// sextant_layout_test [group...]: no argument runs every group; a group is the subject
// file that defines the tests (`scene3d` = scene3d.cpp). --list-groups lists them
// without opening a context. Timings and check counts are printed per group.
#include "layout_test.h"
#include "gl_poison.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace lt;

namespace {
    struct Test {
        const char* group;
        void (*run)();
    };

    // The run order, kept by a filtered run too. errorbar3d follows the kinds that carry
    // one (scatter3d, line3d); window_wait and events' last tests open real windows, so
    // they come last.
    const Test kTests[] = {
        {"text_metrics", test_text_metrics},
        {"text_metrics", test_missing_font_fallback},
        {"text_metrics", test_concurrent_measurement},
        {"free_cells", test_free_cells},
        {"layout", test_font_size_drives_layout},
        {"layout", test_absent_decorations_cost_nothing},
        {"layout", test_wide_tick_labels},
        {"layout", test_zero_tick},
        {"layout", test_reversed_ticks},
        {"layout", test_grid_alignment},
        {"layout", test_margins},
        {"layout", test_degenerate_sizes},
        {"layout", test_legend_and_colorbar_carve},
        {"layout", test_multiple_colorbars},
        {"layout", test_colorbar_labels},
        {"layout", test_show_legend_and_new_keys},
        {"layout", test_png_svg_frame_agreement},
        {"layout", test_layout_cost},
        {"layout", test_figure_edit_lane},
        {"layout", test_public_margins_api},
        {"frame_size", test_frame_size_round_trip},
        {"frame_size", test_frame_size_responds_to_layout},
        {"frame_size", test_public_frame_resize},
        {"frame_size", test_subplot_spans},
        {"placement", test_extended_frame},
        {"placement", test_legend_anchors},
        {"legend_layout", test_legend_layout},
        {"figure_decorations", test_figure_decorations},
        {"placement", test_colorbar_anchors},
        {"placement", test_placement_grid},
        {"placement", test_frame_size_round_trip_anchors},
        {"placement", test_placement_rendered},
        {"stored_layout", test_stored_measure},
        {"stored_layout", test_stored_inverse},
        {"stored_layout", test_layout_store},
        {"stored_layout", test_navigation_edits},
        {"stored_layout", test_stored_export},
        {"grid_ratios", test_grid_ratio_layout},
        {"grid_ratios", test_grid_ratio_inverse},
        {"grid_ratios", test_grid_ratio_api},
        {"grid_ratios", test_grid_ratio_journal},
        {"grid_ratios", test_grid_boundary_drag},
        {"errorbar2d", test_errorbar_api},
        {"errorbar2d", test_errorbar_data},
        {"errorbar2d", test_errorbar_whisker_shape},
        {"errorbar2d", test_errorbar_rendered},
        {"errorbar2d", test_errorbar_hint_and_rows},
        {"draw_order", test_draw_order_2d},
        {"draw_order", test_draw_order_plane},
        {"draw_order", test_draw_order_keys_and_hint},
        {"zorder", test_zorder_order},
        {"zorder", test_zorder_render},
        {"zorder", test_zorder_api},
        {"zorder", test_zorder_edit},
        {"line2d", test_line_loop_segments},
        {"line2d", test_line_loop_rendered},
        {"axis_position", test_axis_placement},
        {"axis_position", test_axis_position_layout},
        {"axis_position", test_axis_origin_and_limits},
        {"axis_position", test_axis_position_rendered},
        {"axis_position", test_axis_placement3d},
        {"axis_position", test_axis_position_3d_plan},
        {"axis_position", test_axis_origin_3d_limits},
        {"contour", test_contour_tracing},
        {"contour", test_contour_planning},
        {"contour", test_contour_cache},
        {"heatmap", test_heatmap_extent},
        {"heatmap", test_heatmap_extent_render},
        {"heatmap", test_heatmap_limits},
        {"color", test_color_from_hex},
        {"color", test_color_cycle},
        {"color", test_colormap_registry},
        {"color", test_colormap_cyclic},
        {"axes3d", test_axes3d_projection},
        {"axes3d", test_axes3d_box_plan},
        {"axes3d", test_axes3d_visibility},
        {"axes3d", test_axes3d_limits_rescale_not_resize},
        {"axes3d", test_axes3d_coexistence},
        {"axes3d", test_axes3d_public_api},
        {"axes3d", test_axes3d_render},
        {"camera3d", test_camera_navigation},
        {"camera3d", test_camera_fit_and_pan},
        {"camera3d", test_perspective_projection},
        {"camera3d", test_perspective_near_clipping},
        {"axes3d", test_annotation_invariance},
        {"bar3d", test_bar3d_clip_matrix},
        {"bar3d", test_bar3d_ingest},
        {"bar3d", test_bar3d_faces},
        {"bar3d", test_bar3d_painter_order},
        {"surface3d", test_surface_ingest},
        {"surface3d", test_surface_draw_order},
        {"surface3d", test_surface_colorbar},
        {"surface3d", test_surface_legend_key},
        {"plane2d", test_plane2d_ingest},
        {"plane2d", test_plane_raster},
        {"plane2d", test_plane2d_geometry},
        {"plane2d", test_plane2d_decoration_hoist},
        {"plane2d", test_axes3d_colorbar_style},
        {"scene3d", test_wide_coordinates3d},
        {"scene3d", test_surface_shading_cache},
        {"scene3d", test_box_aspect_geometry_cache},
        {"scene3d", test_scene3d_order},
        {"scene3d", test_depth_peel_order},
        {"scene3d_svg", test_svg_modes},
        {"scene3d_svg", test_scene3d_svg_order},
        {"scene3d_svg", test_scene3d_svg_wireframe},
        {"scene3d_svg", test_export_budget},
        {"scene3d", test_png_peel_option},
        {"peel_grazing", test_peel_transparent_layers},
        {"scene3d_svg", test_painter3d},
        {"surface3d", test_surface_render},
        {"plane2d_render", test_plane2d_render},
        {"plane2d_render", test_plane2d_composite},
        {"plane2d_render", test_plane2d_kinds},
        {"plane2d_render", test_plane2d_legend_and_contours},
        {"plane2d_render", test_plane2d_log},
        {"plane2d_svg", test_plane2d_log_contents},
        {"plane2d_panel", test_plane2d_edit_journal},
        {"plane2d_panel", test_plane2d_data_tables},
        {"plane2d_panel", test_plane2d_hints},
        {"bar3d", test_bar3d_hints},
        {"bar3d", test_bar3d_data_panel},
        {"bar3d", test_bar3d_log},
        {"surface3d", test_surface_data_panel},
        {"surface3d", test_surface_hints},
        {"surface3d", test_surface3d_log},
        {"scatter3d", test_scatter3d_ingest},
        {"scatter3d", test_scatter3d_render},
        {"scatter3d", test_scatter3d_svg_order},
        {"scatter3d", test_scatter3d_legend_and_colorbar},
        {"scatter3d", test_scatter3d_hints},
        {"scatter3d", test_scatter3d_data_panel},
        {"scatter3d", test_scatter3d_log},
        {"line3d", test_line3d_ingest},
        {"line3d", test_line3d_render},
        {"line3d", test_line3d_svg_order},
        {"line3d", test_line3d_legend_and_colorbar},
        {"line3d", test_line3d_hints_and_panel},
        {"line3d", test_line3d_log},
        {"errorbar3d", test_errorbar3d_api},
        {"errorbar3d", test_errorbar3d_data},
        {"errorbar3d", test_errorbar3d_geometry},
        {"errorbar3d", test_errorbar3d_rendered},
        {"errorbar3d", test_errorbar3d_log},
        {"surface_tri", test_surface_tri_ingest},
        {"surface_tri", test_surface_tri_render},
        {"surface_tri", test_surface_tri_svg},
        {"surface_tri", test_surface_tri_legend_and_colorbar},
        {"surface_tri", test_surface_tri_hints_and_panel},
        {"surface_tri", test_delaunay},
        {"surface_tri", test_surface_tri_log},
        {"isosurface", test_isosurface},
        {"volume", test_volume},
        {"plane2d_panel", test_plane2d_visibility},
        {"camera3d", test_camera_edit_lane},
        {"panel", test_cosmetic_panel_3d},
        {"panel", test_cosmetic_groups_3d},
        {"panel", test_cosmetic_groups_2d},
        {"panel", test_panel_id_conflicts},
        {"panel", test_subplot_selection},
        {"panel", test_figure_context},
        {"panel", test_data_panel_object_tabs},
        {"panel", test_plot_style_lane},
        {"panel", test_panel_axis_position},
        {"panel", test_panel_spines},
        {"panel", test_panel_axis_position_3d},
        {"panel", test_panel_dpi_scale},
        {"dialogs", test_dialog_requests},
        {"dialogs", test_perform_save},
        {"dialogs", test_dialogs_drawn},
        {"render_device", test_render_device_host_context},
        {"render_device", test_render_device_two_figures},
        {"render_device", test_render_device_caller_target},
        {"plot_view", test_axes_layouts},
        {"plot_view", test_plot_view_draw},
        {"plot_view", test_plot_view_two_figures},
        {"nav_history", test_box_zoom},
        {"nav_history", test_nav_history},
        {"nav_history", test_box_zoom_view},
        {"window_shell", test_panel_imgui_setup},
        {"window_shell", test_figure_window_shell},
        {"cell_shading", test_cell_shading_ramp},
        {"cell_shading", test_cell_shading_range},
        {"cell_shading", test_cell_shading_cache},
        {"cell_shading", test_data_panel_shading},
        {"headless_export", test_headless_context},
        {"headless_export", test_headless_export},
        {"headless_export", test_png_dpi},
        {"messages", test_message_handler},
        {"messages", test_message_handler_broker},
        {"messages", test_message_handler_show},
        {"memory_export", test_memory_export},
        {"window_broker", test_window_broker},
        {"window_broker", test_window_broker_pump},
        {"window_input", test_window_input_queue},
        {"window_input", test_window_input_requests},
        {"events", test_event_channel},
        {"events", test_event_key_names},
        {"events", test_plot_events},
        {"events", test_pick_events},
        {"read_back", test_read_back_2d},
        {"read_back", test_read_back_3d},
        {"read_back", test_title_journal},
        {"read_back", test_camera_journal},
        {"read_back", test_set_data_2d},
        {"read_back", test_set_data_3d},
        {"read_back", test_set_data_keep_aligned},
        {"read_back", test_set_errorbar},
        {"read_back", test_set_options},
        {"read_back", test_data_op_stamps},
        {"read_back", test_limit_journal},
        {"read_back", test_style_journal},
        {"figure_impl", test_figure_impl_access},
        {"figure_impl", test_host_frame},
        {"object_id", test_object_ids},
        {"undo", test_undo},
        {"background", test_background},
        {"ticks_hidden", test_ticks_hidden},
        {"scale", test_scale},
        {"scale3d", test_scale3d_api},
        {"scale3d", test_scale3d_transform},
        {"scale3d", test_scale3d_limits},
        {"scale3d", test_scale3d_ticks},
        {"scale3d", test_scale3d_edit},
        {"scale3d", test_scale3d_drops},
        {"scale3d", test_scale3d_minor},
        {"scale3d", test_scale3d_format},
        {"axis_options", test_axis_options},
        {"share", test_share},
        {"twin", test_twin},
        {"secondary_axis", test_secondary_axis},
        {"cell_identity", test_cell_identity},
        {"tick_style", test_tick_style},
        {"spines", test_spines},
        {"yaml_io", test_yaml_io},
        {"style_file", test_style_file},
        {"aspect", test_aspect},
        {"axis_off", test_axis_off},
        {"pie", test_pie},
        {"polar", test_polar},
        {"polar_kinds", test_polar_kinds},
        {"polar_area", test_polar_area},
        {"polar_gpu", test_polar_gpu},
        {"edge_markers", test_edge_markers},
        {"marker_shapes", test_marker_shapes},
        {"line_markers", test_line_markers},
        {"bound_panel", test_bound_panel},
        {"marker_sizes", test_marker_sizes},
        {"alpha", test_alpha},
        {"heatmap_rgb", test_heatmap_rgb},
        {"heatmap_scale", test_heatmap_scale},
        {"heatmap_tri", test_heatmap_tri},
        {"color_norm", test_color_norm},
        {"boundary_norm", test_boundary_norm},
        {"contour_kind", test_contour_kind},
        {"quiver3d", test_quiver3d},
        {"quiver3d", test_quiver3d_log},
        {"surface3d", test_surface3d_norm},
        {"surface_tri", test_surface_tri_norm},
        {"scatter3d", test_scatter3d_norm},
        {"line3d", test_line3d_norm},
        {"scene3d_svg", test_scene3d_svg_norm},
        {"surface_tri", test_norm3d_paths},
        {"line_steps", test_line_steps},
        {"line_steps", test_line_steps_rendered},
        {"bar_widths", test_bar_widths},
        {"bar_orient", test_bar_orientation},
        {"bar_orient", test_bar_orientation_rendered},
        {"derived", test_derived},
        {"reference_lines", test_reference_lines},
        {"reference_lines", test_reference_lines_rendered},
        {"reference_lines", test_axline_sloped},
        {"reference_lines", test_axline_sloped_rendered},
        {"reference_lines", test_plane_axspan},
        {"fill_between", test_fill_between},
        {"bar_stack", test_bar_stack},
        {"fill_between", test_fill_between_rendered},
        {"shapes", test_shape_geometry},
        {"shapes", test_shapes_api},
        {"shapes", test_shapes_rendered},
        {"shapes", test_shapes_plane_rendered},
        {"shapes", test_shapes_pick},
        {"shapes", test_shapes_panel},
        {"shapes", test_shapes_review_fixes},
        {"quiver", test_quiver},
        {"quiver", test_quiver_rendered},
        {"pick_area", test_pick_areas},
        {"visible", test_visible},
        {"text", test_text},
        {"rich_text", test_rich_text},
        {"math_layout", test_math_layout},
        {"describe", test_describe},
        {"headless_export", test_svg_window_close},
        {"memory_export", test_memory_export_windowed},
        {"isosurface", test_isosurface_windowed},
        {"window_wait", test_wait_closed},
        {"window_wait", test_wait_failed_show},
        {"window_wait", test_run_until_closed},
        {"window_wait", test_frame_stats_any_thread},
        {"events", test_plot_events_in_panel},
        {"events", test_event_delivery},
    };

    struct Tally {
        std::string group;
        int checks = 0;
        int failures = 0;
        double seconds = 0;
    };
}

int main(int argc, char** argv) {
    std::vector<std::string> groups;   // each once, in run order
    for (const Test& t : kTests) {
        if (std::find(groups.begin(), groups.end(), t.group) == groups.end()) groups.emplace_back(t.group);
    }
    const std::vector<std::string> wanted(argv + 1, argv + argc);
    if (wanted.size() == 1 && wanted.front() == "--list-groups") {
        for (const auto& group : groups) std::puts(group.c_str());
        return 0;
    }
    for (const std::string& w : wanted) {
        if (std::find(groups.begin(), groups.end(), w) == groups.end()) {
            std::fprintf(stderr, "unknown group '%s'; the groups are:\n", w.c_str());
            for (const std::string& g : groups) std::fprintf(stderr, "  %s\n", g.c_str());
            return 2;
        }
    }

    // Unbuffered, so output up to a crash isn't lost.
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::printf("=== sextant_layout_test ===\n\n");

    // gl_renderer() opens and closes a context of its own on its first call, which
    // leaves no context current; made here, that can't happen inside a group's
    // context (`polar_gpu` alone failed that way). It also loads GLAD.
    using Clock = std::chrono::steady_clock;
    const auto start = Clock::now();
    gl_renderer();

    // SEXTANT_POISON_GL=<seed>: every GL allocation made without data starts as
    // random bytes, so output that changes with the seed read memory never written.
    if (const char* seed = std::getenv("SEXTANT_POISON_GL")) {
        install_gl_poison(static_cast<unsigned>(std::strtoul(seed, nullptr, 10)));
        std::printf("GL allocations poisoned, seed %s\n\n", seed);
    }

    std::vector<Tally> tallies;
    for (const Test& t : kTests) {
        if (!wanted.empty() && std::find(wanted.begin(), wanted.end(), t.group) == wanted.end()) continue;
        const int checks = g_checks;
        const int failures = g_failures;
        const auto before = Clock::now();
        t.run();
        const double elapsed = std::chrono::duration<double>(Clock::now() - before).count();
        auto it = std::find_if(tallies.begin(), tallies.end(), [&](const Tally& y) { return y.group == t.group; });
        if (it == tallies.end()) it = tallies.insert(tallies.end(), Tally{t.group});
        it->seconds += elapsed;
        it->checks += g_checks - checks;
        it->failures += g_failures - failures;
    }

    if (std::getenv("SEXTANT_POISON_GL")) {
        const PoisonCounts n = gl_poison_counts();
        std::printf("\npoisoned: %d textures, %d renderbuffers, %d buffers\n",
                    n.textures, n.renderbuffers, n.buffers);
    }
    std::printf("\nper group:\n");
    for (const Tally& y : tallies) {
        std::printf("  %-18s %5d checks  %7.3f s", y.group.c_str(), y.checks, y.seconds);
        if (y.failures) std::printf(", %d failures", y.failures);
        std::printf("\n");
    }
    std::printf("\nTotal time: %.3f s\n", std::chrono::duration<double>(Clock::now() - start).count());
    std::printf("%d checks, %d failures\n", g_checks, g_failures);
    // A run that made no checks proves nothing.
    return g_failures == 0 && g_checks > 0 ? 0 : 1;
}
