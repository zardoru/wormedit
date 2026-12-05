#pragma once

// Field-scene layers: notes, paint targets, layout bands, comparison rows, grid and cursor.
#include "editor_scene_proposals.h"

namespace wormedit::editor_scene_detail {

inline auto is_hidden_source_span(const export_cut_axis_t* axis, std::uint64_t begin, std::uint64_t end) -> bool {
    return axis && axis->contains_span(begin, end);
}

inline auto is_note_visible_in_scene(const editor_field_scene_note_source_t& note,
                           const scene_geometry_context_t& context) -> bool {
    if (is_hidden_source_span(context.view.cut_axis.get(), note.begin_row, note.end_row) ||
        static_cast<long double>(note.end_row) < context.query_low ||
        static_cast<long double>(note.begin_row) > context.query_high) {
        return false;
    }
    const auto& request = context.request;
    const auto has_layer = [&](layer_id_t layer) {
        return std::ranges::find(note.semantic_layers, layer) != note.semantic_layers.end();
    };
    return (!request.solo_semantic_layer || has_layer(*request.solo_semantic_layer)) &&
           std::ranges::all_of(request.required_semantic_layers, has_layer) &&
           !std::ranges::any_of(request.excluded_semantic_layers, has_layer);
}

inline auto is_bgm_event_visible_in_scene(const editor_field_scene_bgm_source_t& event,
                                const editor_field_scene_request_t& request) -> bool {
    const auto has_layer = [&](layer_id_t layer) {
        return std::ranges::find(event.semantic_layers, layer) != event.semantic_layers.end();
    };
    return (!request.solo_semantic_layer || has_layer(*request.solo_semantic_layer)) &&
           std::ranges::all_of(request.required_semantic_layers, has_layer) &&
           !std::ranges::any_of(request.excluded_semantic_layers, has_layer);
}

template <typename Operate>
auto record_paint_overlaps(const editor_field_scene_note_source_t& note,
                           scene_paint_preview_t& paint, Operate&& operate) -> bool {
    const auto target_rows = paint.visible_rows_by_lane.find(note.lane.value);
    if (target_rows == paint.visible_rows_by_lane.end()) {
        return true;
    }
    const lane_occupant_t occupied{.begin = note.begin_row, .end = note.end_row};
    for (const auto target : occupied.covered_rows(target_rows->second)) {
        if (!operate()) {
            return false;
        }
        const auto removable_tap = note.kind == note_kind_t::tap &&
                                   note.begin_row == note.end_row && note.begin_row == target;
        const paint_cell_key_t cell{note.lane, target};
        const auto overlap_count = ++paint.overlap_counts[cell];
        if (!removable_tap || overlap_count > 1) {
            paint.invalid_cells.insert(cell);
        }
    }
    return true;
}

template <typename Operate, typename Consume, typename YForRow>
auto append_note_hold_bodies(const editor_field_scene_note_source_t& note,
                             note_render_context_t& render, Operate&& operate, Consume&& consume,
                             YForRow&& y_for_row) -> bool {
    if (note.end_row <= note.begin_row) {
        return true;
    }
    for (const auto& band : render.visible_bands) {
        if (!operate()) {
            return false;
        }
        const auto begin =
            std::max(static_cast<long double>(note.begin_row), band.clipped_begin_row);
        const auto end = std::min(static_cast<long double>(note.end_row), band.clipped_end_row);
        if (begin >= end || y_for_row(begin) == y_for_row(end)) {
            continue;
        }
        const auto* bounds = lane_bounds(band, note.lane);
        if (bounds == nullptr) {
            continue;
        }
        if (!consume()) {
            return false;
        }
        const auto lane_width = bounds->right - bounds->left;
        const auto body_width = lane_width * render.geometry.request.hold_body_width_ratio;
        const auto center = (bounds->left + bounds->right) / 2.0;
        const auto [top, bottom] = ordered_vertical_bounds(y_for_row(begin), y_for_row(end));
        render.geometry.scene.hold_bodies.push_back(
            {.note = note.note,
             .lane = note.lane,
             .selected = render.selected,
             .proposal_origin = render.proposal_origin,
             .semantic_color = note.semantic_color,
             .bounds = {center - body_width / 2.0, top, center + body_width / 2.0, bottom}});
    }
    return true;
}

struct scene_note_composition_t {
    scene_geometry_context_t& geometry;
    scene_paint_preview_t& paint;
    const std::unordered_set<std::uint64_t>& selected;
    const duration_proposals_t& duration;
    const move_proposals_t& moves;
    const hold_proposals_t& holds;
    const std::vector<visible_band_t>& visible_bands;
    std::vector<std::pair<std::size_t, paint_cell_key_t>> paint_endpoint_cells;
};

template <typename Consume, typename YForRow, typename BandForRow>
auto append_indexed_note_endpoint(scene_note_composition_t& composition,
                                  const editor_field_scene_note_source_t& note,
                                  const note_render_context_t& render, std::uint64_t row, bool tail,
                                  Consume&& consume, YForRow&& y_for_row, BandForRow&& band_for_row)
    -> bool {
    const auto* band = band_for_row(row);
    if (band == nullptr || (composition.geometry.view.cut_axis && composition.geometry.view.cut_axis->contains_row(row))) {
        return true;
    }
    const auto* bounds = lane_bounds(*band, note.lane);
    if (bounds == nullptr) {
        return true;
    }
    const auto y = y_for_row(row);
    const auto [top, bottom] =
        endpoint_vertical_bounds(y, composition.geometry.request.note_head_height_pixels,
                                 bounds->glyph, composition.geometry.request.scroll_direction);
    const editor_field_rect_t rect{bounds->left, top, bounds->right, bottom};
    if (!is_rect_intersecting_viewport(rect, composition.geometry.view.viewport_height_pixels)) {
        return true;
    }
    if (!consume()) {
        return false;
    }
    const paint_cell_key_t cell{note.lane, row};
    const auto paint_target = !tail && composition.paint.visible_cells.contains(cell);
    const auto invalid_preview = paint_target && composition.paint.invalid_cells.contains(cell);
    const auto erase_preview = paint_target && !invalid_preview && note.kind == note_kind_t::tap &&
                               note.begin_row == note.end_row;
    if (paint_target) {
        composition.paint.consumed_cells.insert(cell);
        composition.paint_endpoint_cells.emplace_back(
            composition.geometry.scene.note_endpoints.size(), cell);
    }
    composition.geometry.scene.note_endpoints.push_back({.note = note.note,
                                                         .lane = note.lane,
                                                         .sound = note.sound,
                                                         .glyph = bounds->glyph,
                                                         .kind = note.kind,
                                                         .tail = tail,
                                                         .selected = render.selected,
                                                         .proposal_origin = render.proposal_origin,
                                                         .semantic_color = note.semantic_color,
                                                         .bounds = rect,
                                                         .paint_preview = paint_target,
                                                         .paint_erase_preview = erase_preview,
                                                         .paint_invalid_preview = invalid_preview});
    return true;
}

template <typename Operate, typename Consume, typename YForRow, typename BandForRow>
auto append_indexed_note(scene_note_composition_t& composition,
                         const editor_field_scene_note_source_t& note, Operate&& operate,
                         Consume&& consume, YForRow&& y_for_row, BandForRow&& band_for_row)
    -> bool {
    if (!is_note_visible_in_scene(note, composition.geometry)) {
        return true;
    }
    if (!record_paint_overlaps(note, composition.paint, operate)) {
        return false;
    }
    const auto selected = composition.selected.contains(note.note.value);
    const auto origin = composition.duration.origin_notes.contains(note.note.value) ||
                        composition.moves.origin_notes.contains(note.note.value) ||
                        composition.holds.origin_notes.contains(note.note.value);
    note_render_context_t render{composition.geometry, composition.visible_bands, selected, origin};
    if (!append_note_hold_bodies(note, render, operate, consume, y_for_row) ||
        !append_indexed_note_endpoint(composition, note, render, note.begin_row, false, consume,
                                      y_for_row, band_for_row)) {
        return false;
    }
    return note.end_row <= note.begin_row ||
           append_indexed_note_endpoint(composition, note, render, note.end_row, true, consume,
                                        y_for_row, band_for_row);
}

template <typename Operate, typename Consume, typename YForRow, typename BandForRow>
auto compose_indexed_notes(scene_note_composition_t& composition, Operate&& operate,
                           Consume&& consume, YForRow&& y_for_row, BandForRow&& band_for_row)
    -> bool {
    const auto& index = composition.geometry.index;
    const auto after_candidates = std::ranges::upper_bound(
        index.notes, composition.geometry.query_high,
        [](long double row, std::uint64_t begin) { return row < static_cast<long double>(begin); },
        &editor_field_scene_note_source_t::begin_row);
    const auto candidate_count =
        static_cast<std::size_t>(std::distance(index.notes.begin(), after_candidates));
    composition.paint_endpoint_cells.reserve(composition.paint.visible_cells.size());
    bool failed{};
    const auto visit = [&](auto&& self, std::size_t node, std::size_t first,
                           std::size_t last) -> void {
        if (failed || first >= candidate_count ||
            is_hidden_source_span(composition.geometry.view.cut_axis.get(), index.notes[first].begin_row,
                index.note_tree_max_end[node]) ||
            static_cast<long double>(index.note_tree_max_end[node]) <
                composition.geometry.query_low) {
            return;
        }
        if (!operate()) {
            failed = true;
            return;
        }
        if (last - first == 1) {
            if (first < index.notes.size()) {
                failed = !append_indexed_note(composition, index.notes[first], operate, consume,
                                              y_for_row, band_for_row);
            }
            return;
        }
        const auto middle = first + (last - first) / 2;
        self(self, node * 2, first, middle);
        self(self, node * 2 + 1, middle, last);
    };
    if (candidate_count != 0) {
        visit(visit, 1, 0, index.note_tree_leaf_base);
    }
    if (failed) {
        composition.geometry.diagnostics.push_back(error(
            diagnostic_code_t::invalid_resolution,
            "field-scene note composition exceeds its configured primitive or operation cap"));
        return false;
    }
    for (const auto& [endpoint_index, cell] : composition.paint_endpoint_cells) {
        auto& endpoint = composition.geometry.scene.note_endpoints[endpoint_index];
        if (composition.paint.invalid_cells.contains(cell)) {
            endpoint.paint_erase_preview = false;
            endpoint.paint_invalid_preview = true;
        }
    }
    return true;
}

template <typename Operate, typename Consume>
auto compose_remaining_paint_targets(scene_note_composition_t& composition, Operate&& operate,
                                     Consume&& consume) -> bool {
    for (const auto& target : composition.paint.visible_targets) {
        if (composition.paint.consumed_cells.contains(target.cell)) {
            continue;
        }
        if (!operate() || !consume()) {
            composition.geometry.diagnostics.push_back(error(
                diagnostic_code_t::invalid_resolution,
                "field-scene paint preview exceeds its configured primitive or operation cap"));
            return false;
        }
        composition.geometry.scene.note_endpoints.push_back(
            {.note = object_id_t{},
             .lane = target.cell.lane,
             .glyph = target.glyph,
             .kind = note_kind_t::tap,
             .tail = false,
             .selected = false,
             .semantic_color = std::nullopt,
             .bounds = target.bounds,
             .paint_preview = true,
             .paint_erase_preview = false,
             .paint_invalid_preview = composition.paint.invalid_cells.contains(target.cell)});
    }
    return true;
}

template <typename Operate, typename YForRow, typename BandForRow>
auto append_visible_paint_target(scene_geometry_context_t& context, scene_paint_preview_t& paint,
                                 const note_paint_target_t& target, Operate&& operate,
                                 YForRow&& y_for_row, BandForRow&& band_for_row) -> bool {
    if (!operate()) {
        context.diagnostics.push_back(
            error(diagnostic_code_t::invalid_resolution,
                  "field-scene paint preview exceeds its configured operation cap"));
        return false;
    }
    const auto row = target.absolute_row(context.index.measures);
    if (!row || *row >= context.canvas_rows) {
        context.diagnostics.push_back(error(diagnostic_code_t::row_out_of_range,
                                            "field-scene paint target is outside chart geometry"));
        return false;
    }
    const auto* layout = *row >= context.index.measures.total_rows && !context.index.layouts.empty()
        ? &context.index.layouts.back() : layout_at_row(context.index, *row);
    if (!has_lane(layout, target.lane)) {
        context.diagnostics.push_back(
            error(diagnostic_code_t::unknown_lane, "field-scene paint target has no active lane"));
        return false;
    }
    const paint_cell_key_t cell{target.lane, *row};
    if (!paint.target_cells.insert(cell).second) {
        context.diagnostics.push_back(
            error(diagnostic_code_t::collision, "field-scene paint targets must be unique"));
        return false;
    }
    if (static_cast<long double>(*row) < context.query_low ||
        static_cast<long double>(*row) > context.query_high) {
        return true;
    }
    const auto* band = band_for_row(*row);
    if (band == nullptr) {
        return true;
    }
    const auto* lane = lane_bounds(*band, target.lane);
    if (lane == nullptr) {
        return true;
    }
    const auto y = y_for_row(*row);
    const auto [top, bottom] = endpoint_vertical_bounds(
        y, context.request.note_head_height_pixels, lane->glyph, context.request.scroll_direction);
    const editor_field_rect_t bounds{lane->left, top, lane->right, bottom};
    if (is_rect_intersecting_viewport(bounds, context.view.viewport_height_pixels)) {
        paint.visible_cells.insert(cell);
        paint.visible_rows_by_lane[target.lane.value].push_back(*row);
        paint.visible_targets.push_back({.cell = cell, .glyph = lane->glyph, .bounds = bounds});
    }
    return true;
}

template <typename Operate, typename YForRow, typename BandForRow>
auto collect_visible_paint_targets(scene_geometry_context_t& context, scene_paint_preview_t& paint,
                                   Operate&& operate, YForRow&& y_for_row,
                                   BandForRow&& band_for_row) -> bool {
    if (!context.view.gesture<note_paint_gesture_preview_t>()) {
        return true;
    }
    const auto& targets = *context.view.gesture<note_paint_gesture_preview_t>()->targets;
    paint.target_cells.reserve(targets.size());
    paint.visible_cells.reserve(targets.size());
    paint.consumed_cells.reserve(targets.size());
    paint.invalid_cells.reserve(targets.size());
    paint.overlap_counts.reserve(targets.size());
    paint.visible_targets.reserve(targets.size());
    for (const auto& target : targets) {
        if (!append_visible_paint_target(context, paint, target, operate, y_for_row,
                                         band_for_row)) {
            return false;
        }
    }
    for (auto& [lane, rows] : paint.visible_rows_by_lane) {
        (void)lane;
        std::ranges::sort(rows);
    }
    return true;
}

template <typename Consume, typename YForRow>
auto append_visible_layout_band(scene_geometry_context_t& context,
                                const editor_field_scene_layout_source_t& source,
                                std::uint64_t source_end, Consume&& consume, YForRow&& y_for_row,
                                std::vector<visible_band_t>& visible_bands) -> bool {
    const auto& request = context.request;
    const auto lanes = editor_presented_lanes(source.layout, request.scratch_on_right);
    if (lanes.empty() && !context.view.gesture<pending_note_move_gesture_t>()) {
        return true;
    }
    const auto split = source.layout.split_stage && source.layout.split_after_column
                           ? std::min<std::size_t>(*source.layout.split_after_column, lanes.size())
                           : lanes.size();
    const auto gutter = split > 0 && split < lanes.size() ? request.split_stage_gutter_pixels : 0.0;
    if (gutter >= request.field_width_pixels) {
        context.diagnostics.push_back(error(diagnostic_code_t::invalid_resolution,
                                            "split-stage gutter consumes the note field"));
        return false;
    }
    const auto clipped_begin =
        std::max(context.query_low, static_cast<long double>(source.begin_row));
    const auto clipped_end = std::min(context.query_high, static_cast<long double>(source_end));
    if (!consume(1 + lanes.size())) {
        context.diagnostics.push_back(
            error(diagnostic_code_t::invalid_resolution,
                  "field-scene geometry exceeds its configured primitive cap"));
        return false;
    }
    const auto scene_band = context.scene.layout_bands.size();
    const auto [band_top, band_bottom] =
        ordered_vertical_bounds(y_for_row(clipped_begin), y_for_row(clipped_end));
    context.scene.layout_bands.push_back({.begin_row = source.begin_row,
                                          .end_row = source_end,
                                          .top_pixels = band_top,
                                          .bottom_pixels = band_bottom,
                                          .profile_id = source.layout.profile_id,
                                          .split_stage = source.layout.split_stage});
    visible_band_t band{.begin_row = source.begin_row,
                        .end_row = source_end,
                        .clipped_begin_row = clipped_begin,
                        .clipped_end_row = clipped_end,
                        .scene_band = scene_band,
                        .layout = &source.layout};
    band.lanes.reserve(lanes.size());
    for (std::size_t lane_index = 0; lane_index < lanes.size(); ++lane_index) {
        const auto [left, right] = editor_presented_lane_bounds(source.layout, lanes.size(),
            lane_index, request.field_left_pixels, request.field_width_pixels,
            request.split_stage_gutter_pixels);
        band.lanes.push_back({lanes[lane_index]->id, lanes[lane_index]->glyph, left, right});
        context.scene.lanes.push_back({.layout_band = scene_band,
                                       .lane = lanes[lane_index]->id,
                                       .role = lanes[lane_index]->role,
                                       .stage = lanes[lane_index]->stage,
                                       .glyph = lanes[lane_index]->glyph,
                                       .display_order = lanes[lane_index]->display_order,
                                       .key_color = lanes[lane_index]->key_color,
                                       .bounds = {left, band_top, right, band_bottom},
                                       .extends_before = &source == &context.index.layouts.front(),
                                       .extends_after = &source == &context.index.layouts.back()});
    }
    visible_bands.push_back(std::move(band));
    return true;
}

template <typename Operate, typename Consume, typename YForRow>
auto compose_visible_layouts(scene_geometry_context_t& context, Operate&& operate,
                             Consume&& consume, YForRow&& y_for_row,
                             std::vector<visible_band_t>& visible_bands) -> bool {
    for (const auto& source : context.index.layouts) {
        const auto source_end =
            &source == &context.index.layouts.back() ? context.canvas_rows : source.end_row;
        if (is_hidden_source_span(context.view.cut_axis.get(), source.begin_row, source_end) ||
            static_cast<long double>(source_end) <= context.query_low ||
            static_cast<long double>(source.begin_row) >= context.query_high) {
            continue;
        }
        if (!operate()) {
            context.diagnostics.push_back(
                error(diagnostic_code_t::invalid_resolution,
                      "field-scene composition exceeds its configured operation cap"));
            return false;
        }
        if (!append_visible_layout_band(context, source, source_end, consume, y_for_row,
                                        visible_bands)) {
            return false;
        }
    }
    return true;
}

template <typename Operate, typename Consume, typename YForRow>
auto compose_comparison_rows(scene_geometry_context_t& context, Operate&& operate,
                             Consume&& consume, YForRow&& y_for_row) -> bool {
    std::vector<std::pair<std::uint64_t, local_position_t>> rows;
    rows.reserve(context.request.comparison_difference_rows.size());
    for (const auto position : context.request.comparison_difference_rows) {
        const auto row = context.index.measures.row_of(position);
        if (!row) {
            context.diagnostics.push_back(
                error(diagnostic_code_t::row_out_of_range,
                      "field-scene comparison row is outside chart geometry"));
            return false;
        }
        rows.emplace_back(*row, position);
    }
    std::ranges::sort(rows,
                      [](const auto& left, const auto& right) { return left.first < right.first; });
    const auto duplicate = std::ranges::adjacent_find(
        rows, [](const auto& left, const auto& right) { return left.first == right.first; });
    if (duplicate != rows.end()) {
        context.diagnostics.push_back(
            error(diagnostic_code_t::collision,
                  "field-scene comparison rows must be unique exact positions"));
        return false;
    }
    const auto half_height = context.request.comparison_difference_height_pixels / 2.0;
    for (const auto& [row, position] : rows) {
        if (editor_axis_projection_t::from(context.view, context.chart.divisions_per_standard_measure).contains_row(row) ||
            static_cast<long double>(row) < context.query_low ||
            static_cast<long double>(row) > context.query_high) {
            continue;
        }
        if (!operate() || !consume()) {
            context.diagnostics.push_back(
                error(diagnostic_code_t::invalid_resolution,
                      "field-scene comparison rows exceed a composition cap"));
            return false;
        }
        const auto y = y_for_row(row);
        const editor_field_rect_t bounds{context.request.field_left_pixels, y - half_height,
                                         context.request.field_left_pixels +
                                             context.request.field_width_pixels,
                                         y + half_height};
        if (is_rect_intersecting_viewport(bounds, context.view.viewport_height_pixels)) {
            context.scene.comparison_differences.push_back(
                {.position = position, .bounds = bounds});
        }
    }
    return true;
}

template <typename Consume, typename YForRow>
auto compose_scene_grid_interval(scene_geometry_context_t& context, std::uint64_t visible_begin,
                        std::uint64_t visible_end, Consume&& consume, YForRow&& y_for_row) -> bool {
    const auto grid = editor_grid_t::from(
        context.chart, {.visible_begin_row = visible_begin,
                        .visible_end_row = visible_end,
                        .active_snap = snap_grid_t{.denominator = context.view.active_snap_denominator,
                                                   .space = context.view.active_snap_space},
                        .include_virtual_bms_tail = context.request.include_virtual_bms_tail,
                        .pixels_per_standard_measure = context.view.pixels_per_standard_measure,
                        .density = context.request.grid_density,
                        .authored_groupings = context.request.authored_groupings,
                        .maximum_line_count = context.request.maximum_grid_lines});
    context.diagnostics = grid.diagnostics;
    if (!grid.ok()) {
        return false;
    }
    if (!consume(grid.value.lines.size())) {
        context.diagnostics.push_back(error(diagnostic_code_t::invalid_resolution,
                                            "field-scene grid exceeds its primitive cap"));
        return false;
    }
    context.scene.grid_lines.reserve(context.scene.grid_lines.size() + grid.value.lines.size());
    for (const auto& line : grid.value.lines) {
        const auto row = static_cast<long double>(line.chart_row.whole_rows) +
                         to_long_double(line.chart_row.fractional_rows);
        if (context.view.cut_axis && context.view.cut_axis->contains_row(row)) continue;
        context.scene.grid_lines.push_back({.y_pixels = y_for_row(row),
                                            .kind = line.kind,
                                            .emphasis = line.emphasis,
                                            .chart_row = line.chart_row});
    }
    return true;
}

template <typename Consume, typename YForRow>
auto compose_scene_grid(scene_geometry_context_t& context, std::uint64_t begin, std::uint64_t end,
                        Consume&& consume, YForRow&& y_for_row) -> bool {
    if (!context.view.cut_axis)
        return compose_scene_grid_interval(context, begin, end, consume, y_for_row);
    for (const auto& kept : context.view.cut_axis->kept_intervals(begin, end)) {
        const auto first = static_cast<std::uint64_t>(std::floor(kept.begin));
        const auto last = kept.begin == kept.end ? std::min(context.canvas_rows, first + 1)
            : static_cast<std::uint64_t>(std::ceil(kept.end));
        if (last > first && !compose_scene_grid_interval(context, first, last, consume, y_for_row)) return false;
    }
    return true;
}

inline auto scene_cursor_row(const scene_geometry_context_t& context) -> std::optional<std::uint64_t> {
    const auto anchor = context.request.fixed_cursor_screen_y_pixels
        ? context.request.fixed_cursor_screen_y_pixels : context.view.fixed_cursor_screen_y_pixels;
    if (!anchor) return context.view.virtual_bms_cursor_row
        ? context.view.virtual_bms_cursor_row : context.index.measures.row_of(context.view.cursor);
    const auto source = context.request.scroll_direction == editor_field_scroll_direction_t::down
        ? context.view.viewport_height_pixels - *anchor : *anchor;
    const auto row = editor_axis_projection_t::from(context.view, context.chart.divisions_per_standard_measure)
        .row_at_y(source);
    if (!context.canvas_rows) return std::nullopt;
    const auto high = std::min(context.query_high, static_cast<long double>(context.canvas_rows - 1));
    return static_cast<std::uint64_t>(std::clamp(row, std::min(std::max(0.0L, context.query_low), high), high));
}

template <typename Consume, typename YForRow, typename BandForRow>
auto compose_scene_cursor(scene_geometry_context_t& context, Consume&& consume, YForRow&& y_for_row,
                          BandForRow&& band_for_row) -> bool {
    (void)y_for_row;
    const auto row = scene_cursor_row(context);
    if (!row || static_cast<long double>(*row) < context.query_low ||
        static_cast<long double>(*row) > context.query_high) {
        return true;
    }
    const auto* band = band_for_row(*row);
    if (band == nullptr) {
        return true;
    }
    auto* lane = lane_bounds(*band, context.view.active_lane);
    if (!lane && (context.request.fixed_cursor_screen_y_pixels || context.view.fixed_cursor_screen_y_pixels))
        lane = band->lanes.empty() ? nullptr : &band->lanes.front();
    if (lane == nullptr) {
        return true;
    }
    if (!consume()) {
        context.diagnostics.push_back(
            error(diagnostic_code_t::invalid_resolution,
                  "field-scene cursor exceeds its configured primitive cap"));
        return false;
    }
    const auto y = editor_cursor_screen_y_pixels(context.view, *row,
        context.chart.divisions_per_standard_measure, context.request.scroll_direction,
        context.request.fixed_cursor_screen_y_pixels);
    context.scene.cursor = editor_field_cursor_geometry_t{
        .lane = lane->lane, .bounds = {lane->left, y - 1.0, lane->right, y + 1.0}};
    return true;
}

} // namespace wormedit::editor_scene_detail
