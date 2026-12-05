#include <wormedit/core/rational.h>
#include "interaction_geometry.h"
#include "lane_occupancy.h"
#include <wormedit/core/editor_scene.h>
#include "editor_scene_internal.h"
#include <wormedit/core/editor_axis.h>
#include <wormedit/core/command.h>
#include <wormedit/core/virtual_canvas.h>
#include <wormedit/core/interaction_cursor_pose.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <functional>
#include <limits>
#include <ranges>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace wormedit {
using editor_scene_detail::has_lane;
using editor_scene_detail::layout_at_row;

auto editor_field_scene_index_t::is_current(chart_id_t current_chart,
                                          std::uint64_t current_revision) const noexcept -> bool {
    return chart == current_chart && document_revision == current_revision;
}

auto editor_field_scene_index_t::is_valid() const noexcept -> bool {
    return measures.total_rows != 0 && note_tree_leaf_base != 0 && note_tree_leaf_base >= notes.size() &&
           note_tree_leaf_base <= std::numeric_limits<std::size_t>::max() / 2 &&
           note_tree_max_end.size() == note_tree_leaf_base * 2 && note_indices_by_id.size() == notes.size() &&
           bgm_tree_leaf_base >= bgm_events.size() && bgm_tree_leaf_base != 0 &&
           bgm_tree_leaf_base <= std::numeric_limits<std::size_t>::max() / 2 &&
           bgm_tree_max_end.size() == bgm_tree_leaf_base * 2;
}

