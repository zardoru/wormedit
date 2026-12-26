#include "sys/compose/views/compose_recipe_areas.h"

#include <wormedit/core/numeric_text.h>
#include <wormedit/core/sv_curve_presets.h>
#include <wormedit/core/sv_recipe.h>

#include <array>

namespace wormedit::sys {
namespace {

// A recipe's end may be the exclusive one-past row of the final measure.
auto recipe_row(const measure_index_t& measures, local_position_t position, bool is_end)
    -> std::optional<std::uint64_t> {
    if (const auto row = (measures).row_of(position)) return row;
    if (is_end && !measures.entries.empty()) {
        const auto& last = measures.entries.back();
        if (position.measure == last.id && position.row == last.row_capacity)
            return measures.total_rows;
    }
    return std::nullopt;
}

auto summary_of(const sv_recipe_t& recipe) -> std::string {
    const auto& values = recipe.parameters;
    switch (recipe.curve) {
    case sv_recipe_curve_t::constant:
        return format_exact_rational(values.value_from);
    case sv_recipe_curve_t::linear:
    case sv_recipe_curve_t::exponential:
        return format_exact_rational(values.value_from) + " to " + format_exact_rational(values.value_to);
    case sv_recipe_curve_t::bump:
        return "Bump";
    case sv_recipe_curve_t::lua_expression:
        break;
    }
    const auto* preset = sv_curve_preset_definition_t::find(recipe.expression_source);
    return preset ? preset->label : "Lua";
}

// Puts the enabled recipes of one output into stacks and works out what each stack multiplies to.
struct recipe_stack_builder_t {
    const chart_document_t& chart;
    recipe_areas_view_t& view;
    // Parallel to view.areas; empty for a recipe that cannot be evaluated.
    const std::vector<std::optional<sv_recipe_prepared_t>>& prepared;

    void build(sv_recipe_output_t output);

