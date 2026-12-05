#pragma once

// Field-scene side panes: the BGM pane and the BGA lane.
#include "editor_scene_internal.h"

namespace wormedit::editor_scene_detail {

using visible_bgm_lanes_t = std::unordered_map<std::uint64_t, editor_field_rect_t>;

template <typename Operate, typename Consume>
auto append_visible_bgm_lanes(scene_geometry_context_t& context, Operate&& operate,
                              Consume&& consume, visible_bgm_lanes_t& visible_lanes) -> bool {
    const auto& chart = context.chart;
    const auto& request = context.request;
    const auto pane_left = request.bgm_pane_left_pixels;
    const auto pane_right = pane_left + request.bgm_pane_width_pixels;
    visible_lanes.reserve(chart.bgm_source_lanes.size());
    double content_offset{};
    for (std::size_t lane_index = 0; lane_index < chart.bgm_source_lanes.size(); ++lane_index) {
        if (!operate()) {
            context.diagnostics.push_back(
                error(diagnostic_code_t::invalid_resolution,
                      "field-scene BGM lanes exceed the configured operation cap"));
            return false;
        }
        const auto& lane = chart.bgm_source_lanes[lane_index];
        const auto offset = request.bgm_lane_widths_pixels.empty()
            ? static_cast<double>(lane_index) * request.bgm_lane_width_pixels : content_offset;
        const auto unclipped_left = pane_left + offset - request.bgm_horizontal_scroll_pixels;
        const auto lane_width = editor_bgm_lane_width_pixels(chart, request, lane_index);
        const auto unclipped_right = unclipped_left + lane_width;
        content_offset += lane_width;
        if (unclipped_right <= pane_left || unclipped_left >= pane_right) {
            continue;
        }
        if (!consume()) {
            context.diagnostics.push_back(
                error(diagnostic_code_t::invalid_resolution,
                      "field-scene BGM lanes exceed the configured primitive cap"));
            return false;
        }
        const editor_field_rect_t bounds{std::max(pane_left, unclipped_left), 0.0,
                                         std::min(pane_right, unclipped_right),
                                         context.view.viewport_height_pixels};
        visible_lanes.emplace(lane.id.value, bounds);
        context.scene.bgm_lanes.push_back(
            {.source_lane = lane.id, .source_order = lane.source_order, .bounds = bounds,
             .unclipped_left_pixels = unclipped_left,
             .unclipped_right_pixels = unclipped_right});
    }
    return true;
}

template <typename Consume, typename YForRow>
auto append_bgm_geometry(scene_geometry_context_t& context,
                          const editor_field_scene_bgm_source_t& event,
                          const visible_bgm_lanes_t& lanes,
                          const std::unordered_set<std::uint64_t>& selected,
                          Consume&& consume, YForRow&& y_for_row) -> bool {
    if (!is_bgm_event_visible_in_scene(event, context.request) ||
        is_hidden_source_span(context.view.cut_axis.get(), event.row, event.end_row)) return true;
    const auto lane = lanes.find(event.source_lane.value);
    if (lane == lanes.end()) return true;
    const auto [top, bottom] = endpoint_vertical_bounds(
        y_for_row(event.row), context.request.note_head_height_pixels, lane_glyph_t::bar,
        context.request.scroll_direction);
    const editor_field_rect_t head{lane->second.left, top, lane->second.right, bottom};
    auto bounds = head;
    const auto has_tail = event.end_row > event.row;
    if (has_tail) {
        const auto tail_y = y_for_row(event.end_row);
        bounds.top = std::min(bounds.top, tail_y);
        bounds.bottom = std::max(bounds.bottom, tail_y);
    }
    if (!is_rect_intersecting_viewport(bounds, context.view.viewport_height_pixels)) return true;
    if (!consume()) return false;
    context.scene.bgm_events.push_back(
        {.event = event.event, .source_lane = event.source_lane, .sound = event.sound,
         .bmson_restart = event.bmson_restart, .selected = selected.contains(event.event.value),
         .bounds = bounds, .head_bounds = head, .has_tail = has_tail,
         .semantic_color = event.semantic_color});
    return true;
}

template <typename Operate, typename Consume, typename YForRow>
auto append_visible_bgm_events(scene_geometry_context_t& context, const visible_bgm_lanes_t& lanes,
                               Operate&& operate, Consume&& consume, YForRow&& y_for_row) -> bool {
    std::unordered_set<std::uint64_t> selected;
    for (const auto& object : context.view.selected_objects)
        if (object.kind == editor_selection_object_kind_t::bgm_event) selected.insert(object.id.value);
    const auto& index = context.index;
    const auto after = std::ranges::upper_bound(
        index.bgm_events, context.query_high,
        [](long double row, std::uint64_t begin) { return row < static_cast<long double>(begin); },
        &editor_field_scene_bgm_source_t::row);
    const auto count = static_cast<std::size_t>(std::distance(index.bgm_events.begin(), after));
    bool failed{};
    const auto visit = [&](auto&& self, std::size_t node, std::size_t first, std::size_t last) -> void {
        if (failed || first >= count ||
            is_hidden_source_span(context.view.cut_axis.get(), index.bgm_events[first].row,
                index.bgm_tree_max_end[node]) ||
            static_cast<long double>(index.bgm_tree_max_end[node]) < context.query_low) return;
        if (!operate()) { failed = true; return; }
        if (last - first == 1) {
            failed = !append_bgm_geometry(context, index.bgm_events[first], lanes, selected,
                                          consume, y_for_row);
            return;
        }
        const auto middle = first + (last - first) / 2;
        self(self, node * 2, first, middle);
        self(self, node * 2 + 1, middle, last);
    };
    if (count != 0) visit(visit, 1, 0, index.bgm_tree_leaf_base);
    if (failed) context.diagnostics.push_back(error(
        diagnostic_code_t::invalid_resolution,
        "field-scene BGM events exceed the configured primitive or operation cap"));
    return !failed;
}

template <typename Operate, typename Consume>
auto append_bgm_preview_lanes(scene_geometry_context_t& context, visible_bgm_lanes_t& lanes,
                              Operate&& operate, Consume&& consume) -> bool {
    if (!context.view.gesture<pending_note_move_gesture_t>()) return true;
    const auto& request = context.request;
    auto offset = editor_bgm_content_width_pixels(context.chart, request);
    for (const auto& lane : context.view.gesture<pending_note_move_gesture_t>()->new_bgm_lanes) {
        if (!operate()) return false;
        const auto left = request.bgm_pane_left_pixels + offset - request.bgm_horizontal_scroll_pixels;
        const auto right = left + request.bgm_lane_width_pixels;
        offset += request.bgm_lane_width_pixels;
        const auto pane_right = request.bgm_pane_left_pixels + request.bgm_pane_width_pixels;
        if (right <= request.bgm_pane_left_pixels || left >= pane_right) continue;
        if (!consume()) return false;
        const editor_field_rect_t bounds{std::max(left, request.bgm_pane_left_pixels), 0,
            std::min(right, pane_right), context.view.viewport_height_pixels};
        lanes.emplace(lane.id.value, bounds);
        context.scene.bgm_lanes.push_back({.source_lane = lane.id, .source_order = lane.source_order, .bounds = bounds,
            .unclipped_left_pixels = left, .unclipped_right_pixels = right});
    }
    return true;
}

template <typename Operate, typename Consume, typename YForRow>
auto append_bgm_move_previews(scene_geometry_context_t& context, const visible_bgm_lanes_t& lanes,
                              Operate&& operate, Consume&& consume, YForRow&& y_for_row) -> bool {
    if (!context.view.gesture<pending_note_move_gesture_t>()) return true;
    const auto& pending = *context.view.gesture<pending_note_move_gesture_t>();
    for (const auto& preview : pending.bgm_preview) {
        if (!operate()) return false;
        const auto begin = preview.canvas_begin_row ? preview.canvas_begin_row : context.index.measures.row_of(preview.position);
        const auto end = preview.canvas_end_row ? preview.canvas_end_row
            : preview.end ? context.index.measures.row_of(*preview.end) : begin;
        if (!begin || !end) return false;
        const auto count = context.scene.bgm_events.size();
        const editor_field_scene_bgm_source_t source{.event = preview.note, .source_lane = preview.lane,
            .row = *begin, .end_row = *end, .sound = preview.sound};
        if (!append_bgm_geometry(context, source, lanes, {}, consume, y_for_row)) return false;
        if (context.scene.bgm_events.size() == count) continue;
        auto& event = context.scene.bgm_events.back();
        event.proposal_ghost = true;
        event.move_conflict = !pending.bgm_diagnostics.empty();
    }
    return true;
}

template <typename Operate, typename Consume, typename YForRow>
auto compose_bgm_pane(scene_geometry_context_t& context, Operate&& operate, Consume&& consume,
                      YForRow&& y_for_row) -> bool {
    const auto& request = context.request;
    if (request.bgm_pane_width_pixels <= 0.0) {
        return true;
    }
    const auto content_width = request.bgm_lane_widths_pixels.empty()
        ? static_cast<long double>(context.chart.bgm_source_lanes.size()) *
              static_cast<long double>(request.bgm_lane_width_pixels)
        : static_cast<long double>(editor_bgm_content_width_pixels(context.chart, request));
    const auto preview_width = context.view.gesture<pending_note_move_gesture_t>()
        ? context.view.gesture<pending_note_move_gesture_t>()->new_bgm_lanes.size() * request.bgm_lane_width_pixels : 0.0;
    const auto maximum_scroll =
        std::max(0.0L, content_width + preview_width - static_cast<long double>(request.bgm_pane_width_pixels));
    if (static_cast<long double>(request.bgm_horizontal_scroll_pixels) > maximum_scroll) {
        context.diagnostics.push_back(
            error(diagnostic_code_t::row_out_of_range,
                  "field-scene BGM horizontal scroll exceeds its content"));
        return false;
    }
    visible_bgm_lanes_t visible_lanes;
    return append_visible_bgm_lanes(context, operate, consume, visible_lanes) &&
           append_visible_bgm_events(context, visible_lanes, operate, consume, y_for_row) &&
           append_bgm_preview_lanes(context, visible_lanes, operate, consume) &&
           append_bgm_move_previews(context, visible_lanes, operate, consume, y_for_row);
}

template <typename Operate, typename Consume, typename YForRow>
auto append_bga_lane_events(scene_geometry_context_t& context,
                            const editor_field_bga_lane_geometry_t& lane,
                            const std::unordered_set<std::uint64_t>& selected,
                            Operate&& operate, Consume&& consume, YForRow&& y_for_row) -> bool {
    const auto& request = context.request;
    const auto lane_index = editor_bga_lane_index(lane.kind);
    const auto first_row = static_cast<std::uint64_t>(std::max(0.0L, std::ceil(context.query_low)));
    const auto last_row = static_cast<std::uint64_t>(std::max(0.0L, std::floor(context.query_high)));
    const auto first = std::ranges::lower_bound(context.index.bga_events, first_row, {},
                                                &editor_field_scene_bga_source_t::row);
    const auto after = std::ranges::upper_bound(first, context.index.bga_events.end(), last_row, {},
                                                &editor_field_scene_bga_source_t::row);
    std::optional<std::uint64_t> overlap_row;
    double overlap_count{};
    double overlap_index{};
    for (auto event = first; event != after; ++event) {
        if (editor_bga_lane_index(event->kind) != lane_index) continue;
        if (!operate()) {
            context.diagnostics.push_back(error(diagnostic_code_t::invalid_resolution,
                                                "field-scene BGA events exceed operation cap"));
            return false;
        }
        if (overlap_row != event->row) {
            const auto same_row = std::ranges::equal_range(first, after, event->row, {},
                                                          &editor_field_scene_bga_source_t::row);
            overlap_count = static_cast<double>(std::ranges::count_if(same_row, [&](const auto& other) {
                return editor_bga_lane_index(other.kind) == lane_index;
            }));
            overlap_index = 0;
            overlap_row = event->row;
        }
        const auto event_overlap_index = overlap_index++;
        const bool stacked = overlap_count > bga_lane_overlap_stack_threshold;
        const auto lane_width = lane.bounds.right - lane.bounds.left;
        const auto width = stacked ? lane_width : lane_width / overlap_count;
        const auto x = stacked ? lane.bounds.left : lane.bounds.left + width * event_overlap_index;
        const auto y = y_for_row(event->row);
        const auto [top, bottom] = endpoint_vertical_bounds(
            y, request.note_head_height_pixels, lane_glyph_t::bar, request.scroll_direction);
        const editor_field_rect_t bounds{x, top, x + width, bottom};
        if (!is_rect_intersecting_viewport(bounds, context.view.viewport_height_pixels) ||
            (context.view.cut_axis && context.view.cut_axis->contains_row(event->row))) continue;
        if (!consume()) {
            context.diagnostics.push_back(error(diagnostic_code_t::invalid_resolution,
                                                "field-scene BGA events exceed primitive cap"));
            return false;
        }
        context.scene.bga_events.push_back({.event = event->event, .resource = event->resource,
            .kind = event->kind, .row = event->row,
            .overlap_count = static_cast<std::size_t>(overlap_count),
            .selected = selected.contains(event->event.value), .bounds = bounds});
    }
    return true;
}

template <typename Operate, typename Consume, typename YForRow>
auto compose_bga_lane(scene_geometry_context_t& context, Operate&& operate, Consume&& consume,
                      YForRow&& y_for_row) -> bool {
    const auto& request = context.request;
    if (!context.view.bga_lane_visible || request.bga_pane_width_pixels <= 0.0) return true;
    const auto mask = editor_bga_visible_lane_mask(context.chart, context.view.bga_revealed_lane_mask,
                                                  context.view.bga_hidden_lane_mask);
    if (!mask) return true;
    const editor_field_rect_t bounds{request.bga_pane_left_pixels, 0.0,
        request.bga_pane_left_pixels + request.bga_pane_width_pixels, context.view.viewport_height_pixels};
    context.scene.bga_lane = editor_field_bga_lane_geometry_t{.bounds = bounds};
    constexpr std::array kinds{visual_event_kind_t::background, visual_event_kind_t::layer,
                               visual_event_kind_t::layer2, visual_event_kind_t::poor};
    const auto width = request.bga_pane_width_pixels / std::popcount(mask);
    std::unordered_set<std::uint64_t> selected;
    selected.reserve(context.view.selected_objects.size());
    for (const auto& object : context.view.selected_objects)
        if (object.kind == editor_selection_object_kind_t::bga_event)
            selected.insert(object.id.value);
    for (std::size_t index = 0; index < kinds.size(); ++index) {
        if (!(mask & (1U << index))) continue;
        if (!operate() || !consume()) {
            context.diagnostics.push_back(error(diagnostic_code_t::invalid_resolution,
                                                "field-scene BGA lane exceeds its configured cap"));
            return false;
        }
        const auto left = bounds.left + width * context.scene.bga_lanes.size();
        const editor_field_bga_lane_geometry_t lane{
            .bounds = {left, bounds.top, left + width, bounds.bottom}, .kind = kinds[index]};
        context.scene.bga_lanes.push_back(lane);
        if (!append_bga_lane_events(context, lane, selected, operate, consume, y_for_row)) return false;
    }
    return true;
}

} // namespace wormedit::editor_scene_detail
