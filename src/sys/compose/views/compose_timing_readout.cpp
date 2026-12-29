#include "sys/compose/views/compose_timing_readout.h"

#include "sys/compose/compose_speed_spans.h"
#include "sys/compose/compose_sv_graph.h"
#include "sys/compose/views/compose_recipe_areas.h"

#include <wormedit/core/rational.h>
#include <wormedit/core/timing.h>

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace wormedit::sys {

namespace {

// Playback counts whole audio samples, so a playhead resting on a row can read a sliver before or
// after it. Reads the row itself that close, so an event there counts as reached.
auto settled_row(double row) -> double {
    constexpr double sample_error_rows = 0.1;
    const auto nearest = std::round(row);
    return std::max(0.0, std::abs(row - nearest) <= sample_error_rows ? nearest : row);
}

auto stack_at(const recipe_areas_view_t* recipes, sv_recipe_output_t output, std::uint64_t row)
    -> const recipe_stack_t* {
    if (!recipes) return nullptr;
    const auto found = std::ranges::find_if(recipes->stacks, [&](const recipe_stack_t& stack) {
        return stack.output == output && row >= stack.begin_row && row < stack.end_row;
    });
    return found == recipes->stacks.end() ? nullptr : &*found;
}

} // namespace

auto timing_readout_source_t::value_at(timing_lane_kind_t lane, double row) const -> std::optional<double> {
    const auto settled = settled_row(row);
    const auto whole_row = static_cast<std::uint64_t>(settled);
    if (lane == timing_lane_kind_t::bpm) return to_double(timing.bpm_at(whole_row));
    const auto output = lane == timing_lane_kind_t::speed ? sv_recipe_output_t::speeds : sv_recipe_output_t::sv;
    // A stack's points already include the chart's own values.
    if (const auto* stack = stack_at(recipes, output, whole_row)) {
        if (stack->points.empty()) return std::nullopt;
        return recipe_value_curve_t::from(*stack).value_at(whole_row);
    }
    if (lane == timing_lane_kind_t::speed) return speeds ? speeds->value_at(settled) : 1.0;
    return scrolls ? scrolls->value_at(whole_row) : 1.0;
}

} // namespace wormedit::sys