  private:
    [[nodiscard]] auto enabled_by_row(sv_recipe_output_t output) const -> std::vector<std::size_t>;
    [[nodiscard]] auto compile(sv_recipe_output_t output, std::optional<std::size_t> stack) const
        -> std::optional<std::vector<sv_recipe_point_t>>;
    void set_points(std::size_t stack, std::span<const sv_recipe_point_t> compiled);
    void set_factors(std::size_t area, recipe_stack_t& stack);
};

auto recipe_stack_builder_t::enabled_by_row(sv_recipe_output_t output) const -> std::vector<std::size_t> {
    std::vector<std::size_t> members;
    for (std::size_t index = 0; index < view.areas.size(); ++index)
        if (view.areas[index].enabled && view.areas[index].output == output) members.push_back(index);
    std::ranges::stable_sort(members, {}, [&](std::size_t index) { return view.areas[index].begin_row; });
    return members;
}

// The composed points of one stack, or of every stack of the output. Nothing when a recipe among
// them cannot be evaluated or the core rejects the combination.
auto recipe_stack_builder_t::compile(sv_recipe_output_t output, std::optional<std::size_t> stack) const
    -> std::optional<std::vector<sv_recipe_point_t>> {
    std::vector<sv_recipe_prepared_t> recipes;
    for (std::size_t index = 0; index < view.areas.size(); ++index) {
        const auto& area = view.areas[index];
        if (!area.enabled || area.output != output || (stack && area.stack != stack)) continue;
        if (!prepared[index]) return std::nullopt;
        recipes.push_back(*prepared[index]);
    }
    auto compiled = sv_recipe_compiled_output_t::from(chart, output, recipes);
    if (!compiled.diagnostics.empty()) return std::nullopt;
    return std::move(compiled.value.points);
}

void recipe_stack_builder_t::set_points(std::size_t index, std::span<const sv_recipe_point_t> compiled) {
    auto& stack = view.stacks[index];
    // The point at the end sets the chart's own value again.
    for (const auto& point : compiled)
        if (point.absolute_row >= stack.begin_row && point.absolute_row < stack.end_row)
            stack.points.push_back({point.absolute_row, point.value});
    if (stack.points.empty()) return;
    const auto widen = [&](double value) {
        stack.scale = {std::min(stack.scale.first, value), std::max(stack.scale.second, value)};
    };
    for (const auto& point : stack.points) widen(point.value);
    for (std::size_t area = 0; area < view.areas.size(); ++area) {
        if (view.areas[area].stack != index) continue;
        for (const auto& point : view.areas[area].points) widen(point.value);
        stack.has_impulses |= !prepared[area]->impulse_boxes().empty();
        set_factors(area, stack);
    }
}

void recipe_stack_builder_t::set_factors(std::size_t index, recipe_stack_t& stack) {
    auto& area = view.areas[index];
    for (const auto& point : stack.points) {
        const auto value = point.row >= area.end_row ? std::optional{prepared[index]->last_value()}
                                                     : prepared[index]->continuous_value_at(point.row);
        area.factors.push_back(area.has_effect_at(point.row) ? static_cast<double>(value.value_or(1)) : 1.0);
    }
}

void recipe_stack_builder_t::build(sv_recipe_output_t output) {
    const auto first = view.stacks.size();
    for (const auto index : enabled_by_row(output)) {
        auto& area = view.areas[index];
        if (view.stacks.size() == first || area.begin_row >= view.stacks.back().end_row)
            view.stacks.push_back({.output = output, .begin_row = area.begin_row, .end_row = area.effect_end_row});
        auto& stack = view.stacks.back();
        stack.end_row = std::max(stack.end_row, area.effect_end_row);
        ++stack.recipe_count;
        area.stack = view.stacks.size() - 1;
    }
    if (view.stacks.size() == first) return;
    const auto together = compile(output, std::nullopt);
    for (auto index = first; index < view.stacks.size(); ++index) {
        // One recipe that cannot be evaluated must not hide the results of the others.
        const auto alone = together ? std::nullopt : compile(output, index);
        if (together || alone) set_points(index, together ? *together : *alone);
    }
}

} // namespace

auto recipe_stack_t::point_at(std::uint64_t row) const -> std::optional<std::size_t> {
    if (points.empty() || row < begin_row || row >= end_row) return std::nullopt;
    const auto after = std::ranges::upper_bound(points, row, {}, &recipe_value_point_t::row);
    return after == points.begin() ? 0 : static_cast<std::size_t>(after - points.begin()) - 1;
}

auto recipe_areas_view_t::find(recipe_id_t recipe) const -> const recipe_area_t* {
    const auto found = std::ranges::find(areas, recipe, &recipe_area_t::recipe);
    return found == areas.end() ? nullptr : &*found;
}

auto recipe_value_curve_t::from(const recipe_area_t& area) -> recipe_value_curve_t {
    return {.points = area.evaluable ? std::span{area.points} : std::span<const recipe_value_point_t>{},
            .begin_row = area.begin_row, .end_row = area.end_row, .is_stepped = area.is_stepped()};
}

auto recipe_value_curve_t::from(const recipe_stack_t& stack) -> recipe_value_curve_t {
    return {.points = stack.points, .begin_row = stack.begin_row, .end_row = stack.end_row,
            .is_stepped = stack.output != sv_recipe_output_t::speeds, .scale = stack.scale};
}

auto recipe_value_curve_t::value_at(std::uint64_t row) const -> double {
    if (row <= points.front().row) return points.front().value;
    if (row >= points.back().row) return points.back().value;
    const auto after = std::ranges::upper_bound(points, row, {}, &recipe_value_point_t::row);
    const auto& right = *after;
    const auto& left = *(after - 1);
    if (is_stepped) return left.value;
    const auto span = static_cast<double>(right.row - left.row);
    const auto t = span > 0.0 ? static_cast<double>(row - left.row) / span : 0.0;
    return left.value + (right.value - left.value) * t;
}

auto recipe_areas_view_t::from(const chart_document_t& chart, const measure_index_t& measures,
                          std::size_t limit) -> recipe_areas_view_t {
    recipe_areas_view_t result;
    std::vector<std::optional<sv_recipe_prepared_t>> prepared;
    for (const auto& recipe : chart.sv_recipes) {
        const auto begin = recipe_row(measures, recipe.range.begin, false);
        const auto end = recipe_row(measures, recipe.range.end, true);
        if (!begin || !end || *end <= *begin) {
            result.truncated = true;
            continue;
        }
        if (result.areas.size() >= limit) {
            result.truncated = true;
            break;
        }
        recipe_area_t area{.recipe = recipe.id,
                           .name = recipe.name,
                           .output = recipe.output,
                           .curve = recipe.curve,
                           .enabled = recipe.enabled,
                           .begin_row = *begin,
                           .end_row = *end,
                           .effect_end_row = sv_recipe_effect_end(chart, measures, recipe).value_or(*end),
                           .summary = summary_of(recipe)};
        auto sampled = sv_recipe_prepared_t::from(chart, recipe);
        area.evaluable = sampled.diagnostics.empty() && !sampled.value.samples().points.empty();
        if (area.evaluable) {
            for (const auto& point : sampled.value.samples().points)
                area.points.push_back({point.absolute_row, point.value});
        }
        prepared.push_back(area.evaluable ? std::optional{std::move(sampled.value)} : std::nullopt);
        result.areas.push_back(std::move(area));
    }
    recipe_stack_builder_t stacks{.chart = chart, .view = result, .prepared = prepared};
    for (const auto output : {sv_recipe_output_t::sv, sv_recipe_output_t::speeds}) stacks.build(output);
    return result;
}

} // namespace wormedit::sys
