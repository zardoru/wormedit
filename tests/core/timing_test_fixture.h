#pragma once

// Shared by the timing index, preview schedule and speed test files.

#include <wormedit/core/timing.h>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>

namespace wormedit::timing_test {

inline auto base_chart() -> chart_document_t {
    chart_document_t chart{
        .id = chart_id_t{1},
        .divisions_per_standard_measure = 960,
        .beat_zero_audio_offset_seconds = {1, 1},
    };
    chart.measures = {
        {.id = measure_id_t{1}, .definition = {{1, 1}, meter_t{4, 4}}},
        {.id = measure_id_t{2}, .definition = {{3, 4}, meter_t{3, 4}}},
    };
    chart.bpms = {
        {.id = object_id_t{10}, .position = {measure_id_t{1}, 0}, .beats_per_minute = {120, 1}},
        {.id = object_id_t{11}, .position = {measure_id_t{2}, 0}, .beats_per_minute = {60, 1}},
    };
    return chart;
}

inline auto seconds_at(const timing_index_t& timing, std::uint64_t row,
                timing_boundary_side_t side = timing_boundary_side_t::event) -> signed_rational_t {
    const auto result = timing.seconds_at(row, side);
    REQUIRE(result);
    return *result.seconds;
}

inline auto row_at(const timing_index_t& timing, signed_rational_t seconds,
            timing_inverse_options_t options = {}) -> signed_rational_t {
    const auto result = timing.row_at(seconds, options);
    REQUIRE(result);
    return *result.absolute_row;
}

} // namespace wormedit::timing_test
