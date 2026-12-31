#include <wormedit/core/command.h>
#include <wormedit/core/lane_transform.h>
#include <wormedit/core/lane_order.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/generators/catch_generators_range.hpp>

#include <wormedit/formats/bms.h>

#include <algorithm>
#include <set>
#include <span>
#include <string_view>
#include <vector>

using namespace wormedit;

namespace {

constexpr auto measure = measure_id_t{3};

auto key_lane(std::uint64_t id, std::uint32_t order, stage_group_t stage = stage_group_t::none)
    -> lane_definition_t {
    return {.id = lane_id_t{id},
            .name = "Key",
            .role = lane_role_t::playable,
            .stage = stage,
            .display_order = order};
}

auto tap(std::uint64_t id, std::uint64_t lane, std::uint64_t row) -> note_t {
    return {.id = object_id_t{id}, .position = {measure, row}, .lane = lane_id_t{lane}};
}

// Scratch lane 8 plus keys 1-7, with a tap on keys 1 and 3, a scratch tap, and
// a hold on key 7.
auto seven_key_song(std::vector<lane_definition_t> lanes = {}) -> song_document_t {
    if (lanes.empty()) {
        lanes.push_back({.id = lane_id_t{8},
                         .name = "Scratch",
                         .role = lane_role_t::scratch,
                         .display_order = 0});
        for (std::uint32_t key = 1; key <= 7; ++key)
            lanes.push_back(key_lane(key, key));
    }
    auto hold = tap(14, 7, 480);
    hold.kind = note_kind_t::hold;
    hold.end = local_position_t{measure, 600};
    song_document_t song{
        .id = song_id_t{1},
        .revision = 4,
        .charts = {{
            .id = chart_id_t{2},
            .divisions_per_standard_measure = 960,
            .measures = {{.id = measure,
                          .notes = {tap(10, 1, 0), tap(11, 3, 120), tap(12, 8, 240), hold}}},
            .lane_layouts = {{.id = object_id_t{20},
                              .position = {measure, 0},
                              .layout = {.profile_id = "seven", .lanes = std::move(lanes)}}},
            .bpms = {{.id = object_id_t{21},
                      .position = {measure, 0},
                      .beats_per_minute = {120, 1}}},
        }},
    };
    REQUIRE(validate_document(song).empty());
    return song;
}

auto lane_of(const document_history_t& history, std::uint64_t note) -> std::uint64_t {
    for (const auto& item : history.document.charts.front().measures.front().notes)
        if (item.id.value == note)
            return item.lane.value;
    return 0;
}

auto has_code(const document_command_result_t& result, diagnostic_code_t code) -> bool {
    return std::ranges::any_of(result.diagnostics,
                               [code](const auto& diagnostic) { return diagnostic.code == code; });
}

const std::vector<object_id_t> all_notes{object_id_t{10}, object_id_t{11}, object_id_t{12},
                                         object_id_t{14}};

} // namespace

TEST_CASE("mirror reverses keys, keeps the scratch lane, and undoes",
          "[unit][core][lane-transform]") {
    auto history = document_history_t::from(seven_key_song());
    const auto before = history.document.charts.front().measures.front().notes;
    const auto result = apply_lane_mirror(history, {.chart = chart_id_t{2}, .notes = all_notes});
    REQUIRE(result);
    CHECK(lane_of(history, 10) == 7);
    CHECK(lane_of(history, 11) == 5);
    CHECK(lane_of(history, 12) == 8);
    CHECK(lane_of(history, 14) == 1);
    const auto& after = history.document.charts.front().measures.front().notes;
    for (std::size_t index = 0; index < after.size(); ++index) {
        CHECK(after[index].position == before[index].position);
        CHECK(after[index].kind == before[index].kind);
        CHECK(after[index].end == before[index].end);
    }
    REQUIRE(undo_document_command(history));
    CHECK(lane_of(history, 10) == 1);
    CHECK(lane_of(history, 14) == 7);
}

