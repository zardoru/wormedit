#include "sv_recipe_sampling.h"
#include <wormedit/core/rational.h>
#include "sv_recipe_baseline.h"
#include "sv_recipe_curve.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <map>
#include <memory>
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
using sv_recipe_detail::fixed_emission_count;
using sv_recipe_detail::is_step_curve;
using sv_recipe_detail::is_valid_curve_result;
using sv_recipe_detail::offset_for_fraction;
using sv_recipe_detail::offset_for_fraction_sum;
using sv_recipe_detail::recipe_cycles;
using sv_recipe_detail::recipe_position_for_row;
using sv_recipe_detail::recipe_range;
using sv_recipe_detail::reject;
using sv_recipe_detail::sampled_emissions_t;

namespace {

thread_local const sv_recipe_script_backend_t* script_backend{};
using recipe_evaluator_t = std::function<long double(std::uint64_t)>;

auto ensure_sample_point(std::map<std::uint64_t, long double>& points, std::uint64_t row,
                         const sv_recipe_t& recipe,
                         const sv_recipe_row_range_t& range,
                         diagnostic_list_t& diagnostics,
                         const recipe_evaluator_t& evaluate = {}) -> bool {
    const auto value = evaluate ? evaluate(row) : curve_value(recipe, recipe_position_for_row(range, row));
    if (!diagnostics.empty()) return false;
    if (!is_valid_curve_result(value, recipe.output)) {
        reject(diagnostics, diagnostic_code_t::invalid_rational,
               "SV recipe evaluates to a non-finite, oversized, or target-invalid value");
        return false;
    }
    points.insert_or_assign(row, value);
    return true;
}

auto add_bump_sample_points(std::map<std::uint64_t, long double>& points,
                           const sv_recipe_t& recipe,
                           const sv_recipe_row_range_t& range,
                           diagnostic_list_t& diagnostics) -> bool {
    if (recipe.curve != sv_recipe_curve_t::bump) {
        return true;
    }
    const auto span = range.end - range.begin;
    const auto begin = offset_for_fraction(span, recipe.parameters.bump_start);
    const auto end = offset_for_fraction_sum(span, recipe.parameters.bump_start,
                                             recipe.parameters.bump_length);
    return begin.has_value() && end.has_value() &&
           ensure_sample_point(points, range.begin + *begin, recipe, range, diagnostics) &&
           ensure_sample_point(points, range.begin + *end, recipe, range, diagnostics);
}

auto add_fixed_sample_points(std::map<std::uint64_t, long double>& points,
                             const sv_recipe_t& recipe,
                             const sv_recipe_row_range_t& range,
                             diagnostic_list_t& diagnostics,
                             const recipe_evaluator_t& evaluate = {}) -> bool {
    const auto span = range.end - range.begin;
    if (recipe.sampling.fixed_point_count.has_value()) {
        const auto count = static_cast<std::uint64_t>(*recipe.sampling.fixed_point_count);
        const auto step = span / (count - 1);
        for (std::uint64_t i = 0; i < count; ++i) {
            if (!ensure_sample_point(points, range.begin + i * step, recipe, range, diagnostics, evaluate)) {
                return false;
            }
        }
        return true;
    }
    const auto step = *recipe.sampling.fixed_step_rows;
    for (auto row = range.begin; row < range.end;) {
        if (!ensure_sample_point(points, row, recipe, range, diagnostics, evaluate)) {
            return false;
        }
        if (range.end - row <= step) {
            break;
        }
        row += step;
    }
    return ensure_sample_point(points, range.end, recipe, range, diagnostics, evaluate);
}

struct adaptive_sampling_context_t {
    const sv_recipe_t& recipe;
    const sv_recipe_row_range_t& range;
    std::size_t maximum_points{};
    long double tolerance{};
    std::map<std::uint64_t, long double>& sampled;
    diagnostic_list_t& diagnostics;
    bool& tolerance_met;
    const recipe_evaluator_t& evaluate;
};

auto refine_adaptive_interval(adaptive_sampling_context_t& context, std::uint64_t left,
                              std::uint64_t right, std::size_t depth) -> void {
    if (right - left <= 1 || depth > 64 || !context.diagnostics.empty()) {
        return;
    }
    const auto middle = left + (right - left) / 2;
    const auto actual = context.evaluate ? context.evaluate(middle) : curve_value(
        context.recipe, recipe_position_for_row(context.range, middle));
    if (!context.diagnostics.empty()) return;
    const auto left_value = context.sampled.at(left);
    const auto right_value = context.sampled.at(right);
    const auto ratio = static_cast<long double>(middle - left) /
                       static_cast<long double>(right - left);
    const auto expected = left_value + (right_value - left_value) * ratio;
    if (!is_valid_curve_result(actual, context.recipe.output)) {
        reject(context.diagnostics, diagnostic_code_t::invalid_rational,
               "adaptive SV recipe evaluates to an invalid value");
        return;
    }
    if (std::abs(actual - expected) <= context.tolerance) {
        return;
    }
    if (context.sampled.size() >= context.maximum_points) {
        context.tolerance_met = false;
        return;
    }
    context.sampled.emplace(middle, actual);
    refine_adaptive_interval(context, left, middle, depth + 1);
    refine_adaptive_interval(context, middle, right, depth + 1);
}

auto add_adaptive_sample_points(std::map<std::uint64_t, long double>& sampled,
                                const sv_recipe_t& recipe,
                                const sv_recipe_row_range_t& range,
                                sv_recipe_sample_outcome_t& result,
                                const recipe_evaluator_t& evaluate = {}) -> bool {
    if (!ensure_sample_point(sampled, range.begin, recipe, range, result.diagnostics, evaluate) ||
        !ensure_sample_point(sampled, range.end, recipe, range, result.diagnostics, evaluate)) {
        return false;
    }
    const auto maximum = static_cast<std::size_t>(recipe.sampling.max_points);
    if (sampled.size() > maximum) {
        reject(result.diagnostics, diagnostic_code_t::invalid_resolution,
               "adaptive SV point cap is smaller than the required structural points");
        return false;
    }
    adaptive_sampling_context_t context{.recipe = recipe,
                                        .range = range,
                                        .maximum_points = maximum,
                                        .tolerance = to_long_double(recipe.sampling.tolerance),
                                        .sampled = sampled,
                                        .diagnostics = result.diagnostics,
                                        .tolerance_met = result.value.tolerance_met,
                                        .evaluate = evaluate};
    std::vector<std::uint64_t> mandatory;
    mandatory.reserve(sampled.size());
    for (const auto& [row, value] : sampled) {
        (void)value;
        mandatory.push_back(row);
    }
    for (std::size_t index = 1; index < mandatory.size(); ++index) {
        refine_adaptive_interval(context, mandatory[index - 1], mandatory[index], 0);
    }
    return result.diagnostics.empty();
}

struct script_sampling_context_t {
    const sv_recipe_t& recipe;
    sv_recipe_script_session_t& session;
    const sv_recipe_row_range_t& range;
    const std::vector<authored_multiplier_t>& baseline;
    diagnostic_list_t& diagnostics;
    std::uint32_t emission_index{}, cycle_index{}, cycle_emission_index{};

