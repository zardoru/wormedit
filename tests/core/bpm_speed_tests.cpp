// "Normalize BPM speed": the preview and exports keep the first BPM's scroll speed.
#include <wormedit/core/bpm_editor.h>
#include <wormedit/core/command.h>
#include <wormedit/core/sv_recipe.h>
#include <wormedit/formats/bms.h>
#include <wormedit/formats/native_project.h>
#include <wormedit/formats/osu_mania.h>
#include <wormedit/formats/stepmania.h>
#include "../support/bms_program_fixture.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <initializer_list>
#include <map>
#include <span>
#include <string>
#include <utility>

using namespace wormedit;

namespace {
constexpr std::uint64_t measure_rows = 960;

auto at(std::uint64_t row) -> local_position_t {
    return {measure_id_t{1 + row / measure_rows}, row % measure_rows};
}

auto row_of(local_position_t position) -> std::uint64_t {
    return (position.measure.value - 1) * measure_rows + position.row;
}

// 120 BPM, then 180 from measure 2, 60 from measure 3 and 120 again from measure 4.
auto song_with_bpm_changes() -> song_document_t {
    chart_document_t chart{.id = chart_id_t{10}, .divisions_per_standard_measure = measure_rows};
    for (std::uint64_t id = 1; id <= 5; ++id) chart.measures.push_back({.id = measure_id_t{id}});
    for (std::uint64_t measure = 0; const std::int64_t bpm : {120, 180, 60, 120}) {
        chart.bpms.push_back({.id = object_id_t{20 + measure}, .position = at(measure * measure_rows),
                              .beats_per_minute = {bpm, 1}});
        ++measure;
    }
    chart.lane_layouts = {{.id = object_id_t{30}, .position = at(0),
        .layout = {.profile_id = "test", .display_name = "Test", .lanes = {
            {.id = lane_id_t{1}, .name = "1", .role = lane_role_t::playable, .display_order = 0},
            {.id = lane_id_t{2}, .name = "2", .role = lane_role_t::playable, .display_order = 1},
            {.id = lane_id_t{3}, .name = "3", .role = lane_role_t::playable, .display_order = 2},
            {.id = lane_id_t{4}, .name = "4", .role = lane_role_t::playable, .display_order = 3}}}}};
    chart.normalize_bpm_speed = true;
    song_document_t song{.id = song_id_t{1}};
    song.charts.push_back(std::move(chart));
    return song;
}

auto bake(const chart_document_t& chart) -> chart_document_t {
    auto baked = bake_sv_for_export(chart);
    INFO((baked.diagnostics.empty() ? "no diagnostic" : baked.diagnostics.front().message));
    REQUIRE(baked.value);
    return std::move(*baked.value);
}

template <typename Event>
auto value_at(const std::vector<Event>& events, signed_rational_t Event::* value, std::uint64_t row) -> double {
    std::map<std::uint64_t, double> values;
    for (const auto& event : events) {
        const auto number = event.*value;
        values[row_of(event.position)] =
            static_cast<double>(number.numerator) / static_cast<double>(number.denominator);
    }
    const auto after = values.upper_bound(row);
    return after == values.begin() ? 1.0 : std::prev(after)->second;
}

// How fast notes move at a row, as a multiple of plain 120 BPM.
auto note_speed(const chart_document_t& chart, std::uint64_t row) -> double {
    return value_at(chart.bpms, &bpm_event_t::beats_per_minute, row) / 120.0 *
           value_at(chart.scrolls, &scroll_event_t::multiplier, row);
}

void check_speeds(const chart_document_t& chart, std::initializer_list<std::pair<std::uint64_t, double>> speeds) {
    for (const auto& [row, speed] : speeds) {
        INFO("row " << row);
        CHECK(note_speed(chart, row) == Catch::Approx(speed));
    }
}
} // namespace

TEST_CASE("Normalized BPM speed keeps the first BPM's scroll speed to the end of the chart", "[bpm-speed]") {
    auto song = song_with_bpm_changes();
    auto& chart = song.charts.front();
    const auto baked = bake(chart);
    check_speeds(baked, {{0, 1}, {959, 1}, {960, 1}, {1920, 1}, {2879, 1}, {2880, 1}, {4799, 1}});
    CHECK(baked.scrolls.size() == 3);
    CHECK(chart.scrolls.empty());

    chart.normalize_bpm_speed = false;
    check_speeds(bake(chart), {{960, 1.5}, {1920, 0.5}, {2880, 1}});
}

