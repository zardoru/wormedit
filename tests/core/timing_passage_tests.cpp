#include <wormedit/core/timing_passage.h>

#include <wormedit/core/document.h>
#include <wormedit/core/measure.h>
#include <wormedit/core/rational.h>
#include <wormedit/core/timing.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

using namespace wormedit;

namespace {

constexpr measure_id_t first_measure{1};
constexpr measure_id_t second_measure{2};
constexpr measure_id_t third_measure{3};
constexpr object_id_t free_id{100};

// Three 4/4 measures at 120 BPM: a bar line every 2 s.
auto make_chart() -> chart_document_t {
    return {.id = chart_id_t{10},
            .measures = {{.id = first_measure}, {.id = second_measure}, {.id = third_measure}},
            .bpms = {{.id = object_id_t{20}, .position = {first_measure, 0}, .beats_per_minute = {120, 1}}}};
}

auto tap(std::uint64_t id, measure_id_t measure, std::uint64_t row) -> note_t {
    return {.id = object_id_t{id}, .kind = note_kind_t::tap, .position = {measure, row}};
}

auto milliseconds_of(const chart_document_t& chart, local_position_t position) -> double {
    const auto measures = measure_index_t::from(chart);
    const auto timing = timing_index_t::from(chart, {.allow_bounded_clock = true});
    REQUIRE(measures);
    REQUIRE(timing.value);
    const auto time = timing.value->seconds_at(measures->row_of(position, measure_chart_end_policy_t::allow).value());
    REQUIRE(time);
    return static_cast<double>(to_long_double(*time.seconds)) * 1000.0;
}

void check_time(const chart_document_t& chart, local_position_t position, double milliseconds) {
    CHECK(milliseconds_of(chart, position) == Catch::Approx(milliseconds).margin(0.01));
}

void check_note_time(const chart_document_t& chart, std::uint64_t id, double milliseconds) {
    const auto* note = chart.find_note(object_id_t{id});
    REQUIRE(note);
    check_time(chart, note->position, milliseconds);
}

struct bar_line_t {
    double milliseconds{};
    double beats_per_minute{};
};

auto bar_lines(const chart_document_t& chart) -> std::vector<bar_line_t> {
    const auto measures = measure_index_t::from(chart);
    const auto timing = timing_index_t::from(chart, {.allow_bounded_clock = true});
    REQUIRE(measures);
    REQUIRE(timing.value);
    std::vector<bar_line_t> result;
    for (const auto& measure : measures->entries) {
        const auto* state = &timing.value->rows.front();
        for (const auto& row : timing.value->rows)
            if (row.absolute_row <= measure.absolute_begin_row) state = &row;
        result.push_back({milliseconds_of(chart, {measure.id, 0}),
                          static_cast<double>(to_long_double(state->effective_bpm))});
    }
    return result;
}

void check_bar_line(const bar_line_t& actual, const bar_line_t& expected) {
    CHECK(actual.milliseconds == Catch::Approx(expected.milliseconds).margin(0.01));
    CHECK(actual.beats_per_minute == Catch::Approx(expected.beats_per_minute).epsilon(0.002));
}

void check_bar_lines(const chart_document_t& chart, const std::vector<bar_line_t>& expected) {
    const auto actual = bar_lines(chart);
    REQUIRE(actual.size() == expected.size());
    for (std::size_t index = 0; index < expected.size(); ++index) {
        INFO("bar line " << index);
        check_bar_line(actual[index], expected[index]);
    }
}

auto write(chart_document_t& chart, std::vector<timing_passage_t> passages) -> diagnostic_list_t {
    return write_timing_passages(chart, passages, free_id);
}

void require_written(chart_document_t& chart, std::vector<timing_passage_t> passages) {
    REQUIRE(write(chart, std::move(passages)).empty());
}

void check_refused(chart_document_t chart, std::vector<timing_passage_t> passages) {
    CHECK_FALSE(write(chart, std::move(passages)).empty());
}

} // namespace

