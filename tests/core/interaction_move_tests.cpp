#include "../support/stale_action_assertions.h"
#include "interaction_move_fixture.h"
#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/formats/native_project.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>

using namespace wormedit;
using namespace wormedit::interaction_test;

namespace {
auto absolute_row(const document_history_t& history, std::uint64_t note) -> std::uint64_t {
    const auto& chart = history.document.charts.front();
    const auto index = measure_index_t::from(chart).value();
    return index.row_of(chart.find_note(object_id_t{note})->position).value();
}
} // namespace

TEST_CASE("Dragging notes carries bar lines only when the reference belongs to the selection",
          "[unit][core][interaction][gesture][move][bar-line]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.measures.push_back({.id = measure_id_t{3}});
    chart.measures[0].notes = {{.id = object_id_t{101}, .position = {measure_id_t{1}, 240}, .lane = lane_id_t{1}}};
    chart.measures[1].notes = {{.id = object_id_t{103}, .position = {measure_id_t{2}, 100}, .lane = lane_id_t{2}}};
    expect_cursor_gesture(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    const bool propagate = GENERATE(false, true);
    const bool reference_selected = GENERATE(false, true);
    if (propagate) state.bar_line_time = bar_line_time_t::propagate;
    std::vector<editor_selection_object_t> selection{
        {editor_selection_object_kind_t::bar_line, object_id_t{2}}};
    if (reference_selected)
        selection.push_back({editor_selection_object_kind_t::note, object_id_t{101}});
    expect_cursor_gesture(static_cast<bool>(dispatch_editor_action(
        history, state,
        select_editor_objects_action_t{selection})));
    expect_cursor_gesture(static_cast<bool>(dispatch_editor_action(history, state, begin_note_move_gesture_action_t{object_id_t{101}})));
    const auto committed = dispatch_editor_action(
        history, state,
        update_note_move_gesture_action_t{.reference_position = {measure_id_t{1}, 480},
                                          .operation = wormedit::proposal_operation_t::apply});
    for (const auto& diagnostic : committed.diagnostics) UNSCOPED_INFO(diagnostic.message);
    expect_cursor_gesture(static_cast<bool>(committed));
    expect_cursor_gesture(committed.document_changed);
    const auto index = measure_index_t::from(history.document.charts.front()).value();
    expect_cursor_gesture(index.entries[1].absolute_begin_row == (reference_selected ? 1200 : 960));
    expect_cursor_gesture(absolute_row(history, 101) == 480);
    expect_cursor_gesture(absolute_row(history, 103) == (reference_selected && propagate ? 1300 : 1060));
    expect_cursor_gesture(index.total_rows == (reference_selected && propagate ? 3120 : 2880));
    expect_cursor_gesture((std::ranges::find(state.selected_object_ids(),
              editor_selection_object_t{editor_selection_object_kind_t::bar_line, object_id_t{2}}) !=
          state.selected_object_ids().end()) == reference_selected);
    expect_cursor_gesture(history.undo.size() == 1);
    expect_cursor_gesture(validate_document(history.document).empty());
}

struct bar_line_move_fixture_t {
    document_history_t history;
    editor_interaction_state_t state;

    bar_line_move_fixture_t()
        : history(document_history_t::from(make_document())), state(make_state(history)) {}

    static auto make_document() -> song_document_t {
        auto song = make_song();
        song.charts.front().measures.push_back({.id = measure_id_t{3}});
        song.charts.front().measures.front().notes = {
            {.id = object_id_t{101}, .position = {measure_id_t{1}, 240}, .lane = lane_id_t{1}}};
        return song;
    }

    void select_objects() {
        REQUIRE(dispatch_editor_action(
            history, state,
            select_editor_objects_action_t{{
                {editor_selection_object_kind_t::note, object_id_t{101}},
                {editor_selection_object_kind_t::bar_line, object_id_t{2}}}}));
    }

    void preview_move() {
        REQUIRE(dispatch_editor_action(
            history, state, begin_bar_line_move_gesture_action_t{measure_id_t{2}}));
        const auto preview = dispatch_editor_action(
            history, state, update_bar_line_move_gesture_action_t{{measure_id_t{2}, 240}});
        for (const auto& diagnostic : preview.diagnostics) UNSCOPED_INFO(diagnostic.message);
        REQUIRE(preview);
        REQUIRE(state.gesture<pending_bar_line_move_gesture_t>() != nullptr);
        CHECK(state.gesture<pending_bar_line_move_gesture_t>()->preview_rows == 240);
        CHECK(history.document.revision == 1);
    }

    void apply_move() {
        const auto committed = dispatch_editor_action(
            history, state,
            update_bar_line_move_gesture_action_t{
                .reference_position = {measure_id_t{2}, 240},
                .operation = proposal_operation_t::apply});
        for (const auto& diagnostic : committed.diagnostics) UNSCOPED_INFO(diagnostic.message);
        REQUIRE(committed);
        CHECK(committed.document_changed);
    }

    void check_committed_move() {
        CHECK(absolute_row(history, 101) == 480);
        const auto index = measure_index_t::from(history.document.charts.front()).value();
        CHECK(index.entries[1].absolute_begin_row == 1200);
        CHECK(state.cursor == local_position_t{measure_id_t{1}, 840}); // a pointer drag keeps the cursor
        CHECK(history.undo.size() == 1);
        CHECK(validate_document(history.document).empty());
    }
};

TEST_CASE("Dragging a selected bar line anchors the shared row-move gesture",
          "[unit][core][interaction][gesture][move][bar-line]") {
    bar_line_move_fixture_t fixture;
    fixture.select_objects();
    fixture.preview_move();
    fixture.apply_move();
    fixture.check_committed_move();
}

TEST_CASE("The step-move request carries selected notes and bar lines with the session policy",
          "[unit][core][interaction][move][bar-line]") {
    auto song = make_song();
    song.charts.front().measures.front().notes = {
        {.id = object_id_t{101}, .position = {measure_id_t{1}, 240}, .lane = lane_id_t{1}}};
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    state.bar_line_time = bar_line_time_t::propagate;
    REQUIRE(dispatch_editor_action(
        history, state,
        select_editor_objects_action_t{{{editor_selection_object_kind_t::note, object_id_t{101}},
                                        {editor_selection_object_kind_t::bar_line, object_id_t{2}}}}));
    const auto action = editor_shift_selection(state, -120);
    CHECK(action.notes == std::vector{object_id_t{101}});
    CHECK(action.bar_lines == std::vector{measure_id_t{2}});
    CHECK(action.rows == -120);
    CHECK(action.bar_line_time == bar_line_time_t::propagate);
}

TEST_CASE("Select All After Cursor selects playable notes from the cursor row onward",
          "[unit][core][interaction][selection]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.measures[0].notes = {{.id = object_id_t{101}, .position = {measure_id_t{1}, 240}, .lane = lane_id_t{1}},
                               {.id = object_id_t{102}, .position = {measure_id_t{1}, 480}, .lane = lane_id_t{1}}};
    chart.measures[1].notes = {{.id = object_id_t{103}, .position = {measure_id_t{2}, 0}, .lane = lane_id_t{2}}};
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    REQUIRE(dispatch_editor_action(history, state,
        select_editor_objects_action_t{{{editor_selection_object_kind_t::bar_line, object_id_t{2}}}}));
    const auto selected = select_editor_scope(history, state, {}, false, local_position_t{measure_id_t{1}, 480});
    REQUIRE(selected);
    CHECK(editor_quantize_selection(state).notes == std::vector{object_id_t{102}, object_id_t{103}});
    CHECK(std::ranges::find(state.selected_object_ids(),
              editor_selection_object_t{editor_selection_object_kind_t::bar_line, object_id_t{2}}) !=
          state.selected_object_ids().end());
    CHECK_FALSE(select_editor_scope(history, state, {}, false, local_position_t{measure_id_t{9}, 0}));
}

