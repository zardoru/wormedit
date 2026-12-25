// To add a Transform button that rearranges keys, edit src/edits/move_notes.cpp.
#include "lane_occupancy.h"
#include "lane_shuffle.h"

#include <wormedit/core/command.h>
#include <wormedit/core/lane_transform.h>

#include <algorithm>
#include <expected>
#include <functional>
#include <map>
#include <set>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace wormedit {
namespace {

// Picks every selected note's lane, in the order given, or says why it can't.
using lane_plan_t = std::expected<std::vector<lane_id_t>, std::string>;
using lane_planner_t = std::function<lane_plan_t(const chart_document_t&, const measure_index_t&,
                                                 std::span<note_t* const>)>;
// Chooses the lane a note moves to, or nullopt to leave it where it is.
using lane_chooser_t =
    std::function<std::optional<lane_id_t>(const lane_layout_t&, lane_id_t)>;

auto plan_each_note(lane_chooser_t choose) -> lane_planner_t {
    return [choose = std::move(choose)](const chart_document_t& chart, const measure_index_t& index,
                                        std::span<note_t* const> notes) -> lane_plan_t {
        std::vector<lane_id_t> lanes;
        for (const auto* note : notes) {
            const auto* layout = layout_at(chart, index, note->position);
            lanes.push_back((layout ? choose(*layout, note->lane) : std::nullopt).value_or(note->lane));
        }
        return lanes;
    };
}

auto has_lane(const lane_layout_t* layout, lane_id_t lane) -> bool {
    return layout != nullptr && layout->has_lane(lane);
}

auto mirror_lane(const lane_layout_t& layout, lane_id_t lane) -> std::optional<lane_id_t> {
    const auto* definition = layout.find(lane);
    if (definition == nullptr || definition->role != lane_role_t::playable)
        return std::nullopt;
    std::vector<const lane_definition_t*> stage;
    for (const auto& candidate : layout.lanes)
        if (candidate.role == lane_role_t::playable && candidate.stage == definition->stage)
            stage.push_back(&candidate);
    std::ranges::stable_sort(stage, {}, &lane_definition_t::display_order);
    const auto position = std::ranges::find(stage, definition);
    const auto reversed = stage.size() - 1 - static_cast<std::size_t>(position - stage.begin());
    return stage[reversed]->id;
}

auto is_valid_permutation(const std::vector<lane_permutation_entry_t>& permutation) -> bool {
    std::set<std::uint64_t> sources;
    std::set<std::uint64_t> targets;
    for (const auto& entry : permutation) {
        if (!entry.from || !entry.to || !sources.insert(entry.from.value).second ||
            !targets.insert(entry.to.value).second)
            return false;
    }
    return !permutation.empty() && sources == targets;
}

auto collect_selected(chart_document_t& chart, const std::vector<object_id_t>& ids)
    -> result_t<std::vector<note_t*>, diagnostic_t> {
    std::unordered_map<std::uint64_t, note_t*> by_id;
    for (auto& measure : chart.measures)
        for (auto& note : measure.notes)
            by_id.try_emplace(note.id.value, &note);
    std::unordered_set<std::uint64_t> seen;
    std::vector<note_t*> notes;
    notes.reserve(ids.size());
    for (const auto id : ids) {
        const auto found = by_id.find(id.value);
        if (!id || found == by_id.end())
            return std::unexpected(
                error(diagnostic_code_t::invalid_id, "lane transform names an unknown note", id));
        if (!seen.insert(id.value).second)
            return std::unexpected(
                error(diagnostic_code_t::duplicate_id, "lane transform names the same note twice", id));
        notes.push_back(found->second);
    }
    return notes;
}

// The first note that overlaps another on a lane that received a note.
auto first_overlap(const chart_document_t& chart, const measure_index_t& index,
                   const std::set<std::uint64_t>& touched) -> std::optional<object_id_t> {
    std::vector<lane_occupant_t> occupants;
    for (const auto& measure : chart.measures)
        for (const auto& note : measure.notes)
            if (touched.contains(note.lane.value))
                if (auto occupant = lane_occupant_t::from(note, index)) occupants.push_back(*occupant);
    const auto occupancy = lane_occupancy_t::from(std::move(occupants), lane_occupancy_order_t::head);
    const auto* collision = occupancy.first_collision(lane_occupancy_pairs_t::all);
    return collision ? std::optional{collision->note} : std::nullopt;
}

auto has_lane_through(const note_t& note, lane_id_t lane, const chart_document_t& chart,
                      const measure_index_t& index) -> bool {
    return has_lane(layout_at(chart, index, note.position), lane) &&
           (!note.end || has_lane(layout_at(chart, index, *note.end), lane));
}

auto move_notes(chart_document_t& chart, const std::vector<object_id_t>& ids,
                const lane_planner_t& plan, const char* label) -> attempt_t<document_edit_effect_t> {
    const auto index = measure_index_t::from(chart);
    if (!index) return {.diagnostics = index.error()};
    const auto notes = collect_selected(chart, ids);
    if (!notes) return {.diagnostics = {notes.error()}};
    const auto lanes = plan(chart, *index, *notes);
    if (!lanes) return {.diagnostics = {error(diagnostic_code_t::collision, lanes.error())}};
    std::set<std::uint64_t> touched;
    for (std::size_t at = 0; at < notes->size(); ++at) {
        auto& note = *(*notes)[at];
        const auto target = (*lanes)[at];
        if (target == note.lane) continue;
        if (!has_lane_through(note, target, chart, *index))
            return {.diagnostics = {error(diagnostic_code_t::unknown_lane,
                "lane transform target lane is missing from the layout at the note", note.id)}};
        touched.insert(note.lane.value);
        touched.insert(target.value);
        note.lane = target;
    }
    if (const auto overlap = first_overlap(chart, *index, touched))
        return {.diagnostics = {error(diagnostic_code_t::collision,
            "lane transform would overlap two notes on one lane", *overlap)}};
    return {.value = document_edit_effect_t{.changed = !touched.empty(), .command_label = label}};
}

auto apply_lane_plan(document_history_t& history, chart_id_t chart_id,
                     const std::vector<object_id_t>& ids, const lane_planner_t& plan,
                     const char* label, lane_transform_limits_t limits) -> document_command_result_t {
    auto transaction = document_command_transaction_t(history);
    if (ids.empty() || ids.size() > limits.maximum_selected_notes)
        return transaction.reject(diagnostic_code_t::invalid_resolution,
            ids.empty() ? "lane transform requires at least one note"
                        : "lane transform selection exceeds its configured cap");
    return transaction.finish_execution(transaction.stage(chart_id,
        "lane transform refers to an unknown chart",
        {.storage = chart_edit_storage_support_t::objects, .objects = ids},
        [&](chart_document_t& chart, const song_document_t&, std::vector<object_id_t>&) {
            return move_notes(chart, ids, plan, label);
        }));
}

} // namespace