namespace {

auto append_scene_layouts(const chart_document_t& chart, editor_field_scene_index_t& index,
                          editor_field_scene_index_options_t options,
                          diagnostic_list_t& diagnostics) -> bool {
    if (chart.lane_layouts.size() > options.maximum_layout_segments) {
        diagnostics.push_back(error(diagnostic_code_t::invalid_resolution,
                                    "field-scene layout count exceeds its configured cap"));
        return false;
    }

    struct positioned_layout_t {
        std::uint64_t row{};
        lane_layout_t layout;
    };
    std::vector<positioned_layout_t> layouts;
    layouts.reserve(chart.lane_layouts.size());
    std::size_t lane_definition_count{};
    for (const auto& segment : chart.lane_layouts) {
        if (segment.layout.lanes.size() >
            options.maximum_lane_definitions - lane_definition_count) {
            diagnostics.push_back(
                error(diagnostic_code_t::invalid_resolution,
                      "field-scene lane definition count exceeds its configured cap", segment.id));
            return false;
        }
        lane_definition_count += segment.layout.lanes.size();
        std::unordered_set<std::uint64_t> lane_ids;
        lane_ids.reserve(segment.layout.lanes.size());
        for (const auto& lane : segment.layout.lanes) {
            if (!lane.id || !lane_ids.insert(lane.id.value).second) {
                diagnostics.push_back(error(
                    diagnostic_code_t::duplicate_id,
                    "field-scene layout has a missing or duplicate lane identity", segment.id));
                break;
            }
        }
        const auto row = index.measures.row_of(segment.position);
        if (!row) {
            diagnostics.push_back(error(diagnostic_code_t::row_out_of_range,
                                        "field-scene layout starts outside chart geometry",
                                        segment.id));
            continue;
        }
        layouts.push_back({*row, segment.layout});
    }
    std::ranges::stable_sort(layouts, {}, &positioned_layout_t::row);
    for (std::size_t layout_index = 0; layout_index < layouts.size(); ++layout_index) {
        if (layout_index != 0 && layouts[layout_index - 1].row == layouts[layout_index].row) {
            diagnostics.push_back(error(diagnostic_code_t::invalid_measure,
                                        "field-scene layouts cannot share a start row"));
            continue;
        }
        const auto end = layout_index + 1 < layouts.size() ? layouts[layout_index + 1].row
                                                           : index.measures.total_rows;
        index.layouts.push_back({.begin_row = layouts[layout_index].row,
                                 .end_row = end,
                                 .layout = std::move(layouts[layout_index].layout)});
    }

    return true;
}

struct scene_note_index_context_t {
    editor_field_scene_index_t& index;
    diagnostic_list_t& diagnostics;
    std::unordered_set<std::uint64_t>& note_ids;
};

template <typename ColorForNote>
auto append_scene_note(const measure_chunk_t& measure, const note_t& note,
                       scene_note_index_context_t& context, ColorForNote&& semantic_color_for_note)
    -> void {
    const auto occupied = lane_occupant_t::from(note, context.index.measures);
    if (!note.id || !context.note_ids.insert(note.id.value).second) {
        context.diagnostics.push_back(error(diagnostic_code_t::duplicate_id,
                                            "field-scene note identity is missing or duplicated",
                                            note.id));
        return;
    }
    if (!occupied || occupied->end < occupied->begin) {
        context.diagnostics.push_back(error(diagnostic_code_t::invalid_hold,
                                            "field-scene note span is outside chart geometry",
                                            note.id));
        return;
    }
    if (note.position.measure != measure.id) {
        context.diagnostics.push_back(
            error(diagnostic_code_t::invalid_measure,
                  "field-scene note is stored outside its position's measure", note.id));
        return;
    }
    if (!has_lane(layout_at_row(context.index, occupied->begin), note.lane) ||
        !has_lane(layout_at_row(context.index, occupied->end), note.lane)) {
        context.diagnostics.push_back(error(diagnostic_code_t::unknown_lane,
                                            "field-scene note endpoint has no active lane",
                                            note.id));
        return;
    }
    context.index.notes.push_back({.note = note.id,
                                   .lane = note.lane,
                                   .sound = note.sound,
                                   .kind = note.kind,
                                   .begin_row = occupied->begin,
                                   .end_row = occupied->end,
                                   .semantic_color = semantic_color_for_note(note),
                                   .semantic_layers = note.semantic_layers});
}

auto append_scene_notes(const chart_document_t& chart, editor_field_scene_index_t& index,
                        editor_field_scene_index_options_t options, diagnostic_list_t& diagnostics)
    -> bool {
    std::size_t note_count{};
    for (const auto& measure : chart.measures) {
        if (measure.notes.size() > options.maximum_notes - note_count) {
            diagnostics.push_back(error(diagnostic_code_t::invalid_resolution,
                                        "field-scene note count exceeds its configured cap"));
            return false;
        }
        note_count += measure.notes.size();
    }
    index.notes.reserve(note_count);
    std::unordered_set<std::uint64_t> note_ids;
    note_ids.reserve(note_count);
    struct visible_palette_color_t {
        std::size_t order{};
        color_rgba_t color;
    };
    std::unordered_map<std::uint64_t, visible_palette_color_t> visible_palette_colors;
    visible_palette_colors.reserve(chart.semantic_layers.size());
    for (std::size_t order = 0; order < chart.semantic_layers.size(); ++order) {
        const auto& layer = chart.semantic_layers[order];
        if (layer.visible) {
            visible_palette_colors.emplace(layer.id.value,
                                           visible_palette_color_t{order, layer.color});
        }
    }
    const auto semantic_color_for_note = [&](const note_t& note) -> std::optional<color_rgba_t> {
        // Palette order is meaningful: the first visible layer is the note's
        // compact field color. This deliberately does not infer a blend from
        // multiple memberships, whose authoring semantics are still open.
        const visible_palette_color_t* chosen{};
        for (const auto layer : note.semantic_layers) {
            const auto found = visible_palette_colors.find(layer.value);
            if (found != visible_palette_colors.end() &&
                (!chosen || found->second.order < chosen->order)) {
                chosen = &found->second;
            }
        }
        return chosen ? std::optional{chosen->color} : std::nullopt;
    };
    scene_note_index_context_t context{index, diagnostics, note_ids};
    for (const auto& measure : chart.measures) {
        for (const auto& note : measure.notes) {
            append_scene_note(measure, note, context, semantic_color_for_note);
        }
    }
    return true;
}

struct scene_bgm_index_context_t {
    editor_field_scene_index_t& index;
    diagnostic_list_t& diagnostics;
    std::unordered_set<std::uint64_t>& bgm_event_ids;
    const std::unordered_set<std::uint64_t>& bgm_source_lanes;
    const std::unordered_map<std::uint64_t, bool>& bmson_restart_by_event;
    const std::unordered_map<std::uint64_t, color_rgba_t>& visible_semantic_colors;
};

auto append_scene_bgm_event(const measure_chunk_t& measure, const bgm_event_t& event,
                            scene_bgm_index_context_t& context) -> void {
    const auto row = context.index.measures.row_of(event.position);
    const auto end = event.end ? context.index.measures.row_of(*event.end) : row;
    if (!event.id) {
        context.diagnostics.push_back(error(diagnostic_code_t::invalid_id,
                                            "field-scene BGM event has invalid source geometry",
                                            event.id));
        return;
    }
    if (!context.bgm_event_ids.insert(event.id.value).second) {
        context.diagnostics.push_back(error(diagnostic_code_t::duplicate_id,
                                            "field-scene BGM event identity is duplicated",
                                            event.id));
        return;
    }
    if (!event.source_lane || !context.bgm_source_lanes.contains(event.source_lane.value) || !row ||
        event.position.measure != measure.id || !end || *end < *row ||
        (event.end && *end == *row)) {
        context.diagnostics.push_back(error(diagnostic_code_t::invalid_id,
                                            "field-scene BGM event has invalid source geometry",
                                            event.id));
        return;
    }
    const auto semantic_color = event.semantic_layers.empty()
                                    ? context.visible_semantic_colors.end()
                                    : context.visible_semantic_colors.find(
                                          event.semantic_layers.front().value);
    context.index.bgm_events.push_back(
        {.event = event.id,
         .source_lane = event.source_lane,
         .row = *row,
         .end_row = *end,
         .sound = event.sound,
         .bmson_restart = event.sound_channel_event ? [&]() -> std::optional<bool> {
             const auto found =
                 context.bmson_restart_by_event.find(event.sound_channel_event->value);
             return found == context.bmson_restart_by_event.end()
                        ? std::nullopt
                        : std::optional<bool>{found->second};
         }()
         : std::nullopt,
         .semantic_color = semantic_color == context.visible_semantic_colors.end()
                               ? std::nullopt
                               : std::optional{semantic_color->second},
         .semantic_layers = event.semantic_layers});
}

auto build_bgm_end_tree(editor_field_scene_index_t& index) -> void {
    while (index.bgm_tree_leaf_base < index.bgm_events.size())
        index.bgm_tree_leaf_base *= 2;
    index.bgm_tree_max_end.assign(index.bgm_tree_leaf_base * 2, 0);
    for (std::size_t event = 0; event < index.bgm_events.size(); ++event)
        index.bgm_tree_max_end[index.bgm_tree_leaf_base + event] = index.bgm_events[event].end_row;
    for (auto node = index.bgm_tree_leaf_base; node-- > 1;)
        index.bgm_tree_max_end[node] = std::max(index.bgm_tree_max_end[node * 2],
                                              index.bgm_tree_max_end[node * 2 + 1]);
}

auto visible_semantic_layer_colors(const chart_document_t& chart)
    -> std::unordered_map<std::uint64_t, color_rgba_t> {
    std::unordered_map<std::uint64_t, color_rgba_t> colors;
    colors.reserve(chart.semantic_layers.size());
    for (const auto& layer : chart.semantic_layers)
        if (layer.visible) colors.emplace(layer.id.value, layer.color);
    return colors;
}

auto append_scene_bgm_events(const chart_document_t& chart, editor_field_scene_index_t& index,
                             editor_field_scene_index_options_t options,
                             diagnostic_list_t& diagnostics) -> bool {
    std::size_t bgm_event_count{};
    for (const auto& measure : chart.measures) {
        if (measure.bgm_events.size() > options.maximum_bgm_events - bgm_event_count) {
            diagnostics.push_back(error(diagnostic_code_t::invalid_resolution,
                                        "field-scene BGM event count exceeds its configured cap"));
            return false;
        }
        bgm_event_count += measure.bgm_events.size();
    }
    index.bgm_events.reserve(bgm_event_count);
    std::unordered_map<std::uint64_t, bool> bmson_restart_by_event;
    if (chart.source_family == format_family_t::bmson) {
        for (const auto& channel : chart.sound_channels) {
            std::unordered_map<std::uint64_t, bool> restart_by_row;
            std::vector<std::pair<object_id_t, std::uint64_t>> channel_events;
            channel_events.reserve(channel.events.size());
            for (const auto& event : channel.events) {
                const auto row = index.measures.row_of(event.position);
                if (!row) {
                    diagnostics.push_back(error(diagnostic_code_t::row_out_of_range,
                                                "BMSON source event is outside chart geometry",
                                                event.id));
                    continue;
                }
                restart_by_row[*row] = restart_by_row[*row] || !event.continuation;
                channel_events.emplace_back(event.id, *row);
            }
            for (const auto& [id, row] : channel_events) {
                bmson_restart_by_event.emplace(id.value, restart_by_row[row]);
            }
        }
    }
    std::unordered_set<std::uint64_t> bgm_source_lanes;
    std::unordered_set<std::uint64_t> bgm_event_ids;
    const auto semantic_colors = visible_semantic_layer_colors(chart);
    bgm_source_lanes.reserve(chart.bgm_source_lanes.size());
    bgm_event_ids.reserve(bgm_event_count);
    for (const auto& lane : chart.bgm_source_lanes) {
        if (!lane.id || !bgm_source_lanes.insert(lane.id.value).second) {
            diagnostics.push_back(error(diagnostic_code_t::duplicate_id,
                                        "field-scene BGM source lane identity is invalid",
                                        lane.id));
        }
    }
    scene_bgm_index_context_t context{index, diagnostics, bgm_event_ids, bgm_source_lanes,
                                      bmson_restart_by_event, semantic_colors};
    for (const auto& measure : chart.measures) {
        for (const auto& event : measure.bgm_events) {
            append_scene_bgm_event(measure, event, context);
        }
    }
    return true;
}

auto append_scene_bga_events(const chart_document_t& chart, editor_field_scene_index_t& index,
                            editor_field_scene_index_options_t options,
                            diagnostic_list_t& diagnostics) -> bool {
    std::unordered_set<std::uint64_t> ids;
    ids.reserve(chart.bga_events.size());
    std::size_t supported_count{};
    for (const auto& event : chart.bga_events) {
        if (!event.id || !ids.insert(event.id.value).second) {
            diagnostics.push_back(error(diagnostic_code_t::duplicate_id,
                                        "field-scene BGA event identity is invalid", event.id));
            continue;
        }
        if (!editor_bga_lane_index(event.kind)) continue;
        if (supported_count == options.maximum_bga_events) {
            diagnostics.push_back(error(diagnostic_code_t::invalid_resolution,
                                        "field-scene BGA event count exceeds its configured cap"));
            return false;
        }
        ++supported_count;
        const auto row = index.measures.row_of(event.position);
        if (!row) {
            diagnostics.push_back(error(diagnostic_code_t::row_out_of_range,
                                        "field-scene BGA event is outside chart geometry", event.id));
            continue;
        }
        index.bga_events.push_back({.event = event.id, .resource = event.resource,
                                    .kind = event.kind, .row = *row});
    }
    if (!diagnostics.empty()) return false;
    std::ranges::sort(index.bga_events, [](const auto& left, const auto& right) {
        return std::tie(left.row, left.event.value) < std::tie(right.row, right.event.value);
    });
    return true;
}

} // namespace

