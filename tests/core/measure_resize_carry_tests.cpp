#include <wormedit/core/measure_editor.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

using namespace wormedit;

namespace {
constexpr chart_id_t chart_id{2};
constexpr object_id_t early_note{30};
constexpr object_id_t late_note{31};
constexpr object_id_t late_bpm{41};

// Four 960-row measures: a note early in the first, a note and a BPM change in the third.
auto carry_song() -> song_document_t {
    song_document_t song{
        .id = song_id_t{1},
        .revision = 1,
        .charts = {{.id = chart_id,
                    .divisions_per_standard_measure = 960,
                    .measures = {{.id = measure_id_t{10}, .notes = {{.id = early_note,
                                      .position = {measure_id_t{10}, 240}, .lane = lane_id_t{1}}}},
                                 {.id = measure_id_t{11}},
                                 {.id = measure_id_t{12}, .notes = {{.id = late_note,
                                      .position = {measure_id_t{12}, 480}, .lane = lane_id_t{1}}}},
                                 {.id = measure_id_t{13}}},
                    .lane_layouts = {{.id = object_id_t{21}, .position = {measure_id_t{10}, 0},
                                      .layout = {.profile_id = "one",
                                                 .lanes = {{.id = lane_id_t{1}, .name = "Key 1"}}}}},
                    .bpms = {{.id = object_id_t{40}, .position = {measure_id_t{10}, 0},
                              .beats_per_minute = {120, 1}},
                             {.id = late_bpm, .position = {measure_id_t{12}, 0},
                              .beats_per_minute = {220, 1}}}}}};
    REQUIRE(validate_document(song).empty());
    return song;
}

auto resize(document_history_t& history, std::vector<std::size_t> indices, measure_definition_t definition,
            bar_line_time_t time = bar_line_time_t::propagate) -> document_command_result_t {
    return apply_measure_edit(history, resize_measure_keep_rows_action_t{
        .chart = chart_id, .measure_indices = std::move(indices), .definition = definition,
        .bar_line_time = time});
}

auto note_position(const document_history_t& history, object_id_t id) -> local_position_t {
    const auto* note = history.document.charts.front().find_note(id);
    REQUIRE(note);
    return note->position;
}
} // namespace

TEST_CASE("a carrying measure resize keeps later content in its own measures",
          "[unit][core][measure-editor][resize-carry]") {
    // 121/120 is eight rows longer, 3/4 a beat shorter.
    const auto length = GENERATE(rational_t{121, 120}, rational_t{3, 4});
    auto history = document_history_t::from(carry_song());
    REQUIRE(resize(history, {0}, {.length = length, .meter = {}}).applied);
    const auto& chart = history.document.charts.front();
    CHECK(chart.measures[0].definition.length == length);
    CHECK(chart.measures[1].definition.length == rational_t{1, 1});
    CHECK(note_position(history, early_note) == local_position_t{measure_id_t{10}, 240});
    CHECK(note_position(history, late_note) == local_position_t{measure_id_t{12}, 480});
    CHECK(chart.bpms.back().position == local_position_t{measure_id_t{12}, 0});
}

TEST_CASE("undo restores a carrying measure resize in one step",
          "[unit][core][measure-editor][resize-carry]") {
    auto history = document_history_t::from(carry_song());
    const auto before = history.document.charts.front();
    REQUIRE(resize(history, {0}, {.length = {3, 4}, .meter = {}}).applied);
    CHECK(history.undo.size() == 1);
    REQUIRE(undo_document_command(history));
    const auto& chart = history.document.charts.front();
    CHECK(chart.measures[0].definition.length == before.measures[0].definition.length);
    CHECK(chart.measures[2].notes == before.measures[2].notes);
}

TEST_CASE("a resize keeps later content at its song rows unless told to carry it",
          "[unit][core][measure-editor][resize-carry]") {
    auto history = document_history_t::from(carry_song());
    REQUIRE(resize(history, {0}, {.length = {121, 120}, .meter = {}}, bar_line_time_t::keep_song_time).applied);
    CHECK(note_position(history, late_note) == local_position_t{measure_id_t{12}, 472});
}

TEST_CASE("a carrying resize of several measures keeps the requested meter",
          "[unit][core][measure-editor][resize-carry]") {
    auto history = document_history_t::from(carry_song());
    REQUIRE(resize(history, {1, 0}, {.length = {3, 4}, .meter = meter_t{3, 4}}).applied);
    const auto& chart = history.document.charts.front();
    CHECK(chart.measures[0].definition.meter == meter_t{3, 4});
    CHECK(chart.measures[1].definition.meter == meter_t{3, 4});
    CHECK(note_position(history, late_note) == local_position_t{measure_id_t{12}, 480});
    CHECK(history.undo.size() == 1);
}

TEST_CASE("a carrying resize works on the last measure", "[unit][core][measure-editor][resize-carry]") {
    auto history = document_history_t::from(carry_song());
    REQUIRE(resize(history, {3}, {.length = {5, 4}, .meter = {}}).applied);
    CHECK(history.document.charts.front().measures[3].definition.length == rational_t{5, 4});
    CHECK(note_position(history, late_note) == local_position_t{measure_id_t{12}, 480});
}

TEST_CASE("a carrying resize that would overlap notes changes nothing",
          "[unit][core][measure-editor][resize-carry]") {
    auto song = carry_song();
    auto& measures = song.charts.front().measures;
    measures[0].notes.front().position.row = 720;
    measures[1].notes = {{.id = object_id_t{32}, .position = {measure_id_t{11}, 0}, .lane = lane_id_t{1}}};
    auto history = document_history_t::from(std::move(song));
    const auto result = resize(history, {0}, {.length = {3, 4}, .meter = {}});
    CHECK_FALSE(result.applied);
    CHECK_FALSE(result.diagnostics.empty());
    CHECK(history.document.charts.front().measures[0].definition.length == rational_t{1, 1});
    CHECK(history.undo.empty());
}