TEST_CASE("Select All Objects After Cursor also takes timing events from the cursor onward",
          "[unit][core][interaction][selection]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.measures[1].notes = {{.id = object_id_t{103}, .position = {measure_id_t{2}, 0}, .lane = lane_id_t{2}}};
    chart.bpms = {{.id = object_id_t{201}, .position = {measure_id_t{1}, 0}, .beats_per_minute = {120, 1}},
                  {.id = object_id_t{202}, .position = {measure_id_t{2}, 480}, .beats_per_minute = {150, 1}}};
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    REQUIRE(select_editor_scope(history, state, {true, true, true, true}, false,
                                local_position_t{measure_id_t{1}, 480}));
    const auto& targets = state.selected_object_ids();
    const auto has = [&](editor_selection_object_kind_t kind, std::uint64_t id) {
        return std::ranges::find(targets, editor_selection_object_t{kind, object_id_t{id}}) != targets.end();
    };
    CHECK(has(editor_selection_object_kind_t::note, 103));
    CHECK(has(editor_selection_object_kind_t::bpm_event, 202));
    CHECK_FALSE(has(editor_selection_object_kind_t::bpm_event, 201));
}

TEST_CASE("selected note moves preview and commit one snapped translation",
          "[unit][core][interaction][gesture][selection][move]") {
    auto song = make_song();
    song.charts.front().measures.front().notes = {
        {.id = object_id_t{101},
         .position = {measure_id_t{1}, 240},
         .lane = lane_id_t{1},
         .kind = note_kind_t::hold,
         .end = local_position_t{measure_id_t{1}, 480}},
        {.id = object_id_t{102}, .position = {measure_id_t{1}, 480}, .lane = lane_id_t{2}},
    };
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    REQUIRE(dispatch_editor_action(
        history, state, select_editor_notes_action_t{{object_id_t{101}, object_id_t{102}}}));
    REQUIRE(
        dispatch_editor_action(history, state, begin_note_move_gesture_action_t{object_id_t{101}}));

    const auto preview = dispatch_editor_action(
        history, state, update_note_move_gesture_action_t{{measure_id_t{2}, 0}});
    REQUIRE(preview);
    REQUIRE(preview.view->gesture<pending_note_move_gesture_t>() != nullptr);
    const auto& moved = preview.view->gesture<pending_note_move_gesture_t>()->preview;
    REQUIRE(moved.size() == 2);
    CHECK(moved[0].position == local_position_t{measure_id_t{2}, 0});
    CHECK(moved[0].end == local_position_t{measure_id_t{2}, 240});
    CHECK(moved[1].position == local_position_t{measure_id_t{2}, 240});
    CHECK_FALSE(moved[1].end.has_value());
    CHECK(history.document.revision == 1);

    const auto committed = dispatch_editor_action(
        history, state,
        update_note_move_gesture_action_t{.reference_position = {measure_id_t{2}, 0},
                                          .operation = wormedit::proposal_operation_t::apply});
    REQUIRE(committed);
    CHECK(committed.document_changed);
    CHECK_FALSE(state.gesture<pending_note_move_gesture_t>() != nullptr);
    CHECK(find_note(history, object_id_t{101})->position == local_position_t{measure_id_t{2}, 0});
    CHECK(find_note(history, object_id_t{101})->end == local_position_t{measure_id_t{2}, 240});
    CHECK(find_note(history, object_id_t{102})->position == local_position_t{measure_id_t{2}, 240});
    REQUIRE(undo_document_command(history));
    CHECK(find_note(history, object_id_t{101})->position == local_position_t{measure_id_t{1}, 240});
    CHECK(find_note(history, object_id_t{102})->position == local_position_t{measure_id_t{1}, 480});
}

