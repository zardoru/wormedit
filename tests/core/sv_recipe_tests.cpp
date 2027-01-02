#include "sv_recipe_test_fixture.h"
#include <wormedit/core/rational.h>
#include <wormedit/core/sv_recipe.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace wormedit;
using namespace wormedit::sv_recipe_test;

namespace {

void check_export_bake_rejection(const sv_recipe_export_bake_outcome_t& result) {
    CHECK_FALSE((result.value && result.diagnostics.empty()));
}

void check_sample_endpoint_rows(std::span<const sv_recipe_point_t> points,
                               std::uint64_t first, std::uint64_t last) {
    REQUIRE_FALSE(points.empty());
    CHECK(points.front().absolute_row == first);
    CHECK(points.back().absolute_row == last);
}

// Models one evaluation session: its counter survives cycle boundaries, while
// each new call rebuilds the session from its declared seed.
auto emit_counter_cycles(std::uint64_t seed, std::size_t& evaluations)
    -> std::vector<sv_recipe_emission_t> {
    std::vector<sv_recipe_emission_t> emissions;
    auto state = seed;
    for (std::uint64_t cycle = 0; cycle < 2; ++cycle)
        for (std::uint64_t division = 0; division < 2; ++division) {
            ++evaluations;
            emissions.push_back({.absolute_row = (cycle * 2 + division) * 240,
                                 .value = static_cast<long double>(++state)});
        }
    return emissions;
}

} // namespace

TEST_CASE("SV recipes sample built-in constant, linear, exponential, and bump curves",
          "[unit][sv-recipe]") {
    auto chart = make_recipe_chart();
    auto linear =
        make_linear_recipe(recipe_id_t{20}, measure_id_t{11}, measure_id_t{12}, {1, 1}, {3, 1});
    auto sampled = sample_sv_recipe(chart, linear);
    REQUIRE(sampled);
    REQUIRE(sampled.points.size() == 3);
    CHECK(sampled.points[0].value == Catch::Approx(1.0));
    CHECK(sampled.points[1].value == Catch::Approx(2.0));
    CHECK(sampled.points[2].value == Catch::Approx(3.0));

    linear.curve = sv_recipe_curve_t::exponential;
    linear.parameters.shape = {0, 1};
    sampled = sample_sv_recipe(chart, linear);
    REQUIRE(sampled);
    CHECK(sampled.points[1].value == Catch::Approx(2.0));

    auto constant = linear;
    constant.curve = sv_recipe_curve_t::constant;
    constant.parameters.value_from = {7, 4};
    sampled = sample_sv_recipe(chart, constant);
    REQUIRE(sampled);
    CHECK(sampled.points[0].value == Catch::Approx(1.75));
    CHECK(sampled.points[1].value == Catch::Approx(1.75));

    auto bump = linear;
    bump.curve = sv_recipe_curve_t::bump;
    bump.parameters.bump_start = {1, 4};
    bump.parameters.bump_length = {1, 2};
    bump.parameters.bump_x = {3, 1};
    bump.parameters.bump_y = {1, 1};
    bump.sampling.fixed_point_count.reset();
    bump.sampling.fixed_step_rows = 240;
    sampled = sample_sv_recipe(chart, bump);
    REQUIRE(sampled);
    CHECK(sampled.points.size() == 5);
    CHECK(sampled.points[0].value == Catch::Approx(1.0));
    CHECK(sampled.points[1].value == Catch::Approx(3.0));
    CHECK(sampled.points[2].value == Catch::Approx(3.0));
    CHECK(sampled.points[3].value == Catch::Approx(1.0));
    CHECK(sampled.points[4].value == Catch::Approx(1.0));

    bump.sampling.fixed_step_rows.reset();
    bump.sampling.fixed_point_count = 2;
    sampled = sample_sv_recipe(chart, bump);
    REQUIRE(sampled);
    REQUIRE(sampled.points.size() == 4);
    CHECK(sampled.points[1].absolute_row == 240);
    CHECK(sampled.points[1].value == Catch::Approx(3.0));
    CHECK(sampled.points[2].absolute_row == 720);
    CHECK(sampled.points[2].value == Catch::Approx(1.0));
}

