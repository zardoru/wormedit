#include "editor_scene_layers.h"
#include "editor_scene_panes.h"

namespace wormedit {

namespace editor_scene_detail {

auto is_valid_scene_index(const chart_document_t& chart, const editor_field_scene_index_t& index,
                       const editor_interaction_view_model_t& view) -> bool {
    return view.chart == chart.id && index.is_current(chart.id, view.document_revision) && index.is_valid();
}

auto is_valid_scene_request_geometry(const editor_field_scene_request_t& request,
                                  double viewport_height) -> bool {
    return is_finite_nonnegative(request.field_left_pixels) &&
           std::isfinite(request.field_width_pixels) && request.field_width_pixels > 0.0 &&
           is_finite_nonnegative(request.split_stage_gutter_pixels) &&
           std::isfinite(request.note_head_height_pixels) &&
           request.note_head_height_pixels > 0.0 &&
           (request.scroll_direction == editor_field_scroll_direction_t::down ||
            request.scroll_direction == editor_field_scroll_direction_t::up) &&
           (!request.fixed_cursor_screen_y_pixels ||
            (std::isfinite(*request.fixed_cursor_screen_y_pixels) &&
             *request.fixed_cursor_screen_y_pixels >= 0.0 &&
             *request.fixed_cursor_screen_y_pixels <= viewport_height)) &&
           std::isfinite(request.comparison_difference_height_pixels) &&
           request.comparison_difference_height_pixels > 0.0 &&
           std::isfinite(request.hold_body_width_ratio) && request.hold_body_width_ratio > 0.0 &&
           request.hold_body_width_ratio <= 1.0 &&
           is_finite_nonnegative(request.bgm_pane_left_pixels) &&
           is_finite_nonnegative(request.bgm_pane_width_pixels) &&
           std::isfinite(request.bgm_pane_left_pixels + request.bgm_pane_width_pixels) &&
           std::isfinite(request.bgm_lane_width_pixels) && request.bgm_lane_width_pixels > 0.0 &&
           is_finite_nonnegative(request.bgm_horizontal_scroll_pixels) &&
           is_finite_nonnegative(request.bga_pane_left_pixels) &&
           is_finite_nonnegative(request.bga_pane_width_pixels) &&
           std::isfinite(request.bga_pane_left_pixels + request.bga_pane_width_pixels);
}

auto is_valid_scene_request_limits(const editor_field_scene_request_t& request) -> bool {
    return request.maximum_grid_lines != 0 && request.maximum_authored_groupings != 0 &&
           request.authored_groupings.size() <= request.maximum_authored_groupings &&
           request.maximum_comparison_difference_rows != 0 &&
           request.comparison_difference_rows.size() <=
               request.maximum_comparison_difference_rows &&
           request.maximum_scene_primitives != 0 && request.maximum_composition_operations != 0;
}

auto is_valid_scene_view(const editor_interaction_view_model_t& view) -> bool {
    return std::isfinite(view.pixels_per_standard_measure) &&
           view.pixels_per_standard_measure >= minimum_pixels_per_standard_measure &&
           view.pixels_per_standard_measure <= maximum_pixels_per_standard_measure &&
           std::isfinite(view.viewport_scroll_pixels) &&
           std::isfinite(view.viewport_height_pixels) && view.viewport_height_pixels > 0.0 &&
           is_editor_viewport_margins_valid(view.viewport_minimum_margin_fraction,
                                         view.viewport_end_margin_fraction);
}

auto scene_canvas_rows(const chart_document_t& chart, const editor_field_scene_index_t& index,
                       const editor_field_scene_request_t& request, diagnostic_list_t& diagnostics)
    -> std::optional<std::uint64_t> {
    if (!request.include_virtual_bms_tail || !has_chart_virtual_tail(chart)) {
        return index.measures.total_rows;
    }
    auto built = build_virtual_canvas(chart);
    if (const auto* failures = std::get_if<diagnostic_list_t>(&built)) {
        diagnostics = *failures;
        return std::nullopt;
    }
    return std::get<virtual_canvas_t>(built).total_rows;
}

auto is_valid_scene_paint_preview(const editor_interaction_view_model_t& view,
                               const editor_field_scene_index_t& index,
                               diagnostic_list_t& diagnostics) -> bool {
    if (!view.gesture<note_paint_gesture_preview_t>()) {
        return true;
    }
    const auto& pending = *view.gesture<note_paint_gesture_preview_t>();
    if (!pending.stamp.is_revision_current(index.document_revision)) {
        diagnostics.push_back(
            error(diagnostic_code_t::invalid_hold, stale_action_message("Field scene preview")));
        return false;
    }
    if (!pending.targets || pending.targets->empty() ||
        pending.targets->size() > maximum_note_paint_targets) {
        diagnostics.push_back(error(diagnostic_code_t::invalid_resolution,
                                    "field-scene paint preview target count is invalid"));
        return false;
    }
    return true;
}

auto is_valid_scene_semantic_filter(const chart_document_t& chart,
                                 const editor_field_scene_request_t& request) -> bool {
    const auto known_layer = [&](layer_id_t id) {
        return std::ranges::find(chart.semantic_layers, id, &semantic_layer_t::id) !=
               chart.semantic_layers.end();
    };
    const auto valid_filter = [&](const std::vector<layer_id_t>& layers) {
        std::unordered_set<std::uint64_t> ids;
        for (const auto layer : layers) {
            if (!layer || !known_layer(layer) || !ids.insert(layer.value).second) {
                return false;
            }
        }
        return true;
    };
    const auto contradictory =
        std::ranges::any_of(request.required_semantic_layers, [&](layer_id_t layer) {
            return std::ranges::find(request.excluded_semantic_layers, layer) !=
                   request.excluded_semantic_layers.end();
        });
    return (!request.solo_semantic_layer || known_layer(*request.solo_semantic_layer)) &&
           valid_filter(request.required_semantic_layers) &&
           valid_filter(request.excluded_semantic_layers) && !contradictory;
}

auto visible_scene_rows(const chart_document_t& chart, const editor_interaction_view_model_t& view,
                        const editor_field_scene_request_t& request, std::uint64_t canvas_rows)
    -> scene_visible_rows_t {
    const auto pixels_per_row = static_cast<long double>(view.pixels_per_standard_measure) /
                                chart.divisions_per_standard_measure;
    const auto row_at_pixel = [&](long double pixel, bool before_seam = false) {
        if (!view.cut_axis) return (pixel + static_cast<long double>(view.viewport_scroll_pixels)) / pixels_per_row;
        return editor_axis_projection_t::from(view, chart.divisions_per_standard_measure).row_at_y(pixel, before_seam);
    };
    const auto low = std::clamp(row_at_pixel(0, true), 0.0L, static_cast<long double>(canvas_rows));
    const auto high = std::clamp(row_at_pixel(view.viewport_height_pixels), 0.0L,
                                 static_cast<long double>(canvas_rows));
    const auto overscan =
        static_cast<long double>(request.note_head_height_pixels) / pixels_per_row;
    auto begin = static_cast<std::uint64_t>(std::floor(low));
    auto end = static_cast<std::uint64_t>(std::ceil(high));
    begin = std::min(begin, canvas_rows - 1);
    end = std::clamp(end, begin + 1, canvas_rows);
    return {.canvas_rows = canvas_rows,
            .begin = begin,
            .end = end,
            .query_low = std::max(0.0L, low - overscan),
            .query_high = std::min(static_cast<long double>(canvas_rows), high + overscan)};
}

auto prepare_scene_visible_rows(const chart_document_t& chart,
                                const editor_field_scene_index_t& index,
                                const editor_interaction_view_model_t& view,
                                const editor_field_scene_request_t& request,
                                diagnostic_list_t& diagnostics)
    -> std::optional<scene_visible_rows_t> {
    if (!index.is_valid() || !is_valid_scene_request_geometry(request, view.viewport_height_pixels) ||
        !is_valid_scene_request_limits(request) || !is_valid_scene_view(view)) {
        diagnostics.push_back(error(diagnostic_code_t::invalid_resolution,
                                    "field-scene index, view, or geometry is invalid"));
        return std::nullopt;
    }
    if (view.chart != chart.id || !index.is_current(chart.id, view.document_revision)) {
        diagnostics.push_back(error(diagnostic_code_t::invalid_resolution, stale_action_message("Field scene index")));
        return std::nullopt;
    }
    const auto canvas_rows = scene_canvas_rows(chart, index, request, diagnostics);
    if (!canvas_rows) {
        return std::nullopt;
    }
    const auto content_height = editor_axis_projection_t::from(view, chart.divisions_per_standard_measure)
        .content_height(*canvas_rows);
    const auto maximum_scroll =
        editor_maximum_viewport_scroll(content_height, view.viewport_height_pixels,
                                       view.viewport_end_margin_fraction);
    if (!is_viewport_scroll_in_range(view.viewport_scroll_pixels, view.viewport_height_pixels,
                                  maximum_scroll, view.viewport_minimum_margin_fraction)) {
        diagnostics.push_back(error(diagnostic_code_t::row_out_of_range,
                                    "field-scene viewport scroll exceeds chart content"));
        return std::nullopt;
    }
    if (!is_valid_scene_paint_preview(view, index, diagnostics)) {
        return std::nullopt;
    }
    if (!is_valid_scene_semantic_filter(chart, request)) {
        diagnostics.push_back(
            error(diagnostic_code_t::invalid_id,
                  "field-scene semantic-layer filter refers to invalid chart layers"));
        return std::nullopt;
    }
    return visible_scene_rows(chart, view, request, *canvas_rows);
}

auto is_valid_note_transform_previews(const editor_interaction_view_model_t& view,
                                   diagnostic_list_t& diagnostics) -> bool {
    const auto count = static_cast<unsigned>((view.hold() != nullptr) ||
                                             view.pending_virtual_hold.has_value() ||
                                             !view.pending_canvas_keyboard_holds.empty()) +
                       static_cast<unsigned>(view.gesture<pending_note_duration_gesture_t>() != nullptr) +
                       static_cast<unsigned>(view.gesture<pending_note_move_gesture_t>() != nullptr);
    if (count > 1) {
        diagnostics.push_back(
            error(diagnostic_code_t::invalid_hold,
                  "field-scene cannot compose simultaneous note-transform previews"));
        return false;
    }
    return true;
}

auto visible_band_at_row(const std::vector<visible_band_t>& bands, std::uint64_t row)
    -> const visible_band_t* {
    const auto after = std::ranges::upper_bound(bands, row, {}, &visible_band_t::begin_row);
    if (after == bands.begin()) {
        return nullptr;
    }
    const auto& candidate = *std::prev(after);
    return row < candidate.end_row ? &candidate : nullptr;
}

auto scene_y_for_row(const chart_document_t& chart, const editor_interaction_view_model_t& view,
                     editor_field_scroll_direction_t direction, long double row) -> double {
    const auto offset = view.cut_axis
        ? static_cast<long double>(editor_axis_projection_t::from(view, chart.divisions_per_standard_measure).y_for_row(row))
        : row * static_cast<long double>(view.pixels_per_standard_measure) / chart.divisions_per_standard_measure -
            static_cast<long double>(view.viewport_scroll_pixels);
    return static_cast<double>(direction == editor_field_scroll_direction_t::down
                                   ? static_cast<long double>(view.viewport_height_pixels) - offset
                                   : offset);
}
} // namespace editor_scene_detail

using editor_scene_detail::collect_duration_proposals;
using editor_scene_detail::collect_move_proposals;
using editor_scene_detail::collect_regular_holds;
using editor_scene_detail::collect_virtual_holds;
using editor_scene_detail::collect_visible_paint_targets;
using editor_scene_detail::compose_bga_lane;
using editor_scene_detail::compose_bgm_pane;
using editor_scene_detail::compose_comparison_rows;
using editor_scene_detail::compose_indexed_notes;
using editor_scene_detail::compose_note_proposals;
using editor_scene_detail::compose_remaining_paint_targets;
using editor_scene_detail::compose_scene_cursor;
using editor_scene_detail::compose_scene_grid;
using editor_scene_detail::compose_visible_layouts;
using editor_scene_detail::duration_proposals_t;
using editor_scene_detail::hold_proposals_t;
using editor_scene_detail::is_valid_note_transform_previews;
using editor_scene_detail::mark_scene_move_occupants;
using editor_scene_detail::move_proposals_t;
using editor_scene_detail::prepare_scene_visible_rows;
using editor_scene_detail::proposal_render_context_t;
using editor_scene_detail::scene_budget_t;
using editor_scene_detail::scene_geometry_context_t;
using editor_scene_detail::scene_note_composition_t;
using editor_scene_detail::scene_paint_preview_t;
using editor_scene_detail::scene_proposal_composition_t;
using editor_scene_detail::scene_y_for_row;
using editor_scene_detail::visible_band_at_row;
using editor_scene_detail::visible_band_t;

auto editor_field_scene_view_t::primitive_count() const noexcept -> std::size_t {
    return layout_bands.size() + lanes.size() + comparison_differences.size() + grid_lines.size() +
        hold_bodies.size() + note_endpoints.size() + bgm_lanes.size() + bgm_events.size() +
        bga_lanes.size() + bga_events.size() + static_cast<std::size_t>(cursor.has_value());
}

auto editor_field_scene_view_result_t::has_errors() const -> bool {
    return diagnostic_queries::has_errors(diagnostics);
}

auto editor_bgm_lane_width_pixels(const chart_document_t& chart,
                                  const editor_field_scene_request_t& request,
                                  std::size_t lane_index) -> double {
    if (request.bgm_lane_widths_pixels.empty()) return request.bgm_lane_width_pixels;
    if (lane_index >= chart.bgm_source_lanes.size() ||
        lane_index >= request.bgm_lane_widths_pixels.size() ||
        !chart.bgm_source_lanes[lane_index].stem_channel) return 36.0;
    const auto width = request.bgm_lane_widths_pixels[lane_index];
    return std::isnan(width) ? 36.0 : std::clamp(width, 36.0, 480.0);
}

auto editor_bgm_content_width_pixels(const chart_document_t& chart,
                                     const editor_field_scene_request_t& request) -> double {
    if (request.bgm_lane_widths_pixels.empty())
        return static_cast<double>(static_cast<long double>(chart.bgm_source_lanes.size()) *
                                   static_cast<long double>(request.bgm_lane_width_pixels));
    long double width{};
    for (std::size_t lane = 0; lane < chart.bgm_source_lanes.size(); ++lane)
        width += editor_bgm_lane_width_pixels(chart, request, lane);
    return static_cast<double>(std::min(width,
        static_cast<long double>(std::numeric_limits<double>::max())));
}

auto editor_field_scene_view_result_t::from(editor_field_scene_view_outcome_t&& outcome)
    -> editor_field_scene_view_result_t {
    return {.scene = std::move(outcome.value), .diagnostics = std::move(outcome.diagnostics)};
}
auto editor_field_scene_view_result_t::into_outcome() && -> editor_field_scene_view_outcome_t {
    return {.value = std::move(scene), .diagnostics = std::move(diagnostics)};
}
auto editor_field_scene_view_result_t::from(const chart_document_t& chart,
                                            const editor_field_scene_index_t& index,
                                            const editor_interaction_view_model_t& view,
                                            const editor_field_scene_request_t& request)
    -> editor_field_scene_view_outcome_t {
    editor_field_scene_view_outcome_t result{};
    const auto visible =
        prepare_scene_visible_rows(chart, index, view, request, result.diagnostics);
    if (!visible) {
        return result;
    }

    editor_field_scene_view_t scene{.visible_begin_row = visible->begin,
                                    .visible_end_row = visible->end};
    auto consume = scene_budget_t::from(request.maximum_scene_primitives);
    auto operate = scene_budget_t::from(request.maximum_composition_operations);
    const auto y_for_row = std::bind_front(scene_y_for_row, std::cref(chart), std::cref(view), request.scroll_direction);

    scene_geometry_context_t geometry{chart,
                                      index,
                                      view,
                                      request,
                                      scene,
                                      result.diagnostics,
                                      visible->query_low,
                                      visible->query_high,
                                      visible->canvas_rows};
    std::vector<visible_band_t> visible_bands;
    if (!compose_visible_layouts(geometry, operate, consume, y_for_row, visible_bands)) {
        return result;
    }
    const auto visible_band_for_row = std::bind_front(visible_band_at_row, std::cref(visible_bands));

    scene_paint_preview_t paint_preview;
    if (!collect_visible_paint_targets(geometry, paint_preview, operate, y_for_row,
                                       visible_band_for_row)) {
        return result;
    }

    if (!compose_comparison_rows(geometry, operate, consume, y_for_row)) {
        return result;
    }

    if (!compose_scene_grid(geometry, visible->begin, visible->end, consume, y_for_row)) {
        return result;
    }

    std::unordered_set<std::uint64_t> selected;
    selected.reserve(view.selected_notes.size());
    for (const auto note : view.selected_notes) {
        selected.insert(note.value);
    }
    if (!is_valid_note_transform_previews(view, result.diagnostics)) {
        return result;
    }
    duration_proposals_t duration;
    if (!collect_duration_proposals(geometry, duration, operate)) {
        return result;
    }
    move_proposals_t moves;
    if (!collect_move_proposals(geometry, moves, operate)) {
        return result;
    }
    hold_proposals_t holds;
    if (!collect_regular_holds(geometry, holds, operate) ||
        !collect_virtual_holds(geometry, holds, operate)) {
        return result;
    }
    scene_note_composition_t note_composition{geometry, paint_preview, selected,      duration,
                                              moves,    holds,         visible_bands, {}};
    if (!compose_indexed_notes(note_composition, operate, consume, y_for_row,
                               visible_band_for_row) ||
        !compose_remaining_paint_targets(note_composition, operate, consume)) {
        return result;
    }

    proposal_render_context_t proposal_render{geometry, visible_bands};
    scene_proposal_composition_t composition{proposal_render, duration, moves, holds, selected};
    if (!compose_note_proposals(composition, operate, consume, y_for_row, visible_band_for_row)) {
        return result;
    }

    if (!compose_bgm_pane(geometry, operate, consume, y_for_row)) {
        return result;
    }
    if (!compose_bga_lane(geometry, operate, consume, y_for_row)) {
        return result;
    }

    if (!compose_scene_cursor(geometry, consume, y_for_row, visible_band_for_row)) {
        return result;
    }

    mark_scene_move_occupants(scene, view);
    result.value = std::move(scene);
    return result;
}

auto editor_field_scene_view_t::from(const chart_document_t& chart,
                                     const editor_field_scene_index_t& index,
                                     const editor_interaction_view_model_t& view,
                                     const editor_field_scene_request_t& request)
    -> editor_field_scene_view_result_t {
    return editor_field_scene_view_result_t::from(
        editor_field_scene_view_result_t::from(chart, index, view, request));
}

} // namespace wormedit