TEST_CASE("mirror works inside each stage of a split layout", "[unit][core][lane-transform]") {
    auto history = document_history_t::from(seven_key_song(
        {key_lane(1, 0, stage_group_t::left), key_lane(2, 1, stage_group_t::left),
         key_lane(3, 2, stage_group_t::right), key_lane(4, 3, stage_group_t::right),
         {.id = lane_id_t{8}, .name = "Scratch", .role = lane_role_t::scratch, .display_order = 4},
         key_lane(7, 5, stage_group_t::right)}));
    // Notes: 1 (left), 3 (right), 8 (scratch), 7 (right hold).
    const auto result = apply_lane_mirror(history, {.chart = chart_id_t{2}, .notes = all_notes});
    REQUIRE(result);
    CHECK(lane_of(history, 10) == 2);
    CHECK(lane_of(history, 11) == 7);
    CHECK(lane_of(history, 12) == 8);
    CHECK(lane_of(history, 14) == 3);
}

TEST_CASE("mirror of only non-playable notes is a no-op", "[unit][core][lane-transform]") {
    auto history = document_history_t::from(seven_key_song());
    const auto result =
        apply_lane_mirror(history, {.chart = chart_id_t{2}, .notes = {object_id_t{12}}});
    CHECK_FALSE(result.applied);
    CHECK(result.diagnostics.empty());
    CHECK(history.document.revision == 4);
    CHECK(history.undo.empty());
}

TEST_CASE("remap swaps lanes and rejects collisions, missing lanes and bad permutations",
          "[unit][core][lane-transform]") {
    auto history = document_history_t::from(seven_key_song());
    const auto swap = apply_lane_remap(
        history, {.chart = chart_id_t{2},
                  .notes = {object_id_t{10}, object_id_t{11}},
                  .permutation = {{lane_id_t{1}, lane_id_t{3}}, {lane_id_t{3}, lane_id_t{1}}}});
    REQUIRE(swap);
    CHECK(lane_of(history, 10) == 3);
    CHECK(lane_of(history, 11) == 1);

    // Moving only one of two same-row notes onto the other's lane would stack them.
    auto stacked = seven_key_song();
    stacked.charts.front().measures.front().notes.push_back(tap(15, 2, 0));
    auto collide = document_history_t::from(std::move(stacked));
    const auto collision = apply_lane_remap(
        collide, {.chart = chart_id_t{2},
                  .notes = {object_id_t{10}},
                  .permutation = {{lane_id_t{1}, lane_id_t{2}}, {lane_id_t{2}, lane_id_t{1}}}});
    CHECK_FALSE(collision.applied);
    CHECK(has_code(collision, diagnostic_code_t::collision));
    CHECK(collide.document.revision == 4);

    const auto missing = apply_lane_remap(
        history, {.chart = chart_id_t{2},
                  .notes = {object_id_t{10}},
                  .permutation = {{lane_id_t{3}, lane_id_t{99}}, {lane_id_t{99}, lane_id_t{3}}}});
    CHECK_FALSE(missing.applied);
    CHECK(has_code(missing, diagnostic_code_t::unknown_lane));

    const auto not_bijection =
        apply_lane_remap(history, {.chart = chart_id_t{2},
                                   .notes = {object_id_t{10}},
                                   .permutation = {{lane_id_t{1}, lane_id_t{2}}}});
    CHECK_FALSE(not_bijection.applied);
    CHECK(has_code(not_bijection, diagnostic_code_t::invalid_resolution));
}

TEST_CASE("lane transforms reject unknown notes",
          "[unit][core][lane-transform]") {
    auto history = document_history_t::from(seven_key_song());
    const auto unknown =
        apply_lane_mirror(history, {.chart = chart_id_t{2}, .notes = {object_id_t{99}}});
    CHECK_FALSE(unknown.applied);
    CHECK(has_code(unknown, diagnostic_code_t::invalid_id));
    const auto wrong_chart =
        apply_lane_mirror(history, {.chart = chart_id_t{9}, .notes = all_notes});
    CHECK_FALSE(wrong_chart.applied);
    const auto twice = apply_lane_mirror(
        history, {.chart = chart_id_t{2}, .notes = {object_id_t{10}, object_id_t{10}}});
    CHECK(has_code(twice, diagnostic_code_t::duplicate_id));
    CHECK(history.document.revision == 4);
}