TEST_CASE("SV recipes use bounded adaptive sampling and preserve exact row positions",
          "[unit][sv-recipe]") {
    auto chart = make_recipe_chart();
    auto recipe =
        make_linear_recipe(recipe_id_t{20}, measure_id_t{11}, measure_id_t{12}, {0, 1}, {1, 1});
    recipe.curve = sv_recipe_curve_t::exponential;
    recipe.parameters.shape = {8, 1};
    recipe.sampling.mode = sv_recipe_sampling_mode_t::adaptive;
    recipe.sampling.fixed_point_count.reset();
    recipe.sampling.tolerance = {1, 1000};
    recipe.sampling.max_points = 32;
    const auto sampled = sample_sv_recipe(chart, recipe);
    REQUIRE(sampled);
    CHECK(sampled.points.size() > 2);
    CHECK(sampled.points.size() <= 32);
    CHECK((sampled.points.front().position == local_position_t{measure_id_t{11}, 0}));
    CHECK((sampled.points.back().position == local_position_t{measure_id_t{12}, 0}));
    for (std::size_t i = 1; i < sampled.points.size(); ++i) {
        CHECK(sampled.points[i - 1].absolute_row < sampled.points[i].absolute_row);
    }
}

TEST_CASE("overlapping SV recipes multiply each other and the authored baseline",
          "[unit][sv-recipe]") {
    auto chart = make_recipe_chart();
    chart.scrolls.push_back(
        {.id = object_id_t{30}, .position = {measure_id_t{11}, 0}, .multiplier = {2, 1}});
    auto half =
        make_linear_recipe(recipe_id_t{20}, measure_id_t{11}, measure_id_t{12}, {1, 2}, {1, 2});
    half.name = "half";
    half.curve = sv_recipe_curve_t::constant;
    auto rise =
        make_linear_recipe(recipe_id_t{21}, measure_id_t{11}, measure_id_t{12}, {1, 1}, {2, 1});
    chart.sv_recipes = {half, rise};

    const auto compiled = compile_sv_recipes(chart, sv_recipe_output_t::sv);
    REQUIRE(compiled);
    REQUIRE(compiled.points.size() == 3);
    CHECK(compiled.points[0].value == Catch::Approx(1.0));
    CHECK(compiled.points[1].value == Catch::Approx(1.5));
    CHECK(compiled.points[2].value == Catch::Approx(2.0));
    CHECK(chart.scrolls.size() == 1);
    CHECK(chart.sv_recipes.size() == 2);

    chart.sv_recipes[0].enabled = false;
    const auto disabled = compile_sv_recipes(chart, sv_recipe_output_t::sv);
    REQUIRE(disabled);
    CHECK(disabled.points.front().value == Catch::Approx(2.0));
}

TEST_CASE("adjacent SV recipes use half-open boundary ownership", "[unit][sv-recipe]") {
    auto chart = make_recipe_chart();
    auto first =
        make_linear_recipe(recipe_id_t{20}, measure_id_t{11}, measure_id_t{12}, {2, 1}, {2, 1});
    first.curve = sv_recipe_curve_t::constant;
    auto second =
        make_linear_recipe(recipe_id_t{21}, measure_id_t{12}, measure_id_t{12}, {3, 1}, {3, 1});
    second.range.end.row = 480;
    second.curve = sv_recipe_curve_t::constant;
    chart.sv_recipes = {first, second};

    const auto compiled = compile_sv_recipes(chart, sv_recipe_output_t::sv);
    REQUIRE(compiled);
    const auto boundary =
        std::ranges::find(compiled.points, std::uint64_t{960}, &sv_recipe_point_t::absolute_row);
    REQUIRE(boundary != compiled.points.end());
    CHECK(boundary->value == Catch::Approx(3.0));
}

TEST_CASE("SPEEDS recipes retain transition settings in transient compiled points",
          "[unit][sv-recipe]") {
    auto chart = make_recipe_chart();
    auto recipe =
        make_linear_recipe(recipe_id_t{20}, measure_id_t{11}, measure_id_t{12}, {1, 1}, {2, 1});
    recipe.output = sv_recipe_output_t::speeds;
    recipe.transition_duration = rational_t{3, 2};
    recipe.transition_is_seconds = true;
    chart.sv_recipes.push_back(recipe);

    const auto compiled = compile_sv_recipes(chart, sv_recipe_output_t::speeds);
    REQUIRE(compiled);
    REQUIRE(compiled.points.size() == 3);
    CHECK((compiled.points[1].transition_duration == rational_t{3, 2}));
    CHECK(compiled.points[1].transition_is_seconds);

    chart.speeds.push_back({.id = object_id_t{31},
                            .position = {measure_id_t{11}, 0},
                            .multiplier = {2, 1},
                            .transition_beats = {1, 1}});
    const auto transitioning_baseline = compile_sv_recipes(chart, sv_recipe_output_t::speeds);
    CHECK_FALSE(transitioning_baseline);

    chart.speeds.front().position = {measure_id_t{12}, 480};
    const auto later_transition = compile_sv_recipes(chart, sv_recipe_output_t::speeds);
    CHECK(later_transition);
}

