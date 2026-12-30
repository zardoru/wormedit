#include <wormedit/core/command.h>
#include <wormedit/core/editor_scene.h>
#include <wormedit/core/player_preview.h>
#include <wormedit/core/note_label_editor.h>
#include <wormedit/formats/native_project.h>
#include <wormedit/formats/native_project_storage.h>
#include <wormedit/persistence/command_journal.h>
#include "../support/temporary_directory.h"

#include <catch2/catch_test_macros.hpp>

#include <chrono>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <string_view>
#include <utility>

namespace {
using namespace wormedit;

// 70 minutes at 120 BPM in 4/4. Each two-second measure contains 80 taps.
constexpr std::uint64_t measure_count = 2'100;
constexpr std::uint64_t taps_per_measure = 80;
constexpr std::uint64_t note_count = measure_count * taps_per_measure;

auto build_difficulty(std::uint64_t number) -> chart_document_t {
    chart_document_t chart{.id = chart_id_t{number}, .divisions_per_standard_measure = 800};
    lane_layout_t layout{.profile_id = "performance-8k", .display_name = "Performance 8K"};
    for (std::uint32_t lane = 0; lane < 8; ++lane)
        layout.lanes.push_back(lane_definition_t::from(lane + 1, lane, stage_group_t::none));
    const auto base = (number - 1) * (note_count + 2);
    chart.lane_layouts.push_back({.id = object_id_t{base + 1}, .position = {measure_id_t{1}, 0},
                                  .layout = std::move(layout)});
    chart.bpms.push_back({.id = object_id_t{base + 2}, .position = {measure_id_t{1}, 0},
                          .beats_per_minute = {120, 1}});
    chart.measures.reserve(measure_count);
    for (std::uint64_t measure = 0; measure < measure_count; ++measure) {
        measure_chunk_t chunk{.id = measure_id_t{measure + 1}};
        chunk.notes.reserve(taps_per_measure);
        for (std::uint64_t tap = 0; tap < taps_per_measure; ++tap) {
            chunk.notes.push_back({.id = object_id_t{base + 3 + measure * taps_per_measure + tap},
                                   .position = {chunk.id, tap * 10}, .lane = lane_id_t{tap % 8 + 1},
                                   .sound = resource_id_t{1}});
        }
        chart.measures.push_back(std::move(chunk));
    }
    return chart;
}

auto build_project() -> song_document_t {
    song_document_t song{.id = song_id_t{1}, .revision = 1,
                         .audio_assets = {{.id = asset_id_t{1}, .source_path = "kick.ogg"}},
                         .resources = {{.id = resource_id_t{1}, .name = "kick", .asset = asset_id_t{1},
                                        .roles = {resource_role_t::sample}}}};
    song.charts.reserve(32);
    for (std::uint64_t difficulty = 1; difficulty <= 32; ++difficulty)
        song.charts.push_back(build_difficulty(difficulty));
    return song;
}

class phase_timer_t {
  public:
    void report(std::string_view phase) {
        const auto now = std::chrono::steady_clock::now();
        std::cout << phase << " " << std::chrono::duration<double, std::milli>(now - start_).count()
                  << " ms\n";
        start_ = std::chrono::steady_clock::now();
    }

