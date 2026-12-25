#include <wormedit/core/bpm_editor.h>
#include <wormedit/core/command.h>
#include <wormedit/core/timing.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>

using namespace wormedit;

namespace {
constexpr std::uint64_t measure_rows = 960;

// Two seconds forward, two back over measure 1, then one second a measure.
auto reversing_chart(format_family_t family = format_family_t::bms) -> chart_document_t {
    chart_document_t chart{.id = chart_id_t{1}, .source_family = family, .divisions_per_standard_measure = measure_rows};
    for (std::uint64_t measure = 1; measure <= 5; ++measure)
        chart.measures.push_back({.id = measure_id_t{measure}, .definition = {{1, 1}, meter_t{4, 4}}});
    chart.bpms = {
        {.id = object_id_t{10}, .position = {measure_id_t{1}, 0}, .beats_per_minute = {120, 1}},
        {.id = object_id_t{11}, .position = {measure_id_t{2}, 0}, .beats_per_minute = {-120, 1}},
        {.id = object_id_t{12}, .position = {measure_id_t{3}, 0}, .beats_per_minute = {240, 1}},
    };
    return chart;
}
auto timing_of(const chart_document_t& chart) -> timing_index_t {
    auto built = timing_index_t::from(chart);
    REQUIRE(built.value);
    return std::move(*built.value);
}
auto seconds_at(const timing_index_t& timing, std::uint64_t row) -> double {
    const auto time = timing.seconds_at(row);
    REQUIRE(time);
    return static_cast<double>(time.seconds->numerator) / static_cast<double>(time.seconds->denominator);
}
auto row_at(const timing_index_t& timing, signed_rational_t seconds) -> double {
    const auto position = timing.query_position(seconds);
    REQUIRE(position);
    return static_cast<double>(position->value.numerator) / static_cast<double>(position->value.denominator);
}
} // namespace

TEST_CASE("A negative BPM runs time backwards while rows keep their measure", "[unit][core][timing][negative-bpm]") {
    const auto timing = timing_of(reversing_chart());
    CHECK(seconds_at(timing, measure_rows) == 2.0);
    CHECK(seconds_at(timing, measure_rows + measure_rows / 2) == 1.0);
    CHECK(seconds_at(timing, 2 * measure_rows) == 0.0);
    CHECK(seconds_at(timing, 4 * measure_rows) == 2.0);
    CHECK(timing.latest_seconds() == signed_rational_t{3, 1});
}

TEST_CASE("A time names the first row that reaches it", "[unit][core][timing][negative-bpm]") {
    const auto timing = timing_of(reversing_chart());
    CHECK(row_at(timing, {1, 1}) == measure_rows / 2);
    CHECK(row_at(timing, {5, 2}) == 4 * measure_rows + measure_rows / 2);
}

TEST_CASE("A chart may end while it runs backwards", "[unit][core][timing][negative-bpm]") {
    auto chart = reversing_chart();
    chart.bpms.pop_back();
    const auto timing = timing_of(chart);
    CHECK(seconds_at(timing, 4 * measure_rows) == -4.0);
    CHECK(timing.latest_seconds() == signed_rational_t{2, 1});
    CHECK(row_at(timing, {1, 1}) == measure_rows / 2);
}

TEST_CASE("A stop waits under a negative BPM", "[unit][core][timing][negative-bpm]") {
    auto chart = reversing_chart();
    chart.pauses.push_back({.id = object_id_t{20}, .position = {measure_id_t{2}, 0},
        .kind = pause_kind_t::stop, .duration = {1, 1}, .source_unit = pause_unit_t::beats});
    CHECK(seconds_at(timing_of(chart), 2 * measure_rows) == 0.5);
}

TEST_CASE("Only a BMS chart takes a typed negative BPM", "[unit][core][timing][negative-bpm]") {
    const auto edit = update_edit_t<bpm_edit_value_t>{chart_id_t{1}, object_id_t{12},
        bpm_edit_value_t::from({measure_id_t{3}, 0}, timing_bpm_value_t{{-60, 1}})};
    auto bms = document_history_t::from(song_document_t{.id = song_id_t{1}, .charts = {reversing_chart()}});
    REQUIRE(apply_bpm_edit(bms, edit).applied);
    CHECK(bms.document.charts.front().bpms.back().beats_per_minute == signed_rational_t{-60, 1});

    auto chart = reversing_chart(format_family_t::stepmania);
    chart.bpms.erase(chart.bpms.begin() + 1);
    auto stepmania = document_history_t::from(song_document_t{.id = song_id_t{1}, .charts = {std::move(chart)}});
    CHECK_FALSE(apply_bpm_edit(stepmania, edit).applied);
}

TEST_CASE("Negative BPM text and steps keep their sign", "[unit][core][negative-bpm]") {
    CHECK(parse_bpm_text("-120.5") == signed_rational_t{-241, 2});
    CHECK(parse_bpm_text("-7/3") == signed_rational_t{-7, 3});
    const auto text = format_bpm_text({-241, 2});
    REQUIRE(text);
    CHECK(text->decimal == "-120.5");
    CHECK(step_bpm_by_one({-2, 1}, bpm_step_direction_t::increment) == signed_rational_t{-1, 1});
    CHECK_FALSE(step_bpm_by_one({-1, 1}, bpm_step_direction_t::increment));
}
