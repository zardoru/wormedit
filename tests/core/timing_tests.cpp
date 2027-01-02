#include "timing_test_fixture.h"
#include <wormedit/core/rational.h>
#include <wormedit/core/timing.h>
#include "../../src/core/timing_arithmetic.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <source_location>
#include <utility>

using namespace wormedit;
using namespace wormedit::timing_test;

namespace {

// Structural timing data from the original x-Aria charts, with no audio/note
// assets required. Keep the irregular meters and dense hex-BPM ramp intact.
auto aria_timing_chart() -> chart_document_t {
    auto chart = base_chart();
    chart.divisions_per_standard_measure = 3840;
    chart.beat_zero_audio_offset_seconds = {0, 1};
    chart.measures.clear();
    for (std::uint64_t index = 0; index < 85; ++index) {
        rational_t length{1, 1};
        if (index >= 49 && index <= 56) length = {1, 2};
        if (index == 57) length = {5, 4};
        chart.measures.push_back({.id = measure_id_t{index + 1},
                                  .definition = {length, std::nullopt}});
    }
    chart.bpms = {
        {.id = object_id_t{100}, .position = {measure_id_t{1}, 0},
         .beats_per_minute = {130, 1}},
        {.id = object_id_t{101}, .position = {measure_id_t{50}, 0},
         .beats_per_minute = {65, 1}}};
    constexpr std::array<int, 14> ramp{66, 71, 76, 81, 86, 91, 96, 101, 106, 111,
                                       116, 121, 126, 130};
    for (std::size_t index = 0; index < ramp.size(); ++index) {
        chart.bpms.push_back({.id = object_id_t{102 + index},
                              .position = {measure_id_t{59}, index * 40},
                              .beats_per_minute = {ramp[index], 1}});
    }
    return chart;
}

auto bounded_segment_round_trip(const timing_index_t& timing, const timing_segment_t& segment)
    -> bool {
    const auto forward = timing.seconds_at(exact_chart_row_t{segment.begin_row, {1, 4}});
    if (!forward) return false;
    const auto inverse = timing.row_at(*forward.seconds);
    if (!inverse) return false;
    const auto row = static_cast<long double>(inverse.absolute_row->numerator) /
                     inverse.absolute_row->denominator;
    return std::abs(row - (static_cast<long double>(segment.begin_row) + 0.25L)) < 1e-6L;
}

} // namespace

