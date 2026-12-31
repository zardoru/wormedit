// For which notes can move and what resizing changes, see src/edits/notes.cpp.
#include "interaction_edit_commit.h"
#include "interaction_internal.h"
#include <wormedit/core/bms_program_edit.h>
#include <wormedit/core/interaction_cursor_pose.h>
#include <wormedit/core/rational.h>
#include <wormedit/core/time_shift.h>

#include <set>
#include <string_view>
#include <tuple>
namespace wormedit::interaction_detail {
auto resolve_resize_parameters(const chart_document_t& chart, const measure_index_t& index,
                               std::vector<object_id_t>& targets, object_id_t reference_id,
                               local_position_t reference_end, snap_grid_t snap,
                               bool exact) -> std::variant<resize_parameters_t, diagnostic_list_t> {
    const auto* reference = chart.find_note(reference_id);
    if (!reference || !can_resize_note(reference->kind))
        return diagnostic_list_t{error(diagnostic_code_t::invalid_id,
                                       "duration resize requires a tap or hold reference note",
                                       reference_id)};
    const auto snapped =
        exact ? (index.row_of(reference_end) ? std::optional{reference_end} : std::nullopt)
              : snap_position(chart, index, reference_end, snap);
    const auto begin = index.row_of(reference->position);
    const auto old_end = reference->end ? index.row_of(*reference->end) : begin;
    const auto new_end = snapped ? index.row_of(*snapped) : std::nullopt;
    if (!snapped || !begin || !old_end || !new_end || *new_end < *begin)
        return diagnostic_list_t{error(diagnostic_code_t::invalid_hold,
                                       "reference duration cannot end before its note head",
                                       reference_id)};
    if (std::ranges::find(targets, reference_id) == targets.end())
        targets = {reference_id};
    const auto old_duration = *old_end - *begin;
    const auto new_duration = *new_end - *begin;
    return resize_parameters_t{reference, *snapped,
                               new_duration < old_duration ? old_duration - new_duration
                                                           : new_duration - old_duration,
                               new_duration < old_duration};
}

auto valid_resize_ids(const std::vector<object_id_t>& targets)
    -> std::variant<std::unordered_set<std::uint64_t>, diagnostic_list_t> {
    std::unordered_set<std::uint64_t> ids;
    ids.reserve(targets.size());
    for (const auto id : targets) {
        if (id.value == 0 || !ids.insert(id.value).second)
            return diagnostic_list_t{
                error(diagnostic_code_t::duplicate_id,
                      "duration resize contains an invalid or duplicate note ID", id)};
    }
    return ids;
}

auto resize_one_note(duration_resize_context_t& context, const resize_parameters_t& parameters,
                     duration_resize_plan_t& plan, object_id_t id) -> std::optional<diagnostic_t> {
    const auto found = context.target_notes.find(id.value);
    const auto* note = found == context.target_notes.end() ? nullptr : found->second;
    if (!note || !can_resize_note(note->kind))
        return error(diagnostic_code_t::invalid_hold,
                     "selected duration resize contains a non-tap/hold note", id);
    const auto begin = context.row_for(note->position);
    const auto old_end = note->end ? context.row_for(*note->end) : begin;
    if (!begin || !old_end)
        return error(diagnostic_code_t::row_out_of_range,
                     "selected note duration lies outside chart geometry", id);
    const auto old_duration = *old_end - *begin;
    if (parameters.shrinking && parameters.delta > old_duration)
        return error(diagnostic_code_t::invalid_hold,
                     "duration delta would move a selected tail before its head", id);
    if (!parameters.shrinking &&
        parameters.delta > std::numeric_limits<std::uint64_t>::max() - old_duration)
        return error(diagnostic_code_t::row_out_of_range, "selected note duration would overflow",
                     id);
    const auto duration =
        parameters.shrinking ? old_duration - parameters.delta : old_duration + parameters.delta;
    if (duration > context.index.total_rows - *begin)
        return error(diagnostic_code_t::row_out_of_range,
                     "selected note tail would leave chart geometry", id);
    const auto end = *begin + duration;
    const auto end_position =
        duration == 0 ? std::optional<local_position_t>{} : position_at(context.index, end);
    if (duration != 0 && !end_position)
        return error(diagnostic_code_t::row_out_of_range,
                     "selected note tail cannot be represented in the chart", id);
    if (end_position &&
        find_active_lane(context.chart, context.index, *end_position, note->lane) == nullptr)
        return error(diagnostic_code_t::unknown_lane,
                     "selected note lane is unavailable at its resized tail", id);
    plan.resized.push_back({id, note->lane, *begin, end, end_position});
    context.collisions.push_back({.lane = lane_occupancy_key_t::from(note->lane), .begin = *begin, .end = end, .note = id, .proposed = true});
    return std::nullopt;
}

auto resize_selected_notes(duration_resize_context_t& context,
                           const resize_parameters_t& parameters, duration_resize_plan_t& plan)
    -> std::optional<diagnostic_t> {
    plan.resized.reserve(plan.notes.size());
    for (const auto id : plan.notes)
        if (auto failure = resize_one_note(context, parameters, plan, id))
            return failure;
    return std::nullopt;
}

auto validate_resize_collisions(std::vector<lane_occupant_t>& collisions)
    -> std::optional<diagnostic_t> {
    const auto occupancy = lane_occupancy_t::from(std::move(collisions), lane_occupancy_order_t::resize);
    duration_collision_sweep_t sweep;
    for (const auto& interval : occupancy.entries())
        if (auto failure = sweep.process(interval))
            return failure;
    return std::nullopt;
}

auto plan_duration_consumption(duration_resize_context_t& context, duration_resize_plan_t& plan)
    -> std::optional<diagnostic_t> {
    for (const auto& existing : context.collisions) {
        if (existing.proposed) continue;
        const auto covered = std::ranges::any_of(plan.resized, [&](const resized_note_t& candidate) {
            return existing.lane == lane_occupancy_key_t::from(candidate.lane) &&
                   candidate.end > candidate.begin && existing.begin >= candidate.begin &&
                   existing.end <= candidate.end;
        });
        if (!covered) continue;
        const auto* note = context.chart.find_note(existing.note);
        if (!note || note->kind != note_kind_t::tap || note->end ||
            !can_consume_note(context.chart, *note))
            return error(diagnostic_code_t::collision,
                         "Duration resize overlaps a non-editable same-lane note", existing.note);
        plan.removals.push_back(existing.note);
    }
    std::unordered_set<std::uint64_t> removed;
    for (const auto id : plan.removals) removed.insert(id.value);
    std::erase_if(context.collisions, [&](const lane_occupant_t& entry) {
        return !entry.proposed && removed.contains(entry.note.value);
    });
    return std::nullopt;
}

auto plan_duration_resize(const chart_document_t& chart, const measure_index_t& index,
                          std::vector<object_id_t> targets, object_id_t reference_id,
                          local_position_t reference_end, snap_grid_t snap,
                          bool reference_end_is_exact)
    -> std::variant<duration_resize_plan_t, diagnostic_list_t> {
    auto parameters_result =
        resolve_resize_parameters(chart, index, targets, reference_id, reference_end,
                                  snap, reference_end_is_exact);
    if (const auto* diagnostics = std::get_if<diagnostic_list_t>(&parameters_result))
        return *diagnostics;
    const auto parameters = std::get<resize_parameters_t>(parameters_result);
    auto ids_result = valid_resize_ids(targets);
    if (const auto* diagnostics = std::get_if<diagnostic_list_t>(&ids_result))
        return *diagnostics;
    duration_resize_context_t context{
        .chart = chart, .index = index, .measures = measure_lookup_t::from(index),
        .target_notes = {}, .collisions = {}};
    if (auto failure =
            context.collect_existing(std::get<std::unordered_set<std::uint64_t>>(ids_result)))
        return diagnostic_list_t{*failure};
    duration_resize_plan_t plan{.reference_note = reference_id,
                                .reference_lane = parameters.reference->lane,
                                .reference_end = parameters.snapped_end,
                                .notes = std::move(targets),
                                .resized = {}};
    if (auto failure = resize_selected_notes(context, parameters, plan))
        return diagnostic_list_t{*failure};
    if (auto failure = plan_duration_consumption(context, plan))
        return diagnostic_list_t{*failure};
    if (auto failure = validate_resize_collisions(context.collisions))
        return diagnostic_list_t{*failure};
    return plan;
}

auto duration_previews(const duration_resize_plan_t& plan) -> std::vector<note_duration_preview_t> {
    std::vector<note_duration_preview_t> result;
    result.reserve(plan.resized.size());
    for (const auto& note : plan.resized) {
        result.push_back(
            {note.id, resized_note_kind(note.end_position.has_value()), note.end_position});
    }
    return result;
}

auto move_linked_sound_events(chart_document_t& chart, const note_move_plan_t& plan)
    -> moved_stem_events_t {
    moved_stem_events_t moved;
    for (const auto& candidate : plan.moved) {
        const auto* note = chart.find_note(candidate.id);
        if (!note || !note->sound_channel_event)
            continue;
        for (std::size_t index = 0; index < chart.sound_channels.size(); ++index) {
            auto& events = chart.sound_channels[index].events;
            const auto event =
                std::ranges::find(events, *note->sound_channel_event, &sound_channel_event_t::id);
            if (event == events.end())
                continue;
            event->position = candidate.position;
            event->end = candidate.end_position;
            if (event->playable)
                event->lane = candidate.lane;
            moved.channels.push_back(index);
            moved.events.push_back(event->id);
        }
    }
    std::ranges::sort(moved.channels);
    moved.channels.erase(std::unique(moved.channels.begin(), moved.channels.end()),
                         moved.channels.end());
    return moved;
}

auto landed_on_taken_row(const sound_channel_t& channel, const moved_stem_events_t& moved)
    -> const sound_channel_event_t* {
    for (const auto& event : channel.events) {
        if (!moved.has_object(event.id))
            continue;
        const auto taken = std::ranges::any_of(channel.events, [&](const auto& other) {
            return !moved.has_object(other.id) && other.position == event.position &&
                   other.playable == event.playable;
        });
        if (taken)
            return &event;
    }
    return nullptr;
}

auto sync_linked_sound_events(chart_document_t& chart, const note_move_plan_t& plan,
                              const song_document_t& document) -> std::optional<diagnostic_t> {
    const auto moved = move_linked_sound_events(chart, plan);
    for (const auto index : moved.channels) {
        const auto& channel = chart.sound_channels[index];
        if (const auto* taken = landed_on_taken_row(channel, moved))
            return error(diagnostic_code_t::collision,
                         "another point of this stem is already on that row", taken->id);
        const auto asset = document.find_audio_asset(channel.source_clip.source);
        if (asset == nullptr || asset->stream.sample_rate == 0)
            continue;
        if (!derive_sound_channel_slices(chart, channel, asset->stream.sample_rate,
                                         asset->stream.frame_count))
            return error(diagnostic_code_t::invalid_resolution,
                         "moving this point would leave the stem with unusable slices", channel.id);
    }
    return std::nullopt;
}

auto known_move_lane(const chart_document_t& chart, lane_id_t id) -> const lane_definition_t* {
    for (const auto& layout : chart.lane_layouts) {
        for (const auto& lane : layout.layout.lanes) {
            if (lane.id == id && lane.is_editable())
                return &lane;
        }
    }
    return nullptr;
}

auto move_lane_column(const chart_document_t& chart, const measure_index_t& index,
                      local_position_t position, const lane_definition_t& lane,
                      const editor_scratch_presentation_t& sides) -> std::int64_t {
    const auto* layout = effective_layout(chart, index, position);
    const auto active_column = layout ? editor_presented_column(*layout, lane.id, sides) : -1;
    if (active_column >= 0)
        return active_column;
    for (const auto& segment : chart.lane_layouts) {
        const auto column = editor_presented_column(segment.layout, lane.id, sides);
        if (column >= 0)
            return column;
    }
    return lane.display_order;
}

// Whether a drag that snapped to the grid row nearest the note leaves the note on its exact row.
// Going to another lane (a sideways drag) always does. In its own lane, the exact row is one more
// place to land beside the grid, so an off-grid note can still reach its nearest grid row.
auto keeps_exact_row(const measure_index_t& index, const note_t& reference, local_position_t requested,
                     local_position_t snapped, lane_id_t requested_lane) -> bool {
    if (requested_lane != reference.lane) return true;
    const auto pointer = index.row_of(requested);
    const auto exact_row = index.row_of(reference.position);
    const auto grid_row = index.row_of(snapped);
    if (!pointer || !exact_row || !grid_row) return true;
    const auto distance = [&](std::uint64_t row) { return row > *pointer ? row - *pointer : *pointer - row; };
    return distance(*exact_row) <= distance(*grid_row);
}

auto resolve_note_move_parameters(const chart_document_t& chart, const measure_index_t& index,
                                  std::vector<object_id_t>& targets, object_id_t reference_id,
                                  local_position_t reference_position, lane_id_t requested_lane,
                                  snap_grid_t snap, bool exact, bool keep_rows,
                                  const editor_scratch_presentation_t& sides)
    -> std::variant<note_move_parameters_t, diagnostic_list_t> {
    const auto* reference = chart.find_note(reference_id);
    if (!reference || !can_drag_note(reference->kind))
        return diagnostic_list_t{error(diagnostic_code_t::invalid_id,
                                       "note move requires a tap or hold reference note",
                                       reference_id)};
    auto snapped =
        exact ? (index.row_of(reference_position) ? std::optional{reference_position}
                                                         : std::nullopt)
              : snap_position(chart, index, reference_position, snap);
    // A pointer move that stays in the reference note's own grid cell may keep its
    // exact row; Y-lock keeps the row whatever the pointer does.
    if (!exact && snapped) {
        const auto home = snap_position(chart, index, reference->position, snap);
        if (keep_rows || (home && *home == *snapped &&
                          keeps_exact_row(index, *reference, reference_position, *snapped, requested_lane)))
            snapped = reference->position;
    }
    const auto begin = index.row_of(reference->position);
    const auto target = snapped ? index.row_of(*snapped) : std::nullopt;
    if (!snapped || !begin || !target)
        return diagnostic_list_t{error(diagnostic_code_t::row_out_of_range,
                                       "note move reference cannot be snapped inside chart",
                                       reference_id)};
    if (std::ranges::find(targets, reference_id) == targets.end())
        targets = {reference_id};
    const auto ids = valid_resize_ids(targets);
    if (const auto* diagnostics = std::get_if<diagnostic_list_t>(&ids)) {
        auto errors = *diagnostics;
        if (!errors.empty())
            errors.front().message = "note move contains an invalid or duplicate note ID";
        return errors;
    }
    const auto preserve = !requested_lane;
    const auto* source_lane = find_active_lane(chart, index, reference->position, reference->lane);
    const auto desired_lane = preserve ? reference->lane : requested_lane;
    const auto* destination = find_active_lane(chart, index, *snapped, desired_lane);
    if (!destination)
        destination = known_move_lane(chart, desired_lane);
    if (!source_lane || !destination)
        return diagnostic_list_t{error(diagnostic_code_t::unknown_lane,
                                       "note move reference lane is unavailable at its target row",
                                       reference_id)};
    return note_move_parameters_t{
        .reference = reference,
        .snapped_position = *snapped,
        .delta = *target >= *begin ? *target - *begin : *begin - *target,
        .forward = *target >= *begin,
        .preserve_lanes = preserve,
        .target_lane = destination->id,
        .lane_delta =
            preserve ? 0
                     : move_lane_column(chart, index, *snapped, *destination, sides) -
                           move_lane_column(chart, index, reference->position, *source_lane, sides),
        .scratch_on_right = sides};
}

auto shifted_move_row(std::uint64_t row, std::uint64_t last,
                      const note_move_parameters_t& parameters) -> shifted_move_row_t {
    if (parameters.forward) {
        if (parameters.delta > last - row)
            return {last, false, true};
        return {row + parameters.delta, false, false};
    }
    if (parameters.delta > row)
        return {0, true, false};
    return {row - parameters.delta, false, false};
}

auto display_move_row(std::uint64_t row, const note_move_parameters_t& parameters) -> long double {
    const auto delta = static_cast<long double>(parameters.delta);
    return static_cast<long double>(row) + (parameters.forward ? delta : -delta);
}

auto move_one_note(note_move_context_t& context, object_id_t id, note_move_plan_t& plan)
    -> std::optional<diagnostic_t> {
    const auto found = context.targets.find(id.value);
    const auto* note = found == context.targets.end() ? nullptr : found->second;
    if (!note || !can_drag_note(note->kind))
        return error(diagnostic_code_t::invalid_hold,
                     "selected note move contains a non-tap/hold note", id);
    const auto begin = context.measures.row_of(note->position);
    const auto end = note->end ? context.measures.row_of(*note->end) : begin;
    if (!begin || !end || *end < *begin)
        return error(diagnostic_code_t::row_out_of_range,
                     "selected note move source lies outside chart geometry", id);
    const auto last = context.index.total_rows - 1;
    const auto shifted_begin = shifted_move_row(*begin, last, context.parameters);
    const auto shifted_end = shifted_move_row(*end, last, context.parameters);
    const auto outside = shifted_begin.before_chart || shifted_end.after_chart;
    const auto moved_begin = shifted_begin.row;
    const auto moved_end = shifted_end.row;
    const auto position = position_at(context.index, moved_begin);
    const auto end_position =
        note->end ? position_at(context.index, moved_end) : std::optional<local_position_t>{};
    if (!position || (note->end && !end_position))
        return error(diagnostic_code_t::row_out_of_range,
                     "selected note move could not resolve its target row", id);
    auto destination = context.destination_lane(*note, *begin, moved_begin);
    if (const auto* failure = std::get_if<diagnostic_t>(&destination))
        return *failure;
    const auto target = std::get<move_destination_t>(destination);
    // The destination already checked the head. Only a span can cross layouts.
    const auto available = target.available &&
        (moved_begin == moved_end || context.is_lane_available_across(moved_begin, moved_end, target.lane));
    auto conflict = available ? note_move_conflict_t::none : note_move_conflict_t::out_of_lane;
    if (available && is_head_blocked_by_warp(context.chart, context.index, moved_begin, note->kind))
        conflict = note_move_conflict_t::other;
    if (outside)
        conflict = note_move_conflict_t::out_of_chart;
    plan.moved.push_back(
        {id,
         target.lane,
         moved_begin,
         moved_end,
         *position,
         end_position,
         conflict,
         {},
         target.column,
         target.columns,
         outside ? std::optional{display_move_row(*begin, context.parameters)} : std::nullopt,
         outside && note->end ? std::optional{display_move_row(*end, context.parameters)}
                              : std::nullopt});
    // Partially visible invalid holds still occupy their safely clipped interval.
    if (target.available && !shifted_begin.after_chart && !shifted_end.before_chart)
        context.collisions.push_back({.lane = lane_occupancy_key_t::from(target.lane), .begin = moved_begin, .end = moved_end, .note = id, .proposed = true});
    return std::nullopt;
}

auto merged_move_ranges(const std::vector<lane_occupant_t>& collisions,
                        std::size_t moved_count) -> std::vector<lane_occupant_t> {
    std::vector<lane_occupant_t> ranges;
    ranges.reserve(moved_count);
    for (const auto& interval : collisions)
        if (interval.proposed)
            ranges.push_back(interval);
    std::ranges::sort(ranges, [](const auto& left, const auto& right) {
        return std::tie(left.lane.value, left.begin, left.end) <
               std::tie(right.lane.value, right.begin, right.end);
    });
    std::size_t merged = 0;
    for (const auto& range : ranges) {
        if (merged != 0 && ranges[merged - 1].overlaps(range)) {
            ranges[merged - 1].end = std::max(ranges[merged - 1].end, range.end);
        } else {
            ranges[merged++] = range;
        }
    }
    ranges.resize(merged);
    return ranges;
}

auto is_overlapping_move_range(const lane_occupant_t& interval,
                         const std::vector<lane_occupant_t>& ranges) -> bool {
    const auto key = std::pair{interval.lane.value, interval.begin};
    const auto found = std::ranges::lower_bound(
        ranges, key, {}, [](const auto& range) { return std::pair{range.lane.value, range.end}; });
    return found != ranges.end() && found->overlaps(interval);
}

void mark_move_collisions(std::vector<lane_occupant_t>& collisions,
                          note_move_plan_t& plan) {
    const auto ranges = merged_move_ranges(collisions, plan.moved.size());
    // Only intervals intersecting a proposed closed range can be occupants.
    // Keeping all moved intervals preserves selected-selected conflicts,
    // including clipped invalid hold portions.
    std::erase_if(collisions, [&](const auto& interval) {
        return !interval.proposed && !is_overlapping_move_range(interval, ranges);
    });
    const auto occupancy = lane_occupancy_t::from(std::move(collisions), lane_occupancy_order_t::move);
    note_move_collision_sweep_t sweep{plan};
    for (const auto& interval : occupancy.entries())
        sweep.process(interval);
    for (const auto id : sweep.occupants)
        plan.occupants.push_back(object_id_t{id});
}

auto plan_note_move(const chart_document_t& chart, const measure_index_t& index,
                    std::vector<object_id_t> targets, object_id_t reference_id,
                    local_position_t reference_position, lane_id_t requested_reference_lane,
                    snap_grid_t snap, bool reference_position_is_exact,
                    bool keep_rows, const editor_scratch_presentation_t& sides)
    -> std::variant<note_move_plan_t, diagnostic_list_t> {
    auto parameters_result = resolve_note_move_parameters(
        chart, index, targets, reference_id, reference_position, requested_reference_lane,
        snap, reference_position_is_exact, keep_rows, sides);
    if (const auto* diagnostics = std::get_if<diagnostic_list_t>(&parameters_result))
        return *diagnostics;
    const auto parameters = std::get<note_move_parameters_t>(parameters_result);
    auto ids_result = valid_resize_ids(targets);
    if (const auto* diagnostics = std::get_if<diagnostic_list_t>(&ids_result)) {
        auto errors = *diagnostics;
        if (!errors.empty())
            errors.front().message = "note move contains an invalid or duplicate note ID";
        return errors;
    }
    duration_resize_context_t collected{
        .chart = chart, .index = index, .measures = measure_lookup_t::from(index),
        .target_notes = {}, .collisions = {}};
    if (auto failure =
            collected.collect_existing(std::get<std::unordered_set<std::uint64_t>>(ids_result))) {
        auto diagnostics = diagnostic_list_t{*failure};
        if (!diagnostics.empty())
            diagnostics.front().message = "existing note lies outside chart geometry";
        return diagnostics;
    }
    note_move_plan_t plan{.reference_note = reference_id,
                          .reference_lane = parameters.target_lane,
                          .reference_position = parameters.snapped_position,
                          .notes = std::move(targets),
                          .moved = {},
                          .occupants = {},
                          .bgm_moves = {}};
    note_move_context_t context{.chart = chart,
                                .index = index,
                                .measures = collected.measures,
                                .parameters = parameters,
                                .targets = collected.target_notes,
                                .collisions = collected.collisions};
    plan.moved.reserve(plan.notes.size());
    for (const auto id : plan.notes)
        if (auto failure = move_one_note(context, id, plan))
            return diagnostic_list_t{*failure};
    mark_move_collisions(collected.collisions, plan);
    return plan;
}

auto selected_move_bgm_ids(const editor_interaction_state_t& state, object_id_t reference,
                           std::span<const object_id_t>) -> std::vector<object_id_t> {
    const auto reference_selected =
        std::ranges::find(state.selected_note_ids(), reference) != state.selected_note_ids().end() ||
        std::ranges::any_of(state.selected_object_ids(),
                            [&](const auto& object) { return object.id == reference; });
    if (!reference_selected)
        return {};
    std::vector<object_id_t> ids;
    for (const auto& object : state.selected_object_ids())
        if (object.kind == editor_selection_object_kind_t::bgm_event)
            ids.push_back(object.id);
    return ids;
}

auto translated_object_position(const measure_index_t& index, local_position_t position,
                                std::uint64_t origin, std::uint64_t target)
    -> std::optional<local_position_t> {
    const auto row = index.row_of(position);
    if (!row)
        return std::nullopt;
    const auto delta = target >= origin ? target - origin : origin - target;
    if (target < origin && delta > *row)
        return std::nullopt;
    if (target >= origin && delta > std::numeric_limits<std::uint64_t>::max() - *row)
        return std::nullopt;
    return index.position_at(target >= origin ? *row + delta : *row - delta);
}

// BGM columns a group can slide across, in on-screen order. Stem lanes belong to their sound
// channel and never take part.
auto movable_bgm_columns(const chart_document_t& chart) -> std::vector<object_id_t> {
    std::vector<object_id_t> columns;
    for (const auto& lane : chart.bgm_source_lanes)
        if (!lane.stem_channel) columns.push_back(lane.id);
    return columns;
}

// How many columns the grabbed event moves when dropped over `hovered`; zero when either is not
// a movable column.
auto bgm_column_shift(const chart_document_t& chart, object_id_t grabbed, std::optional<object_id_t> hovered)
    -> std::ptrdiff_t {
    if (!hovered) return 0;
    const auto columns = movable_bgm_columns(chart);
    const auto from = std::ranges::find(columns, grabbed);
    const auto to = std::ranges::find(columns, *hovered);
    return from == columns.end() || to == columns.end() ? 0 : to - from;
}

auto shifted_bgm_column(const chart_document_t& chart, object_id_t lane, std::ptrdiff_t shift)
    -> std::optional<object_id_t> {
    if (shift == 0) return lane;
    const auto columns = movable_bgm_columns(chart);
    const auto at = std::ranges::find(columns, lane);
    if (at == columns.end()) return lane;
    const auto index = (at - columns.begin()) + shift;
    if (index < 0 || index >= std::ssize(columns)) return std::nullopt;
    return columns[static_cast<std::size_t>(index)];
}

auto append_selected_bgm_moves(const chart_document_t& chart, const measure_index_t& index,
                               std::span<const object_id_t> ids, local_position_t origin,
                               note_move_plan_t& plan, std::ptrdiff_t column_shift) -> diagnostic_list_t {
    const auto from = index.row_of(origin);
    const auto to = index.row_of(plan.reference_position);
    if (!from || !to)
        return {error(diagnostic_code_t::row_out_of_range,
                      "Mixed move reference is outside chart geometry")};
    for (const auto id : ids) {
        const auto* event = chart.find_bgm_event(id);
        if (!event)
            return {error(diagnostic_code_t::invalid_id, "Selected BGM event is unavailable", id)};
        const auto position = translated_object_position(index, event->position, *from, *to);
        const auto end =
            event->end ? translated_object_position(index, *event->end, *from, *to) : std::nullopt;
        if (!position || (event->end && !end))
            return {error(diagnostic_code_t::row_out_of_range,
                          "Mixed move would place a BGM head or tail outside the chart", id)};
        const auto lane = shifted_bgm_column(chart, event->source_lane, column_shift);
        if (!lane)
            return {error(diagnostic_code_t::row_out_of_range,
                          "There's no BGM column that far over for every selected event.", id)};
        plan.bgm_moves.push_back({.note = id, .lane = *lane, .position = *position, .end = end, .sound = event->sound});
    }
    return {};
}

auto plan_selected_object_move(const chart_document_t& chart, const measure_index_t& index,
                               const editor_interaction_state_t& state,
                               std::vector<object_id_t> notes, object_id_t reference,
                               local_position_t position, lane_id_t lane, snap_grid_t snap,
                               bool exact, std::optional<object_id_t> bgm_lane)
    -> std::variant<note_move_plan_t, diagnostic_list_t> {
    const auto bgm_ids = selected_move_bgm_ids(state, reference, notes);
    const auto* reference_note = chart.find_note(reference);
    const auto* reference_bgm = chart.find_bgm_event(reference);
    if (reference_note) {
        auto planned = plan_note_move(chart, index, std::move(notes), reference, position, lane,
                                      snap, exact, state.y_lock, state.scratch_on_right);
        if (auto* plan = std::get_if<note_move_plan_t>(&planned)) {
            auto diagnostics =
                append_selected_bgm_moves(chart, index, bgm_ids, reference_note->position, *plan);
            if (!diagnostics.empty())
                return diagnostics;
        }
        return planned;
    }
    if (!reference_bgm || bgm_ids.empty())
        return diagnostic_list_t{
            error(diagnostic_code_t::invalid_id, "Move reference is unavailable", reference)};
    const auto target =
        state.y_lock ? std::optional{reference_bgm->position}
                     : resolve_resource_placement_position(chart, position, exact ? snap_grid_t{} : snap);
    if (!target)
        return diagnostic_list_t{error(diagnostic_code_t::row_out_of_range,
                                       "BGM move reference is outside chart geometry")};
    note_move_plan_t plan{.reference_note = reference,
                          .reference_lane = state.active_lane,
                          .reference_position = *target,
                          .notes = {},
                          .moved = {},
                          .occupants = {},
                          .bgm_moves = {}};
    if (!notes.empty()) {
        const auto* first = chart.find_note(notes.front());
        const auto origin = index.row_of(reference_bgm->position);
        const auto destination = index.row_of(*target);
        const auto shifted =
            first && origin && destination
                ? translated_object_position(index, first->position, *origin, *destination)
                : std::nullopt;
        if (!shifted)
            return diagnostic_list_t{error(diagnostic_code_t::row_out_of_range,
                                           "Mixed move note is outside chart geometry")};
        auto planned = plan_note_move(chart, index, std::move(notes), first->id, *shifted, {}, {},
                                      true, state.y_lock, state.scratch_on_right);
        if (const auto* diagnostics = std::get_if<diagnostic_list_t>(&planned))
            return *diagnostics;
        plan = std::get<note_move_plan_t>(std::move(planned));
        plan.reference_note = reference;
        plan.reference_position = *target;
    }
    // Sideways, every selected BGM event slides by the grabbed event's column offset.
    auto diagnostics = append_selected_bgm_moves(chart, index, bgm_ids, reference_bgm->position, plan,
                                                 bgm_column_shift(chart, reference_bgm->source_lane, bgm_lane));
    if (!diagnostics.empty())
        return diagnostics;
    return plan;
}

auto stage_single_bgm_move(document_history_t& scratch, chart_id_t chart, const bgm_event_t& source,
                           local_position_t position, object_id_t lane,
                           std::optional<std::uint64_t> canvas_row, snap_grid_t snap)
    -> document_command_result_t {
    if (source.sound_channel_event) {
        if (canvas_row)
            return {.revision = scratch.document.revision,
                    .diagnostics = {error(diagnostic_code_t::row_out_of_range,
                                          "Stem markers cannot move into virtual BMS rows")}};
        return move_bmson_bgm_marker(scratch, chart, source.id,
                                     position, lane);
    }
    if (canvas_row)
        return apply_virtual_bms_bgm_event_move(scratch,
                                                {.chart = chart,
                                                 .event = source.id,
                                                 .canvas_row = *canvas_row,
                                                 .source_lane = lane,
                                                 .snap = snap});
    return apply_bgm_event_move(
        scratch,
        {.chart = chart, .event = source.id, .position = position, .source_lane = lane});
}

auto plan_single_bgm_move(const document_history_t& history,
                          const editor_interaction_state_t& state, const bgm_event_t& source,
                          local_position_t requested, std::optional<object_id_t> lane,
                          std::optional<std::uint64_t> canvas_row, bool exact)
    -> std::variant<note_move_plan_t, diagnostic_list_t> {
    const auto& chart = *history.read_chart(state.chart);
    const auto target =
        state.y_lock ? std::optional{source.position}
        : canvas_row ? std::optional{source.position}
                     : resolve_resource_placement_position(
                           chart, requested, exact ? snap_grid_t{} : edit_snap_grid(chart, state));
    if (!target)
        return diagnostic_list_t{
            error(diagnostic_code_t::row_out_of_range, "BGM move cannot snap to this chart row")};
    auto scratch = document_history_t::from(history.document);
    const auto moved = stage_single_bgm_move(
        scratch, state.chart, source, *target, lane.value_or(source.source_lane),
        state.y_lock ? std::nullopt : canvas_row, exact ? snap_grid_t{} : edit_snap_grid(chart, state));
    if (!moved.diagnostics.empty())
        return moved.diagnostics;
    // read_chart also reaches charts held by a BMS program.
    const auto* destination_chart = scratch.read_chart(state.chart);
    const auto* event = destination_chart ? destination_chart->find_bgm_event(source.id) : nullptr;
    if (!event)
        return diagnostic_list_t{error(diagnostic_code_t::invalid_id, "The BGM event disappeared while moving it.", source.id)};
    const auto& destination = *destination_chart;
    const auto built = measure_index_t::from(destination);
    if (!built)
        return built.error();
    const auto& index = *built;
    note_move_bgm_preview_t preview{.note = event->id, .lane = event->source_lane,
                                    .position = event->position, .end = event->end, .sound = event->sound};
    preview.canvas_begin_row = index.row_of(event->position);
    preview.canvas_end_row =
        event->end ? index.row_of(*event->end) : preview.canvas_begin_row;
    note_move_plan_t plan{.reference_note = source.id,
                          .reference_lane = state.active_lane,
                          .reference_position = event->position,
                          .notes = {},
                          .moved = {},
                          .occupants = {},
                          .bgm_moves = {preview}};
    if (moved.applied)
        plan.staged_bgm_document = std::move(scratch.document);
    return plan;
}

auto plan_move_gesture(const editor_edit_context_t& context,
                       std::vector<object_id_t> targets, object_id_t reference,
                       local_position_t position, lane_id_t lane, bool exact_position,
                       std::optional<object_id_t> bgm_lane,
                       std::optional<std::uint64_t> virtual_row)
    -> std::variant<note_move_plan_t, diagnostic_list_t> {
    const auto& state = context.state;
    const auto& chart = context.scope.chart;
    if (state.selected_note_ids().empty() && state.selected_object_ids().size() == 1 &&
        state.selected_object_ids().front() ==
            editor_selection_object_t{editor_selection_object_kind_t::bgm_event, reference}) {
        if (const auto* bgm = chart.find_bgm_event(reference))
            return plan_single_bgm_move(context.history, state, *bgm, position, bgm_lane, virtual_row,
                                        exact_position);
    }
    if (virtual_row)
        return diagnostic_list_t{
            error(diagnostic_code_t::row_out_of_range, "Mixed moves require authored chart rows")};
    return plan_selected_object_move(chart, context.scope.measures, state, std::move(targets),
                                     reference, position, lane, edit_snap_grid(chart, state),
                                     exact_position, bgm_lane);
}

// Imported BGM usually arrives in column and row order within each measure.
// Strict order proves there are no existing duplicates on a note-only drag.
auto has_ordered_bgm_cells(const chart_document_t& chart) -> bool {
    for (const auto& measure : chart.measures) {
        const bgm_event_t* previous{};
        for (const auto& event : measure.bgm_events) {
            if (event.position.measure != measure.id) return false;
            if (previous && std::tie(previous->source_lane, previous->position.row) >=
                            std::tie(event.source_lane, event.position.row)) return false;
            previous = &event;
        }
    }
    return true;
}

auto find_bgm_move_collision(const chart_document_t& chart, const note_move_plan_t& plan)
    -> std::optional<object_id_t> {
    if (plan.bgm_moves.empty() && has_ordered_bgm_cells(chart)) return std::nullopt;
    std::set<std::tuple<std::uint64_t, std::uint64_t, std::uint64_t>> taken;
    std::optional<object_id_t> collision;
    for (const auto& measure : chart.measures)
        for (const auto& event : measure.bgm_events) {
            const auto moved = std::ranges::find(plan.bgm_moves, event.id, &note_move_bgm_preview_t::note);
            const auto lane = moved == plan.bgm_moves.end() ? event.source_lane : moved->lane;
            const auto position = moved == plan.bgm_moves.end() ? event.position : moved->position;
            if (!taken.emplace(lane.value, position.measure.value, position.row).second && !collision)
                collision = event.id;
        }
    return collision;
}

auto relocate_selected_bgm(song_document_t& proposed, chart_id_t chart_id,
                           const note_move_plan_t& plan) -> diagnostic_list_t {
    if (plan.bgm_moves.empty())
        return {};
    auto scratch = document_history_t::from(proposed);
    std::vector<bgm_event_t> ordinary;
    for (const auto& preview : plan.bgm_moves) {
        auto* chart = scratch.document.find_chart(chart_id);
        const auto* source = (*chart).find_bgm_event(preview.note);
        if (!source)
            return {error(diagnostic_code_t::invalid_id, "Selected BGM event is unavailable",
                          preview.note)};
        if (source->sound_channel_event) {
            const auto moved = move_bmson_bgm_marker(scratch, chart_id,
                                                     preview.note, preview.position, preview.lane);
            if (!moved.diagnostics.empty())
                return moved.diagnostics;
        } else {
            auto moved = *source;
            if (moved.position != preview.position || moved.end != preview.end ||
                moved.source_lane != preview.lane) {
                moved.structural_slot = 0;
                moved.provenance = {};
            }
            moved.position = preview.position;
            moved.end = preview.end;
            moved.source_lane = preview.lane;
            ordinary.push_back(std::move(moved));
        }
    }
    auto* chart = scratch.document.find_chart(chart_id);
    for (auto& measure : chart->measures)
        measure.bgm_events.erase_if([&](const auto& event) {
            return std::ranges::any_of(ordinary,
                                       [&](const auto& moved) { return moved.id == event.id; });
        });
    for (auto& moved : ordinary) {
        const auto destination =
            chart->find_measure(moved.position.measure);
        if (destination == nullptr)
            return {error(diagnostic_code_t::invalid_measure,
                          "Mixed move BGM destination is unavailable", moved.id)};
        destination->bgm_events.push_back(std::move(moved));
    }
    // Validate the complete destination set, so selected objects vacate their old
    // rows together. The ordinary single-object validator allocates lanes on
    // collision; a group move keeps lanes.
    for (const auto& preview : plan.bgm_moves) {
        const auto* source = (*scratch.document.find_chart(chart_id)).find_bgm_event(preview.note);
        if (source->sound_channel_event)
            continue;
        const auto validated = apply_bgm_event_move(scratch,
                                                    {.chart = chart_id,
                                                     .event = preview.note,
                                                     .position = preview.position,
                                                     .source_lane = preview.lane});
        if (!validated.diagnostics.empty())
            return validated.diagnostics;
        if (validated.applied)
            return {error(diagnostic_code_t::collision,
                          "Mixed move would collide in a BGM source lane", preview.note)};
    }
    proposed = std::move(scratch.document);
    return {};
}

auto move_previews(const note_move_plan_t& plan) -> std::vector<note_move_preview_t> {
    std::vector<note_move_preview_t> result;
    result.reserve(plan.moved.size());
    for (const auto& note : plan.moved) {
        result.push_back({note.id, note.lane, note.position, note.end_position, note.conflict,
                          note.occupant, note.display_column, note.display_columns,
                          note.display_begin_row, note.display_end_row});
    }
    return result;
}

auto move_conflict_count(const note_move_plan_t& plan) -> std::size_t {
    return std::ranges::count_if(
        plan.moved, [](const auto& note) { return note.conflict != note_move_conflict_t::none; });
}
} // namespace wormedit::interaction_detail