TEST_CASE("Normalized BPM speed multiplies with the chart's own SV and recipes", "[bpm-speed][sv-recipe]") {
    auto song = song_with_bpm_changes();
    auto& chart = song.charts.front();
    chart.scrolls = {{.id = object_id_t{40}, .position = at(480), .multiplier = {2, 1}},
                     {.id = object_id_t{41}, .position = at(1920), .multiplier = {1, 2}},
                     {.id = object_id_t{42}, .position = at(3000), .multiplier = {3, 1}}};
    check_speeds(bake(chart), {{0, 1}, {480, 2}, {960, 2}, {1920, 0.5}, {2880, 0.5}, {3000, 3}});

    // Half speed across the first BPM change, on top of the events above.
    sv_recipe_t half{.id = recipe_id_t{50}, .name = "half", .range = {at(720), at(1440)},
                     .curve = sv_recipe_curve_t::constant, .parameters = {.value_from = {1, 2}, .value_to = {1, 2}}};
    half.sampling.fixed_point_count = 2;
    chart.sv_recipes = {half};
    check_speeds(bake(chart), {{719, 2}, {720, 1}, {960, 1}, {1439, 1}, {1440, 2}, {1920, 0.5}});
}

TEST_CASE("Baking a normalized chart twice corrects its speed once", "[bpm-speed]") {
    const auto once = bake(song_with_bpm_changes().charts.front());
    CHECK(bake(once).scrolls == once.scrolls);
}

TEST_CASE("Writing a recipe out as SV events leaves the BPM correction out of the lane", "[bpm-speed][sv-recipe]") {
    auto song = song_with_bpm_changes();
    sv_recipe_t twice{.id = recipe_id_t{50}, .name = "twice", .range = {at(0), at(1920)},
                      .curve = sv_recipe_curve_t::constant, .parameters = {.value_from = {2, 1}, .value_to = {2, 1}}};
    twice.sampling.fixed_point_count = 2;
    song.charts.front().sv_recipes = {twice};
    auto history = document_history_t::from(std::move(song));
    REQUIRE(apply_sv_recipe_edit(history, materialize_sv_recipe_action_t{.chart = chart_id_t{10}, .id = recipe_id_t{50}}));
    const auto& chart = history.document.charts.front();
    CHECK(chart.normalize_bpm_speed);
    CHECK(value_at(chart.scrolls, &scroll_event_t::multiplier, 960) == Catch::Approx(2));
    check_speeds(bake(chart), {{0, 2}, {960, 2}, {1920, 1}});
}

TEST_CASE("Osu and StepMania files carry the normalized speed", "[bpm-speed][osu-mania][stepmania]") {
    auto song = song_with_bpm_changes();
    const auto osu = write_osu_mania(song);
    REQUIRE(osu.value);
    const auto reopened_osu = parse_osu_mania_bytes(std::as_bytes(std::span{*osu.value}));
    REQUIRE(reopened_osu.value);
    CHECK_FALSE(reopened_osu.value->charts.front().normalize_bpm_speed);
    check_speeds(reopened_osu.value->charts.front(), {{0, 1}, {960, 1}, {1920, 1}, {2880, 1}});

    stepmania_write_options_t options;
    options.profile = stepmania_profile_t::ssc;
    const auto ssc = write_stepmania(song, options);
    INFO((ssc.diagnostics.empty() ? "no diagnostic" : ssc.diagnostics.front().message));
    REQUIRE(ssc.value);
    const auto reopened_ssc = parse_stepmania_bytes(std::as_bytes(std::span{*ssc.value}),
                                                    {.profile = stepmania_profile_t::ssc});
    REQUIRE(reopened_ssc.value);
    check_speeds(reopened_ssc.value->charts.front(), {{0, 1}, {960, 1}, {1920, 1}, {2880, 1}});
}

TEST_CASE("Normalizing BPM speed is saved with the project only when it is on", "[bpm-speed][native-project]") {
    auto song = song_with_bpm_changes();
    const auto saved = write_native_project(song);
    REQUIRE(saved.value);
    const auto reopened = parse_native_project(*saved.value);
    REQUIRE(reopened.value);
    CHECK(reopened.value->charts.front().normalize_bpm_speed);

    song.charts.front().normalize_bpm_speed = false;
    const auto plain = write_native_project(song);
    REQUIRE(plain.value);
    CHECK_FALSE(plain.value->contains("normalize_bpm_speed"));
}

TEST_CASE("Normalizing BPM speed is one Undo step", "[bpm-speed]") {
    auto song = song_with_bpm_changes();
    song.charts.front().normalize_bpm_speed = false;
    auto history = document_history_t::from(std::move(song));
    REQUIRE(apply_bpm_speed_normalization(history, chart_id_t{10}, true).applied);
    CHECK(history.document.charts.front().normalize_bpm_speed);
    // Turning it on again adds nothing to undo.
    REQUIRE(apply_bpm_speed_normalization(history, chart_id_t{10}, true));
    REQUIRE(undo_document_command(history));
    CHECK_FALSE(history.document.charts.front().normalize_bpm_speed);
    CHECK(history.undo.empty());
}

TEST_CASE("A BMS chart refuses BPM speed normalization", "[bpm-speed][bms]") {
    using namespace wormedit::test::bms_program;
    auto parsed = parse_bms_bytes(bytes(scoped_source), {.lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(parsed.value.song);
    auto history = document_history_t::from(std::move(*parsed.value.song));
    const auto result = apply_bpm_speed_normalization(history, history.document.read_charts().front()->id, true);
    CHECK_FALSE(result.applied);
    CHECK_FALSE(result.diagnostics.empty());
    CHECK(history.undo.empty());
}
