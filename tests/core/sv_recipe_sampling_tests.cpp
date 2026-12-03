#include <wormedit/core/sv_recipe.h>

#include <catch2/catch_test_macros.hpp>

#include <string>

namespace {
using namespace wormedit;
auto make_sampling_chart() -> chart_document_t {
    return {.id = chart_id_t{10}, .divisions_per_standard_measure = 192,
        .measures = {{.id = measure_id_t{11}}, {.id = measure_id_t{12}}}};
}
auto make_counted_recipe(std::uint32_t count) -> sv_recipe_t {
    sv_recipe_t recipe{.id = recipe_id_t{20}, .name = "Ramp",
        .range = {{measure_id_t{11}, 0}, {measure_id_t{12}, 0}}, .curve = sv_recipe_curve_t::linear};
    recipe.sampling.fixed_point_count = count;
    return recipe;
}
auto first_message(std::uint32_t count) -> std::string {
    const auto diagnostics = validate_sv_recipe(make_sampling_chart(), make_counted_recipe(count));
    return diagnostics.empty() ? std::string{} : diagnostics.front().message;
}
} // namespace

TEST_CASE("an uneven SV point count names the nearest counts that fit", "[unit][sv-recipe]") {
    // 192 rows: 7 points step 32 rows and 9 points step 24, but 8 points cannot step evenly.
    CHECK(first_message(7).empty());
    CHECK(first_message(8) ==
          "8 points cannot be spaced evenly across this range. Try 7 or 9 points, or set Points to Grid.");
    CHECK(first_message(1) == "Count must be between 2 and 4096 points.");
}
