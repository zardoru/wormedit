#include "sound_event_staging.h"

#include "chart_object_ids.h"
#include "resource_assignment_internal.h"

#include <wormedit/core/bms_native_content.h>
#include <wormedit/core/measure_editor.h>
#include <wormedit/core/semantic_layer_editor.h>
#include <wormedit/core/virtual_canvas.h>

#include <algorithm>
#include <functional>
#include <unordered_set>
#include <utility>

namespace wormedit {
namespace {

struct row_range_t {
    std::uint64_t first{}, last{};
};

// The columns that hold an event, or one within `rows` when given.
auto used_lanes(const chart_document_t& chart, const measure_index_t& index, std::optional<row_range_t> rows)
    -> std::unordered_set<std::uint64_t> {
    std::unordered_set<std::uint64_t> used;
    for (const auto& measure : chart.measures)
        for (const auto& event : measure.bgm_events) {
            const auto row = rows ? index.row_of(event.position) : std::nullopt;
            if (!row || (*row >= rows->first && *row <= rows->last)) used.insert(event.source_lane.value);
        }
    return used;
}

auto find_free_lane(const chart_document_t& chart, const std::unordered_set<std::uint64_t>& used,
                    std::optional<object_id_t> preferred) -> const bgm_source_lane_t* {
    const auto is_free = [&](const auto& lane) { return !used.contains(lane.id.value); };
    std::vector<const bgm_source_lane_t*> lanes;
    for (const auto& lane : chart.bgm_source_lanes) lanes.push_back(&lane);
    std::ranges::sort(lanes, {}, &bgm_source_lane_t::source_order);
    auto from = preferred ? std::ranges::find(lanes, *preferred, &bgm_source_lane_t::id) : lanes.begin();
    if (from == lanes.end()) from = lanes.begin();
    const auto free = std::ranges::find_if(from, lanes.end(), is_free, [](const auto* lane) -> const auto& { return *lane; });
    return free == lanes.end() ? nullptr : *free;
}

auto stage_new_lane(document_command_transaction_t& transaction, chart_id_t id) -> attempt_t<object_id_t> {
    if (transaction.has_bms_program(id)) return transaction.stage_bms_bgm_column(id);
    return transaction.stage(id, "The chart for the sounds is unknown.",
        [](chart_document_t& chart, song_document_t&) -> attempt_t<object_id_t> {
            document_command_result_t result;
            const auto created = create_bgm_source_lane(chart, result);
            if (!created) return {.diagnostics = std::move(result.diagnostics)};
            return {.value = created};
        });
}

auto stage_lane(document_command_transaction_t& transaction, const sound_events_request_t& request,
                row_range_t rows) -> attempt_t<object_id_t> {
    const auto& chart = *transaction.read_chart(request.chart);
    const auto index = measure_index_t::from(chart);
    if (!index) return {.diagnostics = index.error()};
    const auto used = used_lanes(chart, *index, request.preferred_lane ? std::optional{rows} : std::nullopt);
    if (const auto* lane = find_free_lane(chart, used, request.preferred_lane)) return {.value = lane->id};
    return stage_new_lane(transaction, request.chart);
}

auto stage_chart_extent(document_command_transaction_t& transaction, chart_id_t id, std::uint64_t row)
    -> attempt_t<document_edit_effect_t> {
    constexpr auto message = "The sounds reach past the chart's measure limit.";
    if (!transaction.has_bms_program(id))
        return transaction.stage(id, "The chart for the sounds is unknown.",
            [&](chart_document_t& chart, song_document_t&) -> attempt_t<document_edit_effect_t> {
                if (!extend_chart_to_row(chart, row))
                    return {.diagnostics = {error(diagnostic_code_t::invalid_measure, message)}};
                return {.value = document_edit_effect_t{.changed = true}};
            });
    const auto built = build_virtual_canvas(*transaction.read_chart(id));
    const auto* canvas = std::get_if<virtual_canvas_t>(&built);
    const auto measure = canvas ? canvas->measure_containing(row) : std::nullopt;
    if (!measure) return {.diagnostics = {error(diagnostic_code_t::invalid_measure, message)}};
    return transaction.stage_bms_measure_extent(id, measure->number + 1);
}

auto build_events(const chart_document_t& chart, std::span<const sound_event_t> requested, object_id_t lane)
    -> attempt_t<std::vector<bgm_event_t>> {
    const auto index = measure_index_t::from(chart);
    if (!index) return {.diagnostics = index.error()};
    std::vector<bgm_event_t> events;
    std::unordered_set<std::uint64_t> rows;
    for (const auto& event : requested) {
        const auto position = index->position_at(event.row);
        if (!position || !rows.insert(event.row).second)
            return {.diagnostics = {error(diagnostic_code_t::collision, "Two sounds would start on the same row.")}};
        events.push_back({.position = *position, .source_lane = lane, .sound = event.sound,
                          .semantic_layers = resolve_placement_layers(chart, std::nullopt, event.sound)});
    }
    return {.value = std::move(events)};
}

// Gives the events IDs and puts them into a chart that is not a BMS program.
auto insert_events(chart_document_t& chart, std::vector<bgm_event_t> events, std::optional<object_id_t> replaced)
    -> attempt_t<std::vector<object_id_t>> {
    const auto first = id_ceiling_t<object_id_t>::from(chart).next(events.size());
    if (!first) return {.diagnostics = {error(diagnostic_code_t::invalid_id, "The chart cannot hold more events.")}};
    if (replaced)
        for (auto& measure : chart.measures)
            std::erase_if(measure.bgm_events, [&](const auto& event) { return event.id == *replaced; });
    std::vector<object_id_t> created;
    for (auto& event : events) {
        event.id = object_id_t{first->value + created.size()};
        created.push_back(event.id);
        chart.find_measure(event.position.measure)->bgm_events.push_back(std::move(event));
    }
    return {.value = std::move(created)};
}

} // namespace

auto stage_sound_events(document_command_transaction_t& transaction, const sound_events_request_t& request)
    -> attempt_t<std::vector<object_id_t>> {
    const auto* chart = transaction.read_chart(request.chart);
    if (!chart || chart->source_family == format_family_t::bmson)
        return {.diagnostics = {error(diagnostic_code_t::unsupported_feature,
            "Sounds can be placed like this only in the BGM area of a chart other than BMSON.")}};
    if (request.replaced_event && !chart->find_bgm_event(*request.replaced_event))
        return {.diagnostics = {error(diagnostic_code_t::invalid_id, "The BGM event the sounds replace is gone.")}};
    if (request.events.empty())
        return {.diagnostics = {error(diagnostic_code_t::invalid_id, "There is no sound to place.")}};
    const auto [first, last] = std::ranges::minmax(request.events, {}, &sound_event_t::row);
    if (auto extent = stage_chart_extent(transaction, request.chart, last.row); !extent.value || !extent.ok())
        return {.diagnostics = std::move(extent.diagnostics)};
    auto lane = stage_lane(transaction, request, {first.row, last.row});
    if (!lane.value || !lane.ok()) return {.diagnostics = std::move(lane.diagnostics)};
    auto events = build_events(*transaction.read_chart(request.chart), request.events, *lane.value);
    if (!events.value) return {.diagnostics = std::move(events.diagnostics)};
    if (transaction.has_bms_program(request.chart)) {
        const std::vector<bms_native_event_t> additions(events.value->begin(), events.value->end());
        const auto removals = request.replaced_event ? std::span{&*request.replaced_event, 1} : std::span<const object_id_t>{};
        return transaction.stage_bms_native_events(request.chart, removals, additions, request.label);
    }
    return transaction.stage(request.chart, "The chart for the sounds is unknown.",
        [&](chart_document_t& target, song_document_t&) {
            return insert_events(target, std::move(*events.value), request.replaced_event);
        });
}

} // namespace wormedit
