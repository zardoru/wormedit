#include "sys/compose/views/compose_recipe_areas.h"

#include <array>
#include <catch2/catch_approx.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/catch_test_macros.hpp>
#include <source_location>

using namespace wormedit;
using namespace wormedit::sys;

namespace {

auto base_chart() -> chart_document_t {
    chart_document_t chart{.id = chart_id_t{1}, .divisions_per_standard_measure = 960};
    chart.measures = {{.id = measure_id_t{1}, .definition = {{1, 1}, meter_t{4, 4}}},
                      {.id = measure_id_t{2}, .definition = {{1, 1}, meter_t{4, 4}}}};
    return chart;
}

auto linear_recipe(std::uint64_t id, local_position_t begin, local_position_t end,
                   signed_rational_t from, signed_rational_t to) -> sv_recipe_t {
    sv_recipe_t recipe{.id = recipe_id_t{id},
                       .name = "rise",
                       .range = {begin, end},
                       .output = sv_recipe_output_t::sv,
                       .curve = sv_recipe_curve_t::linear,
                       .parameters = {.value_from = from, .value_to = to}};
    recipe.sampling.fixed_point_count = 3;
    return recipe;
}

auto project(const chart_document_t& chart, std::size_t limit = 16) -> recipe_areas_view_t {
    const auto measures = measure_index_t::from(chart);
    REQUIRE(measures.has_value());
    return recipe_areas_view_t::from(chart, measures.value(), limit);
}

auto y_of(std::uint64_t row) { return static_cast<double>(row); }

void check_area(bool value, std::source_location where = std::source_location::current()) {
    INFO("check at line " << where.line());
    CHECK(value);
}
} // namespace

TEST_CASE("recipe areas project each stored recipe with its sampled values", "[unit][sys][recipe-areas]") {
    auto chart = base_chart();
    chart.sv_recipes.push_back(linear_recipe(10, {measure_id_t{1}, 0}, {measure_id_t{2}, 0}, {1, 1}, {3, 1}));
    const auto result = project(chart);
    REQUIRE(result.areas.size() == 1);
    const auto& area = result.areas[0];
    CHECK(area.recipe == recipe_id_t{10});
    CHECK(area.evaluable);
    CHECK(area.begin_row == 0);
    CHECK(area.end_row == 960);
    REQUIRE(area.points.size() == 3);
    CHECK(area.points[0].value == Catch::Approx(1.0));
    CHECK(area.points[2].value == Catch::Approx(3.0));
    CHECK_FALSE(result.truncated);
}

TEST_CASE("a recipe ending at the chart end and a Lua expression recipe both get areas",
          "[unit][sys][recipe-areas]") {
    auto chart = base_chart();
    chart.sv_recipes.push_back(
        linear_recipe(10, {measure_id_t{2}, 0}, {measure_id_t{2}, 960}, {1, 1}, {2, 1}));
    auto expression = linear_recipe(11, {measure_id_t{1}, 0}, {measure_id_t{1}, 480}, {1, 1}, {1, 1});
    expression.curve = sv_recipe_curve_t::lua_expression;
    expression.expression_source = "return 1";
    chart.sv_recipes.push_back(expression);
    const auto result = project(chart);
    REQUIRE(result.areas.size() == 2);
    CHECK(result.areas[0].end_row == 1920);
    CHECK(result.areas[0].evaluable);
    CHECK_FALSE(result.areas[1].evaluable);
    CHECK(result.areas[1].points.empty());
    CHECK(result.areas[1].curve == sv_recipe_curve_t::lua_expression);
}

TEST_CASE("recipe areas skip invalid ranges and are bounded", "[unit][sys][recipe-areas]") {
    auto chart = base_chart();
    chart.sv_recipes.push_back(linear_recipe(10, {measure_id_t{1}, 0}, {measure_id_t{1}, 240}, {1, 1}, {2, 1}));
    chart.sv_recipes.push_back(linear_recipe(11, {measure_id_t{1}, 480}, {measure_id_t{1}, 240}, {1, 1}, {2, 1}));
    chart.sv_recipes.push_back(linear_recipe(12, {measure_id_t{1}, 500}, {measure_id_t{1}, 600}, {1, 1}, {2, 1}));
    const auto all = project(chart);
    CHECK(all.areas.size() == 2);
    CHECK(all.truncated);
    const auto cut = project(chart, 1);
    CHECK(cut.areas.size() == 1);
    CHECK(cut.truncated);
}