TEST_CASE("export baking materializes ordinary events only in a detached chart copy",
          "[unit][sv-recipe][export]") {
    auto chart = make_recipe_chart();
    auto recipe =
        make_linear_recipe(recipe_id_t{20}, measure_id_t{11}, measure_id_t{12}, {1, 1}, {2, 1});
    recipe.output = sv_recipe_output_t::sv;
    chart.sv_recipes.push_back(recipe);

    const auto baked = bake_sv_for_export(chart);
    require_export_bake(baked);
    REQUIRE(baked.value->sv_recipes.empty());
    REQUIRE(baked.value->scrolls.size() == 3);
    CHECK((baked.value->scrolls[0].multiplier == signed_rational_t{1, 1}));
    CHECK((baked.value->scrolls[1].multiplier == signed_rational_t{3, 2}));
    CHECK((baked.value->scrolls[2].multiplier == signed_rational_t{1, 1}));
    CHECK(chart.scrolls.empty());
    CHECK(chart.sv_recipes.size() == 1);

    auto malformed = chart;
    malformed.sv_recipes.front().range.end = {measure_id_t{11}, 0};
    const auto rejected = bake_sv_for_export(malformed);
    check_export_bake_rejection(rejected);
    CHECK_FALSE(rejected.diagnostics.empty());
}

TEST_CASE("Lua expression recipes are validated and reject sampling without a backend",
          "[unit][sv-recipe][lua]") {
    auto chart = make_recipe_chart();
    auto recipe =
        make_linear_recipe(recipe_id_t{20}, measure_id_t{11}, measure_id_t{12}, {1, 1}, {2, 1});
    recipe.curve = sv_recipe_curve_t::lua_expression;
    CHECK_FALSE(validate_sv_recipe(chart, recipe).empty());  // an expression needs source
    recipe.expression_source = "return 1 + t";
    CHECK(validate_sv_recipe(chart, recipe).empty());
    const auto sampled = sample_sv_recipe(chart, recipe);
    CHECK_FALSE(sampled);
    CHECK(sampled.diagnostics.front().code == diagnostic_code_t::unsupported_feature);
    chart.sv_recipes.push_back(recipe);
    check_export_bake_rejection(bake_sv_for_export(chart));

    auto stray = make_linear_recipe(recipe_id_t{22}, measure_id_t{11}, measure_id_t{12}, {1, 1}, {2, 1});
    stray.expression_source = "return 2";
    CHECK_FALSE(validate_sv_recipe(chart, stray).empty());  // source belongs to the expression curve
    recipe.expression_source.assign(16 * 1024 + 1, 'x');
    CHECK_FALSE(validate_sv_recipe(chart, recipe).empty());
}

TEST_CASE("SV recipes reject malformed UTF-8 and NUL-bearing bounded text", "[unit][sv-recipe]") {
    const auto chart = make_recipe_chart();
    auto recipe = make_linear_recipe(recipe_id_t{20}, measure_id_t{11}, measure_id_t{12}, {1, 1}, {2, 1});
    recipe.name = "\xc0\x80";
    CHECK_FALSE(validate_sv_recipe(chart, recipe).empty());
    recipe.name = std::string{"a\0b", 3};
    CHECK_FALSE(validate_sv_recipe(chart, recipe).empty());
    recipe.name = "expression";
    recipe.curve = sv_recipe_curve_t::lua_expression;
    recipe.expression_source = "return 1 -- \xc0\x80";
    CHECK_FALSE(validate_sv_recipe(chart, recipe).empty());
}

TEST_CASE("SV shared samples retain tolerance and strict legacy warning rejection", "[unit][sv-recipe][results]") {
    sv_recipe_sample_outcome_t samples{.value = {.tolerance_met = false},
        .diagnostics = {{.severity = diagnostic_severity_t::warning,
            .code = diagnostic_code_t::unsupported_feature, .message = "warning"}}};
    CHECK(samples.ok());
    const auto sampled = sv_recipe_sample_result_t::from(std::move(samples));
    CHECK_FALSE(sampled);
    CHECK_FALSE(sampled.tolerance_met);
}

TEST_CASE("SV shared compilation retains output and strict legacy warning rejection", "[unit][sv-recipe][results]") {
    sv_recipe_compilation_outcome_t compilation{.value = {.output = sv_recipe_output_t::speeds},
        .diagnostics = {{.severity = diagnostic_severity_t::warning,
            .code = diagnostic_code_t::unsupported_feature, .message = "warning"}}};
    CHECK(compilation.ok());
    auto compiled = sv_recipe_compilation_t::from(std::move(compilation));
    CHECK_FALSE(compiled);
    const auto restored = std::move(compiled).into_outcome();
    CHECK(restored.ok());
    CHECK(restored.value.output == sv_recipe_output_t::speeds);
}