    auto evaluate(std::uint64_t row) -> long double {
        sv_recipe_script_query_t query{
            .p = recipe_position_for_row(range, row),
            .baseline = base_value_at(baseline, row), .absolute_row = row};
        if (recipe.lua && recipe.lua->mode == sv_recipe_lua_mode_t::ordered) {
            query.cycle_index = cycle_index + 1;
            query.emission_index = ++emission_index;
            query.cycle_emission_index = ++cycle_emission_index;
            query.cycle_count = static_cast<std::uint32_t>(recipe.lua->cycles.size());
            query.emission_count = static_cast<std::uint32_t>(fixed_emission_count(recipe, range.end - range.begin));
            if (cycle_emission_index == recipe.lua->cycles[cycle_index].emission_count) {
                ++cycle_index;
                cycle_emission_index = 0;
            }
        }
        auto outcome = session.evaluate(query);
        diagnostics.insert(diagnostics.end(), outcome.diagnostics.begin(), outcome.diagnostics.end());
        return outcome.value;
    }
};

} // namespace

auto sv_recipe_detail::fixed_emission_count(const sv_recipe_t& recipe, std::uint64_t span) -> std::uint64_t {
    if (recipe.sampling.fixed_point_count) return *recipe.sampling.fixed_point_count;
    const auto step = *recipe.sampling.fixed_step_rows;
    return span / step + static_cast<std::uint64_t>(span % step != 0) + 1;
}

