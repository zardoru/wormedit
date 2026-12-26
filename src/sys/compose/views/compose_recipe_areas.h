#pragma once

#include <wormedit/core/document.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace wormedit::sys {

// A stored SV recipe as Compose shows it: an area over its rows with the recipe's own relative
// value drawn as a graph of its sampled points. SV and scroll values hold until the next point,
// so their graph steps; SPEEDS ease toward each value, so theirs joins the points with lines.
struct recipe_value_point_t {
    std::uint64_t row{};
    double value{};

    auto operator==(const recipe_value_point_t&) const -> bool = default;
};

struct recipe_area_t {
    recipe_id_t recipe;
    std::string name;
    sv_recipe_output_t output{sv_recipe_output_t::sv};
    sv_recipe_curve_t curve{sv_recipe_curve_t::linear};
    bool enabled{true};
    // False when the recipe cannot be sampled (a Lua expression curve, or invalid data); the area
    // is still shown, without a graph.
    bool evaluable{false};
    // Absolute rows, half-open [begin_row, end_row).
    std::uint64_t begin_row{};
    std::uint64_t end_row{};
    std::vector<recipe_value_point_t> points;
    // Past end_row when the recipe keeps its last value until something else sets the speed.
    std::uint64_t effect_end_row{};
    // "1 to 2", or the name of a curve that two values cannot describe.
    std::string summary;
    // The stack it is part of, and what it multiplies by at each of that stack's points.
    std::optional<std::size_t> stack;
    std::vector<double> factors;

    // SV and scroll values hold until the next point; SPEEDS ease between points.
    [[nodiscard]] auto is_stepped() const -> bool { return output != sv_recipe_output_t::speeds; }
    [[nodiscard]] auto keeps_value() const -> bool { return effect_end_row > end_row; }
    [[nodiscard]] auto has_effect_at(std::uint64_t row) const -> bool {
        return enabled && row >= begin_row && row < std::max(end_row, effect_end_row);
    }
    auto operator==(const recipe_area_t&) const -> bool = default;
};

// Enabled recipes of one output that overlap, directly or through each other, and what they and the
// chart's own values multiply to. A recipe on its own is a stack of one.
struct recipe_stack_t {
    sv_recipe_output_t output{sv_recipe_output_t::sv};
    std::uint64_t begin_row{};
    std::uint64_t end_row{};
    std::size_t recipe_count{};
    // Impulses add to the product, so it no longer shows the chart's own value.
    bool has_impulses{};
    // Empty when a recipe in it cannot be evaluated.
    std::vector<recipe_value_point_t> points;
    // The smallest and largest value of the result and of its recipes, with 1 inside.
    std::pair<double, double> scale{1.0, 1.0};

    [[nodiscard]] auto is_combined() const -> bool { return recipe_count > 1 && !points.empty(); }
    // The index of the point in force at `row`; nothing outside the stack.
    [[nodiscard]] auto point_at(std::uint64_t row) const -> std::optional<std::size_t>;
    auto operator==(const recipe_stack_t&) const -> bool = default;
};

struct recipe_areas_view_t {
    // In stored recipe order.
    std::vector<recipe_area_t> areas;
    // By output, then by row.
    std::vector<recipe_stack_t> stacks;
    bool truncated{false};

    [[nodiscard]] auto find(recipe_id_t recipe) const -> const recipe_area_t*;
    [[nodiscard]] auto stack_of(const recipe_area_t& area) const -> const recipe_stack_t* {
        return area.stack ? &stacks[*area.stack] : nullptr;
    }

    // One area per stored recipe whose range lies inside the chart. Sampling is read-only; nothing
    // is written to the chart. Lua recipes need their snapshots in a sv_recipe_prepared_scope_t.
    [[nodiscard]] static auto from(const chart_document_t& chart,
                                   const measure_index_t& measures, std::size_t limit)
        -> recipe_areas_view_t;
};

// A vertex of an area's graph: `x` is the value normalized to the whole area's range in [0, 1] and
// `y` the viewport pixel row.
struct recipe_graph_point_t {
    double x{};
    double y{};
};

struct recipe_graph_t {
    std::vector<recipe_graph_point_t> points;
    std::vector<std::pair<std::uint64_t, double>> kept;
    double minimum{1.0};
    double maximum{1.0};
};

// Values over rows, as an area or a stack draws them.
struct recipe_value_curve_t {
    std::span<const recipe_value_point_t> points;
    std::uint64_t begin_row{};
    std::uint64_t end_row{};
    bool is_stepped{true};
    // The values at x 0 and 1; the curve's own smallest and largest when absent.
    std::optional<std::pair<double, double>> scale;

    [[nodiscard]] static auto from(const recipe_area_t& area) -> recipe_value_curve_t;
    [[nodiscard]] static auto from(const recipe_stack_t& stack) -> recipe_value_curve_t;
    // The latest point at or before `row` when stepped, otherwise linear between the points around it.
    [[nodiscard]] auto value_at(std::uint64_t row) const -> double;
};

// The part of the curve between first_row and last_row (clipped at the window edges), normalized
// to the whole curve's values so scrolling preserves the x axis; a constant curve centers at 0.5.
// `row_to_y` maps an absolute row to viewport pixels in drawn orientation. Refills `graph`.
template <typename RowToY>
void build_recipe_graph(const recipe_value_curve_t& curve, std::uint64_t first_row,
                        std::uint64_t last_row, RowToY&& row_to_y, recipe_graph_t& graph);

template <typename RowToY>
[[nodiscard]] auto build_recipe_graph(const recipe_area_t& area, std::uint64_t first_row,
                                      std::uint64_t last_row, RowToY&& row_to_y) -> recipe_graph_t;

} // namespace wormedit::sys

#include "sys/compose/views/compose_recipe_areas.inl"