TEST_CASE("SV shared export bake retains chart and strict legacy warning rejection", "[unit][sv-recipe][results]") {
    sv_recipe_export_bake_outcome_t bake{.value = make_recipe_chart(),
        .diagnostics = {{.severity = diagnostic_severity_t::warning,
            .code = diagnostic_code_t::unsupported_feature, .message = "warning"}}};
    CHECK(bake.ok());
    const auto baked = std::move(bake);
    check_export_bake_rejection(baked);
    CHECK(baked.value.has_value());
}

TEST_CASE("SV primary sample factory retains exact curve points", "[unit][sv-recipe][results]") {
    const auto chart = make_recipe_chart();
    const auto recipe = make_linear_recipe(recipe_id_t{20}, measure_id_t{11}, measure_id_t{12}, {1, 1}, {3, 1});
    const auto samples = sv_recipe_samples_t::from(chart, recipe);
    REQUIRE(samples.ok());
    REQUIRE(samples.value.points.size() == 3);
    CHECK(samples.value.points[1].value == Catch::Approx(2.0));
}

TEST_CASE("SV primary compilation factory retains the output family", "[unit][sv-recipe][results]") {
    const auto compilation = sv_recipe_compiled_output_t::from(make_recipe_chart(), sv_recipe_output_t::sv);
    REQUIRE(compilation.ok());
    CHECK(compilation.value.output == sv_recipe_output_t::sv);
}

TEST_CASE("SV primary bake factory publishes a chart without recipes", "[unit][sv-recipe][results]") {
    const auto bake = bake_sv_for_export(make_recipe_chart());
    REQUIRE(bake.ok());
    REQUIRE(bake.value.has_value());
    CHECK(bake.value->sv_recipes.empty());
}

TEST_CASE("SV composition preserves exact off-grid values and authored baseline boundaries",
          "[unit][sv-recipe][prepared-characterization]") {
    auto chart = make_recipe_chart();
    chart.scrolls = {{.id = object_id_t{30}, .position = {measure_id_t{11}, 0},
                      .multiplier = {2, 1}},
                     {.id = object_id_t{31}, .position = {measure_id_t{11}, 137},
                      .multiplier = {3, 2}}};
    auto rise = make_linear_recipe(recipe_id_t{20}, measure_id_t{11}, measure_id_t{12},
                                   {1, 3}, {7, 3});
    auto inner = make_constant_recipe(recipe_id_t{21}, measure_id_t{11}, measure_id_t{12}, {2, 1});
    inner.range = {{measure_id_t{11}, 240}, {measure_id_t{11}, 720}};
    chart.sv_recipes = {rise, inner};
    const auto compiled = compile_sv_recipes(chart, sv_recipe_output_t::sv);
    REQUIRE(compiled);
    const std::array<std::uint64_t, 6> expected_rows{0, 137, 240, 480, 720, 960};
    REQUIRE(compiled.points.size() == expected_rows.size());
    for (std::size_t i = 0; i < expected_rows.size(); ++i) {
        const auto row = expected_rows[i];
        const auto baseline = row < 137 ? 2.0L : 1.5L;
        const auto value = row >= 960 ? baseline : baseline *
            (1.0L / 3.0L + (7.0L / 3.0L - 1.0L / 3.0L) * row / 960.0L) *
            (row >= 240 && row < 720 ? 2.0L : 1.0L);
        check_recipe_point(compiled.points[i], row, value);
    }
}

TEST_CASE("SV adaptive point-cap exhaustion retains samples without a diagnostic",
          "[unit][sv-recipe][prepared-characterization]") {
    auto chart = make_recipe_chart();
    auto recipe = make_linear_recipe(recipe_id_t{20}, measure_id_t{11}, measure_id_t{12},
                                      {1, 1}, {4, 1});
    recipe.curve = sv_recipe_curve_t::exponential;
    recipe.parameters.shape = {8, 1};
    recipe.sampling = {.mode = sv_recipe_sampling_mode_t::adaptive,
        .fixed_point_count = std::nullopt, .tolerance = {1, 1'000'000}, .max_points = 2};
    const auto sampled = sv_recipe_samples_t::from(chart, recipe);
    REQUIRE(sampled.diagnostics.empty());
    CHECK_FALSE(sampled.value.tolerance_met);
    REQUIRE(sampled.value.points.size() == 2);
    check_sample_endpoint_rows(sampled.value.points, 0, 960);
    const auto prepared = sv_recipe_prepared_t::from(chart, recipe);
    CHECK(prepared.value.samples() == sampled.value);
    chart.sv_recipes = {recipe};
    const auto compiled = compile_sv_recipes(chart, sv_recipe_output_t::sv);
    REQUIRE(compiled);
    CHECK(compiled.points.size() == 2);
}