TEST_CASE("SV recipe graphs hold each value until the next point",
          "[unit][sys][recipe-areas]") {
    auto chart = base_chart();
    chart.sv_recipes.push_back(linear_recipe(10, {measure_id_t{1}, 0}, {measure_id_t{2}, 0}, {1, 1}, {3, 1}));
    const auto area = project(chart).areas.front();

    // Points at rows 0, 480 and 960 (1, 2, 3): the span shows 1 then 2, the end point is outside.
    const auto full = build_recipe_graph(area, 0, 960, y_of);
    CHECK(full.maximum == Catch::Approx(2.0));
    REQUIRE(full.points.size() == 4);
    // The change at row 480 is a vertical edge from the held 1 to 2.
    CHECK(full.points[1].y == full.points[2].y);
    CHECK((std::array{full.points[1].x, full.points[2].x, full.points[3].x} == std::array{0.0, 1.0, 1.0}));
    // A window inside one step stays at that step's position on the whole recipe's axis.
    CHECK(build_recipe_graph(area, 500, 900, y_of).points.front().x == full.points.back().x);
}

TEST_CASE("SPEEDS recipe graphs are continuous lines normalized to the whole recipe",
          "[unit][sys][recipe-areas]") {
    auto chart = base_chart();
    chart.sv_recipes.push_back(linear_recipe(10, {measure_id_t{1}, 0}, {measure_id_t{2}, 0}, {1, 1}, {3, 1}));
    auto area = project(chart).areas.front();
    area.output = sv_recipe_output_t::speeds;

    const auto full = build_recipe_graph(area, 0, 960, y_of);
    REQUIRE(full.points.size() == 3);
    CHECK((std::array{full.minimum, full.maximum, full.points[0].x, full.points[1].x,
                      full.points[2].x, full.points[1].y} ==
           std::array{1.0, 3.0, 0.0, 0.5, 1.0, 480.0}));

    // A window onto the second half interpolates at its edge without changing the value axis.
    const auto half = build_recipe_graph(area, 480, 960, y_of);
    REQUIRE(half.points.size() == 2);
    CHECK((std::array{half.minimum, half.maximum, half.points.front().x, half.points.back().x} ==
           std::array{full.minimum, full.maximum, full.points[1].x, full.points[2].x}));

    auto flat = area;
    for (auto& point : flat.points) point.value = 2.0;
    const auto centered = build_recipe_graph(flat, 0, 960, y_of);
    auto unevaluable = area;
    unevaluable.evaluable = false;
    CHECK((std::array{build_recipe_graph(area, 2000, 3000, y_of).points.empty(),
                      centered.points.front().x == 0.5,
                      build_recipe_graph(unevaluable, 0, 960, y_of).points.empty()} ==
           std::array{true, true, true}));
}

TEST_CASE("recipe graph value axes keep offscreen extrema while clipping both edges",
          "[unit][sys][recipe-areas]") {
    const auto output = GENERATE(sv_recipe_output_t::sv, sv_recipe_output_t::speeds);
    const auto downscroll = GENERATE(false, true);
    const recipe_area_t area{.output = output, .evaluable = true,
        .begin_row = 100, .end_row = 900,
        .points = {{100, -2.0}, {300, 1.0}, {500, 1.0}, {700, 4.0}, {900, 100.0}}};
    const auto full = build_recipe_graph(area, 0, 1000, y_of);
    // Reuse the frame workspace while scrolling into a constant section. Neither extreme
    // is visible, but its held value must stay in the same place across scroll directions.
    auto window = full;
    build_recipe_graph(recipe_value_curve_t::from(area), 350, 450, [downscroll](std::uint64_t row) {
        return downscroll ? 450.0 - static_cast<double>(row) : static_cast<double>(row) - 350.0;
    }, window);
    const auto held_x = output == sv_recipe_output_t::speeds
        ? full.points.at(1).x : full.points.at(2).x;
    REQUIRE(window.points.size() == 2);
    CHECK((std::array{window.minimum, window.maximum, window.points.front().x,
                      window.points.back().x, window.points.front().y, window.points.back().y} ==
           std::array{full.minimum, full.maximum, held_x, held_x,
                      downscroll ? 100.0 : 0.0, downscroll ? 0.0 : 100.0}));
}

