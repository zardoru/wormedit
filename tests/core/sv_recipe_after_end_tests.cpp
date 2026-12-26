#include <wormedit/core/command.h>
#include <wormedit/core/sv_recipe.h>
#include <wormedit/formats/native_project.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <map>
#include <string>
#include <vector>
#include <source_location>

using namespace wormedit;

namespace {
constexpr std::uint64_t measure_rows = 960;

auto at(std::uint64_t row) -> local_position_t {
    return {measure_id_t{1 + row / measure_rows}, row % measure_rows};
}

auto empty_chart() -> chart_document_t {
    chart_document_t chart{.id = chart_id_t{10}, .divisions_per_standard_measure = measure_rows};
    for (std::uint64_t id = 1; id <= 4; ++id)
        chart.measures.push_back({.id = measure_id_t{id}, .definition = {{1, 1}, meter_t{4, 4}}});
    return chart;
}

auto ramp(std::uint64_t id, std::uint64_t begin, std::uint64_t end, signed_rational_t from, signed_rational_t to)
    -> sv_recipe_t {
    sv_recipe_t recipe{.id = recipe_id_t{id}, .name = "ramp", .range = {at(begin), at(end)},
                       .parameters = {.value_from = from, .value_to = to}};
    recipe.sampling.fixed_point_count = 3;
    return recipe;
}

auto kept(sv_recipe_t recipe) -> sv_recipe_t {
    recipe.after_end = sv_recipe_after_end_t::keep_last;
    return recipe;
}

// The speed at a row once every recipe is written as events, as an export has it.
auto exported_speed(const chart_document_t& chart, std::uint64_t row) -> double {
    const auto baked = bake_sv_recipes_for_export(chart);
    INFO((baked.diagnostics.empty() ? "no diagnostic" : baked.diagnostics.front().message));
    REQUIRE(baked.value);
    std::map<std::uint64_t, double> events;
    for (const auto& event : baked.value->scrolls) {
        const auto event_row = (event.position.measure.value - 1) * measure_rows + event.position.row;
        REQUIRE(events.emplace(event_row, static_cast<double>(event.multiplier.numerator) /
                                              static_cast<double>(event.multiplier.denominator)).second);
    }
    const auto after = events.upper_bound(row);
    return after == events.begin() ? 1.0 : std::prev(after)->second;
}

auto history_with(chart_document_t chart) -> document_history_t {
    song_document_t song{.id = song_id_t{1}};
    song.charts.push_back(std::move(chart));
    return document_history_t{.document = std::move(song)};
}
void check_recipe(bool value, std::source_location where = std::source_location::current()) {
    INFO("check at line " << where.line());
    CHECK(value);
}
} // namespace

TEST_CASE("a recipe returns to the chart's own SV unless it keeps its last value", "[sv-recipe][after-end]") {
    auto chart = empty_chart();
    chart.sv_recipes = {ramp(20, 0, 960, {1, 1}, {2, 1})};
    CHECK(exported_speed(chart, 959) == Catch::Approx(1.5));
    CHECK(exported_speed(chart, 960) == Catch::Approx(1));
    chart.sv_recipes = {kept(chart.sv_recipes.front())};
    CHECK(exported_speed(chart, 960) == Catch::Approx(2));
    CHECK(exported_speed(chart, 3839) == Catch::Approx(2));
}

TEST_CASE("a kept value ends at the next recipe or SV event", "[sv-recipe][after-end]") {
    auto chart = empty_chart();
    chart.sv_recipes = {kept(ramp(20, 0, 960, {1, 1}, {2, 1})), ramp(21, 1920, 2880, {1, 2}, {1, 2})};
    CHECK(exported_speed(chart, 1919) == Catch::Approx(2));
    CHECK(exported_speed(chart, 1920) == Catch::Approx(0.5));
    CHECK(exported_speed(chart, 2880) == Catch::Approx(1));

    chart.scrolls = {{.id = object_id_t{30}, .position = at(1440), .multiplier = {3, 1}}};
    CHECK(exported_speed(chart, 1439) == Catch::Approx(2));
    CHECK(exported_speed(chart, 1440) == Catch::Approx(3));
    CHECK(exported_speed(chart, 1920) == Catch::Approx(1.5));
}

TEST_CASE("a recipe that is off or writes Speeds does not end a kept SV value", "[sv-recipe][after-end]") {
    auto chart = empty_chart();
    auto off = ramp(21, 1920, 2880, {1, 2}, {1, 2});
    off.enabled = false;
    auto speeds = ramp(22, 1440, 1920, {1, 2}, {1, 2});
    speeds.output = sv_recipe_output_t::speeds;
    speeds.transition_duration = rational_t{0, 1};
    speeds.transition_is_seconds = false;
    chart.sv_recipes = {kept(ramp(20, 0, 960, {1, 1}, {2, 1})), off, speeds};
    CHECK(exported_speed(chart, 1920) == Catch::Approx(2));
}

TEST_CASE("a kept value multiplies with a longer recipe that is still running", "[sv-recipe][after-end]") {
    auto chart = empty_chart();
    chart.sv_recipes = {ramp(21, 0, 1920, {1, 2}, {1, 2}), kept(ramp(20, 480, 960, {1, 1}, {2, 1}))};
    CHECK(exported_speed(chart, 960) == Catch::Approx(1));
    CHECK(exported_speed(chart, 1920) == Catch::Approx(2));
}