TEST_CASE("prepared SV builtin samples retain exact off-grid values",
          "[unit][sv-recipe][prepared]") {
    const auto chart = make_recipe_chart();
    auto recipe = make_linear_recipe(recipe_id_t{20}, measure_id_t{11}, measure_id_t{12},
                                     {1, 3}, {7, 3});
    const auto prepared = sv_recipe_prepared_t::from(chart, recipe);
    const auto sampled = sv_recipe_samples_t::from(chart, recipe);
    REQUIRE(prepared.diagnostics.empty());
    CHECK(prepared.value.samples() == sampled.value);
    const auto expected = 1.0L / 3.0L + (7.0L / 3.0L - 1.0L / 3.0L) * (137.0L / 960.0L);
    CHECK(prepared.value.value_at(137) == expected);
    CHECK_FALSE(prepared.value.value_at(960));
}

TEST_CASE("prepared emission queries hold the previous value without advancing a session",
          "[unit][sv-recipe][prepared]") {
    const auto i = GENERATE(0, 1, 2, 3);
    const std::array<std::uint64_t, 4> rows{0, 239, 480, 959};
    const std::array<long double, 4> expected{11, 11, 13, 14};
    const auto chart = make_recipe_chart();
    const auto recipe = make_constant_recipe(recipe_id_t{20}, measure_id_t{11}, measure_id_t{12}, {1, 1});
    std::size_t evaluations{};
    const auto emissions = emit_counter_cycles(10, evaluations);
    const auto prepared = sv_recipe_prepared_t::from_emissions(chart, recipe, emissions);
    REQUIRE(prepared.diagnostics.empty());
    CHECK(prepared.value.value_at(rows[i]) == expected[i]);
    CHECK_FALSE(prepared.value.value_at(960));
    CHECK(evaluations == 4);
}

TEST_CASE("SV composition consumes materialized emissions at authored and overlapping recipe rows",
          "[unit][sv-recipe][prepared]") {
    const auto i = GENERATE(0, 1, 2, 3, 4);
    const std::array<std::uint64_t, 5> rows{137, 300, 420, 480, 540};
    const std::array<long double, 5> expected{22, 72, 72, 78, 26};
    auto chart = make_recipe_chart();
    chart.scrolls = {{.id = object_id_t{30}, .position = {measure_id_t{11}, 137},
                      .multiplier = {2, 1}}};
    const auto recipe = make_constant_recipe(recipe_id_t{20}, measure_id_t{11}, measure_id_t{12}, {1, 1});
    auto overlap = make_constant_recipe(recipe_id_t{21}, measure_id_t{11}, measure_id_t{12}, {3, 1});
    overlap.range = {{measure_id_t{11}, 300}, {measure_id_t{11}, 540}};
    std::size_t evaluations{};
    const auto emissions = emit_counter_cycles(10, evaluations);
    const auto prepared = sv_recipe_prepared_t::from_emissions(chart, recipe, emissions);
    const auto other = sv_recipe_prepared_t::from(chart, overlap);
    REQUIRE(prepared.diagnostics.empty());
    REQUIRE(other.diagnostics.empty());
    const std::array inputs{prepared.value, other.value};
    const auto compiled = sv_recipe_compiled_output_t::from(chart, sv_recipe_output_t::sv, inputs);
    REQUIRE(compiled.diagnostics.empty());
    const auto found = std::ranges::find(compiled.value.points, rows[i], &sv_recipe_point_t::absolute_row);
    REQUIRE(found != compiled.value.points.end());
    check_recipe_point(*found, rows[i], expected[i]);
    CHECK(evaluations == 4);
}

TEST_CASE("rebuilding prepared emission sessions starts fresh from the seed",
          "[unit][sv-recipe][prepared]") {
    const auto chart = make_recipe_chart();
    const auto recipe = make_constant_recipe(recipe_id_t{20}, measure_id_t{11}, measure_id_t{12}, {1, 1});
    std::size_t first_calls{}, second_calls{};
    const auto first = sv_recipe_prepared_t::from_emissions(chart, recipe, emit_counter_cycles(10, first_calls));
    const auto replay = sv_recipe_prepared_t::from_emissions(chart, recipe, emit_counter_cycles(10, second_calls));
    REQUIRE(first.diagnostics.empty());
    REQUIRE(replay.diagnostics.empty());
    CHECK(first.value == replay.value);
    CHECK(first_calls == 4);
    CHECK(second_calls == 4);
}

TEST_CASE("prepared emissions preserve chart-end inspection without evaluating the sentinel",
          "[unit][sv-recipe][prepared]") {
    const auto chart = make_recipe_chart();
    auto recipe = make_constant_recipe(recipe_id_t{20}, measure_id_t{11}, measure_id_t{12}, {1, 1});
    recipe.range.end = {measure_id_t{12}, 960};
    const std::array emissions{sv_recipe_emission_t{0, 3}, sv_recipe_emission_t{960, 5},
                               sv_recipe_emission_t{1920, 99}};
    const auto prepared = sv_recipe_prepared_t::from_emissions(chart, recipe, emissions);
    REQUIRE(prepared.diagnostics.empty());
    check_recipe_point(prepared.value.samples().points.back(), 1919, 5);
    CHECK_FALSE(prepared.value.value_at(1920));
}

