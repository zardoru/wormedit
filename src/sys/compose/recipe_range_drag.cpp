#include "sys/compose/recipe_range_drag.h"

#include "ui/compose_screen_axis.h"

#include <wormedit/core/interaction_queries.h>

#include <algorithm>
#include <cmath>
#include <string>

namespace wormedit::sys {
namespace {
// How close, on screen, an edge must come to another recipe's edge to meet it.
constexpr double magnet_pixels = 8.0;

auto magnet_rows(const chart_document_t& chart, const editor_interaction_view_model_t& view) -> std::uint64_t {
    if (!(view.pixels_per_standard_measure > 0.0)) return 0;
    return static_cast<std::uint64_t>(std::llround(magnet_pixels *
        static_cast<double>(chart.divisions_per_standard_measure) / view.pixels_per_standard_measure));
}

// A point on every sixteenth, so that a new ramp rises visibly instead of jumping at its end. A span
// too short or too long for that keeps the plain two points.
auto starting_points(const chart_document_t& chart, position_span_t range) -> sv_recipe_sampling_t {
    const sv_recipe_sampling_t two_points;
    const auto sixteenth = chart.divisions_per_standard_measure / 16;
    const auto index = measure_index_t::from(chart);
    if (!index || sixteenth == 0) return two_points;
    const auto begin = index->row_of(range.begin);
    const auto end = index->row_of(range.end, measure_chart_end_policy_t::allow);
    if (!begin || !end || *end <= *begin + sixteenth) return two_points;
    if ((*end - *begin) / sixteenth + 2 > maximum_sv_recipe_sample_points) return two_points;
    return {.fixed_point_count = std::nullopt, .fixed_step_rows = sixteenth};
}
} // namespace

auto recipe_range_drag_t::propose(const wormedit::ui::recipe_drag_input_t& pointer) const
    -> proposal_outcome_t<sv_recipe_range_drag_t> {
    const auto reject = [](const char* message) {
        return proposal_outcome_t<sv_recipe_range_drag_t>{.value = {}, .diagnostics = {{
            .severity = diagnostic_severity_t::warning, .code = diagnostic_code_t::row_out_of_range,
            .message = message}}};
    };
    const auto* chart = history.read_chart(view.chart);
    if (!chart) return reject("SV recipe edit is stale or invalid.");
    const auto position_at = [&](double y) {
        const auto height = view.viewport_height_pixels;
        return editor_position_at_y_pixels(*chart, view,
            ui::compose_source_y(std::clamp(y, 0.0, height - 0.001), height, is_downscroll));
    };
    const auto press = position_at(pointer.anchor_y_pixels);
    const auto release = position_at(pointer.y_pixels);
    if (!press || !release) return reject("SV recipe edit has no valid destination.");
    auto drag = sv_recipe_range_drag_t::propose(history, chart->id, pointer.recipe, pointer.handle, *press,
                                                edit_snap_grid(*chart, state), is_timing_locked);
    if (!drag.value) return drag;
    drag.value->payload.magnet_rows = magnet_rows(*chart, view);
    return drag.value->revise(history, {.is_timing_locked = is_timing_locked}, *release);
}

auto new_sv_recipe(const chart_document_t& chart, position_span_t range, sv_recipe_output_t output)
    -> sv_recipe_t {
    sv_recipe_t recipe{.name = "Recipe " + std::to_string(chart.sv_recipes.size() + 1),
                       .range = range,
                       .output = output,
                       .curve = sv_recipe_curve_t::linear,
                       .parameters = {.value_from = {1, 1}, .value_to = {2, 1}},
                       .sampling = starting_points(chart, range)};
    if (output == sv_recipe_output_t::speeds) {
        recipe.transition_duration = rational_t{};
        recipe.transition_is_seconds = false;
    }
    return recipe;
}

auto new_recipe_overlap(const chart_document_t& chart, const measure_index_t& measures,
                        const sv_recipe_t& before, const sv_recipe_t& after)
    -> std::optional<sv_recipe_overlap_t> {
    const auto known = sv_recipe_overlap_t::from(chart, measures, before);
    for (const auto& overlap : sv_recipe_overlap_t::from(chart, measures, after))
        if (std::ranges::find(known, overlap.other, &sv_recipe_overlap_t::other) == known.end()) return overlap;
    return std::nullopt;
}

} // namespace wormedit::sys
