#include <wormedit/core/timing.h>

#include <catch2/catch_test_macros.hpp>

#include <cmath>

using namespace wormedit;

namespace {
// Tempos imported from millisecond beat lengths and an offset dragged by whole audio frames
// leave large, unrelated denominators: whole rows still fit exact arithmetic, but a row with
// a millionths fraction (the chart cursor between grid rows) does not.
auto dragged_offset_chart() -> chart_document_t {
    chart_document_t chart{
        .id = chart_id_t{1},
        .divisions_per_standard_measure = 960,
        .beat_zero_audio_offset_seconds = {-133'930, 88'200},
    };
    for (std::uint64_t measure = 1; measure <= 64; ++measure)
        chart.measures.push_back({.id = measure_id_t{measure}, .definition = {{1, 1}, meter_t{4, 4}}});
    chart.bpms = {
        {.id = object_id_t{10}, .position = {measure_id_t{1}, 0}, .beats_per_minute = {60'000'000'000, 413'793'103}},
        {.id = object_id_t{11}, .position = {measure_id_t{9}, 0}, .beats_per_minute = {60'000'000'000, 413'793'111}},
        {.id = object_id_t{12}, .position = {measure_id_t{17}, 0}, .beats_per_minute = {60'000'000'000, 413'793'097}},
    };
    return chart;
}

auto as_double(signed_rational_t value) -> double {
    return static_cast<double>(value.numerator) / static_cast<double>(value.denominator);
}
} // namespace

TEST_CASE("fractional rows place inside a segment whose exact interpolation would overflow",
          "[unit][core][timing][grid]") {
    const auto built = timing_index_t::from(dragged_offset_chart());
    REQUIRE(built.value);
    const auto& timing = *built.value;
    REQUIRE_FALSE(timing.bounded_clock);
    const auto before = timing.seconds_at(std::uint64_t{58'581});
    const auto after = timing.seconds_at(std::uint64_t{58'582});
    const auto between = timing.seconds_at(exact_chart_row_t{58'581, {185'773, 1'000'000}});
    REQUIRE(before);
    REQUIRE(after);
    REQUIRE(between);
    const auto expected = as_double(*before.seconds) +
        (as_double(*after.seconds) - as_double(*before.seconds)) * .185773;
    CHECK(std::abs(as_double(*between.seconds) - expected) < 1e-6);
}
