#include <wormedit/core/bpm_editor.h>
#include <wormedit/core/command.h>
#include <wormedit/core/sound_pieces.h>
#include <wormedit/core/timing.h>
#include <wormedit/formats/osu_mania.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <span>
#include <string>
#include <vector>

using namespace wormedit;

namespace {
constexpr std::uint32_t rate = 44'100;

// Eight sections of eight measures at 220 BPM, imported with a millisecond beat length.
auto sectioned_song() -> song_document_t {
    chart_document_t chart{.id = chart_id_t{2}, .divisions_per_standard_measure = 960,
                           .beat_zero_audio_offset_seconds = {-23, 50'000}};
    for (std::uint64_t measure = 1; measure <= 64; ++measure)
        chart.measures.push_back({.id = measure_id_t{measure}, .definition = {{1, 1}, meter_t{4, 4}}});
    for (std::uint64_t section = 0; section < 8; ++section)
        chart.bpms.push_back({.id = object_id_t{10 + section},
                              .position = {measure_id_t{1 + section * 8}, 0},
                              .beats_per_minute = {60'000'000'000, 272'727'273}});
    song_document_t song{.id = song_id_t{1}};
    song.charts.push_back(std::move(chart));
    return song;
}

// Fits leave 60 * beats * rate / frames. Different beat counts share no factors, so the exact sum
// of the sections' durations outgrows 64 bits.
auto fitted_song() -> song_document_t {
    auto song = sectioned_song();
    constexpr std::array<std::int64_t, 8> beats{41, 43, 47, 53, 59, 61, 67, 71};
    for (std::size_t section = 0; section < beats.size(); ++section)
        song.charts.front().bpms[section].beats_per_minute = {
            60 * beats[section] * rate, static_cast<std::uint64_t>(12'027 * beats[section] + 1)};
    return song;
}

// Drags the beat one measure into a section later, releases it, and returns whether it landed.
auto is_fit_landing(document_history_t& history, std::uint64_t section, std::uint64_t frames) -> bool {
    const auto chart = chart_id_t{2};
    const auto begun = beat_interval_drag_t::propose(history.document, chart, object_id_t{10 + section},
                                                     {measure_id_t{2 + section * 8}, 240}, rate);
    if (!begun.value) return false;
    const auto target = begun.value->payload.original_sample_frame + frames;
    const auto dragged = begun.value->revise(history.document, {}, target);
    if (!dragged.value || !dragged.diagnostics.empty() || !apply_proposal(history, *dragged.value))
        return false;
    const auto timing = timing_index_t::from(*history.read_chart(chart), {.allow_bounded_clock = true});
    const auto at = timing.value ? timing.value->seconds_at((1 + section * 8) * 960 + 240)
                                 : timing_query_result_t{};
    const auto frame = at ? sample_frame_at(*at.seconds, rate, sample_rounding_t::nearest_ties_to_even)
                          : sample_frame_result_t{};
    return frame && *frame.frame == target;
}

// Import adjusts each BPM so that its section, which ends in a fractional measure, lasts a whole
// number of microseconds. Other measure lengths lose that, and the exact sum overflows.
auto imported_fractional_song() -> song_document_t {
    const std::string source =
        "osu file format v14\n[General]\nMode:3\n[Difficulty]\nCircleSize:4\n[TimingPoints]\n"
        "0,272.727273,3,2,0,15,1,0\n17230,272.727273,4,2,0,15,1,0\n20503,272.727273,6,2,0,15,1,0\n"
        "30321,272.727273,4,2,0,15,1,0\n55412,272.727273,2,2,0,15,1,0\n55957,272.727273,4,2,0,15,1,0\n"
        "67513,461.538462,4,2,0,15,1,0\n82302,428.571428571429,4,2,0,15,1,0\n"
        "92592,272.727273,4,2,0,15,1,0\n96410,272.727273,7,2,0,15,1,0\n"
        "108146,272.727273,4,2,0,15,1,0\n144180,272.727273,3,2,0,15,1,0\n"
        "[HitObjects]\n64,192,150000,1,0,0:0:0:0:\n";
    auto parsed = parse_osu_mania_bytes(std::as_bytes(std::span(source)));
    REQUIRE(parsed.value);
    return *parsed.value;
}

void make_fractional_measures_whole(chart_document_t& chart) {
    for (auto& measure : chart.measures)
        if (measure.definition.length.numerator * 4 % measure.definition.length.denominator != 0)
            measure.definition = {.length = {1, 1}};
}
} // namespace

TEST_CASE("beat fit works on a chart whose exact timing overflows", "[unit][core][timing][beat-fit]") {
    document_history_t history{fitted_song()};
    REQUIRE_FALSE(timing_index_t::from(history.document.charts.front()).value);
    for (std::uint64_t section = 0; section < 8; ++section) {
        CAPTURE(section);
        CHECK(is_fit_landing(history, section, 137 + section));
    }
}

TEST_CASE("beat fit works after imported fractional measures are resized",
          "[unit][core][timing][beat-fit]") {
    auto song = imported_fractional_song();
    auto& chart = song.charts.front();
    REQUIRE(timing_index_t::from(chart).value);
    make_fractional_measures_whole(chart);
    REQUIRE_FALSE(timing_index_t::from(chart).value);

    const document_history_t history{song};
    const auto begun = beat_interval_drag_t::propose(history.document, chart.id, chart.bpms[1].id,
        {measure_id_t{chart.bpms[1].position.measure.value}, 240}, rate);
    REQUIRE(begun.value);
    const auto target = begun.value->payload.original_sample_frame + 97;
    const auto dragged = begun.value->revise(history.document, {}, target);
    REQUIRE(dragged.value);
    CHECK(dragged.diagnostics.empty());
}

TEST_CASE("repeated beat fits keep landing and keep usable BPMs", "[unit][core][timing][beat-fit]") {
    document_history_t history{sectioned_song()};
    std::vector<std::uint64_t> failed;
    for (std::uint64_t step = 0; step < 64; ++step)
        if (!is_fit_landing(history, step * 5 % 8, 1 + step * 37 % 251)) failed.push_back(step);
    CHECK(failed == std::vector<std::uint64_t>{});
    const auto widest = std::ranges::max(history.document.charts.front().bpms, {},
        [](const auto& bpm) { return bpm.beats_per_minute.denominator; });
    CHECK(widest.beats_per_minute.denominator <= 1'000'000'000);
}

TEST_CASE("whole rows have a time when only their section's ends fit exact timing",
          "[unit][core][timing][beat-fit]") {
    // The 245'760 rows of the section cancel a factor of the BPM that a row inside it keeps.
    chart_document_t chart{.id = chart_id_t{2}, .divisions_per_standard_measure = 960,
                           .beat_zero_audio_offset_seconds = {-1'000'003, 999'999'937}};
    for (std::uint64_t measure = 1; measure <= 256; ++measure)
        chart.measures.push_back({.id = measure_id_t{measure}, .definition = {{1, 1}, meter_t{4, 4}}});
    chart.bpms = {{.id = object_id_t{10}, .position = {measure_id_t{1}, 0},
                   .beats_per_minute = {245'760'000'000, 1'117'090'909}}};
    const auto timing = timing_index_t::from(chart);
    REQUIRE(timing.value);
    REQUIRE_FALSE(timing.value->bounded_clock);
    std::vector<std::uint64_t> untimed;
    for (std::uint64_t row = 0; row < timing.value->total_rows; row += 7)
        if (!timing.value->seconds_at(row)) untimed.push_back(row);
    CHECK(untimed == std::vector<std::uint64_t>{});
}

TEST_CASE("slices are placed in a chart whose exact timing overflows",
          "[unit][core][timing][beat-fit]") {
    const auto song = fitted_song();
    const auto rows = rows_of_sound_frames(song.charts.front(), std::array<std::uint64_t, 2>{0, rate},
                                           rate, std::nullopt);
    REQUIRE(rows);
    REQUIRE(rows->size() == 2);
    CHECK(rows->front() < rows->back());
}