TEST_CASE("recipes that touch change over at the shared row", "[sv-recipe][after-end]") {
    auto chart = empty_chart();
    for (const bool keeps : {false, true}) {
        auto first = ramp(20, 0, 960, {1, 1}, {2, 1});
        chart.sv_recipes = {keeps ? kept(first) : first, ramp(21, 960, 1920, {3, 1}, {1, 1})};
        CHECK(exported_speed(chart, 959) == Catch::Approx(1.5));
        CHECK(exported_speed(chart, 960) == Catch::Approx(3));
    }
}

TEST_CASE("a bump keeps the value it ends on", "[sv-recipe][after-end]") {
    auto chart = empty_chart();
    auto recipe = kept(ramp(20, 0, 960, {}, {}));
    recipe.curve = sv_recipe_curve_t::bump;
    recipe.parameters = {.bump_start = {1, 2}, .bump_length = {1, 2}, .bump_x = {3, 1}, .bump_y = {1, 2}};
    chart.sv_recipes = {recipe};
    CHECK(exported_speed(chart, 960) == Catch::Approx(3));
    chart.sv_recipes.front().repeat = {sv_recipe_repeat_kind_t::beats, {1, 1}};
    CHECK(exported_speed(chart, 960) == Catch::Approx(3));
}

TEST_CASE("turning a recipe with a kept value into events changes no speed", "[sv-recipe][after-end][materialize]") {
    auto chart = empty_chart();
    chart.scrolls = {{.id = object_id_t{30}, .position = at(0), .multiplier = {5, 4}}};
    chart.sv_recipes = {kept(ramp(20, 0, 960, {1, 1}, {2, 1})), ramp(21, 1920, 2880, {1, 2}, {1, 2})};
    auto history = history_with(chart);
    const auto result = apply_sv_recipe_edit(history, materialize_sv_recipe_action_t{chart.id, recipe_id_t{20}});
    INFO((result.diagnostics.empty() ? "no diagnostic" : result.diagnostics.front().message));
    REQUIRE(result.applied);
    const auto& after = history.document.charts.front();
    REQUIRE(after.sv_recipes.size() == 1);
    for (const std::uint64_t row : {0, 480, 960, 1919, 1920, 2880, 3839}) {
        CAPTURE(row);
        CHECK(exported_speed(after, row) == Catch::Approx(exported_speed(chart, row)));
    }
}

TEST_CASE("projects save a kept last value and leave the default out", "[sv-recipe][after-end][native-project]") {
    auto chart = empty_chart();
    chart.sv_recipes = {kept(ramp(20, 0, 960, {1, 1}, {2, 1})), ramp(21, 1920, 2880, {1, 2}, {1, 2})};
    const auto history = history_with(chart);
    const auto written = write_native_project(history.document);
    REQUIRE(written.value);
    const auto first = written.value->find("\"after_end\"");
    CHECK(first != std::string::npos);
    CHECK(written.value->find("\"after_end\"", first + 1) == std::string::npos);
    const auto parsed = parse_native_project(*written.value);
    REQUIRE(parsed.value);
    CHECK(parsed.value->charts.front().sv_recipes == chart.sv_recipes);
}

TEST_CASE("overlaps name the shared rows and a range that only touches", "[sv-recipe][overlap]") {
    auto chart = empty_chart();
    chart.sv_recipes = {ramp(20, 480, 1440, {1, 1}, {2, 1}), ramp(21, 960, 1920, {1, 2}, {1, 2})};
    const auto index = measure_index_t::from(chart);
    REQUIRE(index);
    const auto of = [&](std::size_t recipe) {
        return sv_recipe_overlap_t::from(chart, *index, chart.sv_recipes[recipe]);
    };
    REQUIRE(of(0).size() == 1);
    check_recipe(of(0).front().rows == sv_recipe_row_range_t{960, 1440});
    check_recipe(of(0).front().trimmed == position_span_t{at(480), at(960)});
    check_recipe(of(1).front().trimmed == position_span_t{at(1440), at(1920)});
    chart.sv_recipes[1].range = {at(720), at(1200)};
    check_recipe(!of(0).front().trimmed);
    check_recipe(!of(1).front().trimmed);
    chart.sv_recipes[1].range = {at(1440), at(1920)};
    check_recipe(of(0).empty());
}

TEST_CASE("dragged recipe edges meet nearby edges of other recipes", "[sv-recipe][range-drag]") {
    auto chart = empty_chart();
    // The neighbour ends off the quarter-note grid.
    chart.sv_recipes = {ramp(20, 0, 1000, {1, 1}, {2, 1}), ramp(21, 1920, 2880, {1, 2}, {1, 2})};
    const auto history = history_with(chart);
    const auto drag_to = [&](span_handle_t handle, std::uint64_t from, std::uint64_t to, std::uint64_t magnet) {
        auto drag = sv_recipe_range_drag_t::propose(history, chart.id, recipe_id_t{21}, handle, at(from), {4}, false);
        REQUIRE(drag.value);
        drag.value->payload.magnet_rows = magnet;
        const auto revised = drag.value->revise(history, {}, at(to));
        REQUIRE(revised.value);
        return revised.value->payload.preview_range;
    };
    check_recipe(drag_to(span_handle_t::begin, 1920, 1010, 0) == position_span_t{at(960), at(2880)});
    check_recipe(drag_to(span_handle_t::begin, 1920, 1010, 20) == position_span_t{at(1000), at(2880)});
    check_recipe(drag_to(span_handle_t::begin, 1920, 1100, 20) == position_span_t{at(1200), at(2880)});
    check_recipe(drag_to(span_handle_t::body, 2400, 1440, 50) == position_span_t{at(1000), at(1960)});
    // Dragged past the start of the chart, the whole recipe stops there.
    check_recipe(drag_to(span_handle_t::body, 2880, 480, 0) == position_span_t{at(0), at(960)});
}