TEST_CASE("exact timing distinguishes delay event and stop departure boundaries",
          "[unit][core][timing]") {
    auto chart = base_chart();
    chart.pauses = {
        {.id = object_id_t{20},
         .position = {measure_id_t{1}, 240},
         .kind = pause_kind_t::stop,
         .duration = {48, 1},
         .source_unit = pause_unit_t::bms_stop_ticks,
         .provenance = {.source_order = 1}},
        {.id = object_id_t{21},
         .position = {measure_id_t{1}, 240},
         .kind = pause_kind_t::delay,
         .duration = {500, 1},
         .source_unit = pause_unit_t::milliseconds,
         .provenance = {.source_order = 2}},
    };

    const auto built = timing_index_t::from(chart);
    REQUIRE(built.value);
    REQUIRE(built.diagnostics.empty());
    const auto& timing = *built.value;
    CHECK(seconds_at(timing, 0) == signed_rational_t{1, 1});
    CHECK(seconds_at(timing, 240, timing_boundary_side_t::before_delays) ==
          signed_rational_t{3, 2});
    CHECK(seconds_at(timing, 240) == signed_rational_t{2, 1});
    CHECK(seconds_at(timing, 240, timing_boundary_side_t::after_stops) == signed_rational_t{5, 2});
    CHECK(seconds_at(timing, 480) == signed_rational_t{3, 1});
    CHECK(seconds_at(timing, 960) == signed_rational_t{4, 1});
    CHECK(seconds_at(timing, 1'200) == signed_rational_t{5, 1});
}

TEST_CASE("fractional grid rows retain exact timing across tempo and warp boundaries",
          "[unit][core][timing][grid]") {
    auto chart = base_chart();
    const auto built = timing_index_t::from(chart);
    REQUIRE(built.value);
    const auto& timing = *built.value;
    const auto before_change = timing.seconds_at(exact_chart_row_t{959, {1, 2}});
    const auto after_change = timing.seconds_at(exact_chart_row_t{960, {1, 2}});
    REQUIRE(before_change);
    REQUIRE(after_change);
    CHECK(*before_change.seconds == signed_rational_t{2'879, 960});
    CHECK(*after_change.seconds == signed_rational_t{1'441, 480});
    CHECK_FALSE(timing.seconds_at(exact_chart_row_t{960, {1, 0}}));
    CHECK_FALSE(timing.seconds_at(exact_chart_row_t{960, {2, 2}}));

    chart.warps.push_back(
        {.id = object_id_t{30}, .span = {{measure_id_t{1}, 480}, {measure_id_t{2}, 0}}});
    const auto warped = timing_index_t::from(chart);
    REQUIRE(warped.value);
    const auto inside = warped.value->seconds_at(exact_chart_row_t{720, {1, 2}});
    REQUIRE(inside);
    CHECK(inside.inside_warp);
    CHECK(*inside.seconds == signed_rational_t{2, 1});
}

TEST_CASE("chart waveform pointer resolves fractional rows to source frames",
          "[unit][core][timing][waveform-pointer]") {
    const auto built = timing_index_t::from(base_chart());
    REQUIRE(built.value);
    const auto& timing = *built.value;
    CHECK(sample_frame_at_chart_y(timing, 0.0, 240.0, 60.0, 300.0, 48'000) == 72'000);
    CHECK(sample_frame_at_chart_y(timing, 0.0, 240.0, 90.0, 300.0, 48'000) == 84'000);
    CHECK(sample_frame_at_chart_y(timing, 240.0, 240.0, 60.0, 300.0, 48'000) == 192'000);
    CHECK(sample_frame_at_chart_y(timing, -60.0, 240.0, 120.0, 300.0, 48'000) == 72'000);
    CHECK_FALSE(sample_frame_at_chart_y(timing, -60.0, 240.0, 30.0, 300.0, 48'000));
    CHECK_FALSE(sample_frame_at_chart_y(timing, 0.0, 240.0, -1.0, 300.0, 48'000));
    CHECK_FALSE(sample_frame_at_chart_y(timing, 0.0, 240.0, 60.0, 300.0, 0));
}

TEST_CASE("timing preview projects rows onto the fixed source waveform",
          "[unit][core][timing][preview-projection]") {
    auto chart = base_chart();
    const auto original = timing_index_t::from(chart);
    REQUIRE(original.value);
    chart.bpms.front().beats_per_minute = {60, 1};
    const auto proposed = timing_index_t::from(chart);
    REQUIRE(proposed.value);
    CHECK(proposed_timing_y_on_fixed_waveform(*original.value, *proposed.value, {480, {}}, 0.0,
                                              240.0) == 240.0);
    CHECK(proposed_timing_y_on_fixed_waveform(*original.value, *proposed.value, {240, {}}, 30.0,
                                              240.0) == 90.0);

    chart = base_chart();
    chart.beat_zero_audio_offset_seconds = {2, 1};
    const auto offset = timing_index_t::from(chart);
    REQUIRE(offset.value);
    CHECK(proposed_timing_y_on_fixed_waveform(*original.value, *offset.value, {240, {}}, 0.0,
                                              240.0) == 180.0);

    chart = base_chart();
    chart.warps.push_back(
        {.id = object_id_t{30}, .span = {{measure_id_t{1}, 480}, {measure_id_t{2}, 0}}});
    const auto warped = timing_index_t::from(chart);
    REQUIRE(warped.value);
    CHECK(proposed_timing_y_on_fixed_waveform(*warped.value, *warped.value, {720, {1, 2}}, 0.0,
                                              240.0) == 180.125);
    CHECK_FALSE(
        proposed_timing_y_on_fixed_waveform(*original.value, *proposed.value, {480, {}}, 0.0, 0.0));
}

TEST_CASE("interval beat fitting solves exact source frames across pauses and warps",
          "[unit][core][timing][beat-fit]") {
    auto chart = base_chart();
    const auto beat = local_position_t{measure_id_t{1}, 480};
    const auto fit = [&](std::uint64_t frame) {
        return fit_beat_interval(chart, object_id_t{10}, beat, frame, 48'000);
    };
    auto proposed = fit(3 * 48'000);
    REQUIRE(proposed);
    CHECK(proposed.beats_per_minute == signed_rational_t{60, 1});
    proposed = fit(112'000);
    REQUIRE(proposed);
    CHECK(proposed.beats_per_minute == signed_rational_t{90, 1});

    chart.pauses.push_back({.id = object_id_t{19},
                            .position = {measure_id_t{1}, 0},
                            .kind = pause_kind_t::delay,
                            .duration = {1, 1},
                            .source_unit = pause_unit_t::beats});
    proposed = fit(4 * 48'000);
    REQUIRE(proposed);
    CHECK(proposed.beats_per_minute == signed_rational_t{60, 1});
    chart.pauses.clear();

    chart.pauses.push_back({.id = object_id_t{20},
                            .position = {measure_id_t{1}, 240},
                            .kind = pause_kind_t::stop,
                            .duration = {1, 1},
                            .source_unit = pause_unit_t::seconds});
    proposed = fit(4 * 48'000);
    REQUIRE(proposed);
    CHECK(proposed.beats_per_minute == signed_rational_t{60, 1});

    chart.pauses.front().duration = {48, 1};
    chart.pauses.front().source_unit = pause_unit_t::bms_stop_ticks;
    proposed = fit(4 * 48'000);
    REQUIRE(proposed);
    CHECK(proposed.beats_per_minute == signed_rational_t{60, 1});

    chart.pauses.clear();
    chart.warps.push_back(
        {.id = object_id_t{21}, .span = {{measure_id_t{1}, 240}, {measure_id_t{1}, 480}}});
    proposed = fit(2 * 48'000);
    REQUIRE(proposed);
    CHECK(proposed.beats_per_minute == signed_rational_t{60, 1});
}

TEST_CASE("interval beat fitting rejects conflicts and unreachable targets",
          "[unit][core][timing][beat-fit]") {
    auto chart = base_chart();
    const auto beat = local_position_t{measure_id_t{1}, 480};
    chart.timing_anchors.push_back({.id = object_id_t{30},
                                    .position = beat,
                                    .source_sample_frame = 2 * 48'000,
                                    .locked = true});
    auto fit = fit_beat_interval(chart, object_id_t{10}, beat, 3 * 48'000, 48'000);
    REQUIRE_FALSE(fit);
    REQUIRE(fit.error);
    CHECK(fit.error->code == timing_error_code_t::locked_anchor_conflict);

    chart.timing_anchors.clear();
    fit = fit_beat_interval(chart, object_id_t{10}, beat, 48'000, 48'000);
    REQUIRE_FALSE(fit);
    REQUIRE(fit.error);
    CHECK(fit.error->code == timing_error_code_t::invalid_fit);
    fit = fit_beat_interval(chart, object_id_t{10}, {measure_id_t{2}, 240}, 4 * 48'000, 48'000);
    REQUIRE_FALSE(fit);
    REQUIRE(fit.error);
    CHECK(fit.error->code == timing_error_code_t::invalid_fit);
}

TEST_CASE("warps consume no elapsed time and suppress interior pauses and events",
          "[unit][core][timing][warp]") {
    auto chart = base_chart();
    chart.warps.push_back(
        {.id = object_id_t{30}, .span = {{measure_id_t{1}, 480}, {measure_id_t{2}, 0}}});
    chart.pauses.push_back({.id = object_id_t{31},
                            .position = {measure_id_t{1}, 720},
                            .kind = pause_kind_t::stop,
                            .duration = {2, 1},
                            .source_unit = pause_unit_t::seconds});

    const auto built = timing_index_t::from(chart);
    REQUIRE(built.value);
    REQUIRE(built.diagnostics.size() == 1);
    CHECK(built.diagnostics[0].severity == diagnostic_severity_t::warning);
    const auto& timing = *built.value;
    const auto begin = timing.seconds_at(480);
    const auto inside = timing.seconds_at(720);
    const auto end = timing.seconds_at(960);
    REQUIRE(begin);
    REQUIRE(inside);
    REQUIRE(end);
    CHECK(begin.inside_warp);
    CHECK(inside.inside_warp);
    CHECK_FALSE(end.inside_warp);
    CHECK(*begin.seconds == signed_rational_t{2, 1});
    CHECK(*inside.seconds == signed_rational_t{2, 1});
    CHECK(*end.seconds == signed_rational_t{2, 1});
    CHECK(seconds_at(timing, 1'200) == signed_rational_t{3, 1});
}

TEST_CASE("inverse timing maps delays and stops to their row and preserves fractional rows",
          "[unit][core][timing][inverse]") {
    auto chart = base_chart();
    chart.pauses = {
        {.id = object_id_t{20},
         .position = {measure_id_t{1}, 240},
         .kind = pause_kind_t::stop,
         .duration = {48, 1},
         .source_unit = pause_unit_t::bms_stop_ticks},
        {.id = object_id_t{21},
         .position = {measure_id_t{1}, 240},
         .kind = pause_kind_t::delay,
         .duration = {500, 1},
         .source_unit = pause_unit_t::milliseconds},
    };
    const auto built = timing_index_t::from(chart);
    REQUIRE(built.value);
    const auto& timing = *built.value;

    CHECK(row_at(timing, {5, 4}) == signed_rational_t{120, 1});
    CHECK(row_at(timing, {3, 2}) == signed_rational_t{240, 1});
    CHECK(row_at(timing, {7, 4}) == signed_rational_t{240, 1});
    CHECK(row_at(timing, {2, 1}) == signed_rational_t{240, 1});
    CHECK(row_at(timing, {9, 4}) == signed_rational_t{240, 1});
    CHECK(row_at(timing, {5, 2}) == signed_rational_t{240, 1});
    CHECK(row_at(timing, {11, 4}) == signed_rational_t{360, 1});

    // At 120 BPM one row is 1/480 second, so this exact audio time is row 247/2.
    CHECK(row_at(timing, {1'207, 960}) == signed_rational_t{247, 2});
    CHECK(row_at(timing, seconds_at(timing, 240, timing_boundary_side_t::before_delays)) ==
          signed_rational_t{240, 1});
    CHECK(row_at(timing, seconds_at(timing, 240)) == signed_rational_t{240, 1});
    CHECK(row_at(timing, seconds_at(timing, 240, timing_boundary_side_t::after_stops)) ==
          signed_rational_t{240, 1});
}

TEST_CASE("inverse timing exposes the selected side of a half-open warp plateau",
          "[unit][core][timing][inverse][warp]") {
    auto chart = base_chart();
    chart.warps.push_back(
        {.id = object_id_t{30}, .span = {{measure_id_t{1}, 480}, {measure_id_t{2}, 0}}});
    const auto built = timing_index_t::from(chart);
    REQUIRE(built.value);
    const auto& timing = *built.value;

    const auto entry = timing.row_at({2, 1});
    REQUIRE(entry);
    CHECK(entry.absolute_row == signed_rational_t{480, 1});
    CHECK(entry.inside_warp);
    const auto exit =
        timing.row_at({2, 1}, {.warp_side = timing_warp_inverse_side_t::exit});
    REQUIRE(exit);
    CHECK(exit.absolute_row == signed_rational_t{960, 1});
    CHECK_FALSE(exit.inside_warp);
    CHECK(row_at(timing, {9, 4}) == signed_rational_t{1'020, 1});

    const auto begin_round_trip = timing.seconds_at(480);
    const auto end_round_trip = timing.seconds_at(960);
    REQUIRE(begin_round_trip);
    REQUIRE(end_round_trip);
    CHECK(*begin_round_trip.seconds == *end_round_trip.seconds);
    CHECK(row_at(timing, *begin_round_trip.seconds,
                 {.warp_side = timing_warp_inverse_side_t::entry}) == signed_rational_t{480, 1});
    CHECK(row_at(timing, *end_round_trip.seconds,
                 {.warp_side = timing_warp_inverse_side_t::exit}) == signed_rational_t{960, 1});
}

TEST_CASE("inverse timing honors signed beat-zero offsets and reports bounded failures",
          "[unit][core][timing][inverse][bounds]") {
    auto chart = base_chart();
    chart.beat_zero_audio_offset_seconds = {-1, 1};
    const auto built = timing_index_t::from(chart);
    REQUIRE(built.value);
    const auto& timing = *built.value;

    CHECK(row_at(timing, {-1, 1}) == signed_rational_t{0, 1});
    CHECK(row_at(timing, {-3, 4}) == signed_rational_t{120, 1});
    const auto too_early = timing.row_at({-3, 2});
    REQUIRE_FALSE(too_early);
    CHECK(too_early.error->code == timing_error_code_t::position_out_of_range);
    const auto pre_zero = timing.row_at({-3, 2}, {.extrapolate_before_chart = true});
    REQUIRE(pre_zero);
    CHECK(pre_zero.absolute_row == signed_rational_t{-240, 1});
    const auto too_late = timing.row_at({10, 1});
    REQUIRE_FALSE(too_late);
    CHECK(too_late.error->code == timing_error_code_t::position_out_of_range);
    const auto invalid_rational = timing.row_at({0, 0});
    REQUIRE_FALSE(invalid_rational);
    CHECK(invalid_rational.error->code == timing_error_code_t::invalid_document);

    chart.beat_zero_audio_offset_seconds = {};
    const auto zero_offset = timing_index_t::from(chart);
    REQUIRE(zero_offset.value);
    const auto unrepresentable =
        zero_offset.value->row_at({std::numeric_limits<std::int64_t>::max(),
                                                 std::numeric_limits<std::uint64_t>::max() - 2});
    REQUIRE_FALSE(unrepresentable);
    CHECK(unrepresentable.error->code == timing_error_code_t::arithmetic_overflow);
}

TEST_CASE("same-row BPM source order controls beat-derived pause duration",
          "[unit][core][timing][ordering]") {
    auto chart = base_chart();
    chart.beat_zero_audio_offset_seconds = {};
    chart.bpms[0].provenance.source_order = 1;
    chart.bpms.push_back({.id = object_id_t{12},
                          .position = {measure_id_t{1}, 0},
                          .beats_per_minute = {60, 1},
                          .provenance = {.source_order = 2}});
    chart.pauses.push_back({.id = object_id_t{22},
                            .position = {measure_id_t{1}, 0},
                            .kind = pause_kind_t::stop,
                            .duration = {1, 1},
                            .source_unit = pause_unit_t::beats});

    const auto built = timing_index_t::from(chart);
    REQUIRE(built.value);
    CHECK(seconds_at(*built.value, 0) == signed_rational_t{});
    CHECK(seconds_at(*built.value, 0, timing_boundary_side_t::after_stops) ==
          signed_rational_t{1, 1});
    CHECK(seconds_at(*built.value, 240) == signed_rational_t{2, 1});
}

TEST_CASE("sample-frame conversion is exact with explicit rounding",
          "[unit][core][timing][sample-frame]") {
    CHECK(sample_frame_at({1, 2}, 44'100).frame == 22'050);
    CHECK(sample_frame_at({1, 2}, 1, sample_rounding_t::floor).frame == 0);
    CHECK(sample_frame_at({1, 2}, 1, sample_rounding_t::ceil).frame == 1);
    CHECK(sample_frame_at({1, 2}, 1, sample_rounding_t::nearest_ties_to_even).frame == 0);
    CHECK(sample_frame_at({3, 2}, 1, sample_rounding_t::nearest_ties_to_even).frame == 2);
}

TEST_CASE("sample-frame conversion rejects negative times",
          "[unit][core][timing][sample-frame]") {
    const auto negative = sample_frame_t::from({-1, 2}, 44'100);
    REQUIRE_FALSE(negative);
    REQUIRE(negative.error().has_value());
    CHECK(negative.error()->code == timing_error_code_t::negative_sample_frame);
}

TEST_CASE("sample-frame conversion divides a wide coprime rational",
          "[unit][core][timing][sample-frame]") {
    const auto near_one = sample_frame_at(
        {9'000'000'000'000'000'001LL, 100'000'000'000'000'003ULL}, 48'000,
        sample_rounding_t::nearest_ties_to_even);
    REQUIRE(near_one);
    CHECK(near_one.frame == 4'320'000);
}

TEST_CASE("sample-frame conversion handles the osu cursor time at 44.1 kHz",
          "[unit][core][timing][sample-frame]") {
    const auto cursor_row = sample_frame_at(
        {1'046'902'753'305'360'727LL, 14'284'000'000'000'000ULL}, 44'100,
        sample_rounding_t::floor);
    REQUIRE(cursor_row);
    CHECK(cursor_row.frame == 3'232'176);
    const auto rounded_cursor_row = sample_frame_at(
        {1'046'902'753'305'360'727LL, 14'284'000'000'000'000ULL}, 44'100,
        sample_rounding_t::ceil);
    REQUIRE(rounded_cursor_row);
    CHECK(rounded_cursor_row.frame == 3'232'177);
}

TEST_CASE("sample-frame conversion supports the full sample-rate range",
          "[unit][core][timing][sample-frame]") {
    constexpr auto rate = std::numeric_limits<std::uint32_t>::max();
    const auto maximum_rate = sample_frame_at({1, 1}, rate, sample_rounding_t::floor);
    REQUIRE(maximum_rate);
    CHECK(maximum_rate.frame == rate);
    const auto wide_maximum_rate = sample_frame_at(
        {std::numeric_limits<std::int64_t>::max(),
         static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max()) - 1},
        rate, sample_rounding_t::nearest_ties_to_even);
    REQUIRE(wide_maximum_rate);
    CHECK(wide_maximum_rate.frame == rate);
}

TEST_CASE("sample-frame conversion supports the maximum uint64 frame",
          "[unit][core][timing][sample-frame]") {
    constexpr auto maximum_frame = std::numeric_limits<std::uint64_t>::max();
    const auto exact_maximum = sample_frame_at({6'148'914'691'236'517'205LL, 1}, 3,
                                               sample_rounding_t::floor);
    REQUIRE(exact_maximum);
    CHECK(exact_maximum.frame == maximum_frame);
}

TEST_CASE("sample-frame conversion reports a rounding carry past UINT64_MAX",
          "[unit][core][timing][sample-frame]") {
    constexpr auto maximum_frame = std::numeric_limits<std::uint64_t>::max();
    const auto below_rounded_maximum = sample_frame_at(
        {8'198'552'921'648'689'607LL, 4}, 9, sample_rounding_t::floor);
    REQUIRE(below_rounded_maximum);
    CHECK(below_rounded_maximum.frame == maximum_frame);
    const auto ceil_overflow = sample_frame_at(
        {8'198'552'921'648'689'607LL, 4}, 9, sample_rounding_t::ceil);
    REQUIRE_FALSE(ceil_overflow);
    CHECK(ceil_overflow.error->code == timing_error_code_t::arithmetic_overflow);
    const auto nearest_overflow = sample_frame_at(
        {8'198'552'921'648'689'607LL, 4}, 9, sample_rounding_t::nearest_ties_to_even);
    REQUIRE_FALSE(nearest_overflow);
    CHECK(nearest_overflow.error->code == timing_error_code_t::arithmetic_overflow);
}

TEST_CASE("sample-frame conversion rejects a quotient that exceeds uint64",
          "[unit][core][timing][sample-frame]") {
    constexpr auto rate = std::numeric_limits<std::uint32_t>::max();
    const auto overflow = sample_frame_at({std::numeric_limits<std::int64_t>::max(), 1}, rate,
                                          sample_rounding_t::floor);
    REQUIRE_FALSE(overflow);
    CHECK(overflow.error->code == timing_error_code_t::arithmetic_overflow);
    const auto invalid = sample_frame_at({1, 0}, rate);
    REQUIRE_FALSE(invalid);
    CHECK(invalid.error->code == timing_error_code_t::invalid_document);
}

TEST_CASE("timing index permits an explicit discontinuity-profile override",
          "[unit][core][timing][preview][discontinuity]") {
    auto chart = base_chart();
    chart.source_family = format_family_t::bmson;
    const auto timing = timing_index_t::from(
        chart, {.discontinuity_profile = timing_discontinuity_profile_t::canonical});
    REQUIRE(timing.value);
    CHECK(timing.value->discontinuity_profile == timing_discontinuity_profile_t::canonical);

    const auto invalid = timing_index_t::from(
        chart, {.discontinuity_profile = static_cast<timing_discontinuity_profile_t>(255)});
    REQUIRE_FALSE(invalid.value);
    CHECK(invalid.diagnostics.back().code == timing_error_code_t::invalid_document);
}

TEST_CASE("timing rational sums preserve representable wide cancellation",
          "[unit][core][timing][wide]") {
    using timing_arithmetic::sum;
    const auto maximum = std::numeric_limits<std::int64_t>::max();
    const auto minimum = std::numeric_limits<std::int64_t>::min();
    CHECK(sum({maximum, 2}, {maximum, 2}) == signed_rational_t{maximum, 1});
    CHECK(sum({maximum, 3}, {-maximum, 2}) == signed_rational_t{-maximum, 6});
    CHECK(sum({minimum, 1}, {minimum, 1}, true) == signed_rational_t{0, 1});
    CHECK(sum({minimum, 2}, {minimum, 2}) == signed_rational_t{minimum, 1});
    CHECK(sum({1, 10'000'000'000'000'000'000ULL}, {1, 15'000'000'000'000'000'000ULL}) ==
          signed_rational_t{1, 6'000'000'000'000'000'000ULL});
}

TEST_CASE("timing rational sums reject invalid and genuinely unrepresentable results",
          "[unit][core][timing][wide]") {
    using timing_arithmetic::sum;
    CHECK_FALSE(sum({std::numeric_limits<std::int64_t>::max(), 1}, {1, 1}));
    CHECK_FALSE(sum({std::numeric_limits<std::int64_t>::min(), 1}, {1, 1}, true));
    CHECK_FALSE(sum({1, 0}, {1, 1}));
    CHECK_FALSE(sum({6'566'130'408'425'776'333, 59'618'142'813'797'568}, {5, 232}));
}

TEST_CASE("bounded timing clock rounds ties evenly and rejects excessive times",
          "[unit][core][timing][bounded]") {
    using namespace timing_arithmetic;
    CHECK(clock_ticks({1, 2'000'000'000'000}) == 0);
    CHECK(clock_ticks({3, 2'000'000'000'000}) == 2);
    CHECK(clock_ticks({-3, 2'000'000'000'000}) == -2);
    CHECK_FALSE(clock_ticks({1, 0}));
    CHECK_FALSE(clock_ticks({std::numeric_limits<std::int64_t>::max(), 1}));
}

TEST_CASE("bounded timing tick addition preserves the full signed range",
          "[unit][core][timing][bounded]") {
    using namespace timing_arithmetic;
    CHECK(advance_ticks(std::numeric_limits<std::int64_t>::min(), negative_limit) == 0);
    CHECK(advance_ticks(-1, positive_limit + 1) == std::numeric_limits<std::int64_t>::max());
    CHECK_FALSE(advance_ticks(1, positive_limit));
}

TEST_CASE("bounded timing interpolation preserves half rows across negative time",
          "[unit][core][timing][bounded]") {
    using namespace timing_arithmetic;
    CHECK(interpolate_clock(-10, 10, {1, 2}, 1) == signed_rational_t{0, 1});
    CHECK(interpolate_clock(0, 3, {1, 2}, 1) == signed_rational_t{1, 500'000'000'000});
    CHECK(interpolate_row(0, 1, -10, 10, 0) == signed_rational_t{1, 2});
    CHECK_FALSE(interpolate_row(0, 1, 1, 1, 1));
    CHECK_FALSE(interpolate_row(0, positive_limit / row_quantum + 1, 0, 1, 0));
}

TEST_CASE("dense original Aria timing requires explicit bounded clock opt in",
          "[unit][core][timing][bounded]") {
    const auto chart = aria_timing_chart();
    CHECK_FALSE(timing_index_t::from(chart).value);
    const auto built = timing_index_t::from(chart, {.allow_bounded_clock = true});
    REQUIRE(built.value);
    CHECK(built.value->bounded_clock);
    CHECK_FALSE(built.diagnostics.empty());
    CHECK(chart.bpms.back().beats_per_minute == signed_rational_t{130, 1});
}

TEST_CASE("bounded timing opt in preserves ordinary exact clocks",
          "[unit][core][timing][bounded]") {
    const auto exact = timing_index_t::from(base_chart());
    const auto allowed = timing_index_t::from(base_chart(), {.allow_bounded_clock = true});
    REQUIRE(exact.value);
    REQUIRE(allowed.value);
    CHECK_FALSE(allowed.value->bounded_clock);
    CHECK(allowed.diagnostics.empty());
    CHECK(seconds_at(*allowed.value, 1) == seconds_at(*exact.value, 1));
}

TEST_CASE("dense Aria bounded clock retains precise chart completion samples",
          "[unit][core][timing][bounded]") {
    const auto built = timing_index_t::from(aria_timing_chart(), {.allow_bounded_clock = true});
    REQUIRE(built.value);
    const auto end = built.value->seconds_at(built.value->total_rows);
    REQUIRE(end);
    const auto frame = sample_frame_at(*end.seconds, 44100);
    REQUIRE(frame);
    CHECK(*frame.frame == 7'046'944);
}

TEST_CASE("bounded timing rejects excessive clock and row ranges",
          "[unit][core][timing][bounded]") {
    auto chart = aria_timing_chart();
    chart.beat_zero_audio_offset_seconds = {10'000'000, 1};
    CHECK_FALSE(timing_index_t::from(chart, {.allow_bounded_clock = true}).value);
    chart.beat_zero_audio_offset_seconds = {0, 1};
    chart.measures.back().definition.length = {3'000'000, 1};
    chart.measures.back().definition.meter.reset();
    CHECK_FALSE(timing_index_t::from(chart, {.allow_bounded_clock = true}).value);
}

TEST_CASE("bounded timing rejects positive intervals that collapse to zero",
          "[unit][core][timing][bounded]") {
    auto chart = aria_timing_chart();
    chart.bpms.back().beats_per_minute = {std::numeric_limits<std::int64_t>::max(), 1};
    CHECK_FALSE(timing_index_t::from(chart, {.allow_bounded_clock = true}).value);
}

TEST_CASE("bounded Aria forward and inverse queries cover every segment interior",
          "[unit][core][timing][bounded]") {
    const auto built = timing_index_t::from(aria_timing_chart(), {.allow_bounded_clock = true});
    REQUIRE(built.value);
    for (const auto& segment : built.value->segments) {
        CHECK(bounded_segment_round_trip(*built.value, segment));
    }
}

TEST_CASE("bounded Aria preview schedules playable events after the overflowing ramp",
          "[unit][core][timing][bounded][preview]") {
    auto chart = aria_timing_chart();
    chart.measures.back().notes.push_back({.id = object_id_t{200},
                                          .position = {measure_id_t{85}, 0},
                                          .lane = lane_id_t{1}, .sound = resource_id_t{7}});
    const auto built = timing_index_t::from(chart, {.allow_bounded_clock = true});
    REQUIRE(built.value);
    const auto schedule = build_preview_schedule(chart, *built.value);
    REQUIRE(schedule);
    REQUIRE(schedule.schedule->playable.size() == 1);
    CHECK(schedule.schedule->playable.front().sample_frame > 6'000'000);
    CHECK_FALSE(schedule.schedule->metronome.empty());
}

TEST_CASE("bounded timing respects explicitly lowered rounding capacity",
          "[unit][core][timing][bounded]") {
    CHECK_FALSE(timing_index_t::from(aria_timing_chart(),
        {.allow_bounded_clock = true, .maximum_bounded_clock_roundings = 1}).value);
    CHECK(timing_index_t::from(base_chart(),
        {.allow_bounded_clock = true, .maximum_bounded_clock_roundings = 0}).value);
}

TEST_CASE("bounded timing retains stop boundary ownership after the dense ramp",
          "[unit][core][timing][bounded]") {
    auto chart = aria_timing_chart();
    chart.pauses.push_back({.id = object_id_t{300}, .position = {measure_id_t{70}, 0},
                            .kind = pause_kind_t::stop, .duration = {1, 4},
                            .source_unit = pause_unit_t::seconds});
    const auto built = timing_index_t::from(chart, {.allow_bounded_clock = true});
    REQUIRE(built.value);
    CHECK(row_at(*built.value, seconds_at(*built.value, 250'560)) ==
          signed_rational_t{250'560, 1});
    CHECK(row_at(*built.value, seconds_at(*built.value, 250'560,
                                         timing_boundary_side_t::after_stops)) ==
          signed_rational_t{250'560, 1});
}

TEST_CASE("bounded timing retains warp plateau entry and exit ownership",
          "[unit][core][timing][bounded]") {
    auto chart = aria_timing_chart();
    chart.warps.push_back({.id = object_id_t{301},
                           .span = {{measure_id_t{72}, 0}, {measure_id_t{73}, 0}}});
    const auto built = timing_index_t::from(chart, {.allow_bounded_clock = true});
    REQUIRE(built.value);
    const auto plateau = seconds_at(*built.value, 258'240);
    CHECK(row_at(*built.value, plateau) == signed_rational_t{258'240, 1});
    CHECK(row_at(*built.value, plateau, {.warp_side = timing_warp_inverse_side_t::exit}) ==
          signed_rational_t{262'080, 1});
}

TEST_CASE("bounded preview clock extrapolates negative rows before a positive audio offset",
          "[unit][core][timing][bounded][preview]") {
    auto chart = aria_timing_chart();
    chart.beat_zero_audio_offset_seconds = {2, 1};
    const auto built = timing_index_t::from(chart, {.allow_bounded_clock = true});
    REQUIRE(built.value);
    const auto prechart = built.value->row_at({0, 1},
                                               {.extrapolate_before_chart = true});
    REQUIRE(prechart);
    CHECK(prechart.absolute_row == signed_rational_t{-4'160, 1});
    CHECK_FALSE(built.value->row_at({0, 1}));
}

TEST_CASE("bounded clock prechart inverse preserves large in-range fractional queries",
          "[unit][core][timing][bounded][preview]") {
    auto chart = aria_timing_chart();
    chart.beat_zero_audio_offset_seconds = {3'000'000, 1};
    const auto built = timing_index_t::from(chart, {.allow_bounded_clock = true});
    REQUIRE(built.value);
    const auto query = built.value->row_at({1, 44100},
                                            {.extrapolate_before_chart = true});
    REQUIRE(query);
    const auto row = static_cast<long double>(query.absolute_row->numerator) /
                     query.absolute_row->denominator;
    CHECK(std::abs(row - (-6'240'000'000.0L + 2080.0L / 44100)) < 1e-6L);
    CHECK_FALSE(built.value->row_at({-6'000'000, 1},
                                     {.extrapolate_before_chart = true}));
}

TEST_CASE("bounded factor ratio reduces before its rounded wide quotient",
          "[unit][core][timing][bounded][wide]") {
    using namespace timing_arithmetic;
    CHECK(rounded_factor_ratio({3'000'000'000'000'000'000ULL - 22'675'737, 130, 3840,
                                 row_quantum}, {clock_quantum, 1, 240}) ==
          6'239'999'999'952'834'467ULL);
    CHECK_FALSE(rounded_factor_ratio({1, 1, 1, 1}, {0, 1, 1}));
    CHECK_FALSE(factor_product(std::array<std::uint64_t, 3>{
        std::numeric_limits<std::uint64_t>::max(),
        std::numeric_limits<std::uint64_t>::max(), 2}));
}

namespace {

void check_timing_query(bool value, std::source_location at = std::source_location::current()) {
    INFO(at.file_name() << ":" << at.line());
    CHECK(value);
}

void require_timing_query(bool value, std::source_location at = std::source_location::current()) {
    INFO(at.file_name() << ":" << at.line());
    REQUIRE(value);
}

} // namespace

TEST_CASE("Timing owner queries retain exact boundary sides and inverse options", "[unit][timing]") {
    auto chart = base_chart();
    chart.pauses = {{.id = object_id_t{90}, .position = {measure_id_t{1}, 240},
                     .kind = pause_kind_t::stop, .duration = {1, 1}}};
    const auto built = timing_index_t::from(chart);
    require_timing_query(static_cast<bool>(built.value));
    const auto& index = *built.value;
    for (const auto side : {timing_boundary_side_t::before_delays,
                            timing_boundary_side_t::event, timing_boundary_side_t::after_stops}) {
        auto shared = index.query_seconds(240, side);
        const auto member = timing_query_result_t::from(std::move(shared));
        const auto original = index.seconds_at(240, side);
        require_timing_query(static_cast<bool>(member.seconds));
        check_timing_query(static_cast<bool>(member.seconds == original.seconds));
        check_timing_query(static_cast<bool>(member.inside_warp == original.inside_warp));
    }
    auto shared_inverse = index.query_position({0, 1}, {.extrapolate_before_chart = true});
    const auto inverse = timing_position_query_result_t::from(std::move(shared_inverse));
    check_timing_query(static_cast<bool>(inverse.absolute_row == index.row_at({0, 1},
        {.extrapolate_before_chart = true}).absolute_row));
    check_timing_query(static_cast<bool>(index.row_at({0, 1}).error->code == timing_error_code_t::position_out_of_range));
}

TEST_CASE("Timing display queries name and preserve each chart end policy", "[unit][timing]") {
    const auto built = timing_index_t::from(base_chart());
    require_timing_query(static_cast<bool>(built.value));
    const auto& index = *built.value;
    const auto end = index.seconds_at(index.total_rows, timing_boundary_side_t::after_stops);
    require_timing_query(static_cast<bool>(end.seconds));
    const auto end_time = to_double(*end.seconds);
    const auto tail = signed_rational_t{end.seconds->numerator +
                                       static_cast<std::int64_t>(end.seconds->denominator),
                                       end.seconds->denominator};
    check_timing_query(!(index.row_at_approx(tail, chart_end_policy_t::reject)));
    check_timing_query(static_cast<bool>(index.row_at_approx(tail, chart_end_policy_t::clamp_to_end) ==
          std::optional<double>{static_cast<double>(index.total_rows)}));
    check_timing_query(static_cast<bool>(index.row_at_approx(tail, chart_end_policy_t::clamp_to_last_row) ==
          std::optional<double>{static_cast<double>(index.total_rows - 1)}));
    require_timing_query(static_cast<bool>(index.tail_seconds_per_row()));
    check_timing_query(static_cast<bool>(index.tail_seconds_per_row() == std::optional<double>{1.0 / 240.0}));
    check_timing_query(static_cast<bool>(index.row_at_approx(tail, chart_end_policy_t::extrapolate_tail) ==
          std::optional<double>{static_cast<double>(index.total_rows + 240)}));
    check_timing_query(static_cast<bool>(index.row_at(tail, chart_end_policy_t::extrapolate_tail).absolute_row ==
          std::optional<signed_rational_t>{{static_cast<std::int64_t>(index.total_rows + 240), 1}}));
    check_timing_query(!(index.seconds_at_approx(index.total_rows + 240)));
    check_timing_query(static_cast<bool>(index.seconds_at_approx(index.total_rows + 240, chart_end_policy_t::extrapolate_tail) ==
          std::optional<double>{end_time + 1.0}));
    check_timing_query(static_cast<bool>(index.seconds_at_approx(index.total_rows + 240, chart_end_policy_t::clamp_to_end) ==
          std::optional<double>{end_time}));
    check_timing_query(static_cast<bool>(index.seconds_at_approx(index.total_rows, chart_end_policy_t::clamp_to_last_row) ==
          index.seconds_at_approx(index.total_rows - 1)));
    check_timing_query(static_cast<bool>(index.row_at_approx({0, 1}, chart_end_policy_t::clamp_to_end) == std::optional<double>{0}));
    check_timing_query(static_cast<bool>(index.row_at_frame(static_cast<std::uint64_t>((end_time + 1) * 48000), 48000,
          chart_end_policy_t::clamp_to_last_row) ==
          std::optional<double>{static_cast<double>(index.total_rows - 1)}));
}

TEST_CASE("Timing owner display queries reject invalid clocks and frame bounds", "[unit][timing]") {
    const auto built = timing_index_t::from(base_chart());
    require_timing_query(static_cast<bool>(built.value));
    const auto& index = *built.value;
    check_timing_query(!(index.row_at_approx({1, 0}, chart_end_policy_t::clamp_to_end)));
    check_timing_query(!(index.row_at_frame(1, 0, chart_end_policy_t::clamp_to_end)));
    check_timing_query(!(index.row_at_frame(std::numeric_limits<std::uint64_t>::max(), 48000,
                                  chart_end_policy_t::clamp_to_end)));
    const timing_index_t empty;
    check_timing_query(!(empty.tail_seconds_per_row()));
    check_timing_query(!(empty.seconds_at_approx(1, chart_end_policy_t::extrapolate_tail)));
    check_timing_query(!(empty.row_at_approx({1, 1}, chart_end_policy_t::clamp_to_end)));
}

TEST_CASE("Timing frame last-row policy preserves playback clock rejection", "[unit][timing]") {
    const auto built = timing_index_t::from(base_chart());
    require_timing_query(static_cast<bool>(built.value));
    check_timing_query(!built.value->row_at_frame(0, 48000, chart_end_policy_t::clamp_to_last_row));
    check_timing_query(built.value->row_at_frame(0, 48000, chart_end_policy_t::clamp_to_end) ==
                       std::optional<double>{0});
    auto chart = base_chart();
    chart.beat_zero_audio_offset_seconds = {-100, 1};
    const auto before_zero = timing_index_t::from(chart);
    require_timing_query(static_cast<bool>(before_zero.value));
    check_timing_query(!before_zero.value->row_at_frame(0, 48000, chart_end_policy_t::clamp_to_last_row));
}

TEST_CASE("timing query adapters preserve an empty error without fabricating a diagnostic",
          "[unit][core][timing][sample-frame]") {
    auto outcome = timing_query_value_t<sample_frame_t>::from(std::nullopt);
    REQUIRE_FALSE(outcome);
    const auto legacy = sample_frame_result_t::from(std::move(outcome));
    CHECK_FALSE(legacy);
    CHECK_FALSE(legacy.error);
}

TEST_CASE("timing query value presence retains its diagnostic annotation",
          "[unit][core][timing][sample-frame]") {
    auto outcome = timing_query_value_t<sample_frame_t>::from(sample_frame_t{.frame = 7},
        std::optional<timing_diagnostic_t>{timing_diagnostic_t{
            .severity = diagnostic_severity_t::error, .code = timing_error_code_t::arithmetic_overflow,
            .message = "retained annotation"}});
    REQUIRE(outcome);
    const auto legacy = sample_frame_result_t::from(std::move(outcome));
    CHECK(legacy.frame == 7);
    REQUIRE(legacy.error);
    CHECK(legacy.error->message == "retained annotation");
}

TEST_CASE("coordinate errors retain warp metadata even without a diagnostic",
          "[unit][core][timing]") {
    auto original = timing_position_query_result_t{.absolute_row = std::nullopt, .inside_warp = true,
                                                  .error = std::nullopt};
    auto outcome = std::move(original).into_outcome();
    REQUIRE_FALSE(outcome);
    CHECK(outcome.error().inside_warp);
    const auto legacy = timing_position_query_result_t::from(std::move(outcome));
    CHECK(legacy.inside_warp);
    CHECK_FALSE(legacy.error);
}

TEST_CASE("beat fit primary outcome retains the exact fitted rational", "[unit][core][timing][beat-fit][results]") {
    auto fitted = beat_interval_fit_result_t::from(base_chart(), object_id_t{10},
        {measure_id_t{1}, 480}, 3 * 48'000, 48'000);
    REQUIRE(fitted);
    CHECK(*fitted == signed_rational_t{60, 1});
    const auto legacy = beat_interval_fit_result_t::from(std::move(fitted));
    CHECK(legacy.beats_per_minute == signed_rational_t{60, 1});
    CHECK_FALSE(legacy.error);
}

TEST_CASE("beat fit primary outcome retains invalid-fit diagnostics", "[unit][core][timing][beat-fit][results]") {
    auto fitted = beat_interval_fit_result_t::from(base_chart(), object_id_t{10},
        {measure_id_t{1}, 480}, 0, 0);
    REQUIRE_FALSE(fitted);
    CHECK(fitted.error().code == timing_error_code_t::invalid_fit);
    const auto legacy = beat_interval_fit_result_t::from(std::move(fitted));
    REQUIRE(legacy.error);
    CHECK(legacy.error->code == timing_error_code_t::invalid_fit);
    CHECK_FALSE(legacy.beats_per_minute);
}
