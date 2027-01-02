#include "timing_test_fixture.h"
#include <wormedit/core/timing.h>

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <utility>

using namespace wormedit;
using namespace wormedit::timing_test;

TEST_CASE("scroll and speed evaluation is exact, composable, and seekable",
          "[unit][core][timing][scroll-speed]") {
    auto chart = base_chart();
    chart.beat_zero_audio_offset_seconds = {};
    chart.scrolls = {
        {.id = object_id_t{30},
         .position = {measure_id_t{1}, 240},
         .multiplier = {-2, 1},
         .provenance = {.source_order = 20}},
        {.id = object_id_t{31},
         .position = {measure_id_t{1}, 240},
         .multiplier = {0, 1},
         .provenance = {.source_order = 10}},
    };
    chart.speeds = {
        {.id = object_id_t{32},
         .position = {measure_id_t{1}, 0},
         .multiplier = {3, 1},
         .transition_beats = {2, 1}},
        {.id = object_id_t{33},
         .position = {measure_id_t{1}, 480},
         .multiplier = {0, 1},
         .transition_beats = {2, 1}},
    };

    const auto timing = timing_index_t::from(chart);
    REQUIRE(timing.value);
    const auto built = build_scroll_speed_index(chart, *timing.value);
    REQUIRE(built);
    CHECK(is_scroll_speed_index_current(*built.index, chart, *timing.value));

    auto shared_midpoint = scroll_speed_state_t::from(*built.index, *timing.value, {120, 1});
    const auto midpoint = scroll_speed_query_result_t::from(std::move(shared_midpoint));
    REQUIRE(midpoint);
    CHECK(midpoint.state->speed_multiplier == signed_rational_t{3, 2});
    CHECK(midpoint.state->displacement_beats == signed_rational_t{5, 8});

    const auto row_240_before = scroll_speed_at(*built.index, *timing.value, {240, 1},
                                                timing_boundary_side_t::before_delays);
    const auto row_240 = scroll_speed_at(*built.index, *timing.value, {240, 1});
    REQUIRE(row_240_before);
    REQUIRE(row_240);
    CHECK(row_240_before.state->scroll_multiplier == signed_rational_t{1, 1});
    CHECK(row_240.state->scroll_multiplier == signed_rational_t{-2, 1});
    CHECK(row_240.state->speed_multiplier == signed_rational_t{2, 1});
    CHECK(row_240.state->effective_multiplier == signed_rational_t{-4, 1});
    CHECK(row_240.state->displacement_beats == signed_rational_t{3, 2});

    const auto row_720 = scroll_speed_at(*built.index, *timing.value, {720, 1});
    REQUIRE(row_720);
    CHECK(row_720.state->speed_multiplier == signed_rational_t{3, 2});
    CHECK(row_720.state->effective_multiplier == signed_rational_t{-3, 1});

    // Seeking backwards and jumping past several compiled starts uses the
    // same binary-searchable evaluator and cumulative displacement prefix.
    const auto late = scroll_speed_at(*built.index, *timing.value, {960, 1});
    const auto early_again = scroll_speed_at(*built.index, *timing.value, {120, 1});
    REQUIRE(late);
    REQUIRE(early_again);
    CHECK(late.state->speed_multiplier == signed_rational_t{0, 1});
    CHECK(late.state->displacement_beats == built.index->total_displacement_beats);
    CHECK(early_again.state->displacement_beats == midpoint.state->displacement_beats);
}

TEST_CASE("same-row speed source order retargets from the value reached at that instant",
          "[unit][core][timing][scroll-speed][ordering]") {
    auto chart = base_chart();
    chart.beat_zero_audio_offset_seconds = {};
    chart.speeds = {
        {.id = object_id_t{40},
         .position = {measure_id_t{1}, 0},
         .multiplier = {3, 1},
         .transition_beats = {2, 1}},
        // The second source statement is stored first on purpose.
        {.id = object_id_t{42},
         .position = {measure_id_t{1}, 240},
         .multiplier = {5, 1},
         .transition_beats = {1, 1},
         .provenance = {.source_order = 2}},
        {.id = object_id_t{41},
         .position = {measure_id_t{1}, 240},
         .multiplier = {4, 1},
         .transition_beats = {1, 1},
         .provenance = {.source_order = 1}},
    };
    const auto timing = timing_index_t::from(chart);
    REQUIRE(timing.value);
    const auto built = build_scroll_speed_index(chart, *timing.value);
    REQUIRE(built);

    const auto at_retarget = scroll_speed_at(*built.index, *timing.value, {240, 1});
    const auto one_beat_later = scroll_speed_at(*built.index, *timing.value, {480, 1});
    REQUIRE(at_retarget);
    REQUIRE(one_beat_later);
    CHECK(at_retarget.state->speed_multiplier == signed_rational_t{2, 1});
    CHECK(one_beat_later.state->speed_multiplier == signed_rational_t{5, 1});
}