TEST_CASE("note move gestures reject collisions and stale revisions without partial edits",
          "[unit][core][interaction][gesture][move][collision]") {
    auto song = make_song();
    song.charts.front().measures.front().notes = {
        {.id = object_id_t{101}, .position = {measure_id_t{1}, 240}, .lane = lane_id_t{1}},
        {.id = object_id_t{102}, .position = {measure_id_t{1}, 720}, .lane = lane_id_t{1}},
    };
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    REQUIRE(
        dispatch_editor_action(history, state, begin_note_move_gesture_action_t{object_id_t{101}}));
    const auto collision = dispatch_editor_action(
        history, state, update_note_move_gesture_action_t{{measure_id_t{1}, 720}});
    REQUIRE(collision);
    CHECK(collision.diagnostics.empty());
    CHECK(state.gesture<pending_note_move_gesture_t>() != nullptr);
    CHECK(find_note(history, object_id_t{101})->position == local_position_t{measure_id_t{1}, 240});

    auto proposed = history.document;
    proposed.metadata.title = "revision changed during move";
    REQUIRE(commit_document_command(history, std::move(proposed), "Rename song"));
    const auto stale = dispatch_editor_action(
        history, state, update_note_move_gesture_action_t{{measure_id_t{1}, 480}});
    CHECK_FALSE(stale);
    CHECK(has_code(stale.diagnostics, diagnostic_code_t::invalid_hold));
    test::check_stale_action_message(stale.diagnostics, "Editor gesture");
    CHECK_FALSE(state.gesture<pending_note_move_gesture_t>() != nullptr);
    REQUIRE(dispatch_editor_action(
        history, state,
        cancel_editor_gesture_action_t{editor_gesture_cancel_reason_t::focus_lost}));
    CHECK_FALSE(state.gesture<pending_note_move_gesture_t>() != nullptr);
}

TEST_CASE("selected note moves translate playable lane columns atomically",
          "[unit][core][interaction][gesture][move][lane]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.lane_layouts.front().layout.lanes[1].display_order = 1;
    chart.lane_layouts.front().layout.lanes.push_back(
        {.id = lane_id_t{3}, .name = "Key 3", .display_order = 2});
    chart.measures.front().notes = {
        {.id = object_id_t{101},
         .position = {measure_id_t{1}, 240},
         .lane = lane_id_t{1},
         .kind = note_kind_t::hold,
         .end = local_position_t{measure_id_t{1}, 480}},
        {.id = object_id_t{102}, .position = {measure_id_t{1}, 480}, .lane = lane_id_t{2}},
    };
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    REQUIRE(dispatch_editor_action(
        history, state, select_editor_notes_action_t{{object_id_t{101}, object_id_t{102}}}));
    REQUIRE(
        dispatch_editor_action(history, state, begin_note_move_gesture_action_t{object_id_t{101}}));

    const auto preview = dispatch_editor_action(
        history, state, update_note_move_gesture_action_t{{measure_id_t{2}, 0}, lane_id_t{2}});
    REQUIRE(preview);
    REQUIRE(preview.view->gesture<pending_note_move_gesture_t>() != nullptr);
    const auto& moved = preview.view->gesture<pending_note_move_gesture_t>()->preview;
    REQUIRE(moved.size() == 2);
    CHECK(moved[0].lane == lane_id_t{2});
    CHECK(moved[1].lane == lane_id_t{3});

    const auto committed = dispatch_editor_action(
        history, state,
        update_note_move_gesture_action_t{.reference_position = {measure_id_t{2}, 0},
                                          .reference_lane = lane_id_t{2},
                                          .operation = wormedit::proposal_operation_t::apply});
    REQUIRE(committed);
    CHECK(find_note(history, object_id_t{101})->lane == lane_id_t{2});
    CHECK(find_note(history, object_id_t{102})->lane == lane_id_t{3});
    REQUIRE(undo_document_command(history));
    CHECK(find_note(history, object_id_t{101})->lane == lane_id_t{1});
    CHECK(find_note(history, object_id_t{102})->lane == lane_id_t{2});
}

TEST_CASE("selected note lane moves reject unavailable columns and destination collisions",
          "[unit][core][interaction][gesture][move][lane][collision]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.lane_layouts.front().layout.lanes[1].display_order = 1;
    chart.measures.front().notes = {
        {.id = object_id_t{101}, .position = {measure_id_t{1}, 240}, .lane = lane_id_t{1}},
    };
    chart.measures[1].notes = {
        {.id = object_id_t{102}, .position = {measure_id_t{2}, 0}, .lane = lane_id_t{2}},
    };
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    REQUIRE(
        dispatch_editor_action(history, state, begin_note_move_gesture_action_t{object_id_t{101}}));
    const auto collision = dispatch_editor_action(
        history, state, update_note_move_gesture_action_t{{measure_id_t{2}, 0}, lane_id_t{2}});
    REQUIRE(collision);
    CHECK(collision.diagnostics.empty());
    CHECK(find_note(history, object_id_t{101})->lane == lane_id_t{1});

    const auto unavailable = dispatch_editor_action(
        history, state, update_note_move_gesture_action_t{{measure_id_t{2}, 240}, lane_id_t{3}});
    CHECK_FALSE(unavailable);
    CHECK(has_code(unavailable.diagnostics, diagnostic_code_t::unknown_lane));
    CHECK(state.gesture<pending_note_move_gesture_t>() != nullptr);
}