TEST_CASE("timing lines write their BPMs and leave notes at their time", "[unit][core][timing-passage]") {
    auto chart = make_chart();
    chart.measures[0].notes = {tap(30, first_measure, 480)};                                  // 1000 ms
    chart.measures[1].notes = {tap(31, second_measure, 0), tap(32, second_measure, 480)};     // 2000, 3000 ms
    chart.measures[2].notes = {tap(33, third_measure, 240)};                                  // 4500 ms

    require_written(chart, {{.begin_milliseconds = {2500, 1},
                           .lines = {{{100, 1}, {600, 1}}, {{1, 1}, {60'000, 1}}, {{899, 1}, {1, 1}}}}});

    check_bar_lines(chart, {{0, 120}, {2000, 120}, {2500, 600}, {2600, 60'000}, {2601, 1}, {3500, 120}, {4000, 120}});
    check_note_time(chart, 30, 1000);
    check_note_time(chart, 31, 2000);
    check_note_time(chart, 32, 3000);
    check_note_time(chart, 33, 4500);
    check_time(chart, {chart.measures.back().id, chart.divisions_per_standard_measure}, 6000);
}

TEST_CASE("timing lines keep the bar lines and IDs outside them", "[unit][core][timing-passage]") {
    auto chart = make_chart();
    require_written(chart, {{.begin_milliseconds = {2000, 1}, .lines = {{{2000, 1}, {240, 1}}}}});

    check_bar_lines(chart, {{0, 120}, {2000, 240}, {4000, 120}});
    CHECK((chart.measures[0].id == first_measure && chart.measures[2].id == third_measure));
    CHECK(chart.divisions_per_standard_measure == 960);
    REQUIRE(chart.bpms.size() == 3);
    CHECK((chart.bpms[1].id == free_id && chart.bpms[2].id == object_id_t{101}));
}

TEST_CASE("short timing lines give the chart a finer grid", "[unit][core][timing-passage]") {
    auto chart = make_chart();
    chart.measures[1].notes = {tap(31, second_measure, 480)};
    std::vector<timing_passage_line_t> lines;
    for (std::uint64_t index = 0; index < 100; ++index) lines.push_back({{1, 1}, {index % 2 == 0 ? 7U : 333U, 1}});
    require_written(chart, {{.begin_milliseconds = {2000, 1}, .lines = lines}});

    CHECK(chart.divisions_per_standard_measure > 960);
    const auto bars = bar_lines(chart);
    REQUIRE(bars.size() == 103);
    check_bar_line(bars[1], {2000, 7});
    check_bar_line(bars[2], {2001, 333});
    check_bar_line(bars[101], {2100, 120});
    check_note_time(chart, 31, 3000);
}

TEST_CASE("writing the same timing lines again changes no timing", "[unit][core][timing-passage]") {
    auto chart = make_chart();
    const timing_passage_t passage{.begin_milliseconds = {2500, 1}, .lines = {{{3, 1}, {500, 1}}, {{7, 1}, {20, 1}}}};
    require_written(chart, {passage});
    const auto before = bar_lines(chart);
    REQUIRE(write_timing_passages(chart, std::vector{passage}, object_id_t{200}).empty());
    check_bar_lines(chart, before);
}

TEST_CASE("several timing passages are written in one edit", "[unit][core][timing-passage]") {
    auto chart = make_chart();
    chart.measures[1].notes = {tap(31, second_measure, 720)}; // 3500 ms
    require_written(chart, {{.begin_milliseconds = {4500, 1}, .lines = {{{500, 1}, {480, 1}}}},
                          {.begin_milliseconds = {500, 1}, .lines = {{{500, 1}, {240, 1}}}},
                          {.begin_milliseconds = {1000, 1}, .lines = {{{500, 1}, {60, 1}}}}});
    check_bar_lines(chart, {{0, 120}, {500, 240}, {1000, 60}, {1500, 120}, {2000, 120}, {4000, 120}, {4500, 480},
                            {5000, 120}});
    check_note_time(chart, 31, 3500);
}

TEST_CASE("timing lines past the end lengthen the chart", "[unit][core][timing-passage]") {
    auto chart = make_chart();
    require_written(chart, {{.begin_milliseconds = {7000, 1}, .lines = {{{500, 1}, {240, 1}}}}});
    const auto bars = bar_lines(chart);
    const auto written = std::ranges::find_if(bars, [](const auto& bar) { return bar.beats_per_minute > 239; });
    REQUIRE(written != bars.end());
    CHECK(written->milliseconds == Catch::Approx(7000).margin(0.01));
}

TEST_CASE("timing lines carry holds, SV and recipes with them", "[unit][core][timing-passage]") {
    auto chart = make_chart();
    chart.measures[1].notes = {{.id = object_id_t{31}, .kind = note_kind_t::hold, .position = {second_measure, 0},
                                .end = local_position_t{third_measure, 480}}};
    chart.scrolls = {{.id = object_id_t{40}, .position = {third_measure, 0}, .multiplier = {2, 1}}};
    chart.sv_recipes = {{.id = recipe_id_t{41}, .name = "rise",
                         .range = {{third_measure, 0}, {third_measure, 960}}}};
    require_written(chart, {{.begin_milliseconds = {2500, 1}, .lines = {{{250, 1}, {30, 1}}}}});

    const auto* hold = chart.find_note(object_id_t{31});
    REQUIRE(hold);
    check_time(chart, hold->position, 2000);
    check_time(chart, *hold->end, 5000);
    check_time(chart, chart.scrolls[0].position, 4000);
    const auto& range = chart.sv_recipes[0].range;
    check_time(chart, range.begin, 4000);
    check_time(chart, range.end, 6000);
}

TEST_CASE("timing lines are refused where they cannot be exact", "[unit][core][timing-passage][negative]") {
    auto chart = make_chart();
    const timing_passage_t passage{.begin_milliseconds = {2500, 1}, .lines = {{{100, 1}, {240, 1}}}};
    // Before the first measure, overlapping, without a BPM, and with more beats than a measure holds.
    check_refused(chart, {{.begin_milliseconds = {-100, 1}, .lines = passage.lines}});
    check_refused(chart, {passage, passage});
    check_refused(chart, {{.begin_milliseconds = {2500, 1}, .lines = {{{100, 1}, {0, 1}}}}});
    check_refused(chart, {{.begin_milliseconds = {2500, 1}, .lines = {{{1, 1}, {1, 100}}, {{1000, 1}, {1'000'000'000, 1}}}}});
}

TEST_CASE("timing lines are refused over a stop", "[unit][core][timing-passage][negative]") {
    auto chart = make_chart();
    chart.pauses = {{.id = object_id_t{50}, .position = {second_measure, 240}, .duration = {1, 1}}};
    check_refused(chart, {{.begin_milliseconds = {2500, 1}, .lines = {{{100, 1}, {240, 1}}}}});
}

TEST_CASE("a finer grid keeps SV recipes in place", "[unit][core][document][timing-passage]") {
    auto chart = make_chart();
    chart.sv_recipes = {{.id = recipe_id_t{41}, .name = "rise", .range = {{second_measure, 240}, {third_measure, 960}}}};
    chart.sv_recipes[0].sampling.fixed_step_rows = 120;
    const auto finer = redivision_plan_t::from(chart, 9600);
    REQUIRE(finer.value.chart);
    const auto& recipe = finer.value.chart->sv_recipes[0];
    CHECK(recipe.range.begin == local_position_t{second_measure, 2400});
    CHECK(recipe.range.end == local_position_t{third_measure, 9600});
    CHECK(recipe.sampling.fixed_step_rows == 1200);
}