TEST_CASE("beat and second speed transitions use distinct stop and warp clocks",
          "[unit][core][timing][scroll-speed][discontinuity]") {
    auto stopped = base_chart();
    stopped.beat_zero_audio_offset_seconds = {};
    stopped.pauses.push_back({.id = object_id_t{50},
                              .position = {measure_id_t{1}, 240},
                              .kind = pause_kind_t::stop,
                              .duration = {2, 1},
                              .source_unit = pause_unit_t::seconds});
    stopped.speeds.push_back({.id = object_id_t{51},
                              .position = {measure_id_t{1}, 0},
                              .multiplier = {3, 1},
                              .transition_beats = {1, 1},
                              .transition_is_seconds = true});
    auto stopped_timing = timing_index_t::from(stopped);
    REQUIRE(stopped_timing.value);
    const auto stopped_speed = build_scroll_speed_index(stopped, *stopped_timing.value);
    REQUIRE(stopped_speed);
    const auto arrival = scroll_speed_at(*stopped_speed.index, *stopped_timing.value, {240, 1},
                                         timing_boundary_side_t::before_delays);
    const auto departure = scroll_speed_at(*stopped_speed.index, *stopped_timing.value, {240, 1},
                                           timing_boundary_side_t::after_stops);
    REQUIRE(arrival);
    REQUIRE(departure);
    CHECK(arrival.state->speed_multiplier == signed_rational_t{2, 1});
    CHECK(departure.state->speed_multiplier == signed_rational_t{3, 1});
    CHECK(arrival.state->displacement_beats == departure.state->displacement_beats);

    auto beat_stopped = base_chart();
    beat_stopped.beat_zero_audio_offset_seconds = {};
    beat_stopped.pauses = stopped.pauses;
    beat_stopped.speeds.push_back({.id = object_id_t{52},
                                   .position = {measure_id_t{1}, 0},
                                   .multiplier = {3, 1},
                                   .transition_beats = {2, 1}});
    const auto beat_timing = timing_index_t::from(beat_stopped);
    REQUIRE(beat_timing.value);
    const auto beat_speed = build_scroll_speed_index(beat_stopped, *beat_timing.value);
    REQUIRE(beat_speed);
    const auto beat_arrival = scroll_speed_at(*beat_speed.index, *beat_timing.value, {240, 1},
                                              timing_boundary_side_t::before_delays);
    const auto beat_departure = scroll_speed_at(*beat_speed.index, *beat_timing.value, {240, 1},
                                                timing_boundary_side_t::after_stops);
    REQUIRE(beat_arrival);
    REQUIRE(beat_departure);
    CHECK(beat_arrival.state->speed_multiplier == signed_rational_t{2, 1});
    CHECK(beat_departure.state->speed_multiplier == signed_rational_t{2, 1});

    auto warped = base_chart();
    warped.beat_zero_audio_offset_seconds = {};
    warped.warps.push_back(
        {.id = object_id_t{60}, .span = {{measure_id_t{1}, 240}, {measure_id_t{1}, 720}}});
    warped.speeds.push_back({.id = object_id_t{61},
                             .position = {measure_id_t{1}, 0},
                             .multiplier = {3, 1},
                             .transition_beats = {2, 1}});
    const auto warped_timing = timing_index_t::from(warped);
    REQUIRE(warped_timing.value);
    const auto warped_speed = build_scroll_speed_index(warped, *warped_timing.value);
    REQUIRE(warped_speed);
    const auto warp_exit = scroll_speed_at(*warped_speed.index, *warped_timing.value, {720, 1});
    REQUIRE(warp_exit);
    CHECK(warp_exit.state->speed_multiplier == signed_rational_t{3, 1});
    CHECK(warp_exit.state->displacement_beats == signed_rational_t{3, 2});

    auto seconds_warp = base_chart();
    seconds_warp.beat_zero_audio_offset_seconds = {};
    seconds_warp.warps = warped.warps;
    seconds_warp.speeds.push_back({.id = object_id_t{63},
                                   .position = {measure_id_t{1}, 0},
                                   .multiplier = {3, 1},
                                   .transition_beats = {2, 1},
                                   .transition_is_seconds = true});
    const auto seconds_warp_timing = timing_index_t::from(seconds_warp);
    REQUIRE(seconds_warp_timing.value);
    const auto seconds_warp_speed =
        build_scroll_speed_index(seconds_warp, *seconds_warp_timing.value);
    REQUIRE(seconds_warp_speed);
    const auto seconds_warp_exit =
        scroll_speed_at(*seconds_warp_speed.index, *seconds_warp_timing.value, {720, 1});
    REQUIRE(seconds_warp_exit);
    CHECK(seconds_warp_exit.state->speed_multiplier == signed_rational_t{3, 2});

    auto skipped_event = warped;
    skipped_event.scrolls.push_back(
        {.id = object_id_t{62}, .position = {measure_id_t{1}, 240}, .multiplier = {-4, 1}});
    const auto skipped_index = build_scroll_speed_index(skipped_event, *warped_timing.value);
    REQUIRE(skipped_index);
    REQUIRE(skipped_index.diagnostics.size() == 1);
    CHECK(skipped_index.diagnostics[0].severity == diagnostic_severity_t::warning);
    const auto after_warp = scroll_speed_at(*skipped_index.index, *warped_timing.value, {720, 1});
    REQUIRE(after_warp);
    CHECK(after_warp.state->scroll_multiplier == signed_rational_t{1, 1});
}