auto editor_field_scene_index_t::from(const chart_document_t& chart, std::uint64_t document_revision,
                                    editor_field_scene_index_options_t options)
    -> result_t<editor_field_scene_index_t, diagnostic_list_t> {
    diagnostic_list_t diagnostics;
    if (!chart.id || chart.divisions_per_standard_measure == 0 || options.maximum_notes == 0 ||
        options.maximum_bgm_events == 0 || options.maximum_bga_events == 0 ||
        options.maximum_layout_segments == 0 ||
        options.maximum_lane_definitions == 0) {
        diagnostics.push_back(error(diagnostic_code_t::invalid_resolution,
                                    "field-scene index limits and chart identity must be valid"));
        return std::unexpected(std::move(diagnostics));
    }
    const auto built_measures = measure_index_t::from(chart);
    if (!built_measures) {
        return std::unexpected(built_measures.error());
    }

    editor_field_scene_index_t index{
        .chart = chart.id,
        .document_revision = document_revision,
        .measures = *built_measures,
    };
    if (!append_scene_layouts(chart, index, options, diagnostics)) {
        return std::unexpected(std::move(diagnostics));
    }
    if (!append_scene_notes(chart, index, options, diagnostics)) {
        return std::unexpected(std::move(diagnostics));
    }
    if (!append_scene_bgm_events(chart, index, options, diagnostics)) {
        return std::unexpected(std::move(diagnostics));
    }
    if (!append_scene_bga_events(chart, index, options, diagnostics)) {
        return std::unexpected(std::move(diagnostics));
    }
    if (!diagnostics.empty()) {
        return std::unexpected(std::move(diagnostics));
    }

    std::ranges::sort(index.notes, {}, &editor_field_scene_note_source_t::sort_key);
    std::ranges::sort(index.bgm_events, {}, &editor_field_scene_bgm_source_t::sort_key);
    build_bgm_end_tree(index);
    index.note_indices_by_id.reserve(index.notes.size());
    for (std::size_t note = 0; note < index.notes.size(); ++note) {
        if (!index.note_indices_by_id.emplace(index.notes[note].note.value, note).second) {
            diagnostics.push_back(error(diagnostic_code_t::duplicate_id,
                                        "field-scene note index has duplicate identities",
                                        index.notes[note].note));
            return std::unexpected(std::move(diagnostics));
        }
    }
    while (index.note_tree_leaf_base < index.notes.size()) {
        if (index.note_tree_leaf_base > std::numeric_limits<std::size_t>::max() / 2) {
            diagnostics.push_back(error(diagnostic_code_t::invalid_resolution,
                                        "field-scene note tree exceeds addressable storage"));
            return std::unexpected(std::move(diagnostics));
        }
        index.note_tree_leaf_base *= 2;
    }
    index.note_tree_max_end.assign(index.note_tree_leaf_base * 2, 0);
    for (std::size_t note = 0; note < index.notes.size(); ++note) {
        index.note_tree_max_end[index.note_tree_leaf_base + note] = index.notes[note].end_row;
    }
    for (auto node = index.note_tree_leaf_base; node-- > 1;) {
        index.note_tree_max_end[node] =
            std::max(index.note_tree_max_end[node * 2], index.note_tree_max_end[node * 2 + 1]);
    }
    return index;
}

auto build_editor_field_scene_index(const chart_document_t& chart, std::uint64_t document_revision,
    editor_field_scene_index_options_t options) -> std::variant<editor_field_scene_index_t, diagnostic_list_t> {
    auto outcome = editor_field_scene_index_t::from(chart, document_revision, options);
    if (!outcome) return std::move(outcome.error());
    return std::move(*outcome);
}

} // namespace wormedit