TEST_CASE("selected note lane moves validate every target lane across layout boundaries",
          "[unit][core][interaction][gesture][move][lane][layout]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.lane_layouts.front().layout.lanes[1].display_order = 1;
    chart.lane_layouts.front().layout.lanes.push_back(
        {.id = lane_id_t{3}, .name = "Key 3", .display_order = 2});
    auto reduced_layout = chart.lane_layouts.front().layout;
    reduced_layout.lanes.pop_back();
    chart.lane_layouts.push_back({.id = object_id_t{103},
                                  .position = {measure_id_t{1}, 600},
                                  .layout = std::move(reduced_layout)});
    chart.measures.front().notes = {
        {.id = object_id_t{101}, .position = {measure_id_t{1}, 240}, .lane = lane_id_t{1}},
        {.id = object_id_t{102}, .position = {measure_id_t{1}, 480}, .lane = lane_id_t{2}},
    };
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    REQUIRE(dispatch_editor_action(
        history, state, select_editor_notes_action_t{{object_id_t{101}, object_id_t{102}}}));
    REQUIRE(
        dispatch_editor_action(history, state, begin_note_move_gesture_action_t{object_id_t{101}}));

    const auto unavailable = dispatch_editor_action(
        history, state, update_note_move_gesture_action_t{{measure_id_t{1}, 480}, lane_id_t{2}});
    REQUIRE(unavailable);
    CHECK(unavailable.diagnostics.empty());
    CHECK(find_note(history, object_id_t{101})->lane == lane_id_t{1});
    CHECK(find_note(history, object_id_t{102})->lane == lane_id_t{2});
    CHECK(state.gesture<pending_note_move_gesture_t>() != nullptr);
}

namespace {
auto off_grid_history() -> document_history_t {
    auto song = make_song();
    song.charts.front().lane_layouts.front().layout.lanes[1].display_order = 1;
    song.charts.front().measures.front().notes = {
        {.id = object_id_t{201}, .position = {measure_id_t{1}, 100}, .lane = lane_id_t{1}}};
    REQUIRE(validate_document(song).empty());
    return document_history_t::from(std::move(song));
}

auto drag_note(document_history_t& history, editor_interaction_state_t& state, local_position_t to, lane_id_t lane)
    -> editor_interaction_result_t {
    REQUIRE(dispatch_editor_action(history, state, select_editor_notes_action_t{{object_id_t{201}}}));
    REQUIRE(dispatch_editor_action(history, state, begin_note_move_gesture_action_t{object_id_t{201}}));
    return dispatch_editor_action(
        history, state,
        update_note_move_gesture_action_t{.reference_position = to,
                                          .reference_lane = lane,
                                          .operation = wormedit::proposal_operation_t::apply});
}
} // namespace

TEST_CASE("moving a note sideways keeps its exact row instead of resnapping it",
          "[unit][core][interaction][y-lock]") {
    auto history = off_grid_history();
    auto state = make_state(history);
    // The pointer is still in the note's own grid cell (row 100 snaps to 0 on the quarter grid).
    const auto released = drag_note(history, state, {measure_id_t{1}, 20}, lane_id_t{2});
    REQUIRE(released);
    REQUIRE(released.document_changed);
    const auto* note = find_note(history, object_id_t{201});
    CHECK(note->lane == lane_id_t{2});
    CHECK(note->position == (local_position_t{measure_id_t{1}, 100}));
}

TEST_CASE("moving a note vertically still snaps it to the grid", "[unit][core][interaction][y-lock]") {
    auto history = off_grid_history();
    auto state = make_state(history);
    REQUIRE(drag_note(history, state, {measure_id_t{1}, 240}, lane_id_t{1}));
    CHECK(find_note(history, object_id_t{201})->position == (local_position_t{measure_id_t{1}, 240}));
}

TEST_CASE("Y-lock keeps a dragged note on its row whatever the pointer does",
          "[unit][core][interaction][y-lock]") {
    auto history = off_grid_history();
    auto state = make_state(history);
    state.y_lock = true;
    const auto released = drag_note(history, state, {measure_id_t{1}, 480}, lane_id_t{2});
    REQUIRE(released);
    const auto* note = find_note(history, object_id_t{201});
    CHECK(note->lane == lane_id_t{2});
    CHECK(note->position == (local_position_t{measure_id_t{1}, 100}));
}

namespace {
struct move_feedback_fixture_t {
    document_history_t history;
    editor_interaction_state_t state;
    song_document_t original;

