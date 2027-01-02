#pragma once

// Shared by the SV recipe test files. Keep it to fixtures and predicates.

#include <wormedit/core/sv_recipe.h>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>

namespace wormedit::sv_recipe_test {

inline void require_export_bake(const sv_recipe_export_bake_outcome_t& result) {
    REQUIRE(result.value);
    REQUIRE(result.diagnostics.empty());
}

inline auto make_recipe_chart() -> chart_document_t {
    return {
        .id = chart_id_t{10},
        .measures = {{.id = measure_id_t{11}}, {.id = measure_id_t{12}}},
    };
}

inline auto make_linear_recipe(recipe_id_t id, measure_id_t first, measure_id_t second,
                        signed_rational_t from, signed_rational_t to) -> sv_recipe_t {
    auto recipe = sv_recipe_t{
        .id = id,
        .name = "rise",
        .range = {{first, 0}, {second, 0}},
        .output = sv_recipe_output_t::sv,
        .curve = sv_recipe_curve_t::linear,
        .parameters = {.value_from = from, .value_to = to},
    };
    recipe.sampling.fixed_point_count = 3;
    return recipe;
}

inline auto make_constant_recipe(recipe_id_t id, measure_id_t first, measure_id_t second,
                          signed_rational_t value) -> sv_recipe_t {
    auto recipe = make_linear_recipe(id, first, second, value, value);
    recipe.name = "constant";
    recipe.curve = sv_recipe_curve_t::constant;
    return recipe;
}

inline auto make_recipe_song() -> song_document_t {
    song_document_t song{.id = song_id_t{1}};
    song.charts.push_back(make_recipe_chart());
    return song;
}

inline void check_recipe_point(const sv_recipe_point_t& point, std::uint64_t row, long double value) {
    CHECK(point.absolute_row == row);
    CHECK(point.value == static_cast<double>(value));
}

} // namespace wormedit::sv_recipe_test