  private:
    std::chrono::steady_clock::time_point start_{std::chrono::steady_clock::now()};
};
void check_playback(const chart_document_t& chart) {
    const auto player = player_preview_index_t::from(chart, 1);
    REQUIRE(player.value);
    CHECK(player.value->notes.size() == note_count);
    const auto schedule = preview_schedule_t::from(chart, player.value->timing);
    REQUIRE(schedule.value);
    CHECK(schedule.value->playable.size() == note_count);
    const auto end = player.value->timing.seconds_at(measure_count * chart.divisions_per_standard_measure);
    REQUIRE(end);
    CHECK(*end.seconds == (signed_rational_t{4'200, 1}));
}

void check_label_command(document_history_t& history, phase_timer_t& timer) {
    const auto& last = history.document.charts.back();
    const auto id = last.measures.back().notes.back().id;
    const auto* untouched = last.measures.front().notes.data();
    const auto labeled = apply_note_label_edit(history, {.chart = last.id, .notes = {id}, .label = "End"});
    timer.report("label last note");
    REQUIRE(labeled);
    const auto& edited = history.document.charts.back();
    CHECK(edited.measures.front().notes.data() == untouched);
    CHECK(edited.measures.back().notes.back().label == "End");
    REQUIRE(undo_document_command(history));
    CHECK_FALSE(history.document.charts.back().measures.back().notes.read().back().label);
}

void check_native_limit(const song_document_t& document) {
    const auto limited = write_native_project(document, {.maximum_json_nodes = 2'000'000});
    REQUIRE_FALSE(limited.value);
    REQUIRE_FALSE(limited.diagnostics.empty());
    CHECK(limited.diagnostics.front().code == native_project_diagnostic_code_t::resource_limit);
}

void fill_history(document_history_t& history, std::size_t depth) {
    for (std::size_t edit = 0; edit < depth; ++edit) {
        const auto chart = edit % history.document.charts.size();
        const auto measure = edit / history.document.charts.size();
        document_command_transaction_t transaction(history);
        auto& notes = transaction.document().charts[chart].measures[measure].notes;
        notes.front().lane = lane_id_t{2};
        REQUIRE(transaction.commit("Change lane"));
        const auto& before = history.undo.back().snapshot.charts.back().measures.back().notes;
        const auto& after = history.document.charts.back().measures.back().notes;
        REQUIRE(before.data() == after.data());
    }
}

void check_history_step(document_history_t& history, std::size_t edit, bool undo) {
    REQUIRE((undo ? undo_document_command(history) : redo_document_command(history)));
    const auto& charts = history.document.charts;
    const auto& chart = charts[edit % charts.size()];
    const auto& note = chart.measures[edit / charts.size()].notes.front();
    CHECK(note.lane == (undo ? lane_id_t{1} : lane_id_t{2}));
}
} // namespace

TEST_CASE("70 minute keysounded chart fits the default field and playback limits", "[.performance][large-chart]") {
    const auto chart = build_difficulty(1);
    const auto field = editor_field_scene_index_t::from(chart, 1);
    REQUIRE(field);
    CHECK(field->notes.size() == note_count);
    check_playback(chart);
}

// Run separately from the ordinary performance suite. This needs several GiB.
TEST_CASE("32 difficulties at 40 NPS support a transaction and history traversal", "[.large-project]") {
    auto song = build_project();
    phase_timer_t timer;
    auto history = document_history_t::from(std::move(song));
    timer.report("prime history validation");
    const auto diagnostics = validate_document(history.document);
    timer.report("validate");
    if (!diagnostics.empty()) FAIL(diagnostics.front().message);
    document_command_transaction_t transaction(history);
    transaction.document().charts.front().measures.front().notes.front().lane = lane_id_t{2};
    timer.report("first write");
    const auto result = transaction.commit("Change lane");
    timer.report("first commit");
    REQUIRE(result);
    REQUIRE(undo_document_command(history));
    timer.report("undo");
    CHECK(history.document.charts.front().measures.front().notes.front().lane == lane_id_t{1});
    REQUIRE(redo_document_command(history));
    timer.report("redo");
    CHECK(history.document.charts.front().measures.front().notes.front().lane == lane_id_t{2});

    check_label_command(history, timer);
    document_command_transaction_t warm(history);
    warm.document().charts.front().measures.front().notes.front().lane = lane_id_t{3};
    timer.report("warm first write");
    REQUIRE(warm.commit("Change lane again"));
    timer.report("warm commit");
    check_native_limit(history.document);
}

TEST_CASE("full undo depth retains independent changes across 32 difficulties", "[.large-history]") {
    auto history = document_history_t::from(build_project());
    const auto depth = history.maximum_undo_entries;
    phase_timer_t timer;
    fill_history(history, depth);
    timer.report("fill history");
    REQUIRE(history.undo.size() == depth);
    for (std::size_t i = depth; i > 0; --i)
        check_history_step(history, i - 1, true);
    timer.report("all undo");
    CHECK(history.document.revision == 1);
    for (std::size_t i = 0; i < depth; ++i)
        check_history_step(history, i, false);
    timer.report("all redo");
    CHECK(history.document.revision == depth + 1);
}

namespace {
void check_roundtrip_charts(const song_document_t& reopened, const song_document_t& expected) {
    CHECK(reopened.id == expected.id);
    CHECK(reopened.revision == expected.revision);
    REQUIRE(reopened.charts.size() == expected.charts.size());
    for (std::size_t i = 0; i < expected.charts.size(); ++i) {
        const auto& actual = reopened.charts[i];
        const auto& source = expected.charts[i];
        CHECK(actual.id == source.id);
        CHECK(actual.measures == source.measures);
    }
}

void check_roundtrip_file(const std::filesystem::path& path, const song_document_t& song,
                          phase_timer_t& timer, bool recovery) {
    const auto published = recovery
        ? create_native_project_recovery_file(path, song, {.session_sequence = 1})
        : create_native_project_file(path, song);
    if (!published.ok()) FAIL(published.diagnostics.front().message);
    REQUIRE(published.value);
    timer.report(recovery ? "publish recovery" : "publish native");
    if (!recovery) {
        std::string bytes(std::filesystem::file_size(path), '\0');
        std::ifstream file(path, std::ios::binary);
        REQUIRE(file.read(bytes.data(), static_cast<std::streamsize>(bytes.size())));
        const auto parsed = parse_native_project(bytes);
        if (!parsed.value) FAIL(parsed.diagnostics.front().message);
        timer.report("reopen native");
        check_roundtrip_charts(*parsed.value, song);
        return;
    }
    const auto scan = scan_native_project_recovery_candidates({.caller_supplied_entries = {path}});
    REQUIRE(scan.value.candidates.size() == 1);
    timer.report("scan recovery");
    const auto action = perform_native_project_recovery_action(scan.value.candidates, 0,
        native_project_recovery_action_t::recover_into_session, {.expected_session = {.is_set = true}});
    if (!action.value.document) FAIL(action.diagnostics.front().message);
    timer.report("recover into session");
    check_roundtrip_charts(*action.value.document, song);
}
} // namespace

TEST_CASE("32 difficulties publish and reopen with default persistence limits", "[.large-roundtrip]") {
    const auto directory = test::temporary_directory_t::from();
    REQUIRE(directory);
    const auto song = build_project();
    phase_timer_t timer;
    check_roundtrip_file(directory->path() / "large.wormedit", song, timer, false);
}

TEST_CASE("32 difficulties recover into a session with default limits", "[.large-roundtrip][.large-recovery]") {
    const auto directory = test::temporary_directory_t::from();
    REQUIRE(directory);
    const auto song = build_project();
    phase_timer_t timer;
    check_roundtrip_file(directory->path() / "large.wormedit.bak", song, timer, true);
}

TEST_CASE("32 difficulties replay a journal seed and a note delta", "[.large-roundtrip][.large-journal]") {
    const auto directory = test::temporary_directory_t::from();
    REQUIRE(directory);
    auto song = build_project();
    ++song.revision;
    phase_timer_t timer;
    const auto journal_path = directory->path() / "large.journal";
    command_journal_t journal{journal_path};
    const auto seed = journal.append({.sequence = 1, .before_revision = 1, .command = "Seed",
                                      .snapshot = {.song = song}});
    if (!seed) FAIL(seed.error().message);
    timer.report("append journal seed");
    song.charts.back().measures.back().notes.back().label = "Last note";
    ++song.revision;
    const auto delta = journal.append({.sequence = 2, .before_revision = 2, .command = "Label",
                                       .snapshot = {.song = song}});
    if (!delta) FAIL(delta.error().message);
    timer.report("append journal delta");

    const auto replay = command_journal_t{journal_path}.read();
    if (!replay.ok()) FAIL(replay.diagnostics.front().message);
    REQUIRE(replay.value.snapshot);
    REQUIRE(replay.value.positions.size() == 2);
    CHECK_FALSE(replay.value.positions.back().is_seed);
    timer.report("reopen journal");
    check_roundtrip_charts(replay.value.snapshot->song, song);
}
