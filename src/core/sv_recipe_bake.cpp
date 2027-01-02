#include "sv_recipe_bake.h"
#include <wormedit/core/rational.h>
#include "chart_object_ids.h"
#include "sv_recipe_baseline.h"
#include "sv_recipe_curve.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numeric>
#include <optional>
#include <utility>
#include <vector>

namespace wormedit {

using sv_recipe_detail::authored_multiplier_t;
using sv_recipe_detail::base_events_for;
using sv_recipe_detail::base_value_at;
using sv_recipe_detail::bpm_values_for;
using sv_recipe_detail::recipe_range;
using sv_recipe_detail::reject;

namespace {

auto export_rational(double value) -> std::optional<signed_rational_t> {
    constexpr std::uint64_t denominator = 1'000'000'000ULL;
    const auto scaled = static_cast<long double>(value) * static_cast<long double>(denominator);
    if (!std::isfinite(scaled) ||
        scaled < static_cast<long double>(std::numeric_limits<std::int64_t>::min()) ||
        scaled > static_cast<long double>(std::numeric_limits<std::int64_t>::max())) {
        return std::nullopt;
    }
    const auto numerator = static_cast<std::int64_t>(std::round(scaled));
    const auto magnitude = numerator < 0 ? static_cast<std::uint64_t>(-(numerator + 1)) + 1
                                         : static_cast<std::uint64_t>(numerator);
    const auto divisor = std::gcd(magnitude, denominator);
    return signed_rational_t{numerator / static_cast<std::int64_t>(divisor), denominator / divisor};
}

auto active_recipe_ranges(const chart_document_t& chart, sv_recipe_output_t output,
                          const measure_index_t& index)
    -> std::vector<sv_recipe_row_range_t> {
    std::vector<sv_recipe_row_range_t> ranges;
    for (const auto& recipe : chart.sv_recipes) {
        if (recipe.enabled && recipe.output == output) {
            if (const auto range = recipe_range(recipe, index)) {
                ranges.push_back(*range);
            }
        }
    }
    return ranges;
}

auto is_row_in_ranges(std::uint64_t row,
                   const std::vector<sv_recipe_row_range_t>& ranges) -> bool {
    return std::ranges::any_of(
        ranges, [row](const auto& range) { return row >= range.begin && row <= range.end; });
}

auto allocate_transient_id(std::uint64_t& next_id) -> std::optional<object_id_t> {
    if (next_id == 0) {
        return std::nullopt;
    }
    const auto allocated = object_id_t{next_id};
    next_id = next_id == std::numeric_limits<std::uint64_t>::max() ? 0 : next_id + 1;
    return allocated;
}

auto compiled_points_for_export(chart_document_t& chart, sv_recipe_output_t output,
                                diagnostic_list_t& diagnostics)
    -> std::optional<std::vector<sv_recipe_point_t>> {
    const auto compiled = sv_recipe_compiled_output_t::from(chart, output);
    if (!compiled.diagnostics.empty()) {
        diagnostics.insert(diagnostics.end(), compiled.diagnostics.begin(),
                           compiled.diagnostics.end());
        return std::nullopt;
    }
    return compiled.value.points;
}

auto bake_scroll_events(chart_document_t& chart, const measure_index_t& index,
                        const std::vector<sv_recipe_row_range_t>& ranges,
                        std::uint64_t& next_id, diagnostic_list_t& diagnostics) -> bool {
    if (ranges.empty()) {
        return true;
    }
    const auto points = compiled_points_for_export(chart, sv_recipe_output_t::sv, diagnostics);
    if (!points.has_value()) {
        return false;
    }
    std::erase_if(chart.scrolls, [&](const auto& event) {
        const auto row = index.row_of(event.position);
        return row && is_row_in_ranges(*row, ranges);
    });
    for (std::size_t order = 0; order < points->size(); ++order) {
        const auto& point = (*points)[order];
        const auto value = export_rational(point.value);
        const auto id = allocate_transient_id(next_id);
        if (!value || !id) {
            reject(diagnostics, diagnostic_code_t::invalid_rational,
                   "SV export bake cannot represent a sampled scroll value");
            return false;
        }
        chart.scrolls.push_back({.id = *id,
                                 .position = point.position,
                                 .multiplier = *value,
                                 .provenance = {.family = format_family_t::native_project,
                                                .profile = "sv-recipe-export",
                                                .source_field = "SCROLLS",
                                                .source_order = order}});
    }
    return true;
}

auto bake_speed_events(chart_document_t& chart, const measure_index_t& index,
                       const std::vector<sv_recipe_row_range_t>& ranges,
                       std::uint64_t& next_id, diagnostic_list_t& diagnostics) -> bool {
    if (ranges.empty()) {
        return true;
    }
    const auto points = compiled_points_for_export(chart, sv_recipe_output_t::speeds, diagnostics);
    if (!points.has_value()) {
        return false;
    }
    std::erase_if(chart.speeds, [&](const auto& event) {
        const auto row = index.row_of(event.position);
        return row && is_row_in_ranges(*row, ranges);
    });
    for (std::size_t order = 0; order < points->size(); ++order) {
        const auto& point = (*points)[order];
        const auto value = export_rational(point.value);
        const auto id = allocate_transient_id(next_id);
        if (!value || !id) {
            reject(diagnostics, diagnostic_code_t::invalid_rational,
                   "SV export bake cannot represent a sampled speed value");
            return false;
        }
        chart.speeds.push_back({.id = *id,
                                .position = point.position,
                                .multiplier = *value,
                                .transition_beats = point.transition_duration,
                                .transition_is_seconds = point.transition_is_seconds,
                                .provenance = {.family = format_family_t::native_project,
                                               .profile = "sv-recipe-export",
                                               .source_field = "SPEEDS",
                                               .source_order = order}});
    }
    return true;
}

auto bake_recipes(const chart_document_t& chart) -> sv_recipe_export_bake_outcome_t {
    sv_recipe_export_bake_outcome_t result{};
    auto baked = chart;
    if (std::ranges::none_of(baked.sv_recipes, &sv_recipe_t::enabled)) {
        baked.sv_recipes.clear();
        result.value = std::move(baked);
        return result;
    }
    for (const auto& recipe : baked.sv_recipes) {
        if (recipe.enabled) {
            const auto diagnostics = validate_sv_recipe(baked, recipe);
            result.diagnostics.insert(result.diagnostics.end(), diagnostics.begin(), diagnostics.end());
        }
    }
    if (!result.diagnostics.empty()) {
        return result;
    }
    const auto built_index = measure_index_t::from(baked);
    if (!built_index) {
        result.diagnostics = built_index.error();
        return result;
    }
    const auto& index = *built_index;
    const auto first_id = next_chart_object_id(baked, std::numeric_limits<std::size_t>::max()).id;
    if (!first_id) {
        reject(result.diagnostics, diagnostic_code_t::invalid_id,
               "SV export bake cannot allocate transient event IDs");
        return result;
    }
    auto next_id = first_id->value;
    const auto scroll_ranges = active_recipe_ranges(baked, sv_recipe_output_t::sv, index);
    const auto speed_ranges = active_recipe_ranges(baked, sv_recipe_output_t::speeds, index);
    if (!bake_scroll_events(baked, index, scroll_ranges, next_id, result.diagnostics) ||
        !bake_speed_events(baked, index, speed_ranges, next_id, result.diagnostics)) {
        return result;
    }
    baked.sv_recipes.clear();
    result.value = std::move(baked);
    return result;
}

// Scroll speed follows BPM times SV. Multiplying SV by first BPM / current BPM cancels the BPM out;
// a BPM change without an SV event of its own gets one. A negative BPM scrolls as its magnitude.
auto bake_bpm_speed(chart_document_t& chart) -> diagnostic_list_t {
    const auto index = measure_index_t::from(chart);
    if (!index) return index.error();
    const auto bpms = bpm_values_for(chart, *index);
    if (bpms.empty()) return {};
    const auto authored = base_events_for(chart, sv_recipe_output_t::sv, *index);
    const auto first_id = next_chart_object_id(chart).id;
    if (!first_id) return {error(diagnostic_code_t::invalid_id, "BPM speed cannot allocate transient event IDs")};
    auto next_id = first_id->value;
    const auto first_row = bpms.front().row;
    const auto kept_bpm = base_value_at(bpms, first_row);
    const auto factor_at = [&](std::uint64_t row) {
        return std::abs(kept_bpm / base_value_at(bpms, std::max(row, first_row)));
    };
    const auto unrepresentable = [] {
        return diagnostic_list_t{error(diagnostic_code_t::invalid_rational,
                                       "BPM speed cannot represent a corrected scroll value")};
    };
    for (auto& event : chart.scrolls) {
        const auto row = index->row_of(event.position);
        const auto factor = row ? factor_at(*row) : 1.0L;
        // At the first BPM the authored value stays exact.
        if (factor == 1.0L) continue;
        const auto value = export_rational(static_cast<double>(to_long_double(event.multiplier) * factor));
        if (!value) return unrepresentable();
        event.multiplier = *value;
    }
    for (std::size_t change = 1; change < bpms.size(); ++change) {
        const auto row = bpms[change].row;
        if (std::ranges::binary_search(authored, row, {}, &authored_multiplier_t::row) ||
            factor_at(row) == factor_at(bpms[change - 1].row)) continue;
        const auto position = index->position_at(row);
        const auto value = export_rational(static_cast<double>(base_value_at(authored, row) * factor_at(row)));
        const auto id = allocate_transient_id(next_id);
        if (!position || !value || !id) return unrepresentable();
        // The highest order writes the event after the BPM change on its row.
        chart.scrolls.push_back({.id = *id, .position = *position, .multiplier = *value,
                                 .provenance = {.family = format_family_t::native_project,
                                                .profile = "bpm-speed-export",
                                                .source_field = "SCROLLS",
                                                .source_order = std::numeric_limits<std::size_t>::max()}});
    }
    return {};
}

// Marks events that came from baking a recipe so they read as materialized, and moves their source
// order after the chart's existing events so ordering at one row stays deterministic.
template <typename Event>
void mark_materialized_events(std::vector<Event>& events, std::size_t first_order) {
    for (auto& event : events) {
        if (event.provenance.profile != "sv-recipe-export") continue;
        event.provenance.profile = "sv-recipe-materialized";
        event.provenance.source_order += first_order;
    }
}

template <typename Event>
auto next_event_source_order(const std::vector<Event>& events) -> std::size_t {
    std::size_t next = 0;
    for (const auto& event : events) next = std::max(next, event.provenance.source_order + 1);
    return next;
}

// A kept value ends where the next recipe starts, but events have no such rule: restate the chart's
// own value there before the recipe's events are written.
auto close_kept_value(chart_document_t& scratch, const measure_index_t& index, const sv_recipe_t& recipe,
                      std::uint64_t effect_end) -> bool {
    const auto position = index.position_at(effect_end);
    if (recipe.after_end != sv_recipe_after_end_t::keep_last || !position) return true;
    const auto events = base_events_for(scratch, recipe.output, index);
    if (std::ranges::contains(events, effect_end, &authored_multiplier_t::row)) return true;
    const auto value = export_rational(static_cast<double>(base_value_at(events, effect_end)));
    const auto id = next_chart_object_id(scratch).id;
    if (!value || !id) return false;
    const source_provenance_t provenance{.family = format_family_t::native_project, .profile = "sv-recipe-export"};
    if (recipe.output == sv_recipe_output_t::speeds)
        scratch.speeds.push_back({.id = *id, .position = *position, .multiplier = *value, .provenance = provenance});
    else
        scratch.scrolls.push_back({.id = *id, .position = *position, .multiplier = *value, .provenance = provenance});
    return true;
}

} // namespace

auto bake_sv_for_export(const chart_document_t& chart) -> sv_recipe_export_bake_outcome_t {
    auto result = bake_recipes(chart);
    if (!result.value || !result.value->normalize_bpm_speed) return result;
    result.diagnostics = bake_bpm_speed(*result.value);
    // Baking the copy again must not correct it twice.
    result.value->normalize_bpm_speed = false;
    if (!result.diagnostics.empty()) result.value.reset();
    return result;
}

auto sv_recipe_detail::materialize_sv_recipe(const chart_document_t& chart, const sv_recipe_t& recipe)
    -> sv_recipe_export_bake_outcome_t {
    // Bake a detached copy holding only this recipe.
    auto scratch = chart;
    scratch.sv_recipes = {recipe};
    scratch.sv_recipes.front().enabled = true;
    const auto index = measure_index_t::from(chart);
    const auto effect_end = index ? sv_recipe_effect_end(chart, *index, recipe) : std::nullopt;
    if (!effect_end || !close_kept_value(scratch, *index, recipe, *effect_end))
        return {.diagnostics = {error(diagnostic_code_t::invalid_id, "SV recipe could not be materialized")}};
    auto baked = bake_recipes(scratch);
    if (!baked.value) return baked;
    mark_materialized_events(baked.value->scrolls, next_event_source_order(chart.scrolls));
    mark_materialized_events(baked.value->speeds, next_event_source_order(chart.speeds));
    return baked;
}

} // namespace wormedit