auto sv_recipe_detail::sample_script_emissions(const chart_document_t& chart, const sv_recipe_t& recipe)
    -> diagnosed_t<sampled_emissions_t> {
    diagnosed_t<sampled_emissions_t> result;
    result.diagnostics = validate_sv_recipe(chart, recipe);
    if (!result.diagnostics.empty()) return result;
    const auto* backend = sv_recipe_evaluation_scope_t::current();
    if (!backend) return {.diagnostics = {error(diagnostic_code_t::unsupported_feature,
        "Lua SV recipes require an explicit evaluation scope")}};
    auto started = backend->start(chart, recipe);
    if (!started.diagnostics.empty()) return {.diagnostics = std::move(started.diagnostics)};
    if (!started.value) return {.diagnostics = {error(diagnostic_code_t::unsupported_feature,
        "Lua SV recipe backend did not start a session")}};
    const auto index = measure_index_t::from(chart);
    const auto range = *recipe_range(recipe, *index);
    const auto baseline = base_events_for(chart, recipe.output, *index);
    sv_recipe_sample_outcome_t sampled;
    script_sampling_context_t context{recipe, *started.value, range, baseline, sampled.diagnostics};
    const recipe_evaluator_t evaluate = [&](std::uint64_t row) { return context.evaluate(row); };
    std::map<std::uint64_t, long double> points;
    if (recipe.sampling.mode == sv_recipe_sampling_mode_t::fixed)
        (void)add_fixed_sample_points(points, recipe, range, sampled.diagnostics, evaluate);
    else
        (void)add_adaptive_sample_points(points, recipe, range, sampled, evaluate);
    result.diagnostics = std::move(sampled.diagnostics);
    auto finished = started.value->finish();
    result.diagnostics.insert(result.diagnostics.end(), finished.begin(), finished.end());
    if (!result.diagnostics.empty()) return result;
    for (const auto& [row, value] : points) result.value.emissions.push_back({row, value});
    result.value.tolerance_met = sampled.value.tolerance_met;
    return result;
}

namespace {

// ---- Repeats: the curve runs once per cycle -----------------------------------------------------

auto is_played(note_kind_t kind) -> bool {
    return kind == note_kind_t::tap || kind == note_kind_t::hold || kind == note_kind_t::roll ||
           kind == note_kind_t::lift;
}

// The rows a player hits, once each however many notes share one; a note on the range's end closes
// the last gap.
auto played_note_rows(const chart_document_t& chart, const measure_index_t& index,
                      const sv_recipe_row_range_t& range) -> std::vector<std::uint64_t> {
    std::set<std::uint64_t> rows;
    for (const auto& measure : chart.measures) {
        for (const auto& note : measure.notes) {
            const auto row = is_played(note.kind) ? index.row_of(note.position) : std::nullopt;
            if (row && *row >= range.begin && *row <= range.end) rows.insert(*row);
        }
    }
    return {rows.begin(), rows.end()};
}

// Every repeat needs a point, so a recipe with more than this many is rejected without listing them all.
constexpr std::size_t maximum_counted_recipe_points = 16 * maximum_sv_recipe_sample_points;

auto beat_cycles(const sv_recipe_row_range_t& range, long double length)
    -> std::vector<sv_recipe_row_range_t> {
    std::vector<sv_recipe_row_range_t> cycles;
    for (auto begin = range.begin; begin < range.end && cycles.size() <= maximum_counted_recipe_points;) {
        // Each boundary rounds on its own, so a length between rows does not drift.
        const auto next = range.begin + static_cast<std::uint64_t>(
            std::llround(static_cast<long double>(cycles.size() + 1) * length));
        cycles.push_back({begin, std::clamp(next, begin + 1, range.end)});
        begin = cycles.back().end;
    }
    return cycles;
}

auto note_cycles(const sv_recipe_repeat_t& repeat, const std::vector<std::uint64_t>& notes,
                 const sv_recipe_row_range_t& range, long double length)
    -> std::vector<sv_recipe_row_range_t> {
    std::vector<sv_recipe_row_range_t> cycles;
    for (std::size_t note = 0; note < notes.size(); ++note) {
        const auto begin = notes[note];
        const bool is_last = note + 1 == notes.size();
        if (repeat.kind == sv_recipe_repeat_kind_t::note_to_note) {
            if (!is_last) cycles.push_back({begin, notes[note + 1]});
            continue;
        }
        const auto limit = is_last ? range.end : notes[note + 1];
        const auto end = begin + std::max<std::uint64_t>(1, static_cast<std::uint64_t>(std::llround(length)));
        if (begin < limit) cycles.push_back({begin, std::min(end, limit)});
    }
    return cycles;
}

} // namespace