    move_feedback_fixture_t(song_document_t song, std::vector<object_id_t> selected,
                            object_id_t reference)
        : history(document_history_t::from(std::move(song))), state(make_state(history)),
          original(history.document) {
        feedback_require(validate_document(history.document).empty());
        feedback_require(
            dispatch_editor_action(history, state, select_editor_notes_action_t{selected}));
        feedback_require(
            dispatch_editor_action(history, state, begin_note_move_gesture_action_t{reference}));
    }
};

auto move_feedback_song() -> song_document_t {
    auto song = make_song();
    song.charts.front().measures.front().notes = {
        {.id = object_id_t{101},
         .position = {measure_id_t{1}, 0},
         .lane = lane_id_t{1},
         .kind = note_kind_t::hold,
         .end = local_position_t{measure_id_t{1}, 240}},
        {.id = object_id_t{102}, .position = {measure_id_t{1}, 240}, .lane = lane_id_t{2}},
        {.id = object_id_t{203},
         .position = {measure_id_t{1}, 600},
         .lane = lane_id_t{1},
         .kind = note_kind_t::hold,
         .end = local_position_t{measure_id_t{1}, 660}},
        {.id = object_id_t{204}, .position = {measure_id_t{1}, 720}, .lane = lane_id_t{1}},
        {.id = object_id_t{205}, .position = {measure_id_t{1}, 720}, .lane = lane_id_t{2}},
    };
    return song;
}

auto feedback_proposal(const editor_interaction_state_t& state, object_id_t id)
    -> const note_move_preview_t& {
    feedback_require(state.gesture<pending_note_move_gesture_t>());
    const auto& proposals = state.gesture<pending_note_move_gesture_t>()->preview;
    const auto found = std::ranges::find(proposals, id, &note_move_preview_t::note);
    feedback_require(found != proposals.end());
    return *found;
}

void check_feedback_no_document_change(const move_feedback_fixture_t& fixture) {
    feedback_check(feedback_document_bytes(fixture.history.document) ==
                   feedback_document_bytes(fixture.original));
    feedback_check(fixture.history.undo.empty());
    feedback_check(fixture.history.redo.empty());
}

void check_feedback_rejected_release(move_feedback_fixture_t& fixture, local_position_t target,
                                     std::size_t conflicts, lane_id_t lane = {}) {
    const auto result = dispatch_editor_action(
        fixture.history, fixture.state,
        update_note_move_gesture_action_t{.reference_position = target,
                                          .reference_lane = lane,
                                          .operation = wormedit::proposal_operation_t::apply});
    feedback_check(!result);
    feedback_check(!result.document_changed);
    feedback_check(!fixture.state.gesture<pending_note_move_gesture_t>());
    feedback_require(result.diagnostics.size() == 1);
    feedback_check(result.diagnostics.front().severity == diagnostic_severity_t::warning);
    feedback_check(result.diagnostics.front().message ==
                   std::to_string(conflicts) + " notes would overlap");
    check_feedback_no_document_change(fixture);
}
} // namespace

TEST_CASE("move collision previews retain all hold occupants and never warn on motion",
          "[unit][core][interaction][move][collision][t420]") {
    move_feedback_fixture_t fixture{
        move_feedback_song(), {object_id_t{101}, object_id_t{102}}, object_id_t{101}};
    for (int motion = 0; motion < 3; ++motion) {
        const auto update =
            dispatch_editor_action(fixture.history, fixture.state,
                                   update_note_move_gesture_action_t{{measure_id_t{1}, 480}});
        feedback_require(update);
        feedback_check(update.diagnostics.empty());
        feedback_check(!update.document_changed);
    }
    const auto& pending = *fixture.state.gesture<pending_note_move_gesture_t>();
    feedback_check(pending.conflicting_notes == 2);
    feedback_check(pending.occupants ==
                   std::vector<object_id_t>{object_id_t{203}, object_id_t{204}, object_id_t{205}});
    const auto& hold = feedback_proposal(fixture.state, object_id_t{101});
    feedback_check(hold.position == local_position_t{measure_id_t{1}, 480});
    feedback_check(hold.end == local_position_t{measure_id_t{1}, 720});
    feedback_check(hold.conflict == note_move_conflict_t::occupied);
    feedback_check(hold.occupant == object_id_t{203});
    feedback_check(feedback_proposal(fixture.state, object_id_t{102}).conflict ==
                   note_move_conflict_t::occupied);
    check_feedback_no_document_change(fixture);
    check_feedback_rejected_release(fixture, {measure_id_t{1}, 480}, 2);
}

TEST_CASE("move conflict recovery commits final geometry with hold spacing and one undo",
          "[unit][core][interaction][move][collision][t420]") {
    move_feedback_fixture_t fixture{
        move_feedback_song(), {object_id_t{101}, object_id_t{102}}, object_id_t{101}};
    feedback_require(dispatch_editor_action(
        fixture.history, fixture.state, update_note_move_gesture_action_t{{measure_id_t{1}, 480}}));
    feedback_require(dispatch_editor_action(
        fixture.history, fixture.state, update_note_move_gesture_action_t{{measure_id_t{1}, 240}}));
    feedback_check(fixture.state.gesture<pending_note_move_gesture_t>()->conflicting_notes == 0);
    feedback_check(fixture.state.gesture<pending_note_move_gesture_t>()->occupants.empty());
    feedback_check(feedback_proposal(fixture.state, object_id_t{101}).conflict ==
                   note_move_conflict_t::none);
    const auto release = dispatch_editor_action(
        fixture.history, fixture.state,
        update_note_move_gesture_action_t{.reference_position = {measure_id_t{1}, 240},
                                          .operation = wormedit::proposal_operation_t::apply});
    feedback_require(release);
    feedback_check(release.document_changed);
    feedback_check(fixture.history.document.revision == fixture.original.revision + 1);
    feedback_check(fixture.history.undo.size() == 1);
    feedback_check(find_note(fixture.history, object_id_t{101})->position ==
                   local_position_t{measure_id_t{1}, 240});
    feedback_check(find_note(fixture.history, object_id_t{101})->end ==
                   local_position_t{measure_id_t{1}, 480});
    feedback_require(undo_document_command(fixture.history));
    auto undone = fixture.history.document;
    undone.revision = fixture.original.revision;
    feedback_check(feedback_document_bytes(undone) == feedback_document_bytes(fixture.original));
}