TEST_CASE("prepared SV emission batches reject invalid coverage ordering values and capacity",
          "[unit][sv-recipe][prepared]") {
    const auto scenario = GENERATE(0, 1, 2, 3, 4, 5, 6, 7);
    const auto chart = make_recipe_chart();
    auto recipe = make_constant_recipe(recipe_id_t{20}, measure_id_t{11}, measure_id_t{12}, {1, 1});
    std::vector<sv_recipe_emission_t> emissions{{0, 1}, {480, 2}};
    auto code = diagnostic_code_t::row_out_of_range;
    switch (scenario) {
    case 0: emissions.clear(); code = diagnostic_code_t::invalid_resolution; break;
    case 1: emissions.back().absolute_row = 0; break;
    case 2: emissions.front().absolute_row = 240; break;
    case 3: emissions.back().absolute_row = 961; break;
    case 4: emissions.back().value = std::numeric_limits<long double>::infinity();
            code = diagnostic_code_t::invalid_rational; break;
    case 5: emissions.resize(maximum_sv_recipe_sample_points + 1);
            code = diagnostic_code_t::invalid_resolution; break;
    case 6: recipe.output = sv_recipe_output_t::speeds;
            recipe.transition_duration = rational_t{}; recipe.transition_is_seconds = false;
            emissions.back().value = -1; code = diagnostic_code_t::invalid_rational; break;
    case 7: std::ranges::reverse(emissions); break;
    }
    const auto prepared = sv_recipe_prepared_t::from_emissions(chart, recipe, emissions);
    REQUIRE_FALSE(prepared.diagnostics.empty());
    CHECK(prepared.diagnostics.front().code == code);
    CHECK_FALSE(prepared.value.value_at(0));
}

TEST_CASE("prepared SV composition rejects a different geometry or output family",
          "[unit][sv-recipe][prepared]") {
    const auto scenario = GENERATE(0, 1, 2);
    auto chart = make_recipe_chart();
    const auto recipe = make_constant_recipe(recipe_id_t{20}, measure_id_t{11}, measure_id_t{12}, {1, 1});
    const auto prepared = sv_recipe_prepared_t::from(chart, recipe);
    REQUIRE(prepared.diagnostics.empty());
    if (scenario == 0) chart.id = chart_id_t{99};
    if (scenario == 1) chart.measures.front().definition = {{3, 2}, meter_t{6, 4}};
    const auto output = scenario == 2 ? sv_recipe_output_t::speeds : sv_recipe_output_t::sv;
    const auto compiled = sv_recipe_compiled_output_t::from(chart, output, std::span{&prepared.value, 1});
    REQUIRE_FALSE(compiled.diagnostics.empty());
    CHECK(compiled.diagnostics.front().code == diagnostic_code_t::invalid_binding);
    CHECK(compiled.value.points.empty());
}

TEST_CASE("prepared emissions accept evaluated script data while raw Lua sampling remains unsupported",
          "[unit][sv-recipe][prepared]") {
    const auto chart = make_recipe_chart();
    auto recipe = make_constant_recipe(recipe_id_t{20}, measure_id_t{11}, measure_id_t{12}, {1, 1});
    recipe.curve = sv_recipe_curve_t::lua_expression;
    recipe.expression_source = "return function(p) return p end";
    const auto raw = sv_recipe_samples_t::from(chart, recipe);
    REQUIRE_FALSE(raw.diagnostics.empty());
    CHECK(raw.diagnostics.front().code == diagnostic_code_t::unsupported_feature);
    const std::array emissions{sv_recipe_emission_t{0, 7}, sv_recipe_emission_t{480, 9}};
    const auto prepared = sv_recipe_prepared_t::from_emissions(chart, recipe, emissions);
    REQUIRE(prepared.diagnostics.empty());
    CHECK(prepared.value.value_at(137) == 7.0L);
    CHECK(prepared.value.value_at(700) == 9.0L);
}

TEST_CASE("SV postprocess normalizes the emitted batch and retains raw inspection", "[core][sv-recipe][postprocess]") {
    auto chart = make_recipe_chart();
    auto recipe = make_linear_recipe(recipe_id_t{20}, measure_id_t{11}, measure_id_t{12}, {3, 4}, {2, 1});
    recipe.postprocess.push_back({.kind = sv_recipe_postprocess_kind_t::normalize});
    const auto prepared = sv_recipe_prepared_t::from(chart, recipe);
    REQUIRE(prepared.ok());
    CHECK(prepared.value.raw_samples().points.front().value == Catch::Approx(0.75));
    const auto& points = prepared.value.samples().points;
    long double area{};
    for (std::size_t i = 1; i < points.size(); ++i)
        area += points[i - 1].value * (points[i].absolute_row - points[i - 1].absolute_row);
    CHECK(static_cast<double>(area / chart.divisions_per_standard_measure) == Catch::Approx(1.0));
}

