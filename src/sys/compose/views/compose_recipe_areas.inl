#pragma once

#include <algorithm>
#include <tuple>
#include <utility>

namespace wormedit::sys {

namespace recipe_area_detail {

// The window edges plus every sampled point strictly inside; a stepped graph also keeps the held
// value at each point's row so the change draws as a vertical edge.
inline void keep_window_points(const recipe_value_curve_t& curve, std::uint64_t begin, std::uint64_t end,
                               std::vector<std::pair<std::uint64_t, double>>& kept) {
    kept.clear();
    kept.emplace_back(begin, curve.value_at(begin));
    for (const auto& point : curve.points) {
        if (point.row <= begin || point.row >= end) continue;
        if (curve.is_stepped) kept.emplace_back(point.row, kept.back().second);
        kept.emplace_back(point.row, point.value);
    }
    kept.emplace_back(end, curve.value_at(curve.is_stepped && end > begin ? end - 1 : end));
}

// Uses the same endpoint policy as the drawing. Clipping to the viewport must not stretch the
// remaining curve across the lane.
inline auto value_scale(const recipe_value_curve_t& curve,
                        std::vector<std::pair<std::uint64_t, double>>& kept) -> std::pair<double, double> {
    if (curve.scale) return *curve.scale;
    keep_window_points(curve, curve.begin_row, curve.end_row, kept);
    const auto [low, high] = std::ranges::minmax_element(kept, {}, &std::pair<std::uint64_t, double>::second);
    return {low->second, high->second};
}

} // namespace recipe_area_detail

template <typename RowToY>
void build_recipe_graph(const recipe_value_curve_t& curve, std::uint64_t first_row, std::uint64_t last_row,
                        RowToY&& row_to_y, recipe_graph_t& graph) {
    graph.points.clear();
    graph.minimum = graph.maximum = 1.0;
    const auto begin = std::max(first_row, curve.begin_row);
    const auto end = std::min(last_row, curve.end_row);
    if (curve.points.empty() || end <= begin) return;
    std::tie(graph.minimum, graph.maximum) = recipe_area_detail::value_scale(curve, graph.kept);
    const auto span = graph.maximum - graph.minimum;
    recipe_area_detail::keep_window_points(curve, begin, end, graph.kept);
    for (const auto& [row, value] : graph.kept)
        graph.points.push_back({span > 0.0 ? std::clamp((value - graph.minimum) / span, 0.0, 1.0) : 0.5,
                                row_to_y(row)});
}

template <typename RowToY>
auto build_recipe_graph(const recipe_area_t& area, std::uint64_t first_row, std::uint64_t last_row,
                        RowToY&& row_to_y) -> recipe_graph_t {
    recipe_graph_t graph;
    build_recipe_graph(recipe_value_curve_t::from(area), first_row, last_row,
                       std::forward<RowToY>(row_to_y), graph);
    return graph;
}

} // namespace wormedit::sys
