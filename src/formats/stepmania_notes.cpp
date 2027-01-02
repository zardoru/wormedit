#include "stepmania_notes.h"

#include "id_source.h"
#include "stepmania_keysounds.h"
#include "stepmania_note_rows.h"
#include "stepmania_parse_state.h"
#include "stepmania_position.h"
#include "stepmania_source.h"
#include <wormedit/core/document.h>

#include <map>
#include <optional>
#include <string>
#include <utility>

namespace wormedit::stepmania_detail {

using format_detail::id_source_t;

namespace {

struct pending_hold_t {
    note_kind_t kind;
    local_position_t position;
    std::size_t measure_index;
    note_cell_sound_t sound;
};

auto note_kind_for_symbol(char symbol) -> note_kind_t {
    if (symbol == 'M') return note_kind_t::mine;
    if (symbol == 'L') return note_kind_t::lift;
    if (symbol == 'F') return note_kind_t::fake;
    return note_kind_t::tap;
}

auto note_provenance(stepmania_profile_t profile, std::string spelling,
                     const field_t& field) -> source_provenance_t {
    return {format_family_t::stepmania,
            profile == stepmania_profile_t::sm ? "sm" : "ssc",
            "NOTES", std::move(spelling), field.order};
}

void append_hold_tail(stepmania_parse_state_t& context, chart_document_t& chart,
                      const lane_layout_t& layout, std::uint32_t lane_index,
                      local_position_t position,
                      std::map<std::uint32_t, pending_hold_t>& open_holds, const field_t& field) {
    const auto found = open_holds.find(lane_index);
    if (found == open_holds.end())
        fail(stepmania_parse_diagnostic_code_t::invalid_hold,
             "Hold tail has no matching head in its lane", field.order, field.offset);
    chart.measures[found->second.measure_index].notes.push_back(
        {.id = context.ids.take<object_id_t>(),
         .position = found->second.position,
         .lane = layout.lanes[lane_index].id,
         .kind = found->second.kind,
         .end = position,
         .sound = found->second.sound.resource,
         .provenance =
             note_provenance(context.profile, "hold" + found->second.sound.suffix, field)});
    open_holds.erase(found);
}

void append_note_symbol(stepmania_parse_state_t& context, chart_document_t& chart,
                        const lane_layout_t& layout, std::size_t measure_index,
                        std::uint32_t lane_index, char symbol, local_position_t position,
                        std::map<std::uint32_t, pending_hold_t>& open_holds, const field_t& field,
                        note_cell_sound_t sound) {
    if (symbol == '0') return;
    if (symbol == '2' || symbol == '4') {
        if (open_holds.contains(lane_index))
            fail(stepmania_parse_diagnostic_code_t::invalid_hold,
                 "A hold head appears before the previous hold tail", field.order, field.offset);
        open_holds.emplace(lane_index, pending_hold_t{
            symbol == '4' ? note_kind_t::roll : note_kind_t::hold, position, measure_index,
            std::move(sound)});
        return;
    }
    if (symbol == '3') {
        append_hold_tail(context, chart, layout, lane_index, position, open_holds, field);
        return;
    }
    chart.measures[measure_index].notes.push_back(
        {.id = context.ids.take<object_id_t>(),
         .position = position,
         .lane = layout.lanes[lane_index].id,
         .kind = note_kind_for_symbol(symbol),
         .sound = sound.resource,
         .provenance =
             note_provenance(context.profile, std::string(1, symbol) + sound.suffix, field)});
}

// Returns the BGM source lane for the slot-th autokeysound of a row, creating
// lanes left to right on first use and reusing them on later rows.
auto autokeysound_lane(chart_document_t& chart, std::size_t slot, id_source_t& ids,
                       std::size_t source_order) -> object_id_t {
    while (chart.bgm_source_lanes.size() <= slot)
        chart.bgm_source_lanes.push_back({
            .id = ids.take<object_id_t>(),
            .name = "BGM " + std::to_string(chart.bgm_source_lanes.size() + 1),
            .source_order = source_order});
    return chart.bgm_source_lanes[slot].id;
}

struct autokeysound_cell_t {
    std::size_t measure{};
    std::size_t line{};
    std::uint32_t column{};
    std::size_t slot{};
    local_position_t position;
    note_cell_sound_t sound;
};

// A `K` cell plays its keysound without being judged, so it becomes a BGM event.
// One that would play nothing imports as nothing.
void append_autokeysound(stepmania_parse_state_t& context, chart_document_t& chart,
                         const autokeysound_cell_t& cell, const field_t& field) {
    if (!cell.sound.resource) {
        if (cell.sound.suffix.empty())
            append_keysound_warning(context.diagnostics, field,
                                    "Autokeysound in measure " + std::to_string(cell.measure + 1) +
                                        " row " + std::to_string(cell.line) +
                                        " has no keysound index and plays nothing");
        return;
    }
    const auto lane = autokeysound_lane(chart, cell.slot, context.ids, field.order);
    chart.measures[cell.measure].bgm_events.push_back(
        {.id = context.ids.take<object_id_t>(),
         .position = cell.position,
         .source_lane = lane,
         .sound = cell.sound.resource,
         .structural_slot = cell.slot,
         .provenance = note_provenance(
             context.profile, "K" + cell.sound.suffix + " column " + std::to_string(cell.column),
             field)});
}

} // namespace

void append_note_map_rows(stepmania_parse_state_t& context, chart_document_t& chart,
                          const std::vector<std::vector<note_row_t>>& rows,
                          std::uint32_t lane_count, const lane_layout_t& layout,
                          const field_t& note_field) {
    std::map<std::uint32_t, pending_hold_t> open_holds;
    for (std::size_t measure = 0; measure < rows.size(); ++measure) {
        for (const auto& row : rows[measure]) {
            const auto absolute = static_cast<std::uint64_t>(measure) *
                                  chart.divisions_per_standard_measure + row.position;
            const auto position = local_position(absolute, chart.divisions_per_standard_measure);
            std::size_t autokeysounds_in_row{};
            for (std::uint32_t lane = 0; lane < lane_count; ++lane) {
                if (row.symbols[lane] == '0') continue;
                if (++context.total_events > context.options.max_events)
                    fail(stepmania_parse_diagnostic_code_t::event_limit,
                         "StepMania file exceeds the configured event limit",
                         note_field.order, note_field.offset);
                auto sound = cell_sound(context.keysounds, row, lane, measure, note_field,
                                        context.diagnostics);
                if (row.symbols[lane] == 'K') {
                    const bool plays = sound.resource.has_value();
                    append_autokeysound(
                        context, chart,
                        {measure, row.line, lane, autokeysounds_in_row, position, std::move(sound)},
                        note_field);
                    if (plays) ++autokeysounds_in_row;
                    continue;
                }
                append_note_symbol(context, chart, layout, measure, lane, row.symbols[lane],
                                   position, open_holds, note_field, std::move(sound));
            }
        }
    }
    if (!open_holds.empty())
        fail(stepmania_parse_diagnostic_code_t::invalid_hold,
             "StepMania chart contains a hold head with no tail", note_field.order,
             note_field.offset);
}

} // namespace wormedit::stepmania_detail
