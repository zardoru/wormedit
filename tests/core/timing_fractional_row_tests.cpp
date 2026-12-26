#include <wormedit/core/timing.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <vector>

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

// Scroll multipliers imported from osu! decimal beat lengths, whose denominators share no factors.
// Their accumulated displacement cannot stay an exact 64-bit fraction.
auto decimal_scroll_chart(std::vector<signed_rational_t> multipliers) -> chart_document_t {
    chart_document_t chart{
        .id = chart_id_t{1},
        .divisions_per_standard_measure = 960,
        .beat_zero_audio_offset_seconds = {-332'193, 250'000},
    };
    for (std::uint64_t measure = 1; measure <= 64; ++measure)
        chart.measures.push_back({.id = measure_id_t{measure}, .definition = {{1, 1}, meter_t{4, 4}}});
    chart.bpms = {{.id = object_id_t{10}, .position = {measure_id_t{1}, 0},
                   .beats_per_minute = {30'000'000, 171'409}}};
    for (std::size_t index = 0; index < multipliers.size(); ++index)
        chart.scrolls.push_back({.id = object_id_t{100 + index},
                                 .position = {measure_id_t{2 + index}, 7},
                                 .multiplier = multipliers[index]});
    return chart;
}

auto as_double(signed_rational_t value) -> double {
    return static_cast<double>(value.numerator) / static_cast<double>(value.denominator);
}

// The floating-point integral of a decimal_scroll_chart's multipliers from row zero.
auto expected_displacement(const chart_document_t& chart, double row) -> double {
    auto displacement = 0.0;
    auto multiplier = 1.0;
    auto from = 0.0;
    for (std::size_t index = 0; index < chart.scrolls.size(); ++index) {
        const auto to = std::min(row, static_cast<double>((index + 1) * 960 + 7));
        displacement += std::max(0.0, to - from) * 4.0 / 960.0 * multiplier;
        multiplier = as_double(chart.scrolls[index].multiplier);
        from = to;
    }
    return displacement + (row - from) * 4.0 / 960.0 * multiplier;
}

auto is_frame_placed(const chart_document_t& chart, const timing_index_t& timing,
                     const scroll_speed_index_t& scroll, std::int64_t frame) -> bool {
    const auto position = timing.row_at({frame, 44'100});
    if (!position || !position.absolute_row) return false;
    const auto state = scroll_speed_at(scroll, timing, *position.absolute_row);
    return state && std::abs(state.state->render_displacement_beats -
                             expected_displacement(chart, as_double(*position.absolute_row))) < 1e-8;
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

TEST_CASE("scroll displacement places every cursor frame when its exact sum would overflow",
          "[unit][core][timing][scroll]") {
    const auto chart = decimal_scroll_chart(
        {{1'000'000, 1'333'333}, {67, 20}, {-1'000'000, 909'091}, {1, 10}, {1, 2}});
    const auto timing = timing_index_t::from(chart);
    REQUIRE(timing.value);
    const auto scroll = scroll_speed_index_t::from(chart, *timing.value);
    REQUIRE(scroll.value);

    // Step through the chart in uneven audio frames, as a 120 Hz preview does.
    std::vector<std::int64_t> misplaced;
    for (std::int64_t frame = 60'000; frame < 44'100 * 60; frame += 367)
        if (!is_frame_placed(chart, *timing.value, *scroll.value, frame)) misplaced.push_back(frame);
    CHECK(misplaced == std::vector<std::int64_t>{});
}

TEST_CASE("scroll displacement accumulates many decimal multipliers past exact bounds",
          "[unit][core][timing][scroll]") {
    const auto chart = decimal_scroll_chart({{1'000'000, 909'091}, {200'000, 173'913},
        {1'000'000, 833'333}, {1'000'000, 769'231}, {1'000'000, 740'741}, {500'000, 357'143},
        {1'000'000, 666'667}, {1'000'000, 1'333'333}});
    const auto timing = timing_index_t::from(chart);
    REQUIRE(timing.value);
    const auto scroll = scroll_speed_index_t::from(chart, *timing.value);
    REQUIRE(scroll.value);
    CHECK(std::abs(as_double(scroll.value->total_displacement_beats) -
                   expected_displacement(chart, 64 * 960.0)) < 1e-8);
}