TEST_CASE("move sweep marks both selected participants and later endpoint conflicts",
          "[unit][core][interaction][move][collision][t420]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.lane_layouts.front().layout.lanes.push_back(
        {.id = lane_id_t{3}, .name = "Target", .display_order = 1});
    chart.lane_layouts.front().layout.lanes.push_back({.id = lane_id_t{4}, .name = "Other source"});
    chart.measures.front().notes = {
        {.id = object_id_t{101},
         .position = {measure_id_t{1}, 0},
         .lane = lane_id_t{1},
         .kind = note_kind_t::hold,
         .end = local_position_t{measure_id_t{1}, 480}},
        {.id = object_id_t{102}, .position = {measure_id_t{1}, 240}, .lane = lane_id_t{2}},
        {.id = object_id_t{103}, .position = {measure_id_t{1}, 480}, .lane = lane_id_t{4}},
    };
    move_feedback_fixture_t fixture{
        std::move(song), {object_id_t{101}, object_id_t{102}, object_id_t{103}}, object_id_t{101}};
    feedback_require(dispatch_editor_action(
        fixture.history, fixture.state,
        update_note_move_gesture_action_t{{measure_id_t{1}, 480}, lane_id_t{3}}));
    feedback_check(fixture.state.gesture<pending_note_move_gesture_t>()->conflicting_notes == 3);
    feedback_check(fixture.state.gesture<pending_note_move_gesture_t>()->occupants ==
                   std::vector<object_id_t>{object_id_t{101}, object_id_t{102}, object_id_t{103}});
    for (const auto& proposal : fixture.state.gesture<pending_note_move_gesture_t>()->preview) {
        feedback_check(proposal.conflict == note_move_conflict_t::occupied);
        feedback_check(proposal.occupant.has_value());
        feedback_check(proposal.lane == lane_id_t{3});
    }
    check_feedback_rejected_release(fixture, {measure_id_t{1}, 480}, 3, lane_id_t{3});
}

TEST_CASE("move boundary members retain raw display spacing and clipped hold collisions",
          "[unit][core][interaction][move][collision][boundary][t420]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.measures.front().notes = {
        {.id = object_id_t{101},
         .position = {measure_id_t{1}, 0},
         .lane = lane_id_t{1},
         .kind = note_kind_t::hold,
         .end = local_position_t{measure_id_t{1}, 240}},
        {.id = object_id_t{102}, .position = {measure_id_t{1}, 240}, .lane = lane_id_t{2}},
        {.id = object_id_t{103}, .position = {measure_id_t{1}, 0}, .lane = lane_id_t{2}},
    };
    chart.measures.back().notes = {
        {.id = object_id_t{201}, .position = {measure_id_t{2}, 800}, .lane = lane_id_t{1}}};
    move_feedback_fixture_t fixture{
        std::move(song), {object_id_t{101}, object_id_t{102}, object_id_t{103}}, object_id_t{101}};
    const auto update = dispatch_editor_action(
        fixture.history, fixture.state, update_note_move_gesture_action_t{{measure_id_t{2}, 720}});
    feedback_require(update);
    feedback_check(update.diagnostics.empty());
    const auto& hold = feedback_proposal(fixture.state, object_id_t{101});
    feedback_check(hold.conflict == note_move_conflict_t::out_of_chart);
    feedback_check(hold.display_begin_row == 1680.0L);
    feedback_check(hold.display_end_row == 1920.0L);
    feedback_check(hold.occupant == object_id_t{201});
    feedback_check(feedback_proposal(fixture.state, object_id_t{102}).display_begin_row == 1920.0L);
    feedback_check(feedback_proposal(fixture.state, object_id_t{103}).position ==
                   local_position_t{measure_id_t{2}, 720});
    feedback_check(feedback_proposal(fixture.state, object_id_t{103}).conflict ==
                   note_move_conflict_t::none);
    feedback_check(fixture.state.gesture<pending_note_move_gesture_t>()->occupants ==
                   std::vector<object_id_t>{object_id_t{201}});
    check_feedback_rejected_release(fixture, {measure_id_t{2}, 720}, 2);
}

TEST_CASE("move geometry keeps exact integer rows above floating point precision",
          "[unit][core][interaction][move][arithmetic][t420]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.divisions_per_standard_measure = (std::uint64_t{1} << 54) * 3;
    constexpr auto row = (std::uint64_t{1} << 53) + 1;
    chart.measures.front().notes = {
        {.id = object_id_t{101},
         .position = {measure_id_t{1}, row},
         .lane = lane_id_t{1},
         .kind = note_kind_t::hold,
         .end = local_position_t{measure_id_t{1}, row + 4}},
        {.id = object_id_t{102}, .position = {measure_id_t{1}, row + 8}, .lane = lane_id_t{2}},
    };
    move_feedback_fixture_t fixture{
        std::move(song), {object_id_t{101}, object_id_t{102}}, object_id_t{101}};
    fixture.state.snap_enabled = false;
    feedback_require(
        dispatch_editor_action(fixture.history, fixture.state,
                               update_note_move_gesture_action_t{{measure_id_t{1}, row + 100}}));
    const auto& hold = feedback_proposal(fixture.state, object_id_t{101});
    feedback_check(hold.position.row == row + 100);
    feedback_check(hold.end->row == row + 104);
    feedback_check(!hold.display_begin_row);
    feedback_check(feedback_proposal(fixture.state, object_id_t{102}).position.row == row + 108);
    feedback_require(dispatch_editor_action(
        fixture.history, fixture.state,
        update_note_move_gesture_action_t{.reference_position = {measure_id_t{1}, row + 100},
                                          .operation = wormedit::proposal_operation_t::apply}));
    feedback_check(find_note(fixture.history, object_id_t{101})->position.row == row + 100);
    feedback_check(find_note(fixture.history, object_id_t{101})->end->row == row + 104);
    feedback_check(fixture.history.undo.size() == 1);
}