namespace {

void check_processed_value(const diagnosed_t<sv_recipe_prepared_t>& prepared, std::uint64_t row, double expected) {
    REQUIRE(prepared.ok());
    const auto value = prepared.value.value_at(row);
    REQUIRE(value);
    CHECK(static_cast<double>(*value) == Catch::Approx(expected));
}

void check_postprocess_denominator_rejection(const diagnosed_t<sv_recipe_prepared_t>& prepared) {
    REQUIRE_FALSE(prepared.ok());
    REQUIRE_FALSE(prepared.diagnostics.empty());
    CHECK(prepared.diagnostics.front().code == diagnostic_code_t::invalid_rational);
}

void check_processed_export(const chart_document_t& chart, const sv_recipe_compilation_t& compiled) {
    const auto baked = bake_sv_for_export(chart);
    REQUIRE(baked.value);
    REQUIRE(baked.value->scrolls.size() == compiled.points.size());
    for (std::size_t i = 0; i < compiled.points.size(); ++i)
        CHECK(static_cast<double>(to_long_double(baked.value->scrolls[i].multiplier)) == Catch::Approx(compiled.points[i].value));
}

} // namespace

TEST_CASE("SV postprocess balances finite bumps and rejects zero denominators", "[core][sv-recipe][postprocess]") {
    const auto chart = make_recipe_chart();
    auto recipe = make_constant_recipe(recipe_id_t{20}, measure_id_t{11}, measure_id_t{12}, {0, 1});
    SECTION("balanced bump") {
        recipe.curve = sv_recipe_curve_t::bump;
        recipe.parameters.bump_length = {1, 4};
        recipe.parameters.bump_x = {2, 1};
        recipe.postprocess.push_back({.kind = sv_recipe_postprocess_kind_t::balance_bump});
        const auto prepared = sv_recipe_prepared_t::from(chart, recipe);
        check_processed_value(prepared, chart.divisions_per_standard_measure / 2, 2.0 / 3);
        check_processed_value(prepared, 0, 2);
    }
    SECTION("zero denominator") {
        recipe.postprocess.push_back({.kind = sv_recipe_postprocess_kind_t::normalize});
        const auto prepared = sv_recipe_prepared_t::from(chart, recipe);
        check_postprocess_denominator_rejection(prepared);
    }
}

TEST_CASE("SV postprocess order and weighted distance use the emitted step semantics", "[core][sv-recipe][postprocess]") {
    auto chart = make_recipe_chart();
    auto recipe = make_constant_recipe(recipe_id_t{20}, measure_id_t{11}, measure_id_t{12}, {2, 1});
    recipe.postprocess = {{.kind = sv_recipe_postprocess_kind_t::normalize},
        {.kind = sv_recipe_postprocess_kind_t::multiply, .value = {3, 1}}};
    SECTION("normalize then multiply") {
        const auto prepared = sv_recipe_prepared_t::from(chart, recipe);
        check_processed_value(prepared, 0, 3);
    }
    SECTION("multiply then normalize") {
        std::ranges::reverse(recipe.postprocess);
        const auto prepared = sv_recipe_prepared_t::from(chart, recipe);
        check_processed_value(prepared, 0, 1);
    }
    SECTION("distance with a signed varying baseline") {
        chart.scrolls = {{.id = object_id_t{30}, .position = {measure_id_t{11}, 0}, .multiplier = {-1, 1}},
            {.id = object_id_t{31}, .position = {measure_id_t{11}, chart.divisions_per_standard_measure / 2}, .multiplier = {3, 1}}};
        recipe.postprocess = {{.kind = sv_recipe_postprocess_kind_t::normalize, .mode = sv_recipe_normalization_t::preserve_distance}};
        const auto prepared = sv_recipe_prepared_t::from(chart, recipe);
        check_processed_value(prepared, 0, 1);
    }
}

TEST_CASE("SV postprocess rejects target-forbidden outputs and bounded invalid stages", "[core][sv-recipe][postprocess]") {
    const auto chart = make_recipe_chart();
    auto recipe = make_constant_recipe(recipe_id_t{20}, measure_id_t{11}, measure_id_t{12}, {2, 1});
    SECTION("negative speed") {
        recipe.output = sv_recipe_output_t::speeds;
        recipe.postprocess = {{.value = {-1, 1}}};
    }
    SECTION("invalid stage enum") { recipe.postprocess = {{.kind = static_cast<sv_recipe_postprocess_kind_t>(99)}}; }
    SECTION("zero rational denominator") { recipe.postprocess = {{.value = {1, 0}}}; }
    SECTION("stage cap") { recipe.postprocess.resize(maximum_sv_recipe_postprocess_stages + 1); }
    const auto prepared = sv_recipe_prepared_t::from(chart, recipe);
    CHECK_FALSE(prepared.ok());
    CHECK_FALSE(prepared.diagnostics.empty());
    CHECK(prepared.value.samples().points.empty());
}

