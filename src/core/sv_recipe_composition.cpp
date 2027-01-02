#include "sv_recipe_composition.h"
#include "sv_recipe_baseline.h"
#include "sv_recipe_curve.h"

#include <algorithm>
#include <set>
#include <span>
#include <utility>

namespace wormedit {

using sv_recipe_detail::authored_multiplier_t;
using sv_recipe_detail::base_events_for;
using sv_recipe_detail::base_value_at;
using sv_recipe_detail::is_valid_curve_result;
using sv_recipe_detail::recipe_range;
using sv_recipe_detail::reject;

namespace {

auto append_recipe_sample(const chart_document_t& chart, const sv_recipe_t& recipe,
                          std::vector<sv_recipe_prepared_t>& samples,
                          diagnostic_list_t& diagnostics,
                          const sv_recipe_prepared_t* prepared = nullptr) -> bool {
    auto sample = prepared ? diagnosed_t<sv_recipe_prepared_t>{.value = *prepared}
                           : sv_recipe_prepared_t::from(chart, recipe);
    if (!sample.diagnostics.empty()) {
        diagnostics.insert(diagnostics.end(), sample.diagnostics.begin(), sample.diagnostics.end());
        return false;
    }
    samples.push_back(std::move(sample.value));
    return true;
}

auto collect_recipe_samples(const chart_document_t& chart, sv_recipe_output_t output,
                           const sv_recipe_t* candidate,
                           std::optional<recipe_id_t> replacing_recipe,
                           diagnostic_list_t& diagnostics,
                           const sv_recipe_prepared_t* prepared_candidate)
    -> std::vector<sv_recipe_prepared_t> {
    std::vector<sv_recipe_prepared_t> samples;
    for (const auto& stored : chart.sv_recipes) {
        const auto* recipe = replacing_recipe && stored.id == *replacing_recipe
                                 ? candidate
                                 : &stored;
        if (recipe == nullptr || !recipe->enabled || recipe->output != output) {
            continue;
        }
        (void)append_recipe_sample(chart, *recipe, samples, diagnostics,
                                  recipe == candidate ? prepared_candidate : nullptr);
    }
    if (candidate != nullptr && !replacing_recipe && candidate->enabled &&
        candidate->output == output) {
        (void)append_recipe_sample(chart, *candidate, samples, diagnostics, prepared_candidate);
    }
    return samples;
}

auto has_overlapping_speed_transition(const chart_document_t& chart,
                                     const measure_index_t& index,
                                     std::span<const sv_recipe_prepared_t> recipes) -> bool {
    std::uint64_t last_recipe_end{};
    for (const auto& recipe : recipes)
        last_recipe_end = std::max(last_recipe_end, recipe.range().end);
    return std::ranges::any_of(chart.speeds, [&](const auto& event) {
        const auto row = index.row_of(event.position);
        return event.transition_beats.numerator != 0 && row && *row < last_recipe_end;
    });
}

void add_authored_event_rows(const std::vector<authored_multiplier_t>& events,
                             std::span<const sv_recipe_prepared_t> recipes,
                             std::set<std::uint64_t>& rows) {
    for (const auto& [row, value] : events) {
        (void)value;
        if (std::ranges::any_of(recipes, [&](const auto& recipe) {
                return row >= recipe.range().begin && row < recipe.range().end;
            })) {
            rows.insert(row);
        }
    }
}

// The first row at or after `end` where something else sets the speed.
auto next_speed_change(std::uint64_t end, std::span<const std::uint64_t> recipe_begins,
                       const std::vector<authored_multiplier_t>& base_events, std::uint64_t total_rows)
    -> std::uint64_t {
    auto next = total_rows;
    for (const auto begin : recipe_begins)
        if (begin >= end) next = std::min(next, begin);
    const auto event = std::ranges::lower_bound(base_events, end, {}, &authored_multiplier_t::row);
    return event == base_events.end() ? next : std::min(next, event->row);
}

struct recipe_composition_context_t {
    sv_recipe_output_t output{};
    const measure_index_t& index;
    std::span<const sv_recipe_prepared_t> recipes;
    const std::vector<authored_multiplier_t>& base_events;
    std::vector<std::uint64_t> effect_ends{};  // parallel to `recipes`