TEST_CASE("move members before chart retain display holds and inside interval conflicts",
          "[unit][core][interaction][move][boundary][t420]") {
    std::uint64_t tail = 120;
    SECTION("fully outside hold with collapsed integer carrier") {}
    SECTION("partially outside hold overlapping an occupant") {
        tail = 480;
    }
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.lane_layouts.front().layout.lanes.front().display_order = 1;
    chart.lane_layouts.front().layout.lanes.push_back(
        {.id = lane_id_t{4}, .name = "Target", .display_order = 2});
    chart.measures.front().notes = {
        {.id = object_id_t{101}, .position = {measure_id_t{1}, 240}, .lane = lane_id_t{1}},
        {.id = object_id_t{102},
         .position = {measure_id_t{1}, 0},
         .lane = lane_id_t{2},
         .kind = note_kind_t::hold,
         .end = local_position_t{measure_id_t{1}, tail}},
        {.id = object_id_t{203}, .position = {measure_id_t{1}, 120}, .lane = lane_id_t{1}},
    };
    move_feedback_fixture_t fixture{
        std::move(song), {object_id_t{101}, object_id_t{102}}, object_id_t{101}};
    feedback_require(dispatch_editor_action(
        fixture.history, fixture.state,
        update_note_move_gesture_action_t{{measure_id_t{1}, 0}, lane_id_t{4}}));
    const auto& hold = feedback_proposal(fixture.state, object_id_t{102});
    feedback_check(hold.conflict == note_move_conflict_t::out_of_chart);
    feedback_check(hold.display_begin_row == -240.0L);
    feedback_check(hold.display_end_row == static_cast<long double>(tail) - 240);
    feedback_check(hold.position == local_position_t{measure_id_t{1}, 0});
    const auto expected = tail == 480 ? std::optional{object_id_t{203}} : std::nullopt;
    feedback_check(hold.occupant == expected);
    feedback_check(feedback_proposal(fixture.state, object_id_t{101}).conflict ==
                   note_move_conflict_t::none);
    check_feedback_rejected_release(fixture, {measure_id_t{1}, 0}, 1, lane_id_t{4});
}

TEST_CASE("move illegal lanes retain all geometry and recover before release",
          "[unit][core][interaction][move][lane][t420]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.lane_layouts.front().layout.lanes[1].display_order = 1;
    chart.lane_layouts.front().layout.lanes.push_back(
        {.id = lane_id_t{3}, .name = "Key3", .display_order = 2});
    auto reduced = chart.lane_layouts.front().layout;
    reduced.lanes.pop_back();
    chart.lane_layouts.push_back(
        {.id = object_id_t{300}, .position = {measure_id_t{1}, 600}, .layout = reduced});
    chart.measures.front().notes = {
        {.id = object_id_t{101}, .position = {measure_id_t{1}, 240}, .lane = lane_id_t{1}},
        {.id = object_id_t{102}, .position = {measure_id_t{1}, 480}, .lane = lane_id_t{2}},
    };
    move_feedback_fixture_t fixture{
        std::move(song), {object_id_t{101}, object_id_t{102}}, object_id_t{101}};
    feedback_require(dispatch_editor_action(
        fixture.history, fixture.state,
        update_note_move_gesture_action_t{{measure_id_t{1}, 480}, lane_id_t{2}}));
    feedback_check(feedback_proposal(fixture.state, object_id_t{101}).position ==
                   local_position_t{measure_id_t{1}, 480});
    const auto& invalid = feedback_proposal(fixture.state, object_id_t{102});
    feedback_check(invalid.position == local_position_t{measure_id_t{1}, 720});
    feedback_check(invalid.conflict == note_move_conflict_t::out_of_lane);
    feedback_check(invalid.display_column == 2);
    feedback_check(fixture.state.gesture<pending_note_move_gesture_t>()->conflicting_notes == 1);
    feedback_require(dispatch_editor_action(
        fixture.history, fixture.state,
        update_note_move_gesture_action_t{{measure_id_t{1}, 0}, lane_id_t{2}}));
    feedback_check(fixture.state.gesture<pending_note_move_gesture_t>()->conflicting_notes == 0);
    feedback_require(dispatch_editor_action(
        fixture.history, fixture.state,
        update_note_move_gesture_action_t{.reference_position = {measure_id_t{1}, 0},
                                          .reference_lane = lane_id_t{2},
                                          .operation = wormedit::proposal_operation_t::apply}));
    feedback_check(fixture.history.undo.size() == 1);
}