auto sv_recipe_detail::recipe_cycles(const chart_document_t& chart, const sv_recipe_t& recipe,
                   const measure_index_t& index, const sv_recipe_row_range_t& range)
    -> std::vector<sv_recipe_row_range_t> {
    if (!recipe.repeat.is_active()) return {};
    const auto length = std::max(1.0L, to_long_double(recipe.repeat.beats) *
        static_cast<long double>(chart.divisions_per_standard_measure) / 4.0L);
    if (recipe.repeat.kind == sv_recipe_repeat_kind_t::beats) return beat_cycles(range, length);
    return note_cycles(recipe.repeat, played_note_rows(chart, index, range), range, length);
}


auto sv_recipe_detail::bump_rows(const sv_recipe_t& recipe, const sv_recipe_row_range_t& cycle) -> sv_recipe_row_range_t {
    constexpr long double rounding_slack = 1.0e-6L;
    const auto length = cycle.end - cycle.begin;
    const auto rows = static_cast<long double>(length);
    const auto from = to_long_double(recipe.parameters.bump_start);
    const auto to = from + to_long_double(recipe.parameters.bump_length);
    const auto begin = std::min(length - 1, static_cast<std::uint64_t>(from * rows + rounding_slack));
    const auto end = static_cast<std::uint64_t>(std::ceil(to * rows - rounding_slack));
    return {cycle.begin + begin, cycle.begin + std::clamp(end, begin + 1, length)};
}