    void find_effect_ends() {
        std::vector<std::uint64_t> begins;
        for (const auto& recipe : recipes) begins.push_back(recipe.range().begin);
        for (const auto& recipe : recipes)
            effect_ends.push_back(recipe.recipe().after_end == sv_recipe_after_end_t::keep_last
                ? next_speed_change(recipe.range().end, begins, base_events, index.total_rows)
                : recipe.range().end);
    }
    // What a recipe multiplies the speed by at `row`, including the value it keeps after its end.
    [[nodiscard]] auto factor_at(std::size_t recipe, std::uint64_t row) const -> std::optional<long double> {
        const auto& prepared = recipes[recipe];
        if (row >= prepared.range().end && row < effect_ends[recipe]) return prepared.last_value();
        return prepared.continuous_value_at(row);
    }
};

auto composed_impulse_height(const recipe_composition_context_t& context, std::uint64_t row) -> long double {
    long double height{};
    for (const auto& source : context.recipes) {
        for (const auto& box : source.impulse_boxes()) {
            if (row < box.entry_row || row >= box.exit_row) continue;
            auto weighted = box.height * base_value_at(context.base_events, box.entry_row);
            for (std::size_t other = 0; other < context.recipes.size(); ++other) {
                if (context.recipes[other].has_impulse_at(box.entry_row)) continue;
                weighted *= context.factor_at(other, box.entry_row).value_or(1);
            }
            height += weighted;
        }
    }
    return height;
}

auto compose_recipe_point(const recipe_composition_context_t& context, std::uint64_t row,
                         diagnostic_list_t& diagnostics)
    -> std::optional<sv_recipe_point_t> {
    long double value = base_value_at(context.base_events, row);
    const sv_recipe_t* transition_source{};
    for (std::size_t index = 0; index < context.recipes.size(); ++index) {
        const auto factor = context.factor_at(index, row);
        if (!factor) continue;
        value *= *factor;
        // A kept value no longer moves, so it leaves the transition to the recipes that do.
        if (context.output == sv_recipe_output_t::speeds && row <= context.recipes[index].range().end) {
            transition_source = &context.recipes[index].recipe();
        }
    }
    value += composed_impulse_height(context, row);
    if (!is_valid_curve_result(value, context.output)) {
        reject(diagnostics, diagnostic_code_t::invalid_rational,
               "composed SV recipe value is non-finite, oversized, or target-invalid");
        return std::nullopt;
    }
    const auto position = context.index.position_at(row);
    if (!position) {
        reject(diagnostics, diagnostic_code_t::row_out_of_range,
               "compiled SV point is outside chart geometry");
        return std::nullopt;
    }
    auto point = sv_recipe_point_t{
        .absolute_row = row, .position = *position, .value = static_cast<double>(value)};
    if (transition_source != nullptr) {
        point.transition_duration = *transition_source->transition_duration;
        point.transition_is_seconds = *transition_source->transition_is_seconds;
    }
    return point;
}

auto compose_recipe_points(const recipe_composition_context_t& context,
                           const std::set<std::uint64_t>& rows,
                           sv_recipe_compilation_outcome_t& result) -> bool {
    result.value.points.reserve(rows.size());
    for (const auto row : rows) {
        auto point = compose_recipe_point(context, row, result.diagnostics);
        if (!point.has_value()) {
            result.value.points.clear();
            return false;
        }
        result.value.points.push_back(std::move(*point));
    }
    return true;
}

auto compile_sv_recipes_impl(const chart_document_t& chart, sv_recipe_output_t output,
                             const sv_recipe_t* candidate,
                             std::optional<recipe_id_t> replacing_recipe,
                             const sv_recipe_prepared_t* prepared_candidate = nullptr)
    -> sv_recipe_compilation_outcome_t {
    sv_recipe_compilation_outcome_t result{.value = {.output = output}};
    if (!is_known_sv_recipe_output(output)) {
        reject(result.diagnostics, diagnostic_code_t::invalid_id,
               "SV compilation requested an unknown output family");
        return result;
    }
    if (replacing_recipe && candidate == nullptr) {
        reject(result.diagnostics, diagnostic_code_t::invalid_id,
               "SV recipe replacement preview has no candidate");
        return result;
    }
    if (replacing_recipe &&
        std::ranges::count(chart.sv_recipes, *replacing_recipe, &sv_recipe_t::id) != 1) {
        reject(result.diagnostics, diagnostic_code_t::invalid_id,
               "SV recipe replacement preview refers to a missing or ambiguous recipe");
        return result;
    }
    const auto index_result = measure_index_t::from(chart);
    if (!index_result) {
        result.diagnostics = index_result.error();
        return result;
    }
    auto samples = collect_recipe_samples(chart, output, candidate, replacing_recipe,
                                          result.diagnostics, prepared_candidate);
    if (!result.diagnostics.empty() || samples.empty()) {
        return result;
    }
    return sv_recipe_compiled_output_t::from(chart, output, samples);
}

} // namespace

auto sv_recipe_detail::compile_sv_recipe_preview(const chart_document_t& chart,
    const sv_recipe_prepared_t& candidate, std::optional<recipe_id_t> replacing_recipe)
    -> sv_recipe_compilation_outcome_t {
    const auto& recipe = candidate.recipe();
    return compile_sv_recipes_impl(chart, recipe.output, &recipe, replacing_recipe, &candidate);
}

auto sv_recipe_compilation_t::from(sv_recipe_compilation_outcome_t&& outcome) -> sv_recipe_compilation_t {
    return {.output = outcome.value.output, .points = std::move(outcome.value.points),
        .diagnostics = std::move(outcome.diagnostics)};
}
auto sv_recipe_compilation_t::into_outcome() && -> sv_recipe_compilation_outcome_t {
    return {.value = {.output = output, .points = std::move(points)}, .diagnostics = std::move(diagnostics)};
}
auto sv_recipe_compiled_output_t::from(const chart_document_t& chart, sv_recipe_output_t output)
    -> sv_recipe_compilation_outcome_t {
    return compile_sv_recipes_impl(chart, output, nullptr, std::nullopt);
}

auto sv_recipe_compiled_output_t::from(const chart_document_t& chart, sv_recipe_output_t output,
    std::span<const sv_recipe_prepared_t> recipes) -> sv_recipe_compilation_outcome_t {
    sv_recipe_compilation_outcome_t result{.value = {.output = output}};
    if (!is_known_sv_recipe_output(output)) {
        reject(result.diagnostics, diagnostic_code_t::invalid_id,
               "SV compilation requested an unknown output family");
        return result;
    }
    const auto built_index = measure_index_t::from(chart);
    if (!built_index) {
        result.diagnostics = built_index.error();
        return result;
    }
    const auto& index = *built_index;
    std::set<std::uint64_t> rows;
    for (const auto& recipe : recipes) {
        if (recipe.recipe().output != output || !recipe.recipe().enabled ||
            !recipe.has_matching_geometry(chart, index)) {
            reject(result.diagnostics, diagnostic_code_t::invalid_binding,
                   "Prepared SV recipe does not match the chart geometry or active output family");
            return result;
        }
        for (const auto& point : recipe.samples().points) rows.insert(point.absolute_row);
    }
    if (recipes.empty()) return result;
    if (output == sv_recipe_output_t::speeds &&
        has_overlapping_speed_transition(chart, index, recipes)) {
        reject(result.diagnostics, diagnostic_code_t::invalid_rational,
               "SV recipe composition over a potentially overlapping authored SPEEDS "
               "transition is not yet supported");
        return result;
    }
    const auto base_events = base_events_for(chart, output, index);
    add_authored_event_rows(base_events, recipes, rows);
    recipe_composition_context_t context{
        .output = output, .index = index, .recipes = recipes, .base_events = base_events};
    context.find_effect_ends();
    (void)compose_recipe_points(context, rows, result);
    return result;
}
auto sv_recipe_overlap_t::from(const chart_document_t& chart, const measure_index_t& index,
    const sv_recipe_t& recipe) -> std::vector<sv_recipe_overlap_t> {
    std::vector<sv_recipe_overlap_t> result;
    const auto range = recipe_range(recipe, index);
    if (!range || !recipe.enabled) return result;
    for (const auto& other : chart.sv_recipes) {
        const auto rows = recipe_range(other, index);
        if (!rows || !other.enabled || other.id == recipe.id || other.output != recipe.output ||
            rows->begin >= range->end || range->begin >= rows->end) continue;
        sv_recipe_overlap_t overlap{.other = other.id, .rows = {std::max(rows->begin, range->begin),
                                                               std::min(rows->end, range->end)}};
        if (range->begin < rows->begin && range->end < rows->end)
            overlap.trimmed = position_span_t{recipe.range.begin, other.range.begin};
        else if (range->begin > rows->begin && range->end > rows->end)
            overlap.trimmed = position_span_t{other.range.end, recipe.range.end};
        result.push_back(overlap);
    }
    return result;
}
auto sv_recipe_effect_end(const chart_document_t& chart, const measure_index_t& index,
    const sv_recipe_t& recipe) -> std::optional<std::uint64_t> {
    const auto range = recipe_range(recipe, index);
    if (!range) return std::nullopt;
    if (recipe.after_end != sv_recipe_after_end_t::keep_last) return range->end;
    std::vector<std::uint64_t> begins;
    for (const auto& other : chart.sv_recipes)
        if (other.enabled && other.output == recipe.output && other.id != recipe.id)
            if (const auto begin = index.row_of(other.range.begin)) begins.push_back(*begin);
    return next_speed_change(range->end, begins, base_events_for(chart, recipe.output, index), index.total_rows);
}
auto compile_sv_recipes(const chart_document_t& chart, sv_recipe_output_t output) -> sv_recipe_compilation_t {
    return sv_recipe_compilation_t::from(sv_recipe_compiled_output_t::from(chart, output));
}

} // namespace wormedit
