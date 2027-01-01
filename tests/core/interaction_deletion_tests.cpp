#include "interaction_test_fixture.h"
#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/formats/bmson.h>
#include <wormedit/formats/native_project.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <utility>

using namespace wormedit;
using namespace wormedit::interaction_test;

TEST_CASE("editor deletion removes a cursor note or selected notes atomically",
          "[unit][core][interaction][selection][delete]") {
    auto song = make_song();
    song.charts.front().measures.front().notes = {
        {.id = object_id_t{101}, .position = {measure_id_t{1}, 840}, .lane = lane_id_t{1}},
        {.id = object_id_t{102}, .position = {measure_id_t{1}, 0}, .lane = lane_id_t{2}},
    };
    song.charts.front().measures.back().notes = {
        {.id = object_id_t{103}, .position = {measure_id_t{2}, 0}, .lane = lane_id_t{1}},
    };
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);

    const auto cursor_delete =
        dispatch_editor_action(history, state, delete_editor_selection_action_t{});
    REQUIRE(cursor_delete);
    CHECK(cursor_delete.document_changed);
    CHECK(note_count(history) == 2);
    CHECK_FALSE(
        std::ranges::any_of(history.document.charts.front().measures, [](const auto& measure) {
            return std::ranges::find(measure.notes, object_id_t{101}, &note_t::id) !=
                   measure.notes.end();
        }));
    REQUIRE(undo_document_command(history));
    CHECK(note_count(history) == 3);

    const auto selected = dispatch_editor_action(
        history, state, select_editor_notes_action_t{{object_id_t{102}, object_id_t{103}}});
    REQUIRE(selected);
    CHECK(selected.view->selected_notes ==
          std::vector<object_id_t>{object_id_t{102}, object_id_t{103}});
    const auto selection_delete =
        dispatch_editor_action(history, state, delete_editor_selection_action_t{});
    REQUIRE(selection_delete);
    CHECK(selection_delete.document_changed);
    CHECK(selection_delete.view->selected_notes.empty());
    CHECK(note_count(history) == 1);
    CHECK(history.document.charts.front().measures.front().notes.front().id == object_id_t{101});
    REQUIRE(undo_document_command(history));
    CHECK(note_count(history) == 3);

    const auto unknown =
        dispatch_editor_action(history, state, select_editor_notes_action_t{{object_id_t{999}}});
    CHECK_FALSE(unknown);
    CHECK(has_code(unknown.diagnostics, diagnostic_code_t::invalid_id));
    CHECK(state.selected_note_ids().empty());
    CHECK(note_count(history) == 3);
}

TEST_CASE("Delete removes selected bookmarks and sections together with notes",
          "[unit][core][interaction][selection][delete][markers]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.measures.front().notes.push_back(
        {.id = object_id_t{101}, .position = {measure_id_t{1}, 840}, .lane = lane_id_t{1}});
    chart.bookmarks.push_back({.id = object_id_t{300},
                               .anchor = marker_anchor_t::beat,
                               .position = local_position_t{measure_id_t{1}, 120}});
    chart.sections.push_back({.id = object_id_t{301},
                              .label = "intro",
                              .anchor = marker_anchor_t::beat,
                              .beat_span = position_span_t{{measure_id_t{1}, 0},
                                                           {measure_id_t{1}, 480}}});
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    REQUIRE(dispatch_editor_action(
        history, state,
        select_editor_objects_action_t{{{editor_selection_object_kind_t::bookmark, object_id_t{300}},
                                        {editor_selection_object_kind_t::section, object_id_t{301}},
                                        {editor_selection_object_kind_t::note, object_id_t{101}}}}));
    const auto deleted =
        dispatch_editor_action(history, state, delete_editor_selection_action_t{});
    REQUIRE(deleted);
    CHECK(deleted.document_changed);
    CHECK(history.document.charts.front().bookmarks.empty());
    CHECK(history.document.charts.front().sections.empty());
    CHECK(note_count(history) == 0);
    CHECK(history.undo.size() == 1);
    REQUIRE(undo_document_command(history));
    CHECK(history.document.charts.front().bookmarks.size() == 1);
    CHECK(history.document.charts.front().sections.size() == 1);
}

