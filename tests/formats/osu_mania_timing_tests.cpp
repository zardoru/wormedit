#include "osu_mania_test_fixture.h"

#include <wormedit/core/timing.h>
#include <wormedit/formats/osu_mania.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace wormedit::osu_mania_test;

namespace {

auto timing_errors(const wormedit::timing_build_outcome_t& built) -> std::string {
    std::string result;
    for (const auto& diagnostic : built.diagnostics) result += diagnostic.message + "\n";
    return result;
}

void check_core_note_time(const wormedit::chart_document_t& chart, std::string_view source_prefix,
                          long double milliseconds, long double tolerance) {
    const auto built = wormedit::timing_index_t::from(chart);
    INFO(timing_errors(built));
    REQUIRE(built.value);
    const auto indexed = wormedit::measure_index_t::from(chart);
    const auto& measures = indexed;
    REQUIRE(measures);
    const auto* note = source_note(chart, source_prefix);
    REQUIRE(note);
    const auto time = built.value->seconds_at(*measures, note->position);
    REQUIRE(time);
    const auto actual_ms = static_cast<long double>(time.seconds->numerator) * 1000.0L /
                           time.seconds->denominator;
    CHECK(std::fabs(actual_ms - milliseconds) <= tolerance);
    if (actual_ms >= 0) CHECK(wormedit::sample_frame_at(*time.seconds, 48'000));
}

void check_hold_endpoint(const wormedit::note_t& note, const wormedit::measure_index_t& measures,
                          const wormedit::timing_index_t& timing) {
    REQUIRE(note.end);
    CHECK(measures.row_of(*note.end) > measures.row_of(note.position));
    CHECK(timing.seconds_at(measures, *note.end));
}

void check_positive_holds(const wormedit::chart_document_t& chart, std::size_t expected) {
    const auto timing = wormedit::timing_index_t::from(chart);
    REQUIRE(timing.value);
    const auto indexed = wormedit::measure_index_t::from(chart);
    const auto& measures = indexed;
    REQUIRE(measures);
    std::size_t count{};
    for (const auto& measure : chart.measures)
        for (const auto& note : measure.notes) {
            check_hold_endpoint(note, *measures, *timing.value);
            ++count;
        }
    CHECK(count == expected);
}

void check_simple_bpm(std::string_view beat, std::int64_t expected) {
    const auto source = timing_fixture("0," + std::string(beat) + ",4,0,0,100,1,0\n",
                                      "64,192,1000,1,0,0:0:0:0:\n");
    const auto parsed = parse_inline(source);
    REQUIRE(parsed.value);
    const auto& chart = parsed.value->charts.front();
    REQUIRE(chart.bpms.size() == 1);
    CHECK((chart.bpms.front().beats_per_minute == wormedit::signed_rational_t{expected, 1}));
    CHECK(wormedit::timing_index_t::from(chart).value);
}

void check_origin_roundtrip(int origin) {
    const auto time = std::to_string(origin);
    const auto source = timing_fixture(time + ",500,4,0,0,100,1,0\n",
        "64,192," + time + ",1,0,0:0:0:0:\n");
    const auto parsed = parse_inline(source);
    REQUIRE(parsed.value);
    check_core_note_time(parsed.value->charts.front(), "64,192," + time + ",", origin, 1.0e-9L);
    const auto reopened = native_reopen(*parsed.value);
    CHECK(reopened.charts.front().beat_zero_audio_offset_seconds ==
          parsed.value->charts.front().beat_zero_audio_offset_seconds);
    const auto written = write_inline(reopened);
    REQUIRE(written.value);
    const auto reimported = parse_inline(*written.value);
    REQUIRE(reimported.value);
    check_core_note_time(reimported.value->charts.front(), "64,192," + time + ",", origin, 1.0e-9L);
}

void check_zero_origin_output(const std::string& text) {
    const auto reimported = parse_inline(text);
    REQUIRE(reimported.value);
    CHECK(reimported.value->charts.front().beat_zero_audio_offset_seconds.numerator == 0);
    check_core_note_time(reimported.value->charts.front(), "64,192,0,", 0, 1.0e-9L);
}

auto position_for_source(const wormedit::chart_document_t& chart, std::string_view prefix)
    -> std::optional<wormedit::local_position_t> {
    const auto* note = source_note(chart, prefix);
    return note ? std::optional{note->position} : std::nullopt;
}

} // namespace

TEST_CASE("osu!mania import rewires measures at effective timing points only",
          "[unit][format][osu-mania]") {
    const auto result = wormedit::parse_osu_mania_bytes(bytes(rewiring_source));
    REQUIRE(result.value.has_value());
    CHECK(result.ok());
    REQUIRE(result.value->charts.size() == 1);
    const auto& chart = result.value->charts.front();
    CHECK(chart.source_family == wormedit::format_family_t::osu_mania);
    CHECK(chart.divisions_per_standard_measure >= 960);
    REQUIRE(chart.measures.size() == 4);
    CHECK((chart.measures[1].definition.length == wormedit::rational_t{3, 4}));
    CHECK_FALSE(chart.measures[1].definition.meter.has_value());
    CHECK((chart.measures[2].definition.length == wormedit::rational_t{1, 2}));
    CHECK((chart.measures[2].definition.meter ==
           std::optional<wormedit::meter_t>{wormedit::meter_t{2, 4}}));
    CHECK((chart.measures[3].definition.length == wormedit::rational_t{3, 4}));
    REQUIRE(chart.measures[3].definition.meter.has_value());
    CHECK((*chart.measures[3].definition.meter == wormedit::meter_t{3, 4}));

    const auto at_zero = position_for_source(chart, "128,192,1000,");
    const auto at_first_reset = position_for_source(chart, "256,192,1500,");
    const auto at_second_reset = position_for_source(chart, "320,192,2499,");
    const auto after_second_reset = position_for_source(chart, "384,192,2500,");
    REQUIRE(at_zero.has_value());
    REQUIRE(at_first_reset.has_value());
    REQUIRE(at_second_reset.has_value());
    REQUIRE(after_second_reset.has_value());
    CHECK(at_zero->measure == chart.measures[1].id);
    CHECK(at_first_reset->measure == chart.measures[2].id);
    CHECK(at_first_reset->row == 0);
    CHECK(at_second_reset->measure == chart.measures[3].id);
    CHECK(at_second_reset->row == 0);
    CHECK(after_second_reset->measure == chart.measures[3].id);
    CHECK(after_second_reset->row > 0);

    const auto negative_note = position_for_source(chart, "64,192,-500,");
    REQUIRE(negative_note.has_value());
    CHECK(negative_note->measure == chart.measures[0].id);
    const auto spanning_hold = position_for_source(chart, "192,192,1400,");
    REQUIRE(spanning_hold.has_value());
    const auto& hold_measure =
        chart.measures[static_cast<std::size_t>(spanning_hold->measure.value - 1)];
    const auto hold = std::ranges::find_if(hold_measure.notes, [](const auto& note) {
        return note.provenance.source_spelling.read().starts_with("192,192,1400,");
    });
    REQUIRE(hold != hold_measure.notes.end());
    REQUIRE(hold->end.has_value());
    CHECK(hold->end->measure == chart.measures[3].id);

    REQUIRE(chart.scrolls.size() == 2);
    CHECK(chart.scrolls.front().position.measure == chart.measures[1].id);
    CHECK((chart.scrolls.back().multiplier == wormedit::signed_rational_t{1, 1}));
    REQUIRE(chart.bpms.size() == 5);
    CHECK(chart.bpms[0].position.measure == chart.measures[1].id);
    CHECK(chart.bpms[1].position.measure == chart.measures[2].id);
    CHECK(chart.bpms[2].position == chart.bpms[3].position);
    CHECK((chart.bpms[2].beats_per_minute == wormedit::signed_rational_t{150, 1}));
    REQUIRE(chart.kiai.size() == 3);
    CHECK(chart.kiai[1].enabled);
    CHECK(chart.kiai[1].retained_effect_bits == 9);
    CHECK_FALSE(chart.kiai[2].enabled);

    REQUIRE(chart.bookmarks.size() == 2);
    CHECK(chart.bookmarks[0].anchor == wormedit::marker_anchor_t::audio_time);
    CHECK(chart.bookmarks[0].audio_milliseconds == 1000);
    CHECK(chart.bookmarks[1].audio_milliseconds == 2500);
    CHECK(result.value->metadata.ordered_search_tags ==
          std::vector<std::string>{"one", "two-three"});
    CHECK(result.value->metadata.title == "Rewiring check");
    CHECK(chart.metadata.name == "Timing reset fixture");
    REQUIRE(chart.lane_layouts.size() == 1);
    CHECK(chart.lane_layouts.front().layout.lanes.size() == 4);
    CHECK(std::ranges::any_of(
        chart.metadata.format_groups.front().ordered_fields, [](const auto& field) {
            return field.first == "Metadata.UnknownField" && field.second == "retain me";
        }));
    CHECK(std::ranges::any_of(chart.metadata.format_groups.front().ordered_fields,
                              [](const auto& field) {
                                  return field.first == "osu.suppressed_bar_line_displacement_ms";
                              }));
    CHECK(std::ranges::any_of(chart.metadata.format_groups.front().ordered_fields,
                              [](const auto& field) {
                                  return field.first.ends_with(".time") && field.second == "1000";
                              }));
    CHECK(result.value->resources.size() == 3);
    CHECK(result.value->visual_assets.size() == 2);
    CHECK(chart.bga_events.size() == 2);
    const auto diagnostics = wormedit::validate_document(*result.value);
    CHECK(diagnostics.empty());
}

TEST_CASE("osu!mania accepts decimal resets and preserves positive tiny hold spans",
          "[unit][format][osu-mania][timing][quantization]") {
    constexpr std::string_view source = R"osu(osu file format v128
[General]
Mode:3
[Difficulty]
CircleSize:4
[TimingPoints]
0,500,4,0,0,100,1,0
1000.1234,499.875,4,0,0,100,1,0
2000.2345,500.125,4,0,0,100,1,0
3000.3456,499.75,4,0,0,100,1,0
[HitObjects]
64,192,1000.1,128,0,1000.2:0:0:0:
)osu";
    const auto imported = parse_inline(source);
    REQUIRE(imported.value.has_value());
    CHECK(imported.ok());
    CHECK(std::ranges::any_of(imported.diagnostics, [](const auto& diagnostic) {
        return diagnostic.code == wormedit::osu_mania_parse_diagnostic_code_t::timing_quantization &&
               diagnostic.severity == wormedit::diagnostic_severity_t::warning;
    }));
    const auto& chart = imported.value->charts.front();
    CHECK(chart.divisions_per_standard_measure == 960);
    check_positive_holds(chart, 1);
    CHECK(wormedit::validate_document(*imported.value).empty());
}

TEST_CASE("osu!mania preserves colliding positive holds including the last editable row",
          "[unit][format][osu-mania][timing][quantization]") {
    const auto source = timing_fixture("0,500,4,0,0,100,1,0\n",
        "64,192,20.1,128,0,20.2:0:0:0:\n"
        "128,192,1999.8,128,0,1999.9:0:0:0:\n", "128");
    const auto parsed = parse_inline(source);
    REQUIRE(parsed.value);
    CHECK(wormedit::validate_document(*parsed.value).empty());
    const auto& chart = parsed.value->charts.front();
    REQUIRE(chart.measures.size() == 2);
    check_positive_holds(chart, 2);
    check_core_note_time(chart, "64,192,20.1,", 20.1L, 3.0L);
    check_core_note_time(chart, "128,192,1999.8,", 1999.8L, 3.0L);
    const auto limited = wormedit::parse_osu_mania_bytes(bytes(source), {.max_measures = 1});
    CHECK_FALSE(limited.value);
    CHECK(has_code(limited, wormedit::osu_mania_parse_diagnostic_code_t::measure_limit));
}

TEST_CASE("osu!mania retains source origin and initializes a prefix with the source tempo",
          "[unit][format][osu-mania][timing][native-project]") {
    const auto source = timing_fixture("1000,400,4,0,0,100,1,0\n",
        "64,192,0,1,0,0:0:0:0:\n128,192,1000,1,0,0:0:0:0:\n");
    const auto parsed = parse_inline(source);
    REQUIRE(parsed.value);
    const auto& chart = parsed.value->charts.front();
    CHECK((chart.beat_zero_audio_offset_seconds == wormedit::signed_rational_t{-3, 5}));
    const auto initial = std::ranges::find_if(chart.bpms, [&](const auto& bpm) {
        return bpm.position == wormedit::local_position_t{chart.measures.front().id, 0};
    });
    REQUIRE(initial != chart.bpms.end());
    CHECK((initial->beats_per_minute == wormedit::signed_rational_t{150, 1}));
    check_core_note_time(chart, "64,192,0,", 0, 1.0e-9L);
    check_core_note_time(chart, "128,192,1000,", 1000, 1.0e-9L);
    const auto reopened = native_reopen(*parsed.value);
    check_core_note_time(reopened.charts.front(), "64,192,0,", 0, 1.0e-9L);
}

TEST_CASE("osu!mania source origins survive native and osu writing without legacy inference",
          "[unit][format][osu-mania][timing][native-project][writer]") {
    for (const auto origin : {-1500, 0, 1000}) check_origin_roundtrip(origin);
}

TEST_CASE("osu!mania preserves ordinary exact constant BPM values",
          "[unit][format][osu-mania][timing]") {
    check_simple_bpm("500", 120);
    check_simple_bpm("400", 150);
    check_simple_bpm("379.74683544304", 158);
}

TEST_CASE("osu!mania bounds many short decimal measures without losing a positive hold",
          "[unit][format][osu-mania][timing][quantization]") {
    std::string timing;
    for (int index = 0; index < 256; ++index)
        timing += std::to_string(index * 7.123456789) + "," +
                  std::to_string(500.0 + index * 0.0003) + ",4,0,0,100,1,0\n";
    const auto parsed = parse_inline(timing_fixture(timing,
        "64,192,0,1,0,0:0:0:0:\n192,192,2000,128,0,2001:0:0:0:\n"));
    REQUIRE(parsed.value);
    const auto& chart = parsed.value->charts.front();
    CHECK(chart.divisions_per_standard_measure == 96'000);
    CHECK(chart.measures.size() >= 256);
    CHECK(wormedit::validate_document(*parsed.value).empty());
    check_core_note_time(chart, "64,192,0,", 0, 1.0e-9L);
    check_core_note_time(chart, "192,192,2000,", 2000, 3.0L);
}

TEST_CASE("osu!mania fast and near-stop reset geometry has bounded playback timing",
          "[unit][format][osu-mania][timing][quantization]") {
    constexpr std::string_view timing =
        "-1518,379.74683544304,4,2,0,10,1,0\n"
        "82222.110759493,0.059990521497603,4,2,0,10,1,0\n"
        "82223.070607837,379.74683544304,4,2,0,10,1,0\n"
        "106710.83112752,60000000,4,2,0,10,1,0\n"
        "107470.3247984,379.74683544304,4,2,0,10,1,0\n";
    const auto parsed = parse_inline(timing_fixture(timing,
        "64,192,82223,1,0,0:0:0:0:\n"
        "128,192,106716,1,0,0:0:0:0:\n"
        "192,192,106715,128,0,107660:0:0:0:\n"));
    REQUIRE(parsed.value);
    CHECK(wormedit::validate_document(*parsed.value).empty());
    const auto& chart = parsed.value->charts.front();
    CHECK(chart.divisions_per_standard_measure == 96'000'000);
    check_core_note_time(chart, "64,192,82223,", 82223, 0.001L);
    check_core_note_time(chart, "128,192,106716,", 106716, 6.0L);
    check_core_note_time(chart, "192,192,106715,", 106715, 6.0L);
    const auto written = write_inline(*parsed.value);
    REQUIRE(written.value);
    const auto reimported = parse_inline(*written.value);
    REQUIRE(reimported.value);
    CHECK(wormedit::timing_index_t::from(reimported.value->charts.front()).value);
}

TEST_CASE("osu!mania keeps zero source origin after a BPM edit with retained provenance",
          "[unit][format][osu-mania][timing][writer]") {
    auto parsed = parse_inline(timing_fixture(
        "0,500,4,0,0,100,1,0\n1000,500,4,0,0,100,1,0\n",
        "64,192,0,1,0,0:0:0:0:\n192,192,1000,1,0,0:0:0:0:\n"));
    REQUIRE(parsed.value);
    auto& chart = parsed.value->charts.front();
    REQUIRE(chart.bpms.size() == 2);
    chart.bpms.front().beats_per_minute = {240, 1};
    const auto written = write_inline(*parsed.value);
    REQUIRE(written.value);
    CHECK(written.value->find("64,192,0,1,") != std::string::npos);
    CHECK(written.value->find("192,192,500,1,") != std::string::npos);
    check_zero_origin_output(*written.value);
}

namespace {

auto red_timing_lines(const std::string& osu) -> std::vector<std::string> {
    std::vector<std::string> lines;
    const auto begin = osu.find("[TimingPoints]");
    const auto end = osu.find("[HitObjects]");
    REQUIRE(begin != std::string::npos);
    REQUIRE(end != std::string::npos);
    std::size_t cursor = osu.find('\n', begin) + 1;
    while (cursor < end) {
        const auto next = osu.find('\n', cursor);
        const auto line = osu.substr(cursor, next - cursor);
        const auto uninherited_at = [&] {
            std::size_t position = 0;
            for (int skipped = 0; skipped < 6; ++skipped) {
                position = line.find(',', position);
                if (position == std::string::npos) return false;
                ++position;
            }
            return line.compare(position, 2, "1,") == 0;
        }();
        if (uninherited_at) lines.push_back(line);
        cursor = next + 1;
    }
    return lines;
}

// Red (uninherited) lines after parsing an osu! timing section and writing it back.
auto round_trip_red_lines(std::string_view timing, std::string_view hits) -> std::size_t {
    const auto parsed = parse_inline(timing_fixture(timing, hits));
    REQUIRE(parsed.value);
    REQUIRE(parsed.value->charts.front().measures.size() > 3);
    const auto written = write_inline(*parsed.value);
    REQUIRE(written.value);
    return red_timing_lines(*written.value).size();
}

} // namespace

TEST_CASE("osu!mania writer emits red lines only where BPM or meter changes",
          "[unit][format][osu-mania][timing][writer]") {
    const auto hits = std::string("64,192,0,1,0,0:0:0:0:\n64,192,9000,1,0,0:0:0:0:\n");
    // Constant BPM and meter yields a single red line; a meter change keeps its own.
    CHECK(round_trip_red_lines("0,500,4,0,0,100,1,0\n", hits) == 1);
    CHECK(round_trip_red_lines("0,500,4,0,0,100,1,0\n4000,500,3,0,0,100,1,0\n", hits) == 2);
}

TEST_CASE("osu!mania keeps near-stop timing distinct inside a suppressed-barline measure",
          "[unit][format][osu-mania][timing][quantization]") {
    const auto parsed = parse_inline(timing_fixture(
        "0,500,4,0,0,100,1,0\n"
        "1000,60000000,4,0,0,100,1,8\n"
        "1759.493,500,4,0,0,100,1,8\n",
        "64,192,1005,1,0,0:0:0:0:\n"
        "192,192,1004,128,0,1800:0:0:0:\n"));
    REQUIRE(parsed.value);
    const auto& chart = parsed.value->charts.front();
    REQUIRE(chart.bpms.size() == 3);
    CHECK(chart.bpms[1].position != chart.bpms[2].position);
    check_core_note_time(chart, "64,192,1005,", 1005, 6.0L);
    check_core_note_time(chart, "192,192,1004,", 1004, 6.0L);
    CHECK(wormedit::validate_document(*parsed.value).empty());
}

TEST_CASE("osu!mania rejects source-grid bounds and effective timing product overflow",
          "[unit][format][osu-mania][timing][negative][bounds]") {
    for (const auto time : {"9223372036854776", "-9223372036854776"}) {
        INFO(time);
        const auto parsed = parse_inline(timing_fixture(std::string(time) + ",500,4,0,0,100,1,0\n", ""));
        CHECK_FALSE(parsed.value);
        CHECK(has_code(parsed, wormedit::osu_mania_parse_diagnostic_code_t::invalid_timing_point));
    }
    const auto large_span = parse_inline(timing_fixture(
        "-9223372036854774,10000000000000000,4,0,0,100,1,0\n"
        "9223372036854774,10000000000000000,4,0,0,100,1,0\n", ""));
    CHECK_FALSE(large_span.value);
    CHECK(has_code(large_span, wormedit::osu_mania_parse_diagnostic_code_t::invalid_timing_point));
}

TEST_CASE("osu!mania preserves exact source origins near both microsecond grid bounds",
          "[unit][format][osu-mania][timing][bounds]") {
    const std::array cases{
        std::pair{std::int64_t{-9'223'372'036'854'774},
                  wormedit::signed_rational_t{-4'611'686'018'427'387, 500}},
        std::pair{std::int64_t{9'223'372'036'854'772},
                  wormedit::signed_rational_t{2'305'843'009'213'693, 250}}};
    for (const auto& [milliseconds, expected] : cases) {
        INFO(milliseconds);
        const auto parsed = parse_inline(timing_fixture(
            std::to_string(milliseconds) + ",0.5,4,0,0,100,1,0\n", ""));
        REQUIRE(parsed.value);
        const auto& chart = parsed.value->charts.front();
        CHECK(chart.beat_zero_audio_offset_seconds == expected);
        CHECK(wormedit::validate_document(*parsed.value).empty());
    }
}

TEST_CASE("osu!mania source origins keep fractional microsecond half ties away from zero",
          "[unit][format][osu-mania][timing][bounds]") {
    const std::array cases{
        std::pair{"-1.2345", wormedit::signed_rational_t{-247, 200'000}},
        std::pair{"1.2345", wormedit::signed_rational_t{247, 200'000}},
        std::pair{"-0.0005", wormedit::signed_rational_t{-1, 1'000'000}},
        std::pair{"0.0005", wormedit::signed_rational_t{1, 1'000'000}},
        std::pair{"1.2344999999", wormedit::signed_rational_t{617, 500'000}},
        std::pair{"-1.2344999999", wormedit::signed_rational_t{-617, 500'000}},
        std::pair{"1.2345000001", wormedit::signed_rational_t{247, 200'000}},
        std::pair{"-1.2345000001", wormedit::signed_rational_t{-247, 200'000}}};
    for (const auto& [milliseconds, expected] : cases) {
        INFO(milliseconds);
        const auto parsed = parse_inline(timing_fixture(
            std::string(milliseconds) + ",500,4,0,0,100,1,0\n", ""));
        REQUIRE(parsed.value);
        CHECK(parsed.value->charts.front().beat_zero_audio_offset_seconds == expected);
    }
}

TEST_CASE("osu!mania keeps a valid old barline immediately before a timing reset",
          "[unit][format][osu-mania][timing]") {
    constexpr std::string_view source = R"osu(osu file format v14
[General]
Mode:3
[Difficulty]
CircleSize:4
[TimingPoints]
0,500,4,0,0,100,1,0
2001,500,4,0,0,100,1,0
[HitObjects]
128,192,2000,1,0,0:0:0:0:
256,192,2001,1,0,0:0:0:0:
)osu";
    const auto result = wormedit::parse_osu_mania_bytes(bytes(source));
    REQUIRE(result.value.has_value());
    const auto& chart = result.value->charts.front();
    REQUIRE(chart.measures.size() == 3);
    const auto before_reset = position_for_source(chart, "128,192,2000,");
    const auto at_reset = position_for_source(chart, "256,192,2001,");
    REQUIRE(before_reset.has_value());
    REQUIRE(at_reset.has_value());
    CHECK(before_reset->measure == chart.measures[1].id);
    CHECK(before_reset->row == 0);
    CHECK(at_reset->measure == chart.measures[2].id);
    CHECK(at_reset->row == 0);
}

TEST_CASE("osu!mania omitted first barline changes measure geometry and x=512 clamps",
          "[unit][format][osu-mania][timing]") {
    constexpr std::string_view source = R"osu(osu file format v14
[General]
Mode:3
[Difficulty]
CircleSize:4
[TimingPoints]
0,500,4,0,0,100,1,8
[HitObjects]
512,192,0,1,0,0:0:0:0:
0,192,2000,1,0,0:0:0:0:
)osu";
    const auto result = wormedit::parse_osu_mania_bytes(bytes(source));
    REQUIRE(result.value.has_value());
    const auto& chart = result.value->charts.front();
    REQUIRE(chart.measures.size() == 2);
    const auto at_omitted_barline = position_for_source(chart, "512,192,0,");
    const auto at_next_barline = position_for_source(chart, "0,192,2000,");
    REQUIRE(at_omitted_barline.has_value());
    REQUIRE(at_next_barline.has_value());
    CHECK(at_omitted_barline->measure == chart.measures.front().id);
    CHECK(at_omitted_barline->row > 0);
    CHECK(at_next_barline->measure == chart.measures.back().id);
    CHECK(at_next_barline->row == 0);
    const auto omitted_boundary_note =
        std::ranges::find_if(chart.measures.front().notes, [](const auto& note) {
            return note.provenance.source_spelling.read().starts_with("512,192,0,");
        });
    REQUIRE(omitted_boundary_note != chart.measures.front().notes.end());
    CHECK(omitted_boundary_note->lane == chart.lane_layouts.front().layout.lanes.back().id);
    CHECK(std::ranges::any_of(chart.kiai,
                              [](const auto& effect) { return effect.retained_effect_bits == 8; }));
}

TEST_CASE("osu!mania integrates beat distance across an omitted mid-measure tempo reset",
          "[unit][format][osu-mania][timing]") {
    constexpr std::string_view source = R"osu(osu file format v14
[General]
Mode:3
[Difficulty]
CircleSize:4
[TimingPoints]
0,500,4,0,0,100,1,0
1000,250,4,0,0,100,1,8
[HitObjects]
64,192,1000,1,0,0:0:0:0:
192,192,1500,1,0,0:0:0:0:
320,192,2000,1,0,0:0:0:0:
)osu";
    const auto result = wormedit::parse_osu_mania_bytes(bytes(source));
    REQUIRE(result.value.has_value());
    const auto& chart = result.value->charts.front();
    REQUIRE(chart.measures.size() == 2);
    CHECK((chart.measures[0].definition.length == wormedit::rational_t{3, 2}));
    CHECK_FALSE(chart.measures[0].definition.meter.has_value());

    const auto at_tempo_reset = position_for_source(chart, "64,192,1000,");
    const auto within_new_tempo = position_for_source(chart, "192,192,1500,");
    const auto at_next_boundary = position_for_source(chart, "320,192,2000,");
    REQUIRE(at_tempo_reset.has_value());
    REQUIRE(within_new_tempo.has_value());
    REQUIRE(at_next_boundary.has_value());
    CHECK(at_tempo_reset->measure == chart.measures[0].id);
    CHECK(chart.divisions_per_standard_measure % 2 == 0);
    CHECK(at_tempo_reset->row == chart.divisions_per_standard_measure / 2);
    CHECK(within_new_tempo->measure == chart.measures[0].id);
    CHECK(within_new_tempo->row == chart.divisions_per_standard_measure);
    CHECK(at_next_boundary->measure == chart.measures[1].id);
    CHECK(at_next_boundary->row == 0);

    const auto written = write_inline(*result.value);
    REQUIRE(written.value.has_value());
    const auto reimported = parse_inline(*written.value);
    REQUIRE(reimported.value.has_value());
    const auto& round_tripped = reimported.value->charts.front();
    INFO(*written.value);
    REQUIRE(round_tripped.measures.size() == chart.measures.size());
    CHECK(round_tripped.measures[0].definition.length == chart.measures[0].definition.length);
    CHECK(note_source_times(round_tripped) == note_source_times(chart));
}

TEST_CASE("osu!mania export bakes parametric SV recipes into inherited timing points",
          "[unit][format][osu-mania][sv-recipe]") {
    const auto parsed = parse_inline(rewiring_source);
    REQUIRE(parsed.value.has_value());
    auto song = *parsed.value;
    auto& chart = song.charts.front();
    REQUIRE(chart.measures.size() >= 2);
    chart.scrolls.clear();
    chart.sv_recipes.push_back({
        .id = wormedit::recipe_id_t{900002},
        .name = "export guard",
        .range = {{chart.measures[0].id, 0}, {chart.measures[1].id, 0}},
        .output = wormedit::sv_recipe_output_t::sv,
        .curve = wormedit::sv_recipe_curve_t::constant,
        .parameters = {.value_from = {2, 1}},
    });
    const auto written = write_inline(song);
    REQUIRE(written.value.has_value());
    const auto reparsed = parse_inline(*written.value);
    REQUIRE(reparsed.value.has_value());
    CHECK(std::ranges::any_of(reparsed.value->charts.front().scrolls, [](const auto& event) {
        return event.multiplier == wormedit::signed_rational_t{2, 1};
    }));
    CHECK(chart.scrolls.empty());
    CHECK(chart.sv_recipes.size() == 1);
}

TEST_CASE("osu!mania import aligns a millisecond-rounded red line with its notes",
          "[unit][format][osu-mania][writer]") {
    // The red line's true phase is -1518.5 ms; stable osu! stored it and every note
    // in whole milliseconds, which left the notes a row off the editor grid.
    constexpr std::array<int, 24> times{0,    95,   190,  285,  380,  475,  570,  665,
                                        760,  855,  950,  1045, 1140, 1235, 1330, 1425,
                                        1519, 1614, 1709, 1804, 1899, 1994, 2089, 2184};
    std::string source = "osu file format v14\n[General]\nMode: 3\n[Metadata]\nTitle:Phase\n"
                         "Artist:A\nCreator:C\nVersion:4K\n[Difficulty]\nCircleSize:4\n"
                         "[TimingPoints]\n-1518,379.74683544304,4,2,0,10,1,0\n[HitObjects]\n";
    for (std::size_t index = 0; index < times.size(); ++index)
        source += std::to_string(64 + 128 * (index % 4)) + ",192," + std::to_string(times[index]) +
                  ",1,0,0:0:0:0:\n";

    const auto imported = parse_inline(source);
    REQUIRE(imported.value.has_value());
    const auto& chart = imported.value->charts.front();
    for (const auto& measure : chart.measures)
        for (const auto& note : measure.notes) {
            CAPTURE(note.provenance.source_spelling, note.position.row);
            CHECK(note.position.row % 60 == 0);
        }
    const auto downbeat = position_for_source(chart, "64,192,0,");
    REQUIRE(downbeat.has_value());
    CHECK(downbeat->measure == chart.measures[1].id);
    CHECK(downbeat->row == 0);

    const auto written = write_inline(*imported.value);
    REQUIRE(written.value.has_value());
    for (std::size_t index = 0; index < times.size(); ++index) {
        const auto line = "," + std::to_string(times[index]) + ",1,0,";
        CAPTURE(times[index]);
        CHECK(written.value->find(line) != std::string::npos);
    }
}