auto build_lane_permutation(const lane_layout_t& layout,
    int (&destination)(int key, int count))
    -> std::vector<lane_permutation_entry_t> {
    std::map<stage_group_t, std::vector<const lane_definition_t*>> stages;
    for (const auto& lane : layout.lanes)
        if (lane.role == lane_role_t::playable) stages[lane.stage].push_back(&lane);
    std::vector<lane_permutation_entry_t> permutation;
    for (auto& [stage, lanes] : stages) {
        std::ranges::stable_sort(lanes, {}, &lane_definition_t::display_order);
        if (!std::in_range<int>(lanes.size())) return {};
        const auto count = static_cast<int>(lanes.size());
        for (int index = 0; index < count; ++index) {
            const auto target = destination(index, count);
            if (target < 0 || target >= count) return {};
            permutation.push_back({lanes[index]->id, lanes[target]->id});
        }
    }
    return permutation;
}

auto apply_lane_mirror(document_history_t& history,
                       const mirror_lanes_action_t& action, lane_transform_limits_t limits)
    -> document_command_result_t {
    return apply_lane_plan(history, action.chart, action.notes, plan_each_note(mirror_lane),
                           "Mirror lanes", limits);
}

auto apply_lane_remap(document_history_t& history,
                      const remap_lanes_action_t& action, lane_transform_limits_t limits)
    -> document_command_result_t {
    if (!is_valid_permutation(action.permutation)) {
        document_command_result_t result{.revision = history.document.revision};
        reject(result, diagnostic_code_t::invalid_resolution,
               "lane remap must be a non-empty bijection over the lanes it names");
        return result;
    }
    std::unordered_map<std::uint64_t, lane_id_t> mapping;
    for (const auto& entry : action.permutation)
        mapping.emplace(entry.from.value, entry.to);
    const lane_chooser_t choose = [&mapping](const lane_layout_t&, lane_id_t lane) {
        const auto found = mapping.find(lane.value);
        return found == mapping.end() ? std::nullopt : std::optional<lane_id_t>{found->second};
    };
    return apply_lane_plan(history, action.chart, action.notes, plan_each_note(choose), "Remap lanes",
                           limits);
}

auto apply_lane_shuffle(document_history_t& history, const shuffle_lanes_action_t& action,
                        lane_transform_limits_t limits) -> document_command_result_t {
    const auto plan = [&action](const chart_document_t& chart, const measure_index_t& index,
                                std::span<note_t* const> notes) {
        return shuffled_lanes(chart, index, notes, action.scope, action.seed);
    };
    return apply_lane_plan(history, action.chart, action.notes, plan,
                           action.scope == lane_shuffle_t::whole_lanes ? "Random lanes" : "S-Random lanes",
                           limits);
}

} // namespace wormedit
