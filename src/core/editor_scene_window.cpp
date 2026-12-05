#include "editor_scene_layers.h"
#include "editor_scene_panes.h"

namespace wormedit {
using editor_scene_detail::append_visible_bgm_lanes;
using editor_scene_detail::compose_bga_lane;
using editor_scene_detail::compose_scene_cursor;
using editor_scene_detail::compose_visible_layouts;
using editor_scene_detail::is_rect_intersecting_viewport;
using editor_scene_detail::is_valid_scene_index;
using editor_scene_detail::is_valid_scene_request_geometry;
using editor_scene_detail::is_valid_scene_view;
using editor_scene_detail::is_viewport_scroll_in_range;
using editor_scene_detail::ordered_vertical_bounds;
using editor_scene_detail::scene_canvas_rows;
using editor_scene_detail::scene_geometry_context_t;
using editor_scene_detail::scene_y_for_row;
using editor_scene_detail::unbounded_scene_budget_t;
using editor_scene_detail::visible_band_at_row;
using editor_scene_detail::visible_band_t;
using editor_scene_detail::visible_bgm_lanes_t;
using editor_scene_detail::visible_scene_rows;

namespace {
auto window_request_scalars(const editor_field_scene_request_t& request) {
    return std::tuple{request.field_left_pixels, request.field_width_pixels, request.scratch_on_right,
        request.split_stage_gutter_pixels, request.note_head_height_pixels,
        request.scroll_direction, request.comparison_difference_height_pixels,
        request.hold_body_width_ratio, request.bgm_pane_left_pixels,
        request.bgm_pane_width_pixels, request.bgm_lane_width_pixels,
        request.bgm_horizontal_scroll_pixels, request.bga_pane_left_pixels,
        request.bga_pane_width_pixels, request.include_virtual_bms_tail,
        request.solo_semantic_layer, request.maximum_grid_lines,
        request.maximum_authored_groupings, request.maximum_comparison_difference_rows,
        request.maximum_scene_primitives, request.maximum_composition_operations,
        request.grid_density.minimum_group_spacing_pixels,
        request.grid_density.minimum_beat_spacing_pixels,
        request.grid_density.minimum_active_snap_spacing_pixels};
}
auto has_window_edit_preview(const editor_interaction_view_model_t& view) -> bool {
    return view.hold() || !view.additional_keyboard_holds().empty() ||
        view.pending_virtual_hold || !view.pending_canvas_keyboard_holds.empty() ||
        view.gesture<pending_note_duration_gesture_t>() || view.gesture<pending_note_move_gesture_t>() ||
        view.gesture<note_paint_gesture_preview_t>();
}
auto is_window_bgm_width_current(const editor_field_scene_window_t& window,
                             const editor_field_scene_request_t& request) -> bool {
    const auto widths = request.bgm_lane_widths_pixels;
    if (window.bgm_lane_widths_snapshot.size() != widths.size()) return false;
    for (std::size_t index = 0; index < widths.size(); ++index) {
        const auto previous = window.bgm_lane_widths_snapshot[index];
        if (previous != widths[index] && !(std::isnan(previous) && std::isnan(widths[index])))
            return false;
    }
    return true;
}
auto scene_window_height(const editor_interaction_view_model_t& view,
                         const editor_field_scene_request_t& request) -> double {
    return view.viewport_height_pixels * 3.0 +
           request.retained_window_minimum_margin_pixels * 2.0;
}
auto is_window_key_current(const editor_field_scene_window_t& window,
                        const editor_interaction_view_model_t& view,
                        const editor_field_scene_request_t& request) -> bool {
    const auto& previous = window.view;
    return window.scene && previous.chart == view.chart &&
        previous.document_revision == view.document_revision && previous.cut_axis == view.cut_axis &&
        previous.pixels_per_standard_measure == view.pixels_per_standard_measure &&
        previous.viewport_height_pixels == scene_window_height(view, request) &&
        previous.bga_lane_visible == view.bga_lane_visible &&
        previous.bga_revealed_lane_mask == view.bga_revealed_lane_mask &&
        previous.bga_hidden_lane_mask == view.bga_hidden_lane_mask &&
        window.request.retained_window_minimum_margin_pixels ==
            request.retained_window_minimum_margin_pixels &&
        previous.active_snap_denominator == view.active_snap_denominator &&
        previous.active_snap_space == view.active_snap_space &&
        previous.selected_notes == view.selected_notes &&
        previous.selected_objects == view.selected_objects &&
        is_window_bgm_width_current(window, request) &&
        window_request_scalars(window.request) == window_request_scalars(request) &&
        window.request.required_semantic_layers == request.required_semantic_layers &&
        window.request.excluded_semantic_layers == request.excluded_semantic_layers;
}
auto is_view_within_window(const editor_field_scene_window_t& window,
                          const editor_interaction_view_model_t& view) -> bool {
    const auto begin = window.view.viewport_scroll_pixels;
    const auto end = begin + window.view.viewport_height_pixels;
    const auto height = view.viewport_height_pixels;
    const auto minimum_margin = std::max(height * 0.25,
        window.request.retained_window_minimum_margin_pixels);
    const auto low_margin = view.viewport_scroll_pixels - begin;
    const auto high_margin = end - view.viewport_scroll_pixels - height;
    // At the chart's beginning, the missing leading margin contains no objects.
    return low_margin >= std::min(minimum_margin, view.viewport_scroll_pixels) &&
           high_margin >= minimum_margin;
}
auto translated_window_rect(editor_field_rect_t rect, double shift) -> editor_field_rect_t {
    rect.top += shift;
    rect.bottom += shift;
    return rect;
}
template <typename Geometry>
void append_window_rects(const std::vector<Geometry>& source, std::vector<Geometry>& target,
                         double shift, double height) {
    target.reserve(source.size());
    for (const auto& value : source) {
        auto translated = value;
        translated.bounds = translated_window_rect(value.bounds, shift);
        if constexpr (std::is_same_v<Geometry, editor_field_bgm_event_geometry_t>)
            translated.head_bounds = translated_window_rect(value.head_bounds, shift);
        if (is_rect_intersecting_viewport(translated.bounds, height))
            target.push_back(std::move(translated));
    }
}
void append_window_holds(const editor_field_scene_view_t& source, editor_field_scene_view_t& target,
                         double shift, double clip_top, double clip_bottom) {
    target.hold_bodies.reserve(source.hold_bodies.size());
    for (const auto& value : source.hold_bodies) {
        auto translated = value;
        translated.bounds = translated_window_rect(value.bounds, shift);
        translated.bounds.top = std::max(translated.bounds.top, clip_top);
        translated.bounds.bottom = std::min(translated.bounds.bottom, clip_bottom);
        if (translated.bounds.top < translated.bounds.bottom)
            target.hold_bodies.push_back(std::move(translated));
    }
}
void append_window_grid(const editor_field_scene_view_t& source, editor_field_scene_view_t& target,
                        double shift) {
    for (const auto& value : source.grid_lines) {
        if (value.chart_row.whole_rows < target.visible_begin_row ||
            value.chart_row.whole_rows >= target.visible_end_row)
            continue;
        auto translated = value;
        translated.y_pixels += shift;
        target.grid_lines.push_back(std::move(translated));
    }
}
auto is_valid_window_request(const chart_document_t& chart, const editor_field_scene_index_t& index,
                          const editor_interaction_view_model_t& view,
                          const editor_field_scene_request_t& request) -> bool {
    return std::isfinite(request.retained_window_minimum_margin_pixels) &&
           request.retained_window_minimum_margin_pixels >= 0 &&
           std::isfinite(scene_window_height(view, request)) &&
           !has_window_edit_preview(view) && request.authored_groupings.empty() &&
           request.comparison_difference_rows.empty() && is_valid_scene_index(chart, index, view) &&
           is_valid_scene_view(view) &&
           is_valid_scene_request_geometry(request, view.viewport_height_pixels);
}
auto is_reusable_window_current(const editor_field_scene_window_t& window,
                             const editor_interaction_view_model_t& view,
                             const editor_field_scene_request_t& request) -> bool {
    return is_window_key_current(window, view, request) && is_view_within_window(window, view);
}
auto is_window_scroll_valid(const chart_document_t& chart, const editor_interaction_view_model_t& view,
                         const editor_field_scene_window_t& window) -> bool {
    const auto content_height = editor_axis_projection_t::from(view, chart.divisions_per_standard_measure)
        .content_height(window.canvas_rows);
    return is_viewport_scroll_in_range(
        view.viewport_scroll_pixels, view.viewport_height_pixels,
        editor_maximum_viewport_scroll(content_height, view.viewport_height_pixels,
                                       view.viewport_end_margin_fraction),
        view.viewport_minimum_margin_fraction);
}

auto is_scene_within_limit(const std::optional<editor_field_scene_view_t>& scene,
                           const diagnostic_list_t& diagnostics,
                           const editor_field_scene_request_t& request) -> bool {
    return scene && !diagnostic_queries::has_errors(diagnostics) &&
           scene->primitive_count() <= request.maximum_scene_primitives;
}
auto is_projected_window_within_limit(const editor_field_scene_view_result_t& result,
                                      const editor_field_scene_request_t& request) -> bool {
    return is_scene_within_limit(result.scene, result.diagnostics, request);
}
auto is_projected_window_within_limit(const editor_field_scene_view_outcome_t& result,
                                      const editor_field_scene_request_t& request) -> bool {
    return is_scene_within_limit(result.value, result.diagnostics, request);
}
auto rebuild_scene_window(const chart_document_t& chart, const editor_field_scene_index_t& index,
                          const editor_interaction_view_model_t& view,
                          const editor_field_scene_request_t& request,
                          editor_field_scene_window_t& window) -> bool {
    auto expanded = view;
    expanded.viewport_height_pixels = scene_window_height(view, request);
    expanded.viewport_scroll_pixels =
        std::max(0.0, view.viewport_scroll_pixels - view.viewport_height_pixels -
                         request.retained_window_minimum_margin_pixels);
    // A tall window at the end may exceed the allowed viewport scroll. Keep its
    // beginning in the content, while preserving coverage of the original view.
    diagnostic_list_t diagnostics;
    const auto canvas = scene_canvas_rows(chart, index, request, diagnostics);
    if (!canvas)
        return false;
    const auto content_height = static_cast<double>(*canvas) * view.pixels_per_standard_measure /
                                static_cast<double>(chart.divisions_per_standard_measure);
    expanded.viewport_scroll_pixels =
        std::min(expanded.viewport_scroll_pixels,
                 editor_maximum_viewport_scroll(content_height, expanded.viewport_height_pixels,
                                                expanded.viewport_end_margin_fraction));
    auto composed = editor_field_scene_view_result_t::from(chart, index, expanded, request);
    if (!composed.value || !composed.ok())
        return false;
    window.scene = std::move(composed.value);
    window.view = std::move(expanded);
    window.request = request;
    window.bgm_lane_widths_snapshot.assign(request.bgm_lane_widths_pixels.begin(),
                                           request.bgm_lane_widths_pixels.end());
    window.request.bgm_lane_widths_pixels = {};
    window.canvas_rows = *canvas;
    ++window.rebuild_count;
    return true;
}
} // namespace

auto can_reuse_editor_field_scene_window(const chart_document_t& chart,
                                         const editor_field_scene_index_t& index,
                                         const editor_interaction_view_model_t& view,
                                         const editor_field_scene_request_t& request,
                                         const editor_field_scene_window_t& window) -> bool {
    return is_valid_window_request(chart, index, view, request) &&
           is_reusable_window_current(window, view, request) &&
           is_window_scroll_valid(chart, view, window);
}
auto editor_field_scene_view_result_t::compose_window(const chart_document_t& chart,
                                                      const editor_field_scene_index_t& index,
                                                      const editor_interaction_view_model_t& view,
                                                      const editor_field_scene_request_t& request,
                                                      const editor_field_scene_window_t& window)
    -> editor_field_scene_view_outcome_t {
    auto metadata =
        editor_field_scene_window_metadata_view_t::compose(chart, index, view, request, window);
    auto result = std::move(metadata.projection).into_outcome();
    if (!result.value || !result.ok())
        return result;
    auto& scene = *result.value;
    // The metadata pass composes BGA events for metadata-only callers. The full
    // window path projects its cached event geometry below, so keep only that
    // shifted copy in the returned scene.
    scene.bga_events.clear();
    const auto shift = request.scroll_direction == editor_field_scroll_direction_t::down
                           ? view.viewport_height_pixels - window.view.viewport_height_pixels +
                                 view.viewport_scroll_pixels - window.view.viewport_scroll_pixels
                           : window.view.viewport_scroll_pixels - view.viewport_scroll_pixels;
    append_window_grid(*window.scene, scene, shift);
    append_window_rects(window.scene->note_endpoints, scene.note_endpoints, shift,
                        view.viewport_height_pixels);
    append_window_holds(*window.scene, scene, shift, metadata.hold_clip_top,
                        metadata.hold_clip_bottom);
    append_window_rects(window.scene->bgm_events, scene.bgm_events, shift,
                        view.viewport_height_pixels);
    append_window_rects(window.scene->bga_events, scene.bga_events, shift,
                        view.viewport_height_pixels);
    return result;
}

auto editor_field_scene_window_metadata_view_t::compose(const chart_document_t& chart,
                                                        const editor_field_scene_index_t& index,
                                                        const editor_interaction_view_model_t& view,
                                                        const editor_field_scene_request_t& request,
                                                        const editor_field_scene_window_t& window)
    -> editor_field_scene_window_metadata_view_t {
    editor_field_scene_window_metadata_view_t metadata;
    auto& result = metadata.projection;
    const auto visible = visible_scene_rows(chart, view, request, window.canvas_rows);
    editor_field_scene_view_t scene{.visible_begin_row = visible.begin,
                                    .visible_end_row = visible.end};
    scene_geometry_context_t geometry{chart,
                                      index,
                                      view,
                                      request,
                                      scene,
                                      result.diagnostics,
                                      visible.query_low,
                                      visible.query_high,
                                      visible.canvas_rows};
    const auto y_for_row = std::bind_front(scene_y_for_row, std::cref(chart), std::cref(view),
                                           request.scroll_direction);
    const unbounded_scene_budget_t consume{}, operate{};
    std::vector<visible_band_t> bands;
    if (!compose_visible_layouts(geometry, operate, consume, y_for_row, bands))
        return metadata;
    const auto [clip_top, clip_bottom] =
        ordered_vertical_bounds(y_for_row(visible.query_low), y_for_row(visible.query_high));
    metadata.hold_clip_top = clip_top;
    metadata.hold_clip_bottom = clip_bottom;
    visible_bgm_lanes_t bgm_lanes;
    if (request.bgm_pane_width_pixels > 0 &&
        !append_visible_bgm_lanes(geometry, operate, consume, bgm_lanes))
        return metadata;
    if (!compose_bga_lane(geometry, operate, consume, y_for_row))
        return metadata;
    const auto band_for_row = std::bind_front(visible_band_at_row, std::cref(bands));
    if (!compose_scene_cursor(geometry, consume, y_for_row, band_for_row))
        return metadata;
    result.scene = std::move(scene);
    return metadata;
}

auto editor_field_scene_window_metadata_view_t::from(const chart_document_t& chart,
                                                     const editor_field_scene_index_t& index,
                                                     const editor_interaction_view_model_t& view,
                                                     const editor_field_scene_request_t& request,
                                                     const editor_field_scene_window_t& window)
    -> editor_field_scene_window_metadata_view_t {
    if (!can_reuse_editor_field_scene_window(chart, index, view, request, window))
        return {};
    auto metadata =
        editor_field_scene_window_metadata_view_t::compose(chart, index, view, request, window);
    if (!is_projected_window_within_limit(metadata.projection, request))
        return {};
    return metadata;
}

auto editor_field_scene_view_result_t::from(const chart_document_t& chart,
                                            const editor_field_scene_index_t& index,
                                            const editor_interaction_view_model_t& view,
                                            const editor_field_scene_request_t& request,
                                            editor_field_scene_window_t& window)
    -> editor_field_scene_view_outcome_t {
    // Complex transient previews and authored grouping/comparison overlays keep
    // their existing validation and composition path.
    if (!is_valid_window_request(chart, index, view, request)) {
        window.scene.reset();
        return editor_field_scene_view_result_t::from(chart, index, view, request);
    }
    const auto matched = is_reusable_window_current(window, view, request);
    if (!matched && !rebuild_scene_window(chart, index, view, request, window)) {
        window.scene.reset();
        return editor_field_scene_view_result_t::from(chart, index, view, request);
    }
    if (!is_window_scroll_valid(chart, view, window))
        return editor_field_scene_view_result_t::from(chart, index, view, request);
    auto result =
        editor_field_scene_view_result_t::compose_window(chart, index, view, request, window);
    if (!is_projected_window_within_limit(result, request)) {
        window.scene.reset();
        return editor_field_scene_view_result_t::from(chart, index, view, request);
    }
    if (matched) ++window.reuse_count;
    return result;
}

auto editor_field_scene_view_t::from(const chart_document_t& chart,
                                     const editor_field_scene_index_t& index,
                                     const editor_interaction_view_model_t& view,
                                     const editor_field_scene_request_t& request,
                                     editor_field_scene_window_t& window)
    -> editor_field_scene_view_result_t {
    return editor_field_scene_view_result_t::from(
        editor_field_scene_view_result_t::from(chart, index, view, request, window));
}

} // namespace wormedit