TEST_CASE("Delete merges selected bar lines with the other selected objects in one step",
          "[unit][core][interaction][selection][delete][bar-line]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.measures.front().notes.push_back(
        {.id = object_id_t{101}, .position = {measure_id_t{1}, 840}, .lane = lane_id_t{1}});
    chart.measures.back().notes.push_back(
        {.id = object_id_t{102}, .position = {measure_id_t{2}, 100}, .lane = lane_id_t{1}});
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    REQUIRE(dispatch_editor_action(
        history, state,
        select_editor_objects_action_t{{{editor_selection_object_kind_t::bar_line, object_id_t{2}},
                                        {editor_selection_object_kind_t::note, object_id_t{101}}}}));
    const auto deleted = dispatch_editor_action(history, state, delete_editor_selection_action_t{});
    REQUIRE(deleted);
    CHECK(deleted.document_changed);
    const auto& merged = history.document.charts.front();
    REQUIRE(merged.measures.size() == 1);
    REQUIRE(merged.measures.front().notes.size() == 1);
    CHECK(merged.measures.front().notes.front().id == object_id_t{102});
    CHECK(merged.measures.front().notes.front().position.row == 1060);
    CHECK(state.selected_object_ids().empty());
    CHECK(history.undo.size() == 1);
    REQUIRE(undo_document_command(history));
    CHECK(history.document.charts.front().measures.size() == 2);
    CHECK(note_count(history) == 2);
}

TEST_CASE("Selection refuses the first bar line and Delete rejects a stale one",
          "[unit][core][interaction][selection][delete][bar-line]") {
    auto song = make_song();
    song.charts.front().measures.front().notes.push_back(
        {.id = object_id_t{101}, .position = {measure_id_t{1}, 840}, .lane = lane_id_t{1}});
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    CHECK_FALSE(dispatch_editor_action(
        history, state,
        select_editor_objects_action_t{{{editor_selection_object_kind_t::bar_line, object_id_t{1}}}}));
    // A selection made before an earlier merge can name what is now the first measure.
    state.set_selected_objects({{editor_selection_object_kind_t::bar_line, object_id_t{1}},
                              {editor_selection_object_kind_t::note, object_id_t{101}}});
    const auto deleted = dispatch_editor_action(history, state, delete_editor_selection_action_t{});
    CHECK_FALSE(deleted.document_changed);
    CHECK_FALSE(deleted.diagnostics.empty());
    CHECK(note_count(history) == 1);
    CHECK(history.document.charts.front().measures.size() == 2);
    CHECK(history.undo.empty());
}