TEST_CASE("speed transition spans preserve their clock and clip at replacements and chart end",
          "[unit][core][timing][scroll-speed][span]") {
    auto beat_chart = base_chart();
    beat_chart.beat_zero_audio_offset_seconds = {};
    beat_chart.pauses.push_back({.id = object_id_t{80},
                                 .position = {measure_id_t{1}, 240},
                                 .kind = pause_kind_t::stop,
                                 .duration = {2, 1},
                                 .source_unit = pause_unit_t::seconds});
    beat_chart.warps.push_back(
        {.id = object_id_t{81}, .span = {{measure_id_t{1}, 480}, {measure_id_t{1}, 720}}});
    beat_chart.speeds.push_back({.id = object_id_t{82},
                                 .position = {measure_id_t{1}, 0},
                                 .multiplier = {4, 1},
                                 .transition_beats = {3, 1}});
    const auto beat_timing = timing_index_t::from(beat_chart);
    REQUIRE(beat_timing.value);
    const auto beat_speed = build_scroll_speed_index(beat_chart, *beat_timing.value);
    REQUIRE(beat_speed);
    const auto beat_span =
        scroll_speed_transition_span(*beat_speed.index, *beat_timing.value, object_id_t{82});
    REQUIRE(beat_span);
    CHECK(beat_span.span->begin_row == signed_rational_t{0, 1});
    CHECK(beat_span.span->end_row == signed_rational_t{720, 1});
    CHECK(beat_span.span->begin_seconds == signed_rational_t{0, 1});
    CHECK(beat_span.span->end_seconds == signed_rational_t{3, 1});
    CHECK_FALSE(beat_span.span->transition_is_seconds);
    CHECK_FALSE(beat_span.span->clipped);

    auto seconds_chart = base_chart();
    seconds_chart.beat_zero_audio_offset_seconds = {};
    seconds_chart.pauses.push_back({.id = object_id_t{83},
                                    .position = {measure_id_t{1}, 240},
                                    .kind = pause_kind_t::stop,
                                    .duration = {2, 1},
                                    .source_unit = pause_unit_t::seconds});
    seconds_chart.speeds.push_back({.id = object_id_t{84},
                                    .position = {measure_id_t{1}, 0},
                                    .multiplier = {3, 1},
                                    .transition_beats = {2, 1},
                                    .transition_is_seconds = true});
    const auto seconds_timing = timing_index_t::from(seconds_chart);
    REQUIRE(seconds_timing.value);
    const auto seconds_speed = build_scroll_speed_index(seconds_chart, *seconds_timing.value);
    REQUIRE(seconds_speed);
    const auto seconds_span =
        scroll_speed_transition_span(*seconds_speed.index, *seconds_timing.value, object_id_t{84});
    REQUIRE(seconds_span);
    CHECK(seconds_span.span->begin_row == signed_rational_t{0, 1});
    CHECK(seconds_span.span->end_row == signed_rational_t{240, 1});
    CHECK(seconds_span.span->begin_seconds == signed_rational_t{0, 1});
    CHECK(seconds_span.span->end_seconds == signed_rational_t{2, 1});
    CHECK(seconds_span.span->transition_is_seconds);
    CHECK_FALSE(seconds_span.span->clipped);

    auto reducible_duration_chart = base_chart();
    reducible_duration_chart.beat_zero_audio_offset_seconds = {};
    reducible_duration_chart.speeds.push_back({
        .id = object_id_t{89},
        .position = {measure_id_t{1}, 0},
        .multiplier = {3, 1},
        .transition_beats = {std::numeric_limits<std::uint64_t>::max(),
                             std::numeric_limits<std::uint64_t>::max()},
        .transition_is_seconds = true,
    });
    const auto reducible_timing = timing_index_t::from(reducible_duration_chart);
    REQUIRE(reducible_timing.value);
    const auto reducible_speed =
        build_scroll_speed_index(reducible_duration_chart, *reducible_timing.value);
    REQUIRE(reducible_speed);
    const auto reducible_span = scroll_speed_transition_span(
        *reducible_speed.index, *reducible_timing.value, object_id_t{89});
    REQUIRE(reducible_span);
    CHECK(reducible_span.span->end_seconds == signed_rational_t{1, 1});
    CHECK_FALSE(reducible_span.span->clipped);

    auto replaced_chart = base_chart();
    replaced_chart.beat_zero_audio_offset_seconds = {};
    replaced_chart.pauses.push_back({.id = object_id_t{85},
                                     .position = {measure_id_t{1}, 240},
                                     .kind = pause_kind_t::delay,
                                     .duration = {500, 1},
                                     .source_unit = pause_unit_t::milliseconds});
    replaced_chart.speeds = {
        {.id = object_id_t{86},
         .position = {measure_id_t{1}, 0},
         .multiplier = {4, 1},
         .transition_beats = {10, 1},
         .transition_is_seconds = true},
        {.id = object_id_t{87},
         .position = {measure_id_t{1}, 240},
         .multiplier = {2, 1},
         .transition_beats = {0, 1}},
    };
    const auto replaced_timing = timing_index_t::from(replaced_chart);
    REQUIRE(replaced_timing.value);
    const auto replaced_speed = build_scroll_speed_index(replaced_chart, *replaced_timing.value);
    REQUIRE(replaced_speed);
    const auto clipped_span = scroll_speed_transition_span(*replaced_speed.index,
                                                           *replaced_timing.value, object_id_t{86});
    REQUIRE(clipped_span);
    CHECK(clipped_span.span->end_row == signed_rational_t{240, 1});
    CHECK(clipped_span.span->end_seconds == signed_rational_t{1, 1});
    CHECK(clipped_span.span->clipped);
    const auto zero_span = scroll_speed_transition_span(*replaced_speed.index,
                                                        *replaced_timing.value, object_id_t{87});
    REQUIRE(zero_span);
    CHECK(zero_span.span->begin_row == zero_span.span->end_row);
    CHECK(zero_span.span->begin_seconds == zero_span.span->end_seconds);
    CHECK_FALSE(zero_span.span->clipped);

    auto chart_end_chart = base_chart();
    chart_end_chart.beat_zero_audio_offset_seconds = {};
    chart_end_chart.speeds.push_back({.id = object_id_t{88},
                                      .position = {measure_id_t{2}, 480},
                                      .multiplier = {5, 1},
                                      .transition_beats = {2, 1}});
    const auto chart_end_timing = timing_index_t::from(chart_end_chart);
    REQUIRE(chart_end_timing.value);
    const auto chart_end_speed = build_scroll_speed_index(chart_end_chart, *chart_end_timing.value);
    REQUIRE(chart_end_speed);
    const auto chart_end_span = scroll_speed_transition_span_t::from(
        *chart_end_speed.index, *chart_end_timing.value, object_id_t{88});
    REQUIRE(chart_end_span);
    CHECK(chart_end_span->value.begin_row == signed_rational_t{1'440, 1});
    CHECK(chart_end_span->value.end_row == signed_rational_t{1'680, 1});
    CHECK(chart_end_span->value.clipped);
}

TEST_CASE("bulk SPEEDS transition spans preserve compiled order and report caps",
          "[unit][core][timing][scroll-speed][span]") {
    auto chart = base_chart();
    chart.beat_zero_audio_offset_seconds = {};
    chart.speeds = {
        {.id = object_id_t{91},
         .position = {measure_id_t{1}, 0},
         .multiplier = {4, 1},
         .transition_beats = {10, 1},
         .transition_is_seconds = true},
        {.id = object_id_t{92},
         .position = {measure_id_t{1}, 240},
         .multiplier = {2, 1},
         .transition_beats = {1, 2}},
        {.id = object_id_t{93},
         .position = {measure_id_t{1}, 480},
         .multiplier = {3, 1},
         .transition_beats = {0, 1}},
    };
    const auto timing = timing_index_t::from(chart);
    REQUIRE(timing.value);
    const auto speed = build_scroll_speed_index(chart, *timing.value);
    REQUIRE(speed);

    const auto all = scroll_speed_transition_spans(*speed.index, *timing.value);
    REQUIRE(all);
    REQUIRE(all.spans.size() == speed.index->speed_segments.size());
    REQUIRE(all.diagnostics.empty());
    for (std::size_t i = 0; i < all.spans.size(); ++i) {
        const auto single = scroll_speed_transition_span(
            *speed.index, *timing.value, speed.index->speed_segments[i].source_event);
        REQUIRE(single);
        CHECK(all.spans[i].source_event == speed.index->speed_segments[i].source_event);
        CHECK(all.spans[i].begin_row == single.span->begin_row);
        CHECK(all.spans[i].end_row == single.span->end_row);
        CHECK(all.spans[i].begin_seconds == single.span->begin_seconds);
        CHECK(all.spans[i].end_seconds == single.span->end_seconds);
        CHECK(all.spans[i].transition_is_seconds == single.span->transition_is_seconds);
        CHECK(all.spans[i].clipped == single.span->clipped);
    }

    const auto capped =
        scroll_speed_transition_spans_t::from(*speed.index, *timing.value, {.maximum_spans = 1});
    REQUIRE(capped.ok());
    REQUIRE(capped.value.spans.size() == 1);
    CHECK(capped.value.truncated);
    REQUIRE(capped.diagnostics.size() == 1);
    CHECK(capped.diagnostics[0].severity == diagnostic_severity_t::warning);
    CHECK(capped.diagnostics[0].code == timing_error_code_t::capacity_exceeded);
    CHECK(capped.value.spans[0].source_event == speed.index->speed_segments[0].source_event);

    const auto zero_cap =
        scroll_speed_transition_spans_t::from(*speed.index, *timing.value, {.maximum_spans = 0});
    REQUIRE(zero_cap.ok());
    CHECK(zero_cap.value.spans.empty());
    CHECK(zero_cap.value.truncated);
    REQUIRE(zero_cap.diagnostics.size() == 1);
    CHECK(zero_cap.diagnostics[0].severity == diagnostic_severity_t::warning);

    auto stale_timing = *timing.value;
    ++stale_timing.source_fingerprint;
    const auto stale = scroll_speed_transition_spans(*speed.index, stale_timing);
    REQUIRE_FALSE(stale);
    REQUIRE(stale.diagnostics.size() == 1);
    CHECK(stale.diagnostics[0].code == timing_error_code_t::invalid_document);
}

TEST_CASE("bulk SPEEDS span evaluation remains bounded for fifty thousand events",
          "[unit][core][timing][scroll-speed][span][performance]") {
    constexpr std::size_t speed_count = 50'000;
    auto chart = base_chart();
    chart.beat_zero_audio_offset_seconds = {};
    chart.speeds.reserve(speed_count);
    for (std::size_t i = 0; i < speed_count; ++i) {
        chart.speeds.push_back({.id = object_id_t{static_cast<std::uint64_t>(1'000 + i)},
                                .position = {measure_id_t{1}, i % 960},
                                .multiplier = {2, 1}});
    }
    const auto timing = timing_index_t::from(chart);
    REQUIRE(timing.value);
    const auto speed = build_scroll_speed_index(chart, *timing.value);
    REQUIRE(speed);
    REQUIRE(speed.index->speed_segments.size() == speed_count);

    const auto start = std::chrono::steady_clock::now();
    const auto spans =
        scroll_speed_transition_spans(*speed.index, *timing.value, {.maximum_spans = speed_count});
    const auto elapsed = std::chrono::steady_clock::now() - start;

    REQUIRE(spans);
    CHECK_FALSE(spans.truncated);
    CHECK(spans.diagnostics.empty());
    REQUIRE(spans.spans.size() == speed_count);
    for (std::size_t i = 0; i < speed_count; ++i) {
        CHECK(spans.spans[i].source_event == speed.index->speed_segments[i].source_event);
    }
    CHECK(elapsed < std::chrono::milliseconds{125});
}

TEST_CASE("scroll and speed compilation rejects stale malformed and over-cap inputs",
          "[unit][core][timing][scroll-speed][bounds]") {
    auto chart = base_chart();
    chart.beat_zero_audio_offset_seconds = {};
    chart.scrolls.push_back(
        {.id = object_id_t{70}, .position = {measure_id_t{1}, 0}, .multiplier = {-1, 0}});
    const auto timing = timing_index_t::from(chart);
    REQUIRE(timing.value);
    const auto malformed_scroll = build_scroll_speed_index(chart, *timing.value);
    REQUIRE_FALSE(malformed_scroll);
    CHECK(malformed_scroll.diagnostics.back().code == timing_error_code_t::invalid_scroll);

    chart.scrolls[0].multiplier = {-1, 1};
    const auto cap = build_scroll_speed_index(chart, *timing.value,
                                              {.maximum_events = 10, .maximum_segments = 1});
    REQUIRE_FALSE(cap);
    CHECK(cap.diagnostics.back().code == timing_error_code_t::capacity_exceeded);
    const auto boundary_cap = build_scroll_speed_index(
        chart, *timing.value,
        {.maximum_events = 10, .maximum_timing_boundaries = 1, .maximum_segments = 10});
    REQUIRE_FALSE(boundary_cap);
    CHECK(boundary_cap.diagnostics.back().code == timing_error_code_t::capacity_exceeded);

    const auto built = build_scroll_speed_index(chart, *timing.value);
    REQUIRE(built);
    auto changed = chart;
    changed.scrolls[0].multiplier = {2, 1};
    CHECK_FALSE(is_scroll_speed_index_current(*built.index, changed, *timing.value));
    const auto negative_row = scroll_speed_at(*built.index, *timing.value, {-1, 1});
    const auto invalid_row = scroll_speed_at(*built.index, *timing.value, {0, 0});
    REQUIRE_FALSE(negative_row);
    REQUIRE_FALSE(invalid_row);

    auto invalid_speed_chart = base_chart();
    invalid_speed_chart.speeds.push_back(
        {.id = object_id_t{71}, .position = {measure_id_t{1}, 0}, .multiplier = {-1, 1}});
    const auto invalid_speed_timing = timing_index_t::from(invalid_speed_chart);
    REQUIRE(invalid_speed_timing.value);
    const auto invalid_speed =
        build_scroll_speed_index(invalid_speed_chart, *invalid_speed_timing.value);
    REQUIRE_FALSE(invalid_speed);
    CHECK(invalid_speed.diagnostics.back().code == timing_error_code_t::invalid_speed);

    auto overflow_chart = base_chart();
    overflow_chart.scrolls.push_back({.id = object_id_t{72},
                                      .position = {measure_id_t{2}, 719},
                                      .multiplier = {std::numeric_limits<std::int64_t>::max(), 1}});
    overflow_chart.speeds.push_back({.id = object_id_t{73},
                                     .position = {measure_id_t{2}, 719},
                                     .multiplier = {std::numeric_limits<std::int64_t>::max(), 1}});
    const auto overflow_timing = timing_index_t::from(overflow_chart);
    REQUIRE(overflow_timing.value);
    const auto overflow_index = build_scroll_speed_index(overflow_chart, *overflow_timing.value);
    REQUIRE_FALSE(overflow_index);
    CHECK(overflow_index.diagnostics.back().code == timing_error_code_t::arithmetic_overflow);
}