TEST_CASE("recipe area projection uses postprocessed values", "[unit][sys][recipe-areas][postprocess]") {
    auto chart = base_chart();
    auto recipe = linear_recipe(10, {measure_id_t{1}, 0}, {measure_id_t{2}, 0}, {1, 1}, {3, 1});
    recipe.postprocess = {{.value = {2, 1}}};
    chart.sv_recipes.push_back(recipe);
    const auto result = project(chart);
    REQUIRE(result.areas.size() == 1);
    REQUIRE(result.areas.front().points.size() == 3);
    CHECK(result.areas.front().points.front().value == Catch::Approx(2));
    CHECK(result.areas.front().points.back().value == Catch::Approx(6));
}

TEST_CASE("overlapping recipes of one output form a stack with their product and factors",
          "[unit][sys][recipe-areas][recipe-stack]") {
    auto chart = base_chart();
    auto constant = linear_recipe(11, {measure_id_t{1}, 480}, {measure_id_t{2}, 480}, {1, 2}, {1, 2});
    constant.curve = sv_recipe_curve_t::constant;
    auto alone = linear_recipe(12, {measure_id_t{1}, 0}, {measure_id_t{2}, 0}, {1, 1}, {2, 1});
    alone.output = sv_recipe_output_t::speeds;
    chart.sv_recipes = {linear_recipe(10, {measure_id_t{1}, 0}, {measure_id_t{2}, 0}, {1, 1}, {3, 1}), constant, alone};
    const auto result = project(chart);
    REQUIRE(result.stacks.size() == 2);
    const auto* stack = result.stack_of(result.areas[0]);
    REQUIRE(stack);
    check_area(result.stack_of(result.areas[1]) == stack);
    check_area(stack->is_combined());
    check_area(stack->begin_row == 0 && stack->end_row == 1440);
    check_area(!result.stack_of(result.areas[2])->is_combined());

    // Row 600: the ramp holds 2, the constant halves it.
    const auto point = stack->point_at(600);
    REQUIRE(point);
    check_area(stack->points[*point].value == Catch::Approx(1.0));
    check_area(result.areas[0].factors[*point] == Catch::Approx(2.0));
    check_area(result.areas[1].factors[*point] == Catch::Approx(0.5));
    check_area(!stack->point_at(1500));
    check_area(stack->scale.first <= 0.5);
    check_area(stack->scale.second >= 2.0);
    check_area(result.areas[0].summary == "1 to 3" && result.areas[1].summary == "0.5");

    chart.sv_recipes[1].enabled = false;
    const auto disabled = project(chart);
    check_area(!disabled.stack_of(disabled.areas[0])->is_combined());
}

TEST_CASE("a recipe that keeps its last value has effect until the next recipe or SV event",
          "[unit][sys][recipe-areas][recipe-stack]") {
    auto chart = base_chart();
    auto kept = linear_recipe(10, {measure_id_t{1}, 0}, {measure_id_t{1}, 480}, {1, 1}, {2, 1});
    kept.after_end = sv_recipe_after_end_t::keep_last;
    chart.sv_recipes = {kept, linear_recipe(11, {measure_id_t{2}, 480}, {measure_id_t{2}, 720}, {1, 1}, {2, 1})};
    CHECK(project(chart).areas[0].effect_end_row == 1440);
    chart.scrolls.push_back({.id = object_id_t{50}, .position = {measure_id_t{2}, 0}, .multiplier = {2, 1}});
    const auto cut = project(chart);
    CHECK(cut.areas[0].effect_end_row == 960);
    CHECK((cut.areas[0].keeps_value() && cut.areas[0].has_effect_at(959) && !cut.areas[0].has_effect_at(960)));
    CHECK_FALSE(cut.areas[1].keeps_value());
}
