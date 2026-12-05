#pragma once

// Field-scene edit proposals: duration, move and hold previews and their ghost geometry.
#include "editor_scene_internal.h"

namespace wormedit::editor_scene_detail {

template <typename Operate>
auto append_duration_proposal(scene_geometry_context_t& context,
                              const note_duration_preview_t& preview,
                              std::unordered_set<std::uint64_t>& expected,
                              duration_proposals_t& duration, Operate&& operate) -> bool {
    if (!operate() || preview.note.value == 0 || !expected.erase(preview.note.value)) {
        context.diagnostics.push_back(
            error(diagnostic_code_t::invalid_id,
                  "field-scene duration preview does not match its selected notes"));
        return false;
    }
    const auto found = context.index.note_indices_by_id.find(preview.note.value);
    if (found == context.index.note_indices_by_id.end() ||
        (preview.kind != note_kind_t::tap && preview.kind != note_kind_t::hold)) {
        context.diagnostics.push_back(
            error(diagnostic_code_t::invalid_hold,
                  "field-scene duration preview refers to an invalid note proposal"));
        return false;
    }
    std::optional<std::uint64_t> end_row;
    if (preview.kind == note_kind_t::tap) {
        if (preview.end) {
            context.diagnostics.push_back(
                error(diagnostic_code_t::invalid_hold,
                      "field-scene tap duration preview must not carry a tail"));
            return false;
        }
    } else {
        if (!preview.end) {
            context.diagnostics.push_back(
                error(diagnostic_code_t::invalid_hold,
                      "field-scene hold duration preview is missing its tail"));
            return false;
        }
        end_row = context.index.measures.row_of(*preview.end);
        if (!end_row || *end_row <= context.index.notes[found->second].begin_row) {
            context.diagnostics.push_back(
                error(diagnostic_code_t::invalid_hold,
                      "field-scene hold duration preview has an invalid tail"));
            return false;
        }
    }
    duration.origin_notes.insert(preview.note.value);
    duration.proposals.push_back(
        {.source = &context.index.notes[found->second], .preview = &preview, .end_row = end_row});
    return true;
}

template <typename Operate>
auto collect_duration_proposals(scene_geometry_context_t& context, duration_proposals_t& duration,
                                Operate&& operate) -> bool {
    if (!context.view.gesture<pending_note_duration_gesture_t>()) {
        return true;
    }
    const auto& pending = *context.view.gesture<pending_note_duration_gesture_t>();
    if (pending.notes.empty() ||
        pending.notes.size() != pending.preview.size() ||
        pending.notes.size() > context.index.notes.size()) {
        context.diagnostics.push_back(error(diagnostic_code_t::invalid_hold,
                                            "field-scene duration preview is malformed or stale"));
        return false;
    }
    if (!context.view.gesture_stamp<pending_note_duration_gesture_t>()->is_revision_current(context.index.document_revision)) {
        context.diagnostics.push_back(error(diagnostic_code_t::invalid_hold,
                                            stale_action_message("Field scene preview")));
        return false;
    }
    std::unordered_set<std::uint64_t> expected;
    expected.reserve(pending.notes.size());
    for (const auto note : pending.notes) {
        if (note.value == 0 || !expected.insert(note.value).second) {
            context.diagnostics.push_back(
                error(diagnostic_code_t::invalid_id,
                      "field-scene duration preview contains duplicate note identities"));
            return false;
        }
    }
    duration.proposals.reserve(pending.preview.size());
    duration.origin_notes.reserve(pending.preview.size());
    for (const auto& preview : pending.preview) {
        if (!append_duration_proposal(context, preview, expected, duration, operate)) {
            return false;
        }
    }
    if (!expected.empty()) {
        context.diagnostics.push_back(
            error(diagnostic_code_t::invalid_id,
                  "field-scene duration preview omitted a selected note proposal"));
        return false;
    }
    for (const auto id : pending.removals) {
        if (!operate() || !context.index.note_indices_by_id.contains(id.value) ||
            !duration.origin_notes.insert(id.value).second) {
            context.diagnostics.push_back(error(diagnostic_code_t::invalid_id,
                "field-scene duration consumption refers to an invalid or duplicate note", id));
            return false;
        }
    }
    return true;
}

struct move_proposal_t {
    const editor_field_scene_note_source_t* source{};
    const note_move_preview_t* preview{};
    std::uint64_t begin_row{};
    std::optional<std::uint64_t> end_row;
};

struct move_proposals_t {
    std::vector<move_proposal_t> proposals;
    std::unordered_set<std::uint64_t> origin_notes;
};

struct hold_proposal_t {
    lane_id_t lane;
    std::uint64_t head_row{};
    std::optional<std::uint64_t> tail_row;
    bool adds_note{};
};

struct hold_proposals_t {
    std::vector<hold_proposal_t> proposals;
    std::unordered_set<std::uint64_t> origin_notes;
};

struct hold_removal_validation_t {
    lane_id_t lane;
    std::uint64_t head_row{};
    std::uint64_t final_tail{};
    const char* duplicate_message{};
    const char* unknown_message{};
    const char* unrelated_message{};
};

template <typename Operate>
auto record_hold_removals(scene_geometry_context_t& context, hold_proposals_t& holds,
                          const std::vector<object_id_t>& removals,
                          const hold_removal_validation_t& validation, Operate&& operate) -> bool {
    holds.origin_notes.reserve(removals.size());
    for (const auto note : removals) {
        if (!operate() || note.value == 0 || !holds.origin_notes.insert(note.value).second) {
            context.diagnostics.push_back(
                error(diagnostic_code_t::invalid_id, validation.duplicate_message));
            return false;
        }
        const auto found = context.index.note_indices_by_id.find(note.value);
        if (found == context.index.note_indices_by_id.end()) {
            context.diagnostics.push_back(
                error(diagnostic_code_t::invalid_id, validation.unknown_message));
            return false;
        }
        const auto& source = context.index.notes[found->second];
        if ((source.kind != note_kind_t::tap && source.kind != note_kind_t::hold) ||
            source.lane != validation.lane || source.begin_row > validation.final_tail ||
            source.end_row < validation.head_row) {
            context.diagnostics.push_back(
                error(diagnostic_code_t::invalid_hold, validation.unrelated_message, note));
            return false;
        }
    }
    return true;
}

struct regular_hold_rows_t {
    std::uint64_t anchor{};
    std::optional<std::uint64_t> moving;
};

inline auto is_valid_regular_hold_placement(const pending_hold_placement_preview_t& preview,
                                  regular_hold_rows_t rows, std::optional<std::uint64_t> head,
                                  std::optional<std::uint64_t> tail) -> bool {
    const auto final_tail = tail.value_or(head.value_or(0));
    return head && (!tail || *tail > *head) && rows.anchor >= *head && rows.anchor <= final_tail &&
           (!rows.moving || (*rows.moving >= *head && *rows.moving <= final_tail)) &&
           preview.removals &&
           (preview.adds_note || (!preview.tail && !preview.removals->empty())) &&
           (!preview.adds_note || preview.tail || preview.removals->empty());
}

template <typename Operate>
auto append_placed_hold(scene_geometry_context_t& context, hold_proposals_t& holds,
                        const pending_hold_t& pending, regular_hold_rows_t rows, Operate&& operate)
    -> bool {
    const auto& preview = *pending.placement_preview;
    const auto head = context.index.measures.row_of(preview.head);
    const auto tail = preview.tail ? context.index.measures.row_of(*preview.tail)
                                   : std::optional<std::uint64_t>{};
    if (!is_valid_regular_hold_placement(preview, rows, head, tail)) {
        context.diagnostics.push_back(
            error(diagnostic_code_t::invalid_hold,
                  "field-scene hold placement preview is malformed or does not cover its gesture"));
        return false;
    }
    const hold_removal_validation_t validation{
        pending.lane,
        *head,
        tail.value_or(*head),
        "field-scene hold placement preview contains duplicate note identities",
        "field-scene hold placement preview refers to an unknown note",
        "field-scene hold placement preview removes an unrelated note"};
    if (!record_hold_removals(context, holds, *preview.removals, validation, operate)) {
        return false;
    }
    holds.proposals.push_back({.lane = pending.lane,
                               .head_row = *head,
                               .tail_row = tail,
                               .adds_note = preview.adds_note});
    return true;
}

template <typename Operate>
auto append_regular_hold(scene_geometry_context_t& context, hold_proposals_t& holds,
                         const pending_hold_t& pending, Operate&& operate) -> bool {
    if (pending.anchor_canvas_row || pending.preview_canvas_row ||
        (pending.requires_span && !pending.preview_end)) {
        return true;
    }
    const auto anchor = context.index.measures.row_of(pending.position);
    if (!anchor ||
        !has_lane(layout_at_row(context.index, *anchor), pending.lane)) {
        context.diagnostics.push_back(
            error(diagnostic_code_t::invalid_hold, "field-scene hold preview is stale or invalid"));
        return false;
    }
    if (!context.view.gesture_stamp<hold_gesture_preview_t>()->is_revision_current(context.index.document_revision)) {
        context.diagnostics.push_back(error(diagnostic_code_t::invalid_hold,
                                            stale_action_message("Field scene preview")));
        return false;
    }
    std::optional<std::uint64_t> moving;
    if (pending.preview_end) {
        moving = context.index.measures.row_of(*pending.preview_end);
        if (!moving || !has_lane(layout_at_row(context.index, *moving), pending.lane)) {
            context.diagnostics.push_back(
                error(diagnostic_code_t::invalid_hold,
                      "field-scene hold preview has an invalid proposed endpoint"));
            return false;
        }
    }
    if (pending.placement_preview) {
        return append_placed_hold(context, holds, pending, {*anchor, moving}, operate);
    }
    const auto head = moving ? std::min(*anchor, *moving) : *anchor;
    const auto tail = moving ? std::max(*anchor, *moving) : *anchor;
    holds.proposals.push_back(
        {.lane = pending.lane,
         .head_row = head,
         .tail_row = head == tail ? std::optional<std::uint64_t>{} : std::optional{tail},
         .adds_note = true});
    return true;
}

template <typename Operate>
auto collect_regular_holds(scene_geometry_context_t& context, hold_proposals_t& holds,
                           Operate&& operate) -> bool {
    const auto additional = context.view.additional_keyboard_holds();
    auto pending_holds = std::vector<pending_hold_t>{additional.begin(), additional.end()};
    if (context.view.hold()) {
        pending_holds.push_back(*context.view.hold());
    }
    for (const auto& pending : pending_holds) {
        if (!append_regular_hold(context, holds, pending, operate)) {
            return false;
        }
    }
    return true;
}

template <typename Operate>
auto append_virtual_hold(scene_geometry_context_t& context, hold_proposals_t& holds,
                         const editor_interaction_view_model_t::virtual_hold_preview_t& pending,
                         Operate&& operate) -> bool {
    if (!has_chart_virtual_tail(context.chart) ||
        !context.request.include_virtual_bms_tail || pending.anchor_row >= context.canvas_rows ||
        pending.end_row >= context.canvas_rows || context.index.layouts.empty() ||
        !has_lane(&context.index.layouts.back(), pending.lane)) {
        context.diagnostics.push_back(
            error(diagnostic_code_t::invalid_hold, "virtual BMS hold preview is stale or invalid"));
        return false;
    }
    if (pending.document_revision != context.index.document_revision) {
        context.diagnostics.push_back(error(diagnostic_code_t::invalid_hold,
                                            stale_action_message("Field scene preview")));
        return false;
    }
    const auto final_tail = pending.tail_row.value_or(pending.head_row);
    if (pending.head_row > std::min(pending.anchor_row, pending.end_row) ||
        final_tail < std::max(pending.anchor_row, pending.end_row) ||
        (pending.tail_row && *pending.tail_row <= pending.head_row) || !pending.removals ||
        (!pending.adds_note && (pending.tail_row || pending.removals->empty())) ||
        (pending.adds_note && !pending.tail_row && !pending.removals->empty())) {
        context.diagnostics.push_back(
            error(diagnostic_code_t::invalid_hold, "virtual BMS hold preview is malformed"));
        return false;
    }
    const hold_removal_validation_t validation{
        pending.lane,
        pending.head_row,
        final_tail,
        "virtual BMS hold preview contains duplicate note identities",
        "virtual BMS hold preview refers to an unknown note",
        "virtual BMS hold preview removes an unrelated note"};
    if (!record_hold_removals(context, holds, *pending.removals, validation, operate)) {
        return false;
    }
    holds.proposals.push_back({.lane = pending.lane,
                               .head_row = pending.head_row,
                               .tail_row = pending.tail_row,
                               .adds_note = pending.adds_note});
    return true;
}

template <typename Operate>
auto collect_virtual_holds(scene_geometry_context_t& context, hold_proposals_t& holds,
                           Operate&& operate) -> bool {
    auto virtual_holds = context.view.pending_canvas_keyboard_holds;
    if (context.view.pending_virtual_hold) {
        virtual_holds.push_back(*context.view.pending_virtual_hold);
    }
    for (const auto& pending : virtual_holds) {
        if (!append_virtual_hold(context, holds, pending, operate)) {
            return false;
        }
    }
    return true;
}

inline auto is_valid_move_display_rows(const note_move_preview_t& preview, note_kind_t kind,
                             std::uint64_t chart_rows) -> bool {
    if (!preview.display_begin_row && !preview.display_end_row)
        return preview.conflict != note_move_conflict_t::out_of_chart;
    if (preview.conflict != note_move_conflict_t::out_of_chart || !preview.display_begin_row ||
        !std::isfinite(*preview.display_begin_row))
        return false;
    const auto begin = *preview.display_begin_row;
    if (kind == note_kind_t::tap)
        return !preview.display_end_row && (begin < 0 || begin >= chart_rows);
    return preview.display_end_row && std::isfinite(*preview.display_end_row) &&
           *preview.display_end_row > begin &&
           (begin < 0 || *preview.display_end_row >= chart_rows);
}

inline auto is_valid_move_conflict(const editor_field_scene_index_t& index,
                         const note_move_preview_t& preview) -> bool {
    switch (preview.conflict) {
    case note_move_conflict_t::none:
        return !preview.occupant;
    case note_move_conflict_t::occupied:
        if (!preview.occupant)
            return false;
        break;
    case note_move_conflict_t::out_of_lane:
    case note_move_conflict_t::out_of_chart:
        if (!preview.display_column || preview.display_columns == 0)
            return false;
        break;
    case note_move_conflict_t::other:
        break;
    default:
        return false;
    }
    return !preview.occupant || (preview.occupant != preview.note &&
                                 index.note_indices_by_id.contains(preview.occupant->value));
}

template <typename Operate>
auto append_move_proposal(scene_geometry_context_t& context, const note_move_preview_t& preview,
                          std::unordered_set<std::uint64_t>& expected, move_proposals_t& moves,
                          Operate&& operate) -> bool {
    if (!operate() || preview.note.value == 0 || !expected.erase(preview.note.value) ||
        !is_valid_move_conflict(context.index, preview)) {
        context.diagnostics.push_back(
            error(diagnostic_code_t::invalid_id,
                  "field-scene note move preview does not match its selected notes"));
        return false;
    }
    const auto found = context.index.note_indices_by_id.find(preview.note.value);
    const auto begin_row = context.index.measures.row_of(preview.position);
    const auto invalid_lane_preview = (preview.conflict == note_move_conflict_t::out_of_lane ||
                                       preview.conflict == note_move_conflict_t::out_of_chart) &&
                                      preview.display_column && preview.display_columns != 0;
    if (found == context.index.note_indices_by_id.end() || !begin_row ||
        (!invalid_lane_preview &&
         !has_lane(layout_at_row(context.index, *begin_row), preview.lane))) {
        context.diagnostics.push_back(
            error(diagnostic_code_t::invalid_id,
                  "field-scene note move preview refers to an invalid note proposal"));
        return false;
    }
    const auto& source = context.index.notes[found->second];
    if (!is_valid_move_display_rows(preview, source.kind, context.index.measures.total_rows)) {
        context.diagnostics.push_back(error(diagnostic_code_t::invalid_hold,
                                            "field-scene note move display rows are malformed"));
        return false;
    }
    std::optional<std::uint64_t> end_row;
    if (source.kind == note_kind_t::tap) {
        if (preview.end) {
            context.diagnostics.push_back(
                error(diagnostic_code_t::invalid_hold,
                      "field-scene moved tap preview must not carry a tail"));
            return false;
        }
    } else if (source.kind == note_kind_t::hold) {
        if (!preview.end) {
            context.diagnostics.push_back(
                error(diagnostic_code_t::invalid_hold,
                      "field-scene moved hold preview is missing its tail"));
            return false;
        }
        end_row = context.index.measures.row_of(*preview.end);
        if (!end_row || (!preview.display_begin_row && *end_row <= *begin_row) ||
            (!invalid_lane_preview &&
             !has_lane(layout_at_row(context.index, *end_row), preview.lane))) {
            context.diagnostics.push_back(
                error(diagnostic_code_t::invalid_hold,
                      "field-scene moved hold preview has an invalid tail"));
            return false;
        }
    } else {
        context.diagnostics.push_back(
            error(diagnostic_code_t::invalid_hold,
                  "field-scene note move only supports tap and hold proposals"));
        return false;
    }
    moves.origin_notes.insert(preview.note.value);
    moves.proposals.push_back(
        {.source = &source, .preview = &preview, .begin_row = *begin_row, .end_row = end_row});
    return true;
}

inline void mark_scene_move_occupants(editor_field_scene_view_t& scene,
                               const editor_interaction_view_model_t& view) {
    if (!view.gesture<pending_note_move_gesture_t>())
        return;
    const auto& pending = *view.gesture<pending_note_move_gesture_t>();
    std::unordered_set<std::uint64_t> occupants;
    for (const auto id : pending.occupants)
        occupants.insert(id.value);
    for (const auto& proposal : pending.preview) {
        if (proposal.occupant)
            occupants.insert(proposal.occupant->value);
    }
    for (auto& endpoint : scene.note_endpoints)
        endpoint.move_conflict_occupant =
            !endpoint.proposal_ghost && occupants.contains(endpoint.note.value);
    for (auto& body : scene.hold_bodies)
        body.move_conflict_occupant = !body.proposal_ghost && occupants.contains(body.note.value);
}

template <typename Operate>
auto collect_move_proposals(scene_geometry_context_t& context, move_proposals_t& moves,
                            Operate&& operate) -> bool {
    if (!context.view.gesture<pending_note_move_gesture_t>()) {
        return true;
    }
    const auto& pending = *context.view.gesture<pending_note_move_gesture_t>();
    if ((pending.notes.empty() && std::ranges::find(context.index.bgm_events, pending.reference_note,
            &editor_field_scene_bgm_source_t::event) == context.index.bgm_events.end()) ||
        pending.notes.size() != pending.preview.size() ||
        pending.notes.size() > context.index.notes.size()) {
        context.diagnostics.push_back(error(diagnostic_code_t::invalid_hold,
                                            "field-scene note move preview is malformed or stale"));
        return false;
    }
    if (!context.view.gesture_stamp<pending_note_move_gesture_t>()->is_revision_current(context.index.document_revision)) {
        context.diagnostics.push_back(error(diagnostic_code_t::invalid_hold,
                                            stale_action_message("Field scene preview")));
        return false;
    }
    if (pending.to_bgm) return true;
    std::unordered_set<std::uint64_t> expected;
    expected.reserve(pending.notes.size());
    for (const auto note : pending.notes) {
        if (note.value == 0 || !expected.insert(note.value).second) {
            context.diagnostics.push_back(
                error(diagnostic_code_t::invalid_id,
                      "field-scene note move preview contains duplicate note identities"));
            return false;
        }
    }
    moves.proposals.reserve(pending.preview.size());
    moves.origin_notes.reserve(pending.preview.size());
    for (const auto& preview : pending.preview) {
        if (!append_move_proposal(context, preview, expected, moves, operate)) {
            return false;
        }
    }
    if (!expected.empty()) {
        context.diagnostics.push_back(
            error(diagnostic_code_t::invalid_id,
                  "field-scene note move preview omitted a selected note proposal"));
        return false;
    }
    return true;
}

inline auto proposal_source_layout(const proposal_render_context_t& render,
                            const proposal_geometry_t& proposal)
    -> const editor_field_scene_layout_source_t* {
    const auto& index = render.geometry.index;
    const auto found = index.note_indices_by_id.find(proposal.note.value);
    return found == index.note_indices_by_id.end()
               ? nullptr
               : layout_at_row(index, index.notes[found->second].begin_row);
}

inline auto proposal_source_stage(const proposal_render_context_t& render,
                           const proposal_geometry_t& proposal) -> stage_group_t {
    const auto* source = proposal_source_layout(render, proposal);
    if (!source)
        return stage_group_t::none;
    const auto& index = render.geometry.index;
    const auto lane = index.notes[index.note_indices_by_id.at(proposal.note.value)].lane;
    const auto found = source->layout.find(lane);
    return found == nullptr ? stage_group_t::none : found->stage;
}

inline auto proposal_target_stage(const lane_layout_t& layout, const proposal_geometry_t& proposal,
                           stage_group_t source_stage) -> stage_group_t {
    if (proposal.lane.value != 0 || !layout.split_stage)
        return source_stage;
    const lane_definition_t* after = nullptr;
    const lane_definition_t* before = nullptr;
    for (const auto& lane : layout.lanes) {
        if (!lane.is_editable())
            continue;
        if (static_cast<std::int64_t>(lane.display_order) >= *proposal.display_column) {
            if (!after || lane.display_order < after->display_order)
                after = &lane;
        } else if (!before || lane.display_order > before->display_order) {
            before = &lane;
        }
    }
    return after ? after->stage : before ? before->stage : source_stage;
}

inline auto proposal_physical_column(const lane_layout_t& layout, std::int64_t column, stage_group_t stage)
    -> double {
    double rank = 0;
    std::int64_t last = -1;
    for (const auto& lane : layout.lanes) {
        if (!lane.is_editable())
            continue;
        if (layout.split_stage && lane.stage != stage) {
            rank += lane.stage < stage ? 1 : 0;
        } else {
            last = std::max(last, static_cast<std::int64_t>(lane.display_order));
            rank += static_cast<std::int64_t>(lane.display_order) < column ? 1 : 0;
        }
    }
    // A negative requested column remains outside the field rather than collapsing to slot zero.
    return column < 0 ? static_cast<double>(column)
                      : rank + std::max<std::int64_t>(0, column - last - 1);
}

inline auto proposal_lane_bounds(const proposal_render_context_t& render, const visible_band_t& band,
                          const proposal_geometry_t& proposal) -> std::optional<lane_bounds_t> {
    if (const auto* bounds = lane_bounds(band, proposal.lane))
        return *bounds;
    if ((proposal.conflict != note_move_conflict_t::out_of_lane &&
         proposal.conflict != note_move_conflict_t::out_of_chart) ||
        !proposal.display_column)
        return std::nullopt;
    const auto* source = proposal_source_layout(render, proposal);
    const auto* layout = !band.lanes.empty() ? band.layout : source ? &source->layout : band.layout;
    const auto columns = !band.lanes.empty() ? band.lanes.size()
                                             : std::max<std::size_t>(1, proposal.display_columns);
    const auto split = layout && layout->split_stage && layout->split_after_column
                           ? std::min<std::size_t>(*layout->split_after_column, columns)
                           : columns;
    const auto& request = render.geometry.request;
    const auto gutter = split > 0 && split < columns ? request.split_stage_gutter_pixels : 0.0;
    const auto width = (request.field_width_pixels - gutter) / static_cast<double>(columns);
    const auto column =
        layout && is_editor_scratch_presentation_active(*layout, request.scratch_on_right)
            ? static_cast<double>(*proposal.display_column)
            : layout ? proposal_physical_column(
                  *layout, *proposal.display_column,
                  proposal_target_stage(*layout, proposal, proposal_source_stage(render, proposal)))
            : static_cast<double>(*proposal.display_column);
    const auto left = request.field_left_pixels + width * column + (column >= split ? gutter : 0.0);
    return lane_bounds_t{proposal.lane, lane_glyph_t::bar, left, left + width};
}

inline auto proposal_band_rows(const proposal_render_context_t& render, const visible_band_t& band,
                        const proposal_geometry_t& proposal, long double begin, long double end)
    -> std::pair<long double, long double> {
    auto low = band.clipped_begin_row;
    auto high = band.clipped_end_row;
    if (proposal.conflict == note_move_conflict_t::out_of_chart) {
        if (band.begin_row == 0)
            low = std::min(low, begin);
        if (band.end_row == render.geometry.canvas_rows)
            high = std::max(high, end);
    }
    return {std::max(begin, low), std::min(end, high)};
}

template <typename Operate, typename Consume, typename YForRow>
auto append_proposal_hold_bodies(proposal_render_context_t& render,
                                 const proposal_geometry_t& proposal, Operate&& operate,
                                 Consume&& consume, YForRow&& y_for_row) -> bool {
    const auto begin_row = proposal.display_begin_row.value_or(proposal.begin_row);
    const auto end_row =
        proposal.display_end_row.value_or(proposal.end_row.value_or(proposal.begin_row));
    if (proposal.kind != note_kind_t::hold || !proposal.end_row || end_row <= begin_row) {
        return true;
    }
    for (const auto& band : render.visible_bands) {
        if (!operate()) {
            return false;
        }
        const auto [begin, end] = proposal_band_rows(render, band, proposal, begin_row, end_row);
        if (begin >= end) {
            continue;
        }
        const auto bounds = proposal_lane_bounds(render, band, proposal);
        if (!bounds) {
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
            {.note = proposal.note,
             .lane = proposal.lane,
             .selected = proposal.selected,
             .proposal_ghost = true,
             .semantic_color = proposal.semantic_color,
             .bounds = {center - body_width / 2.0, top, center + body_width / 2.0, bottom},
             .move_conflict = proposal.conflict});
    }
    return true;
}

template <typename Consume, typename YForRow, typename BandForRow>
auto append_proposal_endpoint(proposal_render_context_t& render,
                              const proposal_geometry_t& proposal, long double row, bool tail,
                              Consume&& consume, YForRow&& y_for_row, BandForRow&& band_for_row)
    -> bool {
    const auto layout_row =
        tail ? proposal.end_row.value_or(proposal.begin_row) : proposal.begin_row;
    const auto* band = band_for_row(layout_row);
    if (band == nullptr || (render.geometry.view.cut_axis && render.geometry.view.cut_axis->contains_row(row))) {
        return true;
    }
    const auto bounds = proposal_lane_bounds(render, *band, proposal);
    if (!bounds) {
        return true;
    }
    const auto y = y_for_row(row);
    const auto [top, bottom] =
        endpoint_vertical_bounds(y, render.geometry.request.note_head_height_pixels, bounds->glyph,
                                 render.geometry.request.scroll_direction);
    const editor_field_rect_t rect{bounds->left, top, bounds->right, bottom};
    if (!is_rect_intersecting_viewport(rect, render.geometry.view.viewport_height_pixels)) {
        return true;
    }
    if (!consume()) {
        return false;
    }
    render.geometry.scene.note_endpoints.push_back({.note = proposal.note,
                                                    .lane = proposal.lane,
                                                    .sound = proposal.sound,
                                                    .glyph = bounds->glyph,
                                                    .kind = proposal.kind,
                                                    .tail = tail,
                                                    .selected = proposal.selected,
                                                    .proposal_ghost = true,
                                                    .semantic_color = proposal.semantic_color,
                                                    .bounds = rect,
                                                    .move_conflict = proposal.conflict});
    return true;
}

template <typename Operate, typename Consume, typename YForRow, typename BandForRow>
auto append_proposal_geometry(proposal_render_context_t& render,
                              const proposal_geometry_t& proposal, Operate&& operate,
                              Consume&& consume, YForRow&& y_for_row, BandForRow&& band_for_row)
    -> bool {
    if (!append_proposal_hold_bodies(render, proposal, operate, consume, y_for_row) ||
        !append_proposal_endpoint(render, proposal,
                                  proposal.display_begin_row.value_or(proposal.begin_row), false,
                                  consume, y_for_row, band_for_row)) {
        return false;
    }
    return proposal.kind != note_kind_t::hold || !proposal.end_row ||
           append_proposal_endpoint(render, proposal,
                                    proposal.display_end_row.value_or(*proposal.end_row), true,
                                    consume, y_for_row, band_for_row);
}

struct scene_proposal_composition_t {
    proposal_render_context_t& render;
    const duration_proposals_t& duration;
    const move_proposals_t& moves;
    const hold_proposals_t& holds;
    const std::unordered_set<std::uint64_t>& selected;
};

template <typename Operate, typename Consume, typename YForRow, typename BandForRow>
auto compose_note_proposals(scene_proposal_composition_t& composition, Operate&& operate,
                            Consume&& consume, YForRow&& y_for_row, BandForRow&& band_for_row)
    -> bool {
    auto& diagnostics = composition.render.geometry.diagnostics;
    for (const auto& proposal : composition.duration.proposals) {
        const proposal_geometry_t geometry{
            .note = proposal.source->note,
            .lane = proposal.source->lane,
            .sound = proposal.source->sound,
            .kind = proposal.preview->kind,
            .begin_row = proposal.source->begin_row,
            .end_row = proposal.end_row,
            .selected = composition.selected.contains(proposal.source->note.value),
            .semantic_color = proposal.source->semantic_color};
        if (!append_proposal_geometry(composition.render, geometry, operate, consume, y_for_row,
                                      band_for_row)) {
            diagnostics.push_back(error(diagnostic_code_t::invalid_resolution,
                                        "field-scene duration preview exceeds a composition cap"));
            return false;
        }
    }
    for (const auto& proposal : composition.moves.proposals) {
        const proposal_geometry_t geometry{
            proposal.source->note,
            proposal.preview->lane,
            proposal.source->sound,
            proposal.source->kind,
            proposal.begin_row,
            proposal.end_row,
            composition.selected.contains(proposal.source->note.value),
            proposal.source->semantic_color,
            proposal.preview->conflict,
            proposal.preview->display_column,
            proposal.preview->display_columns,
            proposal.preview->display_begin_row,
            proposal.preview->display_end_row};
        if (!append_proposal_geometry(composition.render, geometry, operate, consume, y_for_row,
                                      band_for_row)) {
            diagnostics.push_back(error(diagnostic_code_t::invalid_resolution,
                                        "field-scene note move preview exceeds a composition cap"));
            return false;
        }
    }
    for (const auto& hold : composition.holds.proposals) {
        if (!hold.adds_note) {
            continue;
        }
        const auto kind = hold.tail_row ? note_kind_t::hold : note_kind_t::tap;
        const proposal_geometry_t geometry{.lane = hold.lane, .kind = kind, .begin_row = hold.head_row,
                                           .end_row = hold.tail_row};
        if (!append_proposal_geometry(composition.render, geometry, operate, consume, y_for_row,
                                      band_for_row)) {
            diagnostics.push_back(error(diagnostic_code_t::invalid_resolution,
                                        "field-scene hold preview exceeds a composition cap"));
            return false;
        }
    }
    return true;
}

} // namespace wormedit::editor_scene_detail
