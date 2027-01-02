#include <wormedit/core/rational.h>
#include <wormedit/core/sv_recipe.h>
#include <wormedit/core/timing.h>
#include "checked_math.h"
#include "sv_recipe_baseline.h"
#include "sv_recipe_curve.h"
#include "sv_recipe_sampling.h"
#include "timing_arithmetic.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
#include <map>
#include <numeric>
#include <optional>
#include <set>
#include <string>
#include <utility>

namespace wormedit {

using sv_recipe_detail::authored_multiplier_t;
using sv_recipe_detail::base_events_for;
using sv_recipe_detail::base_value_at;
using sv_recipe_detail::bump_rows;
using sv_recipe_detail::curve_value;
using sv_recipe_detail::is_step_curve;
using sv_recipe_detail::is_valid_curve_result;
using sv_recipe_detail::offset_for_fraction;
using sv_recipe_detail::offset_for_fraction_sum;
using sv_recipe_detail::recipe_cycles;
using sv_recipe_detail::recipe_position_for_row;
using sv_recipe_detail::recipe_range;
using sv_recipe_detail::sample_cycles;
using sv_recipe_detail::sample_script_emissions;

namespace {

thread_local const sv_recipe_prepared_scope_t* prepared_scope{};

auto validate_recipe_emissions(std::span<const sv_recipe_emission_t> emissions,
    const sv_recipe_row_range_t& range, sv_recipe_output_t output)
    -> diagnostic_list_t {
    if (emissions.empty() || emissions.size() > maximum_sv_recipe_sample_points)
        return {error(diagnostic_code_t::invalid_resolution,
                      "SV emissions require 1 to 4096 bounded points")};
    if (emissions.front().absolute_row != range.begin)
        return {error(diagnostic_code_t::row_out_of_range,
                      "SV emissions must cover the recipe's first row")};
    std::optional<std::uint64_t> previous;
    for (const auto& emission : emissions) {
        if (emission.absolute_row < range.begin || emission.absolute_row > range.end ||
            (previous && emission.absolute_row <= *previous))
            return {error(diagnostic_code_t::row_out_of_range,
                          "SV emission rows must be strictly increasing inside the recipe range")};
        if (!is_valid_curve_result(emission.value, output))
            return {error(diagnostic_code_t::invalid_rational,
                          "SV emission value is non-finite, oversized, or target-invalid")};
        previous = emission.absolute_row;
    }
    return {};
}

auto impulse_width_error(const timing_index_t& timing, std::uint64_t row) -> diagnostic_t {
    const auto first = timing.seconds_at(row);
    const auto next = timing.seconds_at(row + 1);
    std::string minimum = "unavailable";
    if (first.seconds && next.seconds) {
        const auto seconds = timing_arithmetic::subtract_exact(*next.seconds, *first.seconds);
        if (seconds && seconds->numerator > 0) {
            const auto divisor = std::gcd(seconds->denominator, std::uint64_t{1000});
            const auto numerator = checked_math::checked_multiply(
                static_cast<std::uint64_t>(seconds->numerator), 1000 / divisor);
            if (numerator)
                minimum = std::to_string(*numerator) + "/" + std::to_string(seconds->denominator / divisor);
        }
    }
    return error(diagnostic_code_t::invalid_resolution,
        "SV impulse width must map exactly to non-warped chart rows; minimum grid width here is " +
        minimum +
        " ms. Promote chart resolution or choose an exact representable width; no rounding is applied.");
}

auto impulse_exit_row(const timing_index_t& timing, const sv_recipe_t& recipe,
    std::uint64_t entry, std::uint64_t range_end) -> std::optional<std::uint64_t> {
    const auto start = timing.seconds_at(entry);
    if (!start.seconds || start.inside_warp) return std::nullopt;
    const auto width = recipe.finite_box_width_milliseconds;
    const auto end_time = timing_arithmetic::add_exact(*start.seconds,
        {static_cast<std::int64_t>(width.numerator), width.denominator * 1000});
    if (!end_time) return std::nullopt;
    const auto mapped = timing.row_at(*end_time, chart_end_policy_t::clamp_to_end);
    if (!mapped.absolute_row || mapped.inside_warp || mapped.absolute_row->numerator < 0 ||
        mapped.absolute_row->denominator == 0) return std::nullopt;
    const auto row = *mapped.absolute_row;
    if (static_cast<std::uint64_t>(row.numerator) % row.denominator != 0) return std::nullopt;
    const auto exit = static_cast<std::uint64_t>(row.numerator) / row.denominator;
    if (exit <= entry || exit > range_end) return std::nullopt;
    const auto actual_end = timing.seconds_at(exit);
    if (!actual_end.seconds || timing_arithmetic::try_normalize(*actual_end.seconds) !=
        timing_arithmetic::try_normalize(*end_time)) return std::nullopt;
    if (std::ranges::any_of(timing.segments, [&](const auto& segment) {
        return segment.warped && segment.begin_row < exit && segment.end_row > entry;
    })) return std::nullopt;
    return exit;
}

auto realized_impulse_area(long double height, std::uint64_t width, std::uint64_t span) -> long double {
    return static_cast<long double>(static_cast<double>(height)) * static_cast<long double>(width) /
        static_cast<long double>(span);
}

auto build_impulse_boxes(const chart_document_t& chart, const sv_recipe_t& recipe,
    const sv_recipe_row_range_t& range)
    -> diagnosed_t<std::vector<sv_recipe_impulse_box_t>> {
    if (recipe.impulses.empty()) return {};
    const auto timing = timing_index_t::from(chart);
    if (!timing.value) return {.diagnostics = {error(diagnostic_code_t::invalid_resolution,
        "SV impulse time boxes need a valid exact timing map and an initial BPM")}};
    std::map<std::uint64_t, signed_rational_t> areas;
    const auto span = range.end - range.begin;
    for (const auto& impulse : recipe.impulses) {
        const auto row = range.begin + *offset_for_fraction(span, impulse.at);
        const auto area = timing_arithmetic::add_exact(areas[row], impulse.area);
        if (!area) return {.diagnostics = {error(diagnostic_code_t::invalid_rational, "Coincident SV impulse area overflows")}};
        areas[row] = *area;
    }
    diagnosed_t<std::vector<sv_recipe_impulse_box_t>> result;
    for (const auto& [entry, authored_area] : areas) {
        const auto exit = impulse_exit_row(*timing.value, recipe, entry, range.end);
        if (!exit) return {.diagnostics = {impulse_width_error(*timing.value, entry)}};
        const auto area = to_long_double(authored_area);
        const auto height = area * static_cast<long double>(span) / static_cast<long double>(*exit - entry);
        result.value.push_back({.entry_row = entry, .exit_row = *exit, .raw_area = area,
            .area = area, .realized_area = realized_impulse_area(height, *exit - entry, span),
            .width_milliseconds = to_long_double(recipe.finite_box_width_milliseconds), .height = height});
        result.value.back().area_error = result.value.back().realized_area - area;
    }
    return result;
}

auto build_builtin_impulse_emissions(const chart_document_t& chart, const sv_recipe_t& recipe,
    const sv_recipe_row_range_t& range, const sv_recipe_samples_t& sampled)
    -> diagnosed_t<std::vector<sv_recipe_emission_t>> {
    const auto boxes = build_impulse_boxes(chart, recipe, range);
    if (!boxes.diagnostics.empty()) return {.diagnostics = boxes.diagnostics};
    std::set<std::uint64_t> rows;
    for (const auto& point : sampled.points) rows.insert(point.absolute_row);
    for (const auto& box : boxes.value) {
        rows.insert(box.entry_row);
        rows.insert(box.exit_row - 1);
        rows.insert(box.exit_row);
    }
    diagnosed_t<std::vector<sv_recipe_emission_t>> result;
    for (const auto row : rows) result.value.push_back({.absolute_row = row,
        .value = curve_value(recipe, recipe_position_for_row(range, row))});
    return result;
}

auto impulse_height_at(std::span<const sv_recipe_impulse_box_t> boxes, std::uint64_t row) -> long double {
    long double value{};
    for (const auto& box : boxes)
        if (row >= box.entry_row && row < box.exit_row) value += box.height;
    return value;
}

void add_impulse_inspection_rows(std::map<std::uint64_t, long double>& points,
    std::span<const sv_recipe_emission_t> emissions, std::span<const sv_recipe_impulse_box_t> boxes,
    std::uint64_t total_rows) {
    for (const auto& box : boxes) {
        for (const auto row : {box.entry_row, box.exit_row}) {
            if (row >= total_rows) continue;
            const auto after = std::upper_bound(emissions.begin(), emissions.end(), row,
                [](std::uint64_t sought, const auto& point) { return sought < point.absolute_row; });
            points.try_emplace(row, std::prev(after)->value);
        }
    }
}

auto sample_recipe_emissions(const measure_index_t& index, const sv_recipe_t& recipe,
    const sv_recipe_row_range_t& range,
    std::span<const sv_recipe_emission_t> emissions,
    std::span<const sv_recipe_impulse_box_t> boxes = {}) -> sv_recipe_sample_outcome_t {
    std::map<std::uint64_t, long double> points;
    for (const auto& emission : emissions)
        if (emission.absolute_row < index.total_rows)
            points.emplace(emission.absolute_row, emission.value);
    const auto last = range.end == index.total_rows ? index.total_rows - 1 : range.end;
    if (!points.contains(last)) points.emplace(last, points.rbegin()->second);
    add_impulse_inspection_rows(points, emissions, boxes, index.total_rows);
    if (points.size() > maximum_sv_recipe_sample_points)
        return {.diagnostics = {error(diagnostic_code_t::invalid_resolution,
            "SV emission inspection boundaries exceed the point cap")}};
    sv_recipe_sample_outcome_t result{};
    result.value.points.reserve(points.size());
    for (const auto& [row, value] : points) {
        const auto position = index.position_at(row);
        if (!position)
            return {.diagnostics = {error(diagnostic_code_t::row_out_of_range,
                                          "SV emission point is outside chart geometry")}};
        const auto combined = value + impulse_height_at(boxes, row);
        if (!is_valid_curve_result(combined, recipe.output)) return {.diagnostics = {
            error(diagnostic_code_t::invalid_rational, "SV impulse box output is non-finite, oversized or target-forbidden")}};
        result.value.points.push_back({.absolute_row = row, .position = *position,
            .value = static_cast<double>(combined),
            .transition_duration = recipe.transition_duration.value_or(rational_t{}),
            .transition_is_seconds = recipe.transition_is_seconds.value_or(false)});
    }
    return result;
}

auto emission_value_at(std::span<const sv_recipe_emission_t> emissions, std::uint64_t row) -> long double {
    const auto after = std::upper_bound(emissions.begin(), emissions.end(), row,
        [](std::uint64_t sought, const auto& point) { return sought < point.absolute_row; });
    return std::prev(after)->value;
}

auto is_bump_region(const sv_recipe_t& recipe, const sv_recipe_row_range_t& range,
    std::uint64_t row) -> bool {
    const auto p = recipe_position_for_row(range, row);
    const auto begin = to_long_double(recipe.parameters.bump_start);
    return p >= begin && p < begin + to_long_double(recipe.parameters.bump_length);
}

struct postprocess_integrals_t {
    std::array<long double, 2> baseline{}, processed{}, impulses{};
};
auto postprocess_integrals(const chart_document_t& chart, const sv_recipe_t& recipe,
    const sv_recipe_row_range_t& range,
    std::span<const sv_recipe_emission_t> emissions, std::span<const sv_recipe_impulse_box_t> boxes,
    bool distance) -> postprocess_integrals_t {
    const auto index = measure_index_t::from(chart);
    const auto base = base_events_for(chart, recipe.output, *index);
    std::set<std::uint64_t> rows{range.begin, range.end};
    for (const auto& point : emissions) rows.insert(point.absolute_row);
    for (const auto& [row, value] : base) {
        (void)value;
        if (row > range.begin && row < range.end) rows.insert(row);
    }
    postprocess_integrals_t result;
    for (auto row = rows.begin(), next = std::next(row); next != rows.end(); ++row, ++next) {
        const auto region = is_bump_region(recipe, range, *row) ? 0U : 1U;
        const auto baseline = base_value_at(base, *row);
        const auto weighted = baseline * emission_value_at(emissions, *row);
        const auto length = static_cast<long double>(*next - *row);
        result.baseline[region] += (distance ? std::abs(baseline) : baseline) * length;
        result.processed[region] += (distance ? std::abs(weighted) : weighted) * length;
    }
    const auto span = static_cast<long double>(range.end - range.begin);
    for (const auto& box : boxes) {
        const auto region = is_bump_region(recipe, range, box.entry_row) ? 0U : 1U;
        const auto weighted = box.area * span * base_value_at(base, box.entry_row);
        result.impulses[region] += distance ? std::abs(weighted) : weighted;
        result.processed[region] += distance ? std::abs(weighted) : weighted;
    }
    return result;
}

auto postprocess_factor(const chart_document_t& chart, const sv_recipe_t& recipe,
    const sv_recipe_row_range_t& range,
    std::span<const sv_recipe_emission_t> emissions, std::span<const sv_recipe_impulse_box_t> boxes,
    const sv_recipe_postprocess_t& stage) -> std::optional<long double> {
    const auto target = to_long_double(stage.value);
    if (stage.kind == sv_recipe_postprocess_kind_t::multiply) return target;
    const auto integrals = postprocess_integrals(chart, recipe, range, emissions, boxes,
        stage.kind == sv_recipe_postprocess_kind_t::normalize && stage.mode == sv_recipe_normalization_t::preserve_distance);
    const auto total = integrals.baseline[0] + integrals.baseline[1];
    const auto solved = stage.solve == sv_recipe_bump_solve_t::x ? 0U : 1U;
    const auto denominator = stage.kind == sv_recipe_postprocess_kind_t::normalize
        ? integrals.processed[0] + integrals.processed[1] : integrals.baseline[solved];
    if (!std::isfinite(denominator) || denominator == 0) return {};
    return stage.kind == sv_recipe_postprocess_kind_t::normalize ? total * target / denominator
        : (total * target - integrals.processed[1U - solved] - integrals.impulses[solved]) / denominator;
}

void scale_impulse_boxes(std::vector<sv_recipe_impulse_box_t>& boxes, long double factor, std::uint64_t span) {
    for (auto& box : boxes) {
        box.area *= factor;
        box.height *= factor;
        box.realized_area = realized_impulse_area(box.height, box.exit_row - box.entry_row, span);
        box.area_error = box.realized_area - box.area;
    }
}

// The distance the chart's own scroll covers between two rows.
auto baseline_distance(const std::vector<authored_multiplier_t>& events, std::uint64_t from, std::uint64_t to)
    -> long double {
    long double distance{};
    auto next = std::upper_bound(events.begin(), events.end(), from,
        [](std::uint64_t sought, const auto& event) { return sought < event.row; });
    for (auto row = from; row < to;) {
        const auto end = next == events.end() ? to : std::min(to, next->row);
        distance += base_value_at(events, row) * static_cast<long double>(end - row);
        row = end;
        if (next != events.end()) ++next;
    }
    return distance;
}

// What one cycle's solved region must be worth for the cycle to cover `target` times its own distance.
// Nothing when that region is empty; a non-finite value when the chart does not move in it.
auto balanced_cycle_value(const std::vector<authored_multiplier_t>& base, const sv_recipe_t& recipe,
    const sv_recipe_row_range_t& cycle, const sv_recipe_postprocess_t& stage,
    std::span<const sv_recipe_emission_t> emissions) -> std::optional<long double> {
    const auto bump = bump_rows(recipe, cycle);
    const auto inside = baseline_distance(base, bump.begin, bump.end);
    const auto before = baseline_distance(base, cycle.begin, bump.begin);
    const auto after = baseline_distance(base, bump.end, cycle.end);
    const auto total = (inside + before + after) * to_long_double(stage.value);
    if (stage.solve == sv_recipe_bump_solve_t::x) {
        const auto outside_value = [&](std::uint64_t row, long double distance) {
            return distance == 0 ? 0.0L : emission_value_at(emissions, row) * distance;
        };
        return (total - outside_value(cycle.begin, before) - outside_value(bump.end, after)) / inside;
    }
    if (bump.end - bump.begin == cycle.end - cycle.begin) return std::nullopt;
    return (total - emission_value_at(emissions, bump.begin) * inside) / (before + after);
}

auto balance_cycles(const chart_document_t& chart, const sv_recipe_t& recipe,
    std::span<const sv_recipe_row_range_t> cycles, const sv_recipe_postprocess_t& stage,
    std::vector<sv_recipe_emission_t>& emissions) -> diagnostic_list_t {
    const auto index = measure_index_t::from(chart);
    const auto base = base_events_for(chart, recipe.output, *index);
    for (const auto& cycle : cycles) {
        const auto value = balanced_cycle_value(base, recipe, cycle, stage, emissions);
        if (!value) continue;
        if (!is_valid_curve_result(*value, recipe.output))
            return {error(diagnostic_code_t::invalid_rational,
                "A repeat cannot be balanced with these values: the speed it needs is out of range")};
        const auto bump = bump_rows(recipe, cycle);
        const auto first = std::ranges::lower_bound(emissions, cycle.begin, {}, &sv_recipe_emission_t::absolute_row);
        for (auto point = first; point != emissions.end() && point->absolute_row < cycle.end; ++point) {
            const bool is_inside = point->absolute_row >= bump.begin && point->absolute_row < bump.end;
            if (is_inside == (stage.solve == sv_recipe_bump_solve_t::x)) point->value = *value;
        }
    }
    return {};
}

auto transform_recipe_batch(const chart_document_t& chart, const sv_recipe_t& recipe,
    const sv_recipe_row_range_t& range, std::span<const sv_recipe_row_range_t> cycles,
    std::vector<sv_recipe_emission_t>& emissions, std::vector<sv_recipe_impulse_box_t>& boxes) -> diagnostic_list_t {
    for (const auto& stage : recipe.postprocess) {
        if (recipe.repeat.is_active() && stage.kind == sv_recipe_postprocess_kind_t::balance_bump) {
            if (auto failed = balance_cycles(chart, recipe, cycles, stage, emissions); !failed.empty())
                return failed;
            continue;
        }
        const auto factor = postprocess_factor(chart, recipe, range, emissions, boxes, stage);
        if (!factor)
            return {error(diagnostic_code_t::invalid_rational, "SV postprocess denominator is zero or non-finite")};
        if (stage.kind != sv_recipe_postprocess_kind_t::balance_bump)
            scale_impulse_boxes(boxes, *factor, range.end - range.begin);
        for (auto& point : emissions) {
            if (stage.kind != sv_recipe_postprocess_kind_t::balance_bump) point.value *= *factor;
            else if (is_bump_region(recipe, range, point.absolute_row) == (stage.solve == sv_recipe_bump_solve_t::x)) point.value = *factor;
            if (!is_valid_curve_result(point.value, recipe.output))
                return {error(diagnostic_code_t::invalid_rational, "SV postprocess output is non-finite, oversized, or target-forbidden")};
        }
    }
    return {};
}

auto add_bump_emission_boundaries(const sv_recipe_t& recipe,
    const sv_recipe_row_range_t& range,
    std::vector<sv_recipe_emission_t>& emissions) -> diagnostic_list_t {
    if (recipe.curve != sv_recipe_curve_t::bump || recipe.postprocess.empty() || recipe.repeat.is_active())
        return {};
    const auto span = range.end - range.begin;
    const std::array offsets{*offset_for_fraction(span, recipe.parameters.bump_start),
        *offset_for_fraction_sum(span, recipe.parameters.bump_start, recipe.parameters.bump_length)};
    for (const auto offset : offsets) {
        const auto row = range.begin + offset;
        const auto found = std::lower_bound(emissions.begin(), emissions.end(), row,
            [](const auto& point, std::uint64_t sought) { return point.absolute_row < sought; });
        if (found == emissions.end() || found->absolute_row != row) {
            const auto value = emission_value_at(emissions, row);
            emissions.insert(found, {.absolute_row = row, .value = value});
        }
    }
    if (emissions.size() > maximum_sv_recipe_sample_points)
        return {error(diagnostic_code_t::invalid_resolution, "SV bump boundaries exceed the emission cap")};
    return {};
}

} // namespace

sv_recipe_prepared_scope_t::sv_recipe_prepared_scope_t(std::span<const sv_recipe_prepared_t> prepared)
    : prepared_(prepared), previous_(std::exchange(prepared_scope, this)) {}
sv_recipe_prepared_scope_t::~sv_recipe_prepared_scope_t() { prepared_scope = previous_; }
auto sv_recipe_prepared_scope_t::current() -> const sv_recipe_prepared_scope_t* { return prepared_scope; }
auto sv_recipe_prepared_scope_t::find(const chart_document_t& chart, const sv_recipe_t& recipe) const
    -> const sv_recipe_prepared_t* {
    const auto index = measure_index_t::from(chart);
    if (!index) return nullptr;
    const auto found = std::ranges::find_if(prepared_, [&](const auto& prepared) {
        return prepared.recipe() == recipe && prepared.has_matching_geometry(chart, *index);
    });
    return found == prepared_.end() ? nullptr : &*found;
}

auto sv_recipe_prepared_t::from(const chart_document_t& chart, const sv_recipe_t& recipe)
    -> diagnosed_t<sv_recipe_prepared_t> {
    if (const auto* scope = sv_recipe_prepared_scope_t::current()) {
        if (const auto* prepared = scope->find(chart, recipe)) return {.value = *prepared};
        if (recipe.curve == sv_recipe_curve_t::lua_expression) return {.value = sv_recipe_prepared_t{}, .diagnostics = {
            error(diagnostic_code_t::invalid_binding, "Lua recipe has no matching prepared snapshot")}};
    }
    if (recipe.repeat.is_active()) {
        auto sampled = sample_cycles(chart, recipe);
        if (!sampled.diagnostics.empty()) return {.value = sv_recipe_prepared_t{}, .diagnostics = std::move(sampled.diagnostics)};
        auto prepared = from_emissions(chart, recipe, sampled.value.emissions);
        prepared.value.samples_.tolerance_met = sampled.value.tolerance_met;
        prepared.value.raw_samples_.tolerance_met = sampled.value.tolerance_met;
        return prepared;
    }
    if (recipe.curve == sv_recipe_curve_t::lua_expression) {
        auto sampled = sample_script_emissions(chart, recipe);
        if (!sampled.diagnostics.empty()) return {.value = sv_recipe_prepared_t{}, .diagnostics = std::move(sampled.diagnostics)};
        auto prepared = from_emissions(chart, recipe, sampled.value.emissions);
        prepared.value.samples_.tolerance_met = sampled.value.tolerance_met;
        prepared.value.raw_samples_.tolerance_met = sampled.value.tolerance_met;
        return prepared;
    }
    return from_builtin_samples(chart, recipe, sv_recipe_samples_t::from(chart, recipe));
}

auto sv_recipe_prepared_t::from_builtin_samples(const chart_document_t& chart, const sv_recipe_t& recipe,
    sv_recipe_sample_outcome_t sampled) -> diagnosed_t<sv_recipe_prepared_t> {
    if (sampled.diagnostics.empty() && (!recipe.postprocess.empty() || !recipe.impulses.empty())) {
        const auto index = measure_index_t::from(chart);
        const auto range = *recipe_range(recipe, *index);
        diagnosed_t<std::vector<sv_recipe_emission_t>> emissions;
        if (!recipe.impulses.empty()) emissions = build_builtin_impulse_emissions(chart, recipe, range, sampled.value);
        else {
            for (const auto& point : sampled.value.points)
                emissions.value.push_back({.absolute_row = point.absolute_row,
                    .value = curve_value(recipe, recipe_position_for_row(range, point.absolute_row))});
        }
        if (!emissions.diagnostics.empty()) return {.value = sv_recipe_prepared_t{}, .diagnostics = std::move(emissions.diagnostics)};
        auto result = from_emissions(chart, recipe, emissions.value);
        result.value.uses_analytic_curve_ = recipe.postprocess.empty();
        if (recipe.impulses.empty()) result.value.raw_samples_ = std::move(sampled.value);
        result.value.samples_.tolerance_met = sampled.value.tolerance_met;
        result.value.raw_samples_.tolerance_met = sampled.value.tolerance_met;
        return result;
    }
    sv_recipe_prepared_t prepared;
    prepared.samples_ = std::move(sampled.value);
    if (sampled.diagnostics.empty()) {
        const auto index = measure_index_t::from(chart);
        prepared.recipe_ = recipe;
        prepared.chart_ = chart.id;
        prepared.divisions_ = chart.divisions_per_standard_measure;
        prepared.range_ = *recipe_range(recipe, *index);
    }
    return {.value = std::move(prepared), .diagnostics = std::move(sampled.diagnostics)};
}

auto sv_recipe_prepared_t::from_emissions(const chart_document_t& chart,
    const sv_recipe_t& recipe, std::span<const sv_recipe_emission_t> emissions)
    -> diagnosed_t<sv_recipe_prepared_t> {
    sv_recipe_prepared_t prepared;
    auto diagnostics = validate_sv_recipe(chart, recipe);
    if (!diagnostics.empty())
        return {.value = std::move(prepared), .diagnostics = std::move(diagnostics)};
    const auto index = measure_index_t::from(chart);
    const auto range = *recipe_range(recipe, *index);
    diagnostics = validate_recipe_emissions(emissions, range, recipe.output);
    if (!diagnostics.empty())
        return {.value = std::move(prepared), .diagnostics = std::move(diagnostics)};
    auto boxes = build_impulse_boxes(chart, recipe, range);
    if (!boxes.diagnostics.empty()) return {.value = std::move(prepared), .diagnostics = std::move(boxes.diagnostics)};
    if (!recipe.postprocess.empty()) {
        auto raw = sample_recipe_emissions(*index, recipe, range, emissions, boxes.value);
        if (!raw.diagnostics.empty()) return {.value = std::move(prepared), .diagnostics = std::move(raw.diagnostics)};
        prepared.raw_samples_ = std::move(raw.value);
    }
    auto cycles = recipe_cycles(chart, recipe, *index, range);
    std::vector<sv_recipe_emission_t> processed{emissions.begin(), emissions.end()};
    diagnostics = add_bump_emission_boundaries(recipe, range, processed);
    if (diagnostics.empty()) diagnostics = transform_recipe_batch(chart, recipe, range, cycles, processed, boxes.value);
    if (!diagnostics.empty())
        return {.value = std::move(prepared), .diagnostics = std::move(diagnostics)};
    auto sampled = sample_recipe_emissions(*index, recipe, range, processed, boxes.value);
    prepared.samples_ = std::move(sampled.value);
    if (sampled.diagnostics.empty()) {
        prepared.recipe_ = recipe;
        prepared.chart_ = chart.id;
        prepared.divisions_ = chart.divisions_per_standard_measure;
        prepared.range_ = range;
        prepared.cycles_ = std::move(cycles);
        prepared.emissions_ = std::move(processed);
        prepared.impulse_boxes_ = std::move(boxes.value);
    }
    return {.value = std::move(prepared), .diagnostics = std::move(sampled.diagnostics)};
}

auto sv_recipe_prepared_t::value_at(std::uint64_t row) const -> std::optional<long double> {
    const auto continuous = continuous_value_at(row);
    return continuous ? std::optional{*continuous + impulse_height_at(impulse_boxes_, row)} : std::nullopt;
}

auto sv_recipe_prepared_t::has_impulse_at(std::uint64_t entry_row) const -> bool {
    return std::ranges::any_of(impulse_boxes_, [entry_row](const auto& box) {
        return box.entry_row == entry_row;
    });
}

auto sv_recipe_prepared_t::continuous_value_at(std::uint64_t row) const -> std::optional<long double> {
    if (row < range_.begin || row >= range_.end) return std::nullopt;
    return curve_at(row);
}

auto sv_recipe_prepared_t::last_value() const -> long double {
    // A sliding curve arrives at its last value on the end row; a stepped one is already past it there.
    return curve_at(is_step_curve(recipe_.curve) ? range_.end - 1 : range_.end);
}

auto sv_recipe_prepared_t::curve_at(std::uint64_t row) const -> long double {
    if (emissions_.empty() || uses_analytic_curve_)
        return curve_value(recipe_, recipe_position_for_row(range_, row));
    const auto after = std::upper_bound(emissions_.begin(), emissions_.end(), row,
        [](std::uint64_t sought, const auto& emission) { return sought < emission.absolute_row; });
    return std::prev(after)->value;
}

auto sv_recipe_prepared_t::has_matching_geometry(const chart_document_t& chart,
    const measure_index_t& index) const -> bool {
    return range_.begin < range_.end && chart.id == chart_ &&
        chart.divisions_per_standard_measure == divisions_ &&
        index.row_of(recipe_.range.begin) == range_.begin &&
        index.row_of(recipe_.range.end, measure_chart_end_policy_t::allow) == range_.end &&
        cycles_ == recipe_cycles(chart, recipe_, index, range_) &&
        std::ranges::all_of(samples_.points, [&](const auto& point) {
            return index.row_of(point.position) == point.absolute_row;
        });
}

auto sv_recipe_sample_result_t::from(sv_recipe_sample_outcome_t&& outcome) -> sv_recipe_sample_result_t {
    return {.points = std::move(outcome.value.points), .diagnostics = std::move(outcome.diagnostics),
        .tolerance_met = outcome.value.tolerance_met};
}
auto sample_sv_recipe(const chart_document_t& chart, const sv_recipe_t& recipe) -> sv_recipe_sample_result_t {
    auto prepared = sv_recipe_prepared_t::from(chart, recipe);
    return sv_recipe_sample_result_t::from({.value = prepared.value.samples(), .diagnostics = std::move(prepared.diagnostics)});
}

} // namespace wormedit