TEST_CASE("move holds detect an unavailable lane anywhere across their target span",
          "[unit][core][interaction][move][lane][t420]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    auto gap = chart.lane_layouts.front().layout;
    gap.lanes.erase(gap.lanes.begin());
    chart.lane_layouts.push_back(
        {.id = object_id_t{300}, .position = {measure_id_t{1}, 600}, .layout = gap});
    chart.lane_layouts.push_back({.id = object_id_t{301},
                                  .position = {measure_id_t{1}, 660},
                                  .layout = chart.lane_layouts.front().layout});
    chart.measures.front().notes = {{.id = object_id_t{101},
                                     .position = {measure_id_t{1}, 0},
                                     .lane = lane_id_t{1},
                                     .kind = note_kind_t::hold,
                                     .end = local_position_t{measure_id_t{1}, 240}}};
    move_feedback_fixture_t fixture{std::move(song), {object_id_t{101}}, object_id_t{101}};
    feedback_require(dispatch_editor_action(
        fixture.history, fixture.state, update_note_move_gesture_action_t{{measure_id_t{1}, 480}}));
    const auto& hold = feedback_proposal(fixture.state, object_id_t{101});
    feedback_check(hold.position == local_position_t{measure_id_t{1}, 480});
    feedback_check(hold.end == local_position_t{measure_id_t{1}, 720});
    feedback_check(hold.conflict == note_move_conflict_t::out_of_lane);
    check_feedback_rejected_release(fixture, {measure_id_t{1}, 480}, 1);
}

TEST_CASE("move warp conflicts remain accepted previews and clear on recovery",
          "[unit][core][interaction][move][dead-span][t420]") {
    auto song = make_song();
    song.charts.front().warps.push_back(
        {.id = object_id_t{900}, .span = {{measure_id_t{2}, 240}, {measure_id_t{2}, 720}}});
    song.charts.front().measures.front().notes = {
        {.id = object_id_t{101}, .position = {measure_id_t{1}, 0}, .lane = lane_id_t{1}}};
    move_feedback_fixture_t fixture{std::move(song), {object_id_t{101}}, object_id_t{101}};
    const auto update = dispatch_editor_action(
        fixture.history, fixture.state, update_note_move_gesture_action_t{{measure_id_t{2}, 480}});
    feedback_require(update);
    feedback_check(update.diagnostics.empty());
    feedback_check(feedback_proposal(fixture.state, object_id_t{101}).position ==
                   local_position_t{measure_id_t{2}, 480});
    feedback_check(feedback_proposal(fixture.state, object_id_t{101}).conflict ==
                   note_move_conflict_t::other);
    feedback_require(dispatch_editor_action(
        fixture.history, fixture.state, update_note_move_gesture_action_t{{measure_id_t{2}, 720}}));
    feedback_check(feedback_proposal(fixture.state, object_id_t{101}).conflict ==
                   note_move_conflict_t::none);
    feedback_require(dispatch_editor_action(
        fixture.history, fixture.state,
        update_note_move_gesture_action_t{.reference_position = {measure_id_t{2}, 720},
                                          .operation = wormedit::proposal_operation_t::apply}));
    feedback_check(fixture.history.undo.size() == 1);
}

TEST_CASE("move release validates its actual final cell and outside chart cancels",
          "[unit][core][interaction][move][release][t420]") {
    move_feedback_fixture_t fixture{
        move_feedback_song(), {object_id_t{101}, object_id_t{102}}, object_id_t{101}};
    feedback_require(dispatch_editor_action(
        fixture.history, fixture.state, update_note_move_gesture_action_t{{measure_id_t{1}, 240}}));
    SECTION("final release moved into conflict") {
        check_feedback_rejected_release(fixture, {measure_id_t{1}, 480}, 2);
    }
    SECTION("final release outside chart") {
        const auto release = dispatch_editor_action(
            fixture.history, fixture.state,
            update_note_move_gesture_action_t{.reference_position = {measure_id_t{99}, 0},
                                              .operation = wormedit::proposal_operation_t::apply});
        feedback_check(!release);
        feedback_check(!fixture.state.gesture<pending_note_move_gesture_t>());
        check_feedback_no_document_change(fixture);
    }
}

TEST_CASE("move range filter retains a hold crossing multiple disjoint proposed ranges",
          "[unit][core][interaction][move][collision][t420]") {
    auto song = make_song();
    song.charts.front().measures.front().notes = {
        {.id = object_id_t{101}, .position = {measure_id_t{1}, 0}, .lane = lane_id_t{1}},
        {.id = object_id_t{102}, .position = {measure_id_t{1}, 240}, .lane = lane_id_t{1}},
        {.id = object_id_t{201},
         .position = {measure_id_t{1}, 600},
         .lane = lane_id_t{1},
         .kind = note_kind_t::hold,
         .end = local_position_t{measure_id_t{2}, 0}}};
    move_feedback_fixture_t fixture{
        std::move(song), {object_id_t{101}, object_id_t{102}}, object_id_t{101}};
    fixture.state.snap_enabled = false;
    feedback_require(dispatch_editor_action(
        fixture.history, fixture.state, update_note_move_gesture_action_t{{measure_id_t{1}, 600}}));
    const auto& pending = *fixture.state.gesture<pending_note_move_gesture_t>();
    feedback_check(pending.conflicting_notes == 2);
    feedback_check(pending.occupants == std::vector<object_id_t>{object_id_t{201}});
    for (const auto& proposal : pending.preview) {
        feedback_check(proposal.conflict == note_move_conflict_t::occupied);
        feedback_check(proposal.occupant == object_id_t{201});
    }
    check_feedback_rejected_release(fixture, {measure_id_t{1}, 600}, 2);
}