namespace {
void check_lane_move(const lane_permutation_entry_t& move, lane_id_t from, lane_id_t to) {
    CHECK(move.from == from);
    CHECK(move.to == to);
}

int missing_wrap(int key, int) {
    return key + 1; // Forgot to wrap the last key.
}
} // namespace

TEST_CASE("rotation uses display order within each stage and skips scratch", "[unit][core][lane-transform]") {
    const lane_layout_t layout{.lanes = {
        key_lane(3, 2, stage_group_t::left), key_lane(1, 0, stage_group_t::left),
        key_lane(2, 1, stage_group_t::left), key_lane(4, 3, stage_group_t::right),
        {.id = lane_id_t{5}, .role = lane_role_t::scratch, .stage = stage_group_t::right}}};
    const auto rules = lane_moves();
    const auto left = std::ranges::find(rules, "rotate-left", &lane_move_t::id);
    REQUIRE(left != rules.end());
    const auto moves = build_lane_permutation(layout, left->destination);
    REQUIRE(moves.size() == 4);
    check_lane_move(moves[0], lane_id_t{1}, lane_id_t{3});
    check_lane_move(moves[1], lane_id_t{2}, lane_id_t{1});
    check_lane_move(moves[2], lane_id_t{3}, lane_id_t{2});
    check_lane_move(moves[3], lane_id_t{4}, lane_id_t{4});
}

TEST_CASE("a bad lane rule cannot publish a partial remap", "[unit][core][lane-transform]") {
    auto history = document_history_t::from(seven_key_song());
    const auto& layout = history.document.charts.front().lane_layouts.front().layout;
    const auto moves = build_lane_permutation(layout, missing_wrap);
    CHECK(moves.empty());
    const auto result = apply_lane_remap(history, {.chart = chart_id_t{2}, .notes = all_notes,
                                                   .permutation = moves});
    CHECK_FALSE(result.applied);
    CHECK(history.undo.empty());
    CHECK(lane_of(history, 10) == 1);
}

namespace {

auto shuffle(document_history_t& history, std::vector<object_id_t> notes, lane_shuffle_t scope,
             std::uint64_t seed) -> document_command_result_t {
    return apply_lane_shuffle(history, {.chart = history.document.read_charts().front()->id,
                                        .notes = std::move(notes), .scope = scope, .seed = seed});
}

auto song_with(std::vector<note_t> notes) -> song_document_t {
    auto song = seven_key_song();
    song.charts.front().measures.front().notes.edit() = std::move(notes);
    REQUIRE(validate_document(song).empty());
    return song;
}

} // namespace

TEST_CASE("Random moves each lane as a whole and keeps the scratch lane", "[unit][core][lane-transform]") {
    const auto seed = GENERATE(range(1, 20));
    auto history = document_history_t::from(song_with(
        {tap(10, 1, 0), tap(11, 2, 0), tap(12, 8, 0), tap(13, 1, 240), tap(14, 2, 240)}));
    REQUIRE(shuffle(history, {object_id_t{10}, object_id_t{11}, object_id_t{12}, object_id_t{13}, object_id_t{14}},
                    lane_shuffle_t::whole_lanes, static_cast<std::uint64_t>(seed)));
    CHECK(lane_of(history, 10) == lane_of(history, 13));
    CHECK(lane_of(history, 11) == lane_of(history, 14));
    CHECK(lane_of(history, 10) != lane_of(history, 11));
    CHECK(lane_of(history, 12) == 8);
    CHECK(history.undo.size() == 1);
}