TEST_CASE("Delete uses typed BGM selection instead of removing a cursor note",
          "[unit][core][interaction][selection][delete][bgm]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.source_family = format_family_t::bms;
    chart.bgm_source_lanes.push_back({.id = object_id_t{200}, .name = "BGM 1"});
    chart.measures.front().notes.push_back(
        {.id = object_id_t{101}, .position = {measure_id_t{1}, 840}, .lane = lane_id_t{1}});
    chart.measures.front().bgm_events.push_back(
        {.id = object_id_t{201},
         .position = {measure_id_t{1}, 840},
         .source_lane = object_id_t{200}});
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    REQUIRE(dispatch_editor_action(
        history, state,
        select_editor_objects_action_t{{{editor_selection_object_kind_t::bgm_event,
                                         object_id_t{201}}}}));
    const auto bgm_delete = dispatch_editor_action(
        history, state, delete_editor_selection_action_t{});
    REQUIRE(bgm_delete);
    CHECK(bgm_delete.document_changed);
    CHECK(history.document.charts.front().measures.front().bgm_events.empty());
    CHECK(note_count(history) == 1);
    CHECK(state.selected_object_ids().empty());
    REQUIRE(undo_document_command(history));

    REQUIRE(dispatch_editor_action(
        history, state,
        select_editor_objects_action_t{
            {{editor_selection_object_kind_t::note, object_id_t{101}},
             {editor_selection_object_kind_t::bgm_event, object_id_t{201}}}}));
    const auto mixed_delete = dispatch_editor_action(
        history, state, delete_editor_selection_action_t{});
    REQUIRE(mixed_delete);
    CHECK(mixed_delete.document_changed);
    CHECK(history.document.charts.front().measures.front().bgm_events.empty());
    CHECK(note_count(history) == 0);
    CHECK(history.undo.size() == 1);
    REQUIRE(undo_document_command(history));
    CHECK(history.document.charts.front().measures.front().bgm_events.size() == 1);
    CHECK(note_count(history) == 1);

    state.virtual_bms_cursor_row = 1'920;
    REQUIRE(dispatch_editor_action(
        history, state,
        select_editor_objects_action_t{{{editor_selection_object_kind_t::bgm_event,
                                         object_id_t{201}}}}));
    REQUIRE(dispatch_editor_action(
        history, state, delete_editor_selection_action_t{}));
    CHECK(state.virtual_bms_cursor_row == 1'920);
    CHECK(history.document.charts.front().measures.front().bgm_events.empty());
    CHECK(note_count(history) == 1);
}

TEST_CASE("Delete routes a linked BMSON BGM marker through its sound channel",
          "[unit][core][interaction][selection][delete][bmson]") {
    std::ifstream input(std::filesystem::path(WORMEDIT_FIXTURE_DIR) / "bmson" /
                            "published-vox-slicing.bmson", std::ios::binary);
    const std::string bytes{std::istreambuf_iterator<char>(input),
                            std::istreambuf_iterator<char>()};
    const auto parsed = parse_bmson_bytes(std::as_bytes(std::span{bytes.data(), bytes.size()}));
    REQUIRE(parsed.value);
    auto song = *parsed.value;
    song.audio_assets.front().stream = {48'000, 2, 200'000, true};
    auto history = document_history_t::from(std::move(song));
    const auto& chart = history.document.charts.front();
    const auto measure = std::ranges::find_if(chart.measures, [](const auto& item) {
        return !item.bgm_events.empty();
    });
    REQUIRE(measure != chart.measures.end());
    const auto bgm = measure->bgm_events.front();
    REQUIRE(bgm.sound_channel_event);
    const auto lane = chart.lane_layouts.front().layout.lanes.front().id;
    const std::array snaps{std::uint64_t{1}};
    const auto setup = editor_interaction_state_t::from(
        history, chart.id, lane, {chart.measures.front().id, 0}, snaps, 1);
    REQUIRE(setup);
    auto state = *setup.state;
    REQUIRE(dispatch_editor_action(
        history, state,
        select_editor_objects_action_t{{{editor_selection_object_kind_t::bgm_event, bgm.id}}}));
    const auto deleted = dispatch_editor_action(
        history, state, delete_editor_selection_action_t{});
    REQUIRE(deleted);
    CHECK(deleted.document_changed);
    CHECK(state.selected_object_ids().empty());
    CHECK(std::ranges::none_of(history.document.charts.front().measures,
                               [id = bgm.id](const auto& item) {
                                   return std::ranges::any_of(item.bgm_events,
                                                              [id](const auto& event) {
                                                                  return event.id == id;
                                                              });
                               }));
    CHECK(std::ranges::none_of(history.document.charts.front().sound_channels.front().events,
                               [id = *bgm.sound_channel_event](const auto& event) {
                                   return event.id == id;
                               }));
    REQUIRE(undo_document_command(history));
    CHECK(std::ranges::any_of(history.document.charts.front().measures,
                              [id = bgm.id](const auto& item) {
                                  return std::ranges::any_of(item.bgm_events,
                                                             [id](const auto& event) {
                                                                 return event.id == id;
                                                             });
                              }));
}

TEST_CASE("Delete preserves a branch-owned BMS BGM source statement",
          "[unit][core][interaction][selection][delete][bms]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.source_family = format_family_t::bms;
    chart.bgm_source_lanes.push_back({.id = object_id_t{200}, .name = "Branch BGM"});
    chart.measures.front().bgm_events.push_back(
        {.id = object_id_t{201},
         .position = {measure_id_t{1}, 0},
         .source_lane = object_id_t{200},
         .provenance = {.family = format_family_t::bms,
                        .source_spelling = "01",
                        .source_order = 7}});
    chart.bms_control_tree = bms_control_node_t{
        .id = branch_id_t{1},
        .kind = bms_control_kind_t::root,
        .children = {{.id = branch_id_t{2},
                      .kind = bms_control_kind_t::random,
                      .children = {{.id = branch_id_t{3},
                                    .kind = bms_control_kind_t::raw_statement,
                                    .source_order = 7}}}}};
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    REQUIRE(dispatch_editor_action(
        history, state,
        select_editor_objects_action_t{{{editor_selection_object_kind_t::bgm_event,
                                         object_id_t{201}}}}));
    const auto rejected = dispatch_editor_action(
        history, state, delete_editor_selection_action_t{});
    CHECK_FALSE(rejected);
    CHECK(has_code(rejected.diagnostics, diagnostic_code_t::unsupported_feature));
    CHECK(history.document.charts.front().measures.front().bgm_events.size() == 1);
    CHECK(history.undo.empty());
}

TEST_CASE("bare lane assignment moves every selected note and retains selection",
          "[unit][core][interaction][selection][lane]") {
    auto song = make_song();
    song.charts.front().measures.front().notes = {
        {.id = object_id_t{101}, .position = {measure_id_t{1}, 0}, .lane = lane_id_t{1}},
        {.id = object_id_t{102}, .position = {measure_id_t{1}, 480}, .lane = lane_id_t{2}},
    };
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    REQUIRE(dispatch_editor_action(
        history, state, select_editor_notes_action_t{{object_id_t{102}, object_id_t{101}}}));

    const auto assigned = dispatch_editor_action(
        history, state, assign_selected_objects_to_lane_action_t{lane_id_t{2}, false});
    REQUIRE(assigned);
    CHECK(assigned.document_changed);
    CHECK_FALSE(assigned.audition.has_value());
    CHECK(find_note(history, object_id_t{101})->lane == lane_id_t{2});
    CHECK(find_note(history, object_id_t{102})->lane == lane_id_t{2});
    CHECK(assigned.view->selected_notes ==
          std::vector<object_id_t>{object_id_t{102}, object_id_t{101}});
    CHECK(assigned.view->active_lane == lane_id_t{2});
    REQUIRE(undo_document_command(history));
    CHECK(find_note(history, object_id_t{101})->lane == lane_id_t{1});
}

TEST_CASE("Shift lane assignment consumes deterministic selected notes and requests audition",
          "[unit][core][interaction][selection][lane]") {
    auto song = make_song();
    song.charts.front().measures.front().notes = {
        {.id = object_id_t{101}, .position = {measure_id_t{1}, 480}, .lane = lane_id_t{1}},
        {.id = object_id_t{102}, .position = {measure_id_t{1}, 0}, .lane = lane_id_t{1}},
        {.id = object_id_t{103}, .position = {measure_id_t{1}, 240}, .lane = lane_id_t{1}},
    };
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    REQUIRE(dispatch_editor_action(
        history, state,
        select_editor_notes_action_t{{object_id_t{101}, object_id_t{103}, object_id_t{102}}}));

    const auto first = dispatch_editor_action(
        history, state, assign_selected_objects_to_lane_action_t{lane_id_t{2}, true});
    REQUIRE(first);
    CHECK(first.document_changed);
    REQUIRE(first.audition.has_value());
    CHECK(std::get<editor_object_audition_request_t>(*first.audition).object ==
          editor_selection_object_t{editor_selection_object_kind_t::note, object_id_t{102}});
    CHECK(std::get<editor_object_audition_request_t>(*first.audition).document_revision == history.document.revision);
    CHECK(first.view->selected_notes ==
          std::vector<object_id_t>{object_id_t{101}, object_id_t{103}});
    CHECK(find_note(history, object_id_t{102})->lane == lane_id_t{2});

    const auto second = dispatch_editor_action(
        history, state, assign_selected_objects_to_lane_action_t{lane_id_t{2}, true});
    REQUIRE(second);
    REQUIRE(second.audition.has_value());
    CHECK(std::get<editor_object_audition_request_t>(*second.audition).object ==
          editor_selection_object_t{editor_selection_object_kind_t::note, object_id_t{103}});
    CHECK(second.view->selected_notes == std::vector<object_id_t>{object_id_t{101}});
    CHECK(find_note(history, object_id_t{103})->lane == lane_id_t{2});
}

TEST_CASE("lane assignment rejects selected and existing collisions atomically",
          "[unit][core][interaction][selection][lane]") {
    auto song = make_song();
    song.charts.front().measures.front().notes = {
        {.id = object_id_t{101}, .position = {measure_id_t{1}, 0}, .lane = lane_id_t{1}},
        {.id = object_id_t{102}, .position = {measure_id_t{1}, 0}, .lane = lane_id_t{2}},
        {.id = object_id_t{103}, .position = {measure_id_t{1}, 480}, .lane = lane_id_t{2}},
        {.id = object_id_t{104}, .position = {measure_id_t{1}, 480}, .lane = lane_id_t{1}},
    };
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    REQUIRE(dispatch_editor_action(
        history, state, select_editor_notes_action_t{{object_id_t{101}, object_id_t{102}}}));
    const auto revision = history.document.revision;

    const auto selected_collision = dispatch_editor_action(
        history, state, assign_selected_objects_to_lane_action_t{lane_id_t{2}, false});
    CHECK_FALSE(selected_collision);
    CHECK(has_code(selected_collision.diagnostics, diagnostic_code_t::collision));
    CHECK(history.document.revision == revision);
    CHECK(state.selected_note_ids() == std::vector<object_id_t>{object_id_t{101}, object_id_t{102}});

    REQUIRE(
        dispatch_editor_action(history, state, select_editor_notes_action_t{{object_id_t{104}}}));
    const auto existing_collision = dispatch_editor_action(
        history, state, assign_selected_objects_to_lane_action_t{lane_id_t{2}, false});
    CHECK_FALSE(existing_collision);
    CHECK(has_code(existing_collision.diagnostics, diagnostic_code_t::collision));
    CHECK(find_note(history, object_id_t{104})->lane == lane_id_t{1});
}

TEST_CASE("lane assignment remains bounded for fifty thousand selected notes",
          "[unit][core][interaction][selection][lane][stress]") {
    // Slow: exercises acceptance at the fixed 50,000-note interactive lane-assignment limit.
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.divisions_per_standard_measure = 100'000;
    chart.measures.resize(1);
    chart.measures.front().notes.clear();
    chart.measures.front().notes.reserve(50'000);
    std::vector<object_id_t> selected;
    selected.reserve(50'000);
    for (std::uint64_t index = 0; index < 50'000; ++index) {
        const auto id = object_id_t{1'000 + index};
        chart.measures.front().notes.push_back(
            {.id = id, .position = {measure_id_t{1}, index * 2}, .lane = lane_id_t{1}});
        selected.push_back(id);
    }
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    constexpr std::array snaps{std::uint64_t{100000}};
    auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1}, {measure_id_t{1}, 0},
                                         snaps, 100'000);
    REQUIRE(setup);
    auto state = std::move(*setup.state);
    REQUIRE(dispatch_editor_action(history, state, select_editor_notes_action_t{selected}));

    const auto assigned = dispatch_editor_action(
        history, state, assign_selected_objects_to_lane_action_t{lane_id_t{2}, false});
    REQUIRE(assigned);
    CHECK(assigned.document_changed);
    CHECK(assigned.view->selected_notes.size() == 50'000);
    CHECK(history.document.charts.front().measures.front().notes.front().lane == lane_id_t{2});
    CHECK(history.document.charts.front().measures.front().notes.back().lane == lane_id_t{2});
}