TEST_CASE("SV processed draft composition and export use the same completed batch", "[core][sv-recipe][postprocess]") {
    auto history = document_history_t::from(make_recipe_song());
    auto recipe = make_linear_recipe(recipe_id_t{20}, measure_id_t{11}, measure_id_t{12}, {3, 4}, {2, 1});
    recipe.postprocess = {{.kind = sv_recipe_postprocess_kind_t::normalize}};
    auto proposal = sv_recipe_draft_t::propose(history, chart_id_t{10}, recipe);
    REQUIRE(proposal.value);
    const auto preview = preview_sv_recipe_draft(history, *proposal.value);
    REQUIRE(preview);
    REQUIRE(apply_proposal(history, *proposal.value));
    const auto& chart = history.document.charts.front();
    const auto compiled = compile_sv_recipes(chart, sv_recipe_output_t::sv);
    REQUIRE(compiled);
    CHECK(compiled.points == preview.effective_output.points);
    check_processed_export(chart, compiled);
}

TEST_CASE("SV normalization weighs emitted values by authored baseline intervals", "[core][sv-recipe][postprocess]") {
    auto chart = make_recipe_chart();
    auto recipe = make_constant_recipe(recipe_id_t{20}, measure_id_t{11}, measure_id_t{12}, {1, 1});
    const auto middle = chart.divisions_per_standard_measure / 2;
    chart.scrolls = {{.id = object_id_t{30}, .position = {measure_id_t{11}, middle}, .multiplier = {3, 1}}};
    recipe.postprocess = {{.kind = sv_recipe_postprocess_kind_t::normalize}};
    const std::array emissions{sv_recipe_emission_t{.absolute_row = 0, .value = 2},
        sv_recipe_emission_t{.absolute_row = middle, .value = 4}};
    const auto prepared = sv_recipe_prepared_t::from_emissions(chart, recipe, emissions);
    REQUIRE(prepared.ok());
    CHECK(static_cast<double>(*prepared.value.value_at(0)) == Catch::Approx(4.0 / 7));
    CHECK(static_cast<double>(*prepared.value.value_at(middle)) == Catch::Approx(8.0 / 7));
    CHECK(prepared.value.raw_samples().points.front().value == Catch::Approx(2));
}

TEST_CASE("SV bump balancing can solve X against a varying authored baseline", "[core][sv-recipe][postprocess]") {
    auto chart = make_recipe_chart();
    auto recipe = make_constant_recipe(recipe_id_t{20}, measure_id_t{11}, measure_id_t{12}, {1, 1});
    recipe.curve = sv_recipe_curve_t::bump;
    recipe.parameters.bump_length = {1, 4};
    recipe.parameters.bump_y = {1, 2};
    chart.scrolls = {{.id = object_id_t{30}, .position = {measure_id_t{11}, 0}, .multiplier = {2, 1}},
        {.id = object_id_t{31}, .position = {measure_id_t{11}, chart.divisions_per_standard_measure / 4}, .multiplier = {1, 1}}};
    recipe.postprocess = {{.kind = sv_recipe_postprocess_kind_t::balance_bump, .solve = sv_recipe_bump_solve_t::x}};
    const auto prepared = sv_recipe_prepared_t::from(chart, recipe);
    check_processed_value(prepared, 0, 1.75);
    check_processed_value(prepared, chart.divisions_per_standard_measure / 2, 0.5);
}

TEST_CASE("Prepared emitted postprocess is consumed once by composition", "[core][sv-recipe][postprocess]") {
    const auto chart = make_recipe_chart();
    auto recipe = make_constant_recipe(recipe_id_t{20}, measure_id_t{11}, measure_id_t{12}, {1, 1});
    recipe.postprocess = {{.value = {2, 1}}};
    const std::array emissions{sv_recipe_emission_t{.absolute_row = 0, .value = 3}};
    const auto prepared = sv_recipe_prepared_t::from_emissions(chart, recipe, emissions);
    check_processed_value(prepared, 0, 6);
    const std::array batch{prepared.value};
    const auto compiled = sv_recipe_compiled_output_t::from(chart, sv_recipe_output_t::sv, batch);
    REQUIRE(compiled.ok());
    REQUIRE_FALSE(compiled.value.points.empty());
    CHECK(compiled.value.points.front().value == Catch::Approx(6));
}