namespace {

using recipe_points_t = std::map<std::uint64_t, long double>;

void add_cycle_steps(recipe_points_t& points, const sv_recipe_t& recipe,
                     const sv_recipe_row_range_t& cycle) {
    if (recipe.curve == sv_recipe_curve_t::constant) {
        points.insert_or_assign(cycle.begin, to_long_double(recipe.parameters.value_from));
        return;
    }
    const auto bump = bump_rows(recipe, cycle);
    points.insert_or_assign(cycle.begin, to_long_double(recipe.parameters.bump_y));
    points.insert_or_assign(bump.begin, to_long_double(recipe.parameters.bump_x));
    if (bump.end < cycle.end) points.insert_or_assign(bump.end, to_long_double(recipe.parameters.bump_y));
}

void add_cycle_curve(recipe_points_t& points, const sv_recipe_t& recipe,
                     const sv_recipe_row_range_t& cycle, sv_recipe_sample_outcome_t& result,
                     const recipe_evaluator_t& evaluate) {
    recipe_points_t sampled;
    const auto rows = cycle.end - cycle.begin;
    const auto add = [&](std::uint64_t offset) {
        return ensure_sample_point(sampled, cycle.begin + offset, recipe, cycle, result.diagnostics, evaluate);
    };
    if (recipe.sampling.mode == sv_recipe_sampling_mode_t::adaptive) {
        (void)add_adaptive_sample_points(sampled, recipe, cycle, result, evaluate);
    } else if (const auto step = recipe.sampling.fixed_step_rows) {
        for (std::uint64_t offset = 0; offset < rows && add(offset); offset += *step) {}
    } else {
        // Evenly spaced as if the last point were on the cycle's end, where the next one takes over.
        const std::uint64_t last = *recipe.sampling.fixed_point_count - 1;
        for (std::uint64_t point = 0; point < last && add((point * rows + last / 2) / last); ++point) {}
    }
    sampled.erase(sampled.lower_bound(cycle.end), sampled.end());
    points.merge(sampled);
}

// Rows outside every cycle keep the chart's own speed.
void fill_between_cycles(recipe_points_t& points, std::span<const sv_recipe_row_range_t> cycles,
                         const sv_recipe_row_range_t& range) {
    points.try_emplace(range.begin, 1.0L);
    for (const auto& cycle : cycles)
        if (cycle.end < range.end) points.try_emplace(cycle.end, 1.0L);
}

auto cycle_emissions(const recipe_points_t& points) -> diagnosed_t<std::vector<sv_recipe_emission_t>> {
    diagnosed_t<std::vector<sv_recipe_emission_t>> result;
    if (points.size() > maximum_sv_recipe_sample_points) {
        const auto needed = points.size() > maximum_counted_recipe_points
            ? "more than " + std::to_string(maximum_counted_recipe_points) : std::to_string(points.size());
        reject(result.diagnostics, diagnostic_code_t::invalid_resolution,
               "This recipe needs " + needed + " SV points; the most is " +
                   std::to_string(maximum_sv_recipe_sample_points) +
                   ". Use fewer points per repeat, or split it into shorter recipes.");
        return result;
    }
    for (const auto& [row, value] : points) result.value.push_back({.absolute_row = row, .value = value});
    return result;
}

struct cycle_sampling_t {
    const sv_recipe_t& recipe;
    std::span<const sv_recipe_row_range_t> cycles;
    const sv_recipe_row_range_t& range;

    // `evaluator_for` returns how one cycle's rows are evaluated.
    template <class EvaluatorFor>
    auto sample(sv_recipe_sample_outcome_t& result, const EvaluatorFor& evaluator_for) const -> recipe_points_t {
        recipe_points_t points;
        for (const auto& cycle : cycles) {
            if (!result.diagnostics.empty() || points.size() > maximum_counted_recipe_points) break;
            if (is_step_curve(recipe.curve)) add_cycle_steps(points, recipe, cycle);
            else add_cycle_curve(points, recipe, cycle, result, evaluator_for(cycle));
        }
        fill_between_cycles(points, cycles, range);
        return points;
    }
};

auto sample_script_cycles(const chart_document_t& chart, const cycle_sampling_t& sampling,
                          const measure_index_t& index, sv_recipe_sample_outcome_t& result) -> recipe_points_t {
    const auto* backend = sv_recipe_evaluation_scope_t::current();
    auto started = backend ? backend->start(chart, sampling.recipe)
                           : diagnosed_t<std::unique_ptr<sv_recipe_script_session_t>>{};
    result.diagnostics = std::move(started.diagnostics);
    if (!started.value) {
        if (result.diagnostics.empty())
            reject(result.diagnostics, diagnostic_code_t::unsupported_feature,
                   "Lua SV recipes require an explicit evaluation scope");
        return {};
    }
    const auto baseline = base_events_for(chart, sampling.recipe.output, index);
    auto points = sampling.sample(result, [&](const sv_recipe_row_range_t& cycle) -> recipe_evaluator_t {
        return [&, cycle](std::uint64_t row) {
            script_sampling_context_t context{sampling.recipe, *started.value, cycle, baseline, result.diagnostics};
            return context.evaluate(row);
        };
    });
    const auto finished = started.value->finish();
    result.diagnostics.insert(result.diagnostics.end(), finished.begin(), finished.end());
    return points;
}

} // namespace