TEST_CASE("Random keeps notes on their side of a split layout", "[unit][core][lane-transform]") {
    const auto seed = GENERATE(range(1, 10));
    auto song = seven_key_song({key_lane(1, 0, stage_group_t::left), key_lane(2, 1, stage_group_t::left),
        key_lane(3, 2, stage_group_t::right), key_lane(7, 3, stage_group_t::right),
        {.id = lane_id_t{8}, .name = "Scratch", .role = lane_role_t::scratch, .display_order = 4}});
    auto history = document_history_t::from(std::move(song));
    REQUIRE(shuffle(history, all_notes, lane_shuffle_t::each_row, static_cast<std::uint64_t>(seed)));
    CHECK(lane_of(history, 10) <= 2);
    CHECK((lane_of(history, 11) == 3 || lane_of(history, 11) == 7));
    CHECK((lane_of(history, 14) == 3 || lane_of(history, 14) == 7));
}

TEST_CASE("S-Random fills the only free lanes around holds and unselected notes",
          "[unit][core][lane-transform]") {
    const auto seed = GENERATE(range(1, 20));
    // At row 240 a selected hold and four unselected taps leave two lanes for the chord.
    auto hold = tap(10, 1, 0);
    hold.kind = note_kind_t::hold;
    hold.end = local_position_t{measure, 480};
    auto history = document_history_t::from(song_with({hold, tap(11, 2, 240), tap(12, 3, 240),
        tap(30, 4, 240), tap(31, 5, 240), tap(32, 6, 240), tap(33, 7, 240)}));
    const std::vector notes{object_id_t{10}, object_id_t{11}, object_id_t{12}};
    REQUIRE(shuffle(history, notes, lane_shuffle_t::each_row, static_cast<std::uint64_t>(seed)));
    CHECK(std::set{lane_of(history, 10), lane_of(history, 11), lane_of(history, 12)} ==
          std::set<std::uint64_t>{1, 2, 3});
}

TEST_CASE("a shuffle with nowhere to go changes nothing", "[unit][core][lane-transform]") {
    const auto scope = GENERATE(lane_shuffle_t::whole_lanes, lane_shuffle_t::each_row);
    std::vector<note_t> notes;
    for (std::uint64_t lane = 1; lane <= 7; ++lane) notes.push_back(tap(10 + lane, lane, 0));
    auto history = document_history_t::from(song_with(std::move(notes)));
    const auto result = shuffle(history, {object_id_t{11}}, scope, 1);
    CHECK_FALSE(result.applied);
    CHECK(result.diagnostics.empty());
    CHECK(history.undo.empty());
}

namespace {

auto import_two_note_bms() -> song_document_t {
    constexpr std::string_view source =
        "#PLAYER 1\n#TITLE Lanes\n#BPM 120\n#WAV01 kick.wav\n#00111:01000000\n#00112:00010000\n";
    auto parsed = parse_bms_bytes(std::as_bytes(std::span{source.data(), source.size()}),
                                  {.lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(parsed.value.song);
    return std::move(*parsed.value.song);
}

auto all_notes_of(const document_history_t& history) -> std::vector<note_t> {
    std::vector<note_t> notes;
    for (const auto& measure : history.document.read_charts().front()->measures)
        notes.insert(notes.end(), measure.notes.begin(), measure.notes.end());
    return notes;
}

} // namespace

TEST_CASE("Mirror edits an imported BMS chart", "[unit][core][lane-transform]") {
    auto history = document_history_t::from(import_two_note_bms());
    const auto before = all_notes_of(history);
    const auto chart = history.document.read_charts().front()->id;
    REQUIRE(apply_lane_mirror(history, {.chart = chart, .notes = {before.at(0).id, before.at(1).id}}));
    CHECK(all_notes_of(history) != before);
    REQUIRE(undo_document_command(history));
    CHECK(all_notes_of(history) == before);
}

TEST_CASE("Random and S-Random edit an imported BMS chart", "[unit][core][lane-transform]") {
    const auto scope = GENERATE(lane_shuffle_t::whole_lanes, lane_shuffle_t::each_row);
    auto history = document_history_t::from(import_two_note_bms());
    const auto before = all_notes_of(history);
    REQUIRE(shuffle(history, {before.at(0).id, before.at(1).id}, scope, 3));
    CHECK(all_notes_of(history) != before);
}