namespace wormedit {
using namespace interaction_detail;
auto stage_duration_consumption(document_command_transaction_t& transaction, chart_id_t chart_id,
                                 const duration_resize_plan_t& plan) -> diagnostic_list_t {
    auto diagnostics = stage_hold_note_consumption(transaction, chart_id, plan.removals);
    if (!diagnostics.empty()) return diagnostics;
    if (!transaction.has_bms_program(chart_id)) {
        auto removed = transaction.stage(chart_id, "Duration resize chart no longer exists",
            [&](chart_document_t& chart, song_document_t&) -> attempt_t<document_edit_effect_t> {
                erase_notes(chart, plan.removals);
                return {.value = document_edit_effect_t{.changed = !plan.removals.empty(),
                    .command_label = "Consume covered notes"}};
            });
        return std::move(removed.diagnostics);
    }
    std::vector<object_id_t> deletions;
    const auto* chart = transaction.read_chart(chart_id);
    for (const auto id : plan.removals)
        if (chart->find_note(id)) deletions.push_back(id);
    if (deletions.empty()) return {};
    auto removed = transaction.stage_bms_native_events(chart_id, deletions, {}, "Consume covered notes");
    return std::move(removed.diagnostics);
}

auto apply_scoped_duration_resize(editor_edit_context_t& context, const duration_resize_plan_t& plan)
    -> editor_interaction_result_t {
    return run_editor_edit(context, [&](document_command_transaction_t& transaction) -> attempt_t<editor_edit_effect_t> {
        auto diagnostics = stage_duration_consumption(transaction, context.state.chart, plan);
        if (!diagnostics.empty()) return {.diagnostics = std::move(diagnostics)};
        auto staged = transaction.stage_bms_native_objects(context.state.chart, plan.notes, bms_existing_edit_kind_t::update,
            [&](chart_document_t& chart) -> attempt_t<document_edit_effect_t> {
                bool changed{};
                for (const auto& candidate : plan.resized) {
                    auto* note = chart.find_note(candidate.id);
                    if (!note) return {.diagnostics = {error(diagnostic_code_t::invalid_id,
                        "Scoped duration target no longer exists.", candidate.id)}};
                    if (candidate.apply_to(*note)) changed = true;
                }
                return {.value = document_edit_effect_t{.changed = changed, .command_label = "Resize note duration"}};
            });
        if (!staged.value || !staged.ok()) return {.diagnostics = std::move(staged.diagnostics)};
        return {.value = editor_edit_effect_t{.label = "Resize note duration", .has_document_changes = staged.value->changed,
            .selection = plan.notes, .cursor = plan.reference_end, .lane = plan.reference_lane}};
    });
}

auto apply_duration_resize_plan(editor_edit_context_t& context, const duration_resize_plan_t& plan)
    -> editor_interaction_result_t {
    auto& history = context.history;
    auto& state = context.state;
    if (history.document.find_bms_program(state.chart)) return apply_scoped_duration_resize(context, plan);

    auto transaction = document_command_transaction_t(history);
    auto diagnostics = stage_duration_consumption(transaction, state.chart, plan);
    if (!diagnostics.empty()) return {.diagnostics = std::move(diagnostics)};
    auto& proposed = transaction.document();
    auto* chart = proposed.find_chart(state.chart);
    auto changed = false;
    for (const auto& candidate : plan.resized) {
        auto* note = (*chart).find_note(candidate.id);
        if (candidate.apply_to(*note)) changed = true;
    }
    return commit_editor_edit(context, transaction,
                              {.label = plan.notes.size() == 1 ? "Resize note duration"
                                                               : "Resize selected note durations",
                               .has_document_changes = changed,
                               .selection = plan.notes,
                               .cursor = plan.reference_end,
                               .lane = plan.reference_lane});
}

auto has_note_move_changes(const chart_document_t& chart, const note_move_plan_t& plan) -> bool {
    for (const auto& candidate : plan.moved) {
        const auto* note = chart.find_note(candidate.id);
        if (!note || note->position != candidate.position || note->lane != candidate.lane ||
            note->end != candidate.end_position)
            return true;
    }
    return false;
}

auto relocate_moved_notes(chart_document_t& chart, const note_move_plan_t& plan,
                          document_history_t& history, editor_interaction_state_t& state)
    -> std::optional<diagnostic_t> {
    for (const auto& candidate : plan.moved) {
        measure_chunk_t* source{};
        auto found = measure_notes_t::iterator{};
        for (auto measure = chart.measures.begin(); measure != chart.measures.end(); ++measure) {
            const auto& notes = measure->notes.read();
            const auto item = std::ranges::find(notes, candidate.id, &note_t::id);
            if (item == notes.end()) continue;
            const auto offset = item - notes.begin();
            source = &*measure;
            found = measure->notes.begin() + offset;
            break;
        }
        auto destination =
            chart.find_measure(candidate.position.measure);
        if (source == nullptr || destination == nullptr)
            return error(diagnostic_code_t::invalid_id,
                         "note move could not relocate a planned note", candidate.id);
        auto moved = std::move(*found);
        source->notes.erase(found);
        moved.position = candidate.position;
        moved.lane = candidate.lane;
        moved.end = candidate.end_position;
        destination->notes.push_back(std::move(moved));
    }
    (void)state;
    return sync_linked_sound_events(chart, plan, history.document);
}

auto stage_scoped_note_move(chart_document_t& chart, const note_move_plan_t& plan,
    document_history_t& history, editor_interaction_state_t& state) -> attempt_t<document_edit_effect_t>;

// A move into BGM accepts lanes left empty and cells whose occupant it displaces, nothing else.
auto bgm_note_move_conflicts(const note_move_plan_t& plan, const pending_note_move_gesture_t& pending)
    -> diagnostic_list_t {
    for (const auto& moved : plan.moved) {
        if (moved.conflict == note_move_conflict_t::none ||
            (pending.to_bgm && moved.conflict == note_move_conflict_t::out_of_lane))
            continue;
        if (moved.conflict != note_move_conflict_t::occupied)
            return {error(diagnostic_code_t::collision, "Note move lies outside chart geometry")};
        if (!pending.to_bgm && (!pending.displace_to_bgm || !moved.occupant ||
                                std::ranges::find(plan.notes, *moved.occupant) != plan.notes.end()))
            return {error(diagnostic_code_t::collision, "Selected notes would overlap")};
    }
    return {};
}

auto stage_bgm_note_move(const document_history_t& history, editor_interaction_state_t& state,
                         const note_move_plan_t& plan, const pending_note_move_gesture_t& pending)
    -> std::variant<song_document_t, diagnostic_list_t> {
    if (auto failures = bgm_note_move_conflicts(plan, pending); !failures.empty()) return failures;
    const auto* source = history.read_chart(state.chart);
    const note_to_bgm_policy_t policy{.allow_new_lanes =
                                          source->source_family == format_family_t::bms ||
                                          source->source_family == format_family_t::bmson ||
                                          source->source_family == format_family_t::native_project};
    if (history.document.find_bms_program(state.chart))
        return diagnostic_list_t{error(diagnostic_code_t::unsupported_feature,
            "A BMS chart moves notes into BGM through its owner.")};
    auto scratch = document_history_t::from(history.document);
    if (!pending.to_bgm) {
        auto converted = move_notes_to_bgm(scratch, state.chart,
                                           plan.occupants, std::nullopt, policy);
        if (!converted)
            return converted.diagnostics;
    }
    auto* chart = scratch.document.find_chart(state.chart);
    if (auto failure = relocate_moved_notes(*chart, plan, scratch, state))
        return diagnostic_list_t{*failure};
    if (pending.to_bgm) {
        auto converted = move_notes_to_bgm(scratch, state.chart,
                                           plan.notes, pending.preferred_bgm_lane, policy);
        if (!converted)
            return converted.diagnostics;
    }
    auto failures = relocate_selected_bgm(scratch.document, state.chart, plan);
    if (!failures.empty())
        return failures;
    failures = validate_document(scratch.document);
    if (!failures.empty())
        return failures;
    return std::move(scratch.document);
}

void reselect_bar_lines(editor_interaction_state_t& state, const shift_selection_action_t* bar_line_shift) {
    if (bar_line_shift == nullptr) return;
    for (const auto measure : bar_line_shift->bar_lines)
        state.add_selected_object({editor_selection_object_kind_t::bar_line, object_id_t{measure.value}});
}

auto stage_scoped_note_move(chart_document_t& chart, const note_move_plan_t& plan,
    document_history_t& history, editor_interaction_state_t& state) -> attempt_t<document_edit_effect_t> {
    const bool changed = has_note_move_changes(chart, plan) || !plan.bgm_moves.empty();
    for (const auto id : plan.notes) {
        const auto* note = chart.find_note(id);
        if (!note || note->sound_channel_event) return {.diagnostics = {error(diagnostic_code_t::unsupported_feature,
            "This note is tied to a sliced sound and can't be moved this way.", id)}};
    }
    if (auto failure = relocate_moved_notes(chart, plan, history, state)) return {.diagnostics = {*failure}};
    for (const auto& candidate : plan.bgm_moves) {
        auto* event = chart.find_bgm_event(candidate.note);
        if (!event || event->sound_channel_event) return {.diagnostics = {error(diagnostic_code_t::unsupported_feature,
            "This BGM event is tied to a sliced sound and can't be moved this way.", candidate.note)}};
        event->position = candidate.position;
        event->end = candidate.end;
        event->source_lane = candidate.lane;
    }
    return {.value = document_edit_effect_t{.changed = changed, .command_label = "Move chart objects"}};
}

auto scoped_move_refusal(const note_move_plan_t& plan, const chart_document_t& chart,
                         const shift_selection_action_t* bar_line_shift) -> std::optional<std::string_view> {
    if (plan.staged_bgm_document) return "Can't move this past the last measure of a BMS chart yet.";
    if (!plan.occupants.empty() || move_conflict_count(plan))
        return "Something is already in that spot. Move the selection to an empty spot.";
    if (bar_line_shift && bar_line_shift->rows != 0)
        return "Bar lines can't move together with notes in a BMS chart. Move them on their own.";
    if (find_bgm_move_collision(chart, plan)) return "Two BGM events would land on the same row of one BGM column.";
    return std::nullopt;
}

// A BMS program converts through its owner, staged by the shared runner without committing:
// notes dropped on the BGM area become BGM events where they are and then take the drag's rows in
// their new columns; notes displaced by a drag become BGM first, so the moved notes land on free cells.
auto stage_scoped_bgm_note_move(editor_edit_context_t& context, const note_move_plan_t& plan,
                                const pending_note_move_gesture_t& pending)
    -> std::variant<song_document_t, diagnostic_list_t> {
    auto& state = context.state;
    auto prepared = prepare_editor_edit(context, [&](document_command_transaction_t& transaction) -> attempt_t<editor_edit_effect_t> {
        const auto& converted_ids = pending.to_bgm ? plan.notes : plan.occupants;
        auto converted = stage_move_notes_to_bgm(transaction, state.chart, converted_ids,
            pending.to_bgm ? pending.preferred_bgm_lane : std::nullopt, {.allow_new_lanes = true});
        if (!converted.value || !converted.ok()) return {.diagnostics = std::move(converted.diagnostics)};
        if (pending.to_bgm) {
            for (const auto& moved : plan.moved) {
                auto relocated = stage_bgm_event_move(transaction, {.chart = state.chart, .event = moved.id, .position = moved.position});
                if (!relocated.value || !relocated.ok()) return {.diagnostics = std::move(relocated.diagnostics)};
            }
        } else {
            auto relocated = transaction.stage_bms_native_objects(state.chart, plan.notes, bms_existing_edit_kind_t::update,
                [&](chart_document_t& chart) { return stage_scoped_note_move(chart, plan, context.history, state); });
            if (!relocated.value || !relocated.ok()) return {.diagnostics = std::move(relocated.diagnostics)};
        }
        return {.value = editor_edit_effect_t{.label = "Move selected notes to BGM", .has_document_changes = true}};
    });
    if (!prepared.value || !prepared.ok()) return std::move(prepared.diagnostics);
    if (!prepared.value->document) return context.history.document;
    return std::move(*prepared.value->document);
}

auto stage_bgm_note_move(editor_edit_context_t& context, const note_move_plan_t& plan,
                         const pending_note_move_gesture_t& pending)
    -> std::variant<song_document_t, diagnostic_list_t> {
    if (!context.history.document.find_bms_program(context.state.chart))
        return stage_bgm_note_move(context.history, context.state, plan, pending);
    if (auto failures = bgm_note_move_conflicts(plan, pending); !failures.empty()) return failures;
    return stage_scoped_bgm_note_move(context, plan, pending);
}

// One BGM event in a BMS program goes through the owner-aware BGM move, which keeps its
// WAV value and changes its row and column together.
auto apply_scoped_single_bgm_move(editor_edit_context_t& context, const note_move_bgm_preview_t& move)
    -> editor_interaction_result_t {
    return run_editor_edit(context, [&](document_command_transaction_t& transaction) -> attempt_t<editor_edit_effect_t> {
        auto staged = stage_bgm_event_move(transaction,
            {.chart = context.state.chart, .event = move.note, .position = move.position, .source_lane = move.lane});
        if (!staged.value || !staged.ok()) return {.diagnostics = std::move(staged.diagnostics)};
        return {.value = editor_edit_effect_t{.label = "Move BGM event", .has_document_changes = staged.value->changed,
            .cursor = move.position}};
    }, [&](editor_interaction_state_t& selected) {
        selected.add_selected_object({editor_selection_object_kind_t::bgm_event, move.note});
    });
}

auto is_single_bgm_plan(const note_move_plan_t& plan, const shift_selection_action_t* bar_line_shift) -> bool {
    return plan.notes.empty() && plan.occupants.empty() && plan.bgm_moves.size() == 1 &&
           (!bar_line_shift || bar_line_shift->rows == 0);
}

// The plan already contains every destination. For ordinary authored taps
// we can update the program directly without relocating a scratch chart and
// searching it again for each event. Mixed edits use the native adapter.
auto scoped_tap_moves(const document_command_transaction_t& transaction, const chart_document_t& chart,
    const note_move_plan_t& plan) -> std::optional<bms_program_content_edit_batch_t> {
    if (!plan.bgm_moves.empty() || plan.moved.empty() || plan.moved.size() != plan.notes.size()) return {};
    const auto* owner = transaction.current_document().find_bms_program(chart.id);
    if (!owner || owner->prepared().program.has_control_flow()) return {};
    const auto projection = owner->read_current_projection();
    if (!projection->value || !projection->diagnostics.empty() || projection->value->active_charts().size() != 1)
        return {};
    const auto target = transaction.bms_target(chart.id, plan.moved.front().id);
    if (!target) return {};
    const auto& items = std::get<bms_chart_content_t>(owner->prepared().program.find(target->chart)->value).items;
    bms_program_content_edit_batch_t batch{.target = *target, .label = "Move chart objects"};
    batch.edits.reserve(plan.moved.size());
    for (const auto& move : plan.moved) {
        const auto item = items.find(move.id);
        if (item == items.end() || move.end_position) return {};
        const auto* before = std::get_if<bms_note_content_t>(&item->value);
        if (!before || before->kind != note_kind_t::tap) return {};
        const auto position = bms_program_position_t::from(move.position, chart);
        if (!position) return {};
        auto tap = *before;
        // A lane-only move keeps even an unreduced source fraction.
        if (position->measure != tap.position.measure || position->fraction != reduce_fraction(tap.position.fraction))
            tap.position = *position;
        tap.lane = move.lane;
        batch.edits.push_back(bms_program_content_update_t{
            .owner = {target->scope, target->chart, move.id}, .value = std::move(tap)});
    }
    return batch;
}

auto stage_scoped_move(document_command_transaction_t& transaction, editor_edit_context_t& context,
    const note_move_plan_t& plan) -> attempt_t<document_edit_effect_t> {
    if (const auto batch = scoped_tap_moves(transaction, context.scope.chart, plan))
        return transaction.stage(*batch);
    auto objects = plan.notes;
    for (const auto& event : plan.bgm_moves) objects.push_back(event.note);
    return transaction.stage_bms_native_objects(context.state.chart, objects, bms_existing_edit_kind_t::update,
        [&](chart_document_t& chart) { return stage_scoped_note_move(chart, plan, context.history, context.state); });
}

auto apply_scoped_note_move(editor_edit_context_t& context, const note_move_plan_t& plan,
    const shift_selection_action_t* bar_line_shift) -> editor_interaction_result_t {
    if (is_single_bgm_plan(plan, bar_line_shift)) return apply_scoped_single_bgm_move(context, plan.bgm_moves.front());
    if (const auto refusal = scoped_move_refusal(plan, context.scope.chart, bar_line_shift))
        return {.diagnostics = {error(diagnostic_code_t::unsupported_feature, std::string{*refusal})}};
    return run_editor_edit(context, [&](document_command_transaction_t& transaction) -> attempt_t<editor_edit_effect_t> {
        auto staged = stage_scoped_move(transaction, context, plan);
        if (!staged.value || !staged.ok()) return {.diagnostics = std::move(staged.diagnostics)};
        return {.value = editor_edit_effect_t{.label = "Move chart objects", .has_document_changes = staged.value->changed,
            .selection = plan.notes, .cursor = plan.reference_position, .lane = plan.reference_lane}};
    }, [&](editor_interaction_state_t& selected) {
        for (const auto& event : plan.bgm_moves)
            selected.add_selected_object({editor_selection_object_kind_t::bgm_event, event.note});
    });
}

auto apply_note_move_plan(editor_edit_context_t& context, const note_move_plan_t& plan,
                          const shift_selection_action_t* bar_line_shift) -> editor_interaction_result_t {
    auto& history = context.history;
    auto& state = context.state;
    if (history.document.find_bms_program(state.chart)) return apply_scoped_note_move(context, plan, bar_line_shift);

    auto transaction = document_command_transaction_t(history);
    transaction.adopt_document(plan.staged_bgm_document.value_or(history.document));
    auto& proposed = transaction.document();
    auto* chart = proposed.find_chart(state.chart);
    const auto changed = plan.staged_bgm_document.has_value() ||
                         has_note_move_changes(*chart, plan) ||
                         (bar_line_shift != nullptr && bar_line_shift->rows != 0) ||
                         std::ranges::any_of(plan.bgm_moves, [&](const auto& move) {
                             const auto* source = (*chart).find_bgm_event(move.note);
                             return !source || source->position != move.position ||
                                    source->end != move.end || source->source_lane != move.lane;
                         });
    if (changed) {
        if (auto failure = relocate_moved_notes(*chart, plan, history, state))
            return editor_interaction_result_t{.diagnostics = {*failure}};
        auto failures = plan.staged_bgm_document
                            ? diagnostic_list_t{}
                            : relocate_selected_bgm(proposed, state.chart, plan);
        if (!failures.empty()) {
            return editor_interaction_result_t{.diagnostics = std::move(failures)};
        }
        if (bar_line_shift != nullptr) {
            auto shifted = stage_shift_selection(proposed, *bar_line_shift);
            if (!shifted.command.diagnostics.empty())
                return editor_interaction_result_t{.diagnostics =
                                                       std::move(shifted.command.diagnostics)};
        }
    }
    return commit_editor_edit(
        context, transaction,
        {.label = plan.bgm_moves.empty()
                      ? (plan.notes.size() == 1 ? "Move note" : "Move selected notes")
                      : "Move selected chart objects",
         .has_document_changes = changed,
         .selection = plan.notes,
         .cursor = plan.reference_position,
         .lane = plan.reference_lane},
        [&](editor_interaction_state_t& selected) {
            for (const auto& moved : plan.bgm_moves)
                selected.add_selected_object(
                    {editor_selection_object_kind_t::bgm_event, moved.note});
            reselect_bar_lines(selected, bar_line_shift);
        });
}
} // namespace wormedit