auto sv_recipe_detail::sample_cycles(const chart_document_t& chart, const sv_recipe_t& recipe) -> diagnosed_t<sampled_emissions_t> {
    if (auto invalid = validate_sv_recipe(chart, recipe); !invalid.empty())
        return {.diagnostics = std::move(invalid)};
    const auto index = measure_index_t::from(chart);
    const auto range = *recipe_range(recipe, *index);
    const auto cycles = recipe_cycles(chart, recipe, *index, range);
    const cycle_sampling_t sampling{.recipe = recipe, .cycles = cycles, .range = range};
    sv_recipe_sample_outcome_t sampled;
    const auto points = recipe.curve == sv_recipe_curve_t::lua_expression
        ? sample_script_cycles(chart, sampling, *index, sampled)
        : sampling.sample(sampled, [](const sv_recipe_row_range_t&) { return recipe_evaluator_t{}; });
    if (!sampled.diagnostics.empty()) return {.diagnostics = std::move(sampled.diagnostics)};
    auto emissions = cycle_emissions(points);
    return {.value = {.emissions = std::move(emissions.value), .tolerance_met = sampled.value.tolerance_met},
            .diagnostics = std::move(emissions.diagnostics)};
}

namespace {

auto materialize_sample_points(const chart_document_t&, const sv_recipe_t& recipe,
                               const measure_index_t& index,
                               const sv_recipe_row_range_t& range,
                               std::map<std::uint64_t, long double>& sampled,
                               sv_recipe_sample_outcome_t& result) -> bool {
    if (sampled.size() > maximum_sv_recipe_sample_points) {
        reject(result.diagnostics, diagnostic_code_t::invalid_resolution,
               "SV recipe structural and sampled points exceed the point cap");
        return false;
    }
    if (range.end == index.total_rows) {
        sampled.erase(index.total_rows);
        if (index.total_rows == 0 ||
            !ensure_sample_point(sampled, index.total_rows - 1, recipe, range,
                                 result.diagnostics)) {
            return false;
        }
    }
    result.value.points.reserve(sampled.size());
    for (const auto& [row, value] : sampled) {
        const auto position = index.position_at(row);
        if (!position) {
            reject(result.diagnostics, diagnostic_code_t::row_out_of_range,
                   "sampled SV recipe point is outside chart geometry");
            result.value.points.clear();
            return false;
        }
        result.value.points.push_back({.absolute_row = row,
                                 .position = *position,
                                 .value = static_cast<double>(value),
                                 .transition_duration =
                                     recipe.transition_duration.value_or(rational_t{}),
                                 .transition_is_seconds =
                                     recipe.transition_is_seconds.value_or(false)});
    }
    return true;
}

} // namespace

auto sv_recipe_samples_t::from(const chart_document_t& chart, const sv_recipe_t& recipe)
    -> sv_recipe_sample_outcome_t {
    sv_recipe_sample_outcome_t result{};
    result.diagnostics = validate_sv_recipe(chart, recipe);
    if (!result.diagnostics.empty()) {
        return result;
    }
    if (recipe.curve == sv_recipe_curve_t::lua_expression || recipe.repeat.is_active()) {
        reject(result.diagnostics, diagnostic_code_t::unsupported_feature,
               "raw Lua or repeating SV inspection requires the prepared recipe owner");
        return result;
    }
    const auto index_result = measure_index_t::from(chart);
    const auto& index = *index_result;
    const auto range = *recipe_range(recipe, index);
    std::map<std::uint64_t, long double> sampled;
    if (!add_bump_sample_points(sampled, recipe, range, result.diagnostics)) {
        return result;
    }
    if (recipe.sampling.mode == sv_recipe_sampling_mode_t::fixed) {
        if (!add_fixed_sample_points(sampled, recipe, range, result.diagnostics)) {
            return result;
        }
    } else if (!add_adaptive_sample_points(sampled, recipe, range, result)) {
        return result;
    }
    (void)materialize_sample_points(chart, recipe, index, range, sampled, result);
    return result;
}

sv_recipe_evaluation_scope_t::sv_recipe_evaluation_scope_t(const sv_recipe_script_backend_t& backend)
    : previous_(std::exchange(script_backend, &backend)) {}
sv_recipe_evaluation_scope_t::~sv_recipe_evaluation_scope_t() { script_backend = previous_; }
auto sv_recipe_evaluation_scope_t::current() -> const sv_recipe_script_backend_t* { return script_backend; }

} // namespace wormedit
