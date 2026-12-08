#include "core/interaction_edit_commit.h"
#include "core/interaction_gesture_runner.h"
#include <array>
#include <catch2/catch_test_macros.hpp>
#include <limits>
#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/formats/native_project.h>

using namespace wormedit;

namespace {
struct edit_fixture_t {
    document_history_t history;
    editor_interaction_state_t state;
    measure_index_t measures;

    static auto from() -> edit_fixture_t {
        auto history = document_history_t::from(
            {.id = song_id_t{1},
             .charts = {{.id = chart_id_t{1},
                         .divisions_per_standard_measure = 960,
                         .measures = {{.id = measure_id_t{1},
                                       .notes = {{.id = object_id_t{101},
                                                  .position = {measure_id_t{1}, 0},
                                                  .lane = lane_id_t{1}}}}},
                         .lane_layouts = {
                             {.id = object_id_t{100},
                              .position = {measure_id_t{1}, 0},
                              .layout = {.profile_id = "edit-test",
                                         .lanes = {{.id = lane_id_t{1}, .name = "Key"}}}}}}}});
        const std::array snaps{std::uint64_t{4}};
        auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1},
                                                      {measure_id_t{1}, 0}, snaps, 4);
        REQUIRE(setup);
        auto measures = measure_index_t::from(history.document.charts.front());
        REQUIRE(measures);
        return {std::move(history), std::move(*setup.state), std::move(*measures)};
    }

    void check_published(const editor_interaction_result_t& result, std::string_view label) const {
        REQUIRE(result);
        CHECK(result.document_changed);
        REQUIRE(history.undo.size() == 1);
        CHECK(history.undo.front().label == label);
    }

    void check_unpublished(const std::optional<std::string>& before) const {
        CHECK(write_native_project(history.document).value == before);
        CHECK(history.undo.empty());
    }

    auto context() -> editor_edit_context_t {
        return {.history = history,
                .state = state,
                .scope = {.chart = history.document.charts.front(), .measures = measures}};
    }
};
} // namespace

TEST_CASE("Editor edit finisher rejects without publishing document or effects",
          "[core][edit-commit]") {
    auto fixture = edit_fixture_t::from();
    auto context = fixture.context();
    capture_gesture(context, hold_gesture_t{pending_hold_t{.position = {measure_id_t{1}, 0},
                                                           .lane = lane_id_t{1}}});
    const auto before = write_native_project(fixture.history.document);
    const auto captured = fixture.state.active_gesture;
    auto transaction = document_command_transaction_t(fixture.history);
    fixture.history.next_revision = std::numeric_limits<std::uint64_t>::max();
    transaction.document().charts.front().measures.front().notes.front().label = "Rejected";
    bool selected{};
    const auto result = commit_editor_edit(context, transaction,
                                           {.label = "Rejected edit",
                                            .selection = std::vector{object_id_t{101}},
                                            .cursor = local_position_t{measure_id_t{1}, 240},
                                            .lane = lane_id_t{99},
                                            .consume_primary_hold = true},
                                           [&](editor_interaction_state_t&) { selected = true; });
    CHECK_FALSE(result);
    REQUIRE_FALSE(result.diagnostics.empty());
    CHECK(result.diagnostics.front().code == diagnostic_code_t::invalid_id);
    fixture.check_unpublished(before.value);
    CHECK((fixture.state.selected_note_ids().empty() && !selected &&
           fixture.state.active_gesture == captured));
    CHECK((fixture.state.cursor == local_position_t{measure_id_t{1}, 0} &&
           fixture.state.active_lane == lane_id_t{1}));
}

TEST_CASE("Editor edit finisher publishes selection cursor and result payload once",
          "[core][edit-commit]") {
    auto fixture = edit_fixture_t::from();
    auto context = fixture.context();
    auto transaction = document_command_transaction_t(fixture.history);
    transaction.document().charts.front().measures.front().notes.front().label = "Changed";
    const auto result = commit_editor_edit(
        context, transaction,
        {.label = "Edit note",
         .selection = std::vector{object_id_t{101}},
         .cursor = local_position_t{measure_id_t{1}, 240},
         .lane = lane_id_t{1},
         .created_note = object_id_t{101},
         .audition = editor_object_audition_request_t{
             .chart = chart_id_t{1},
             .object = {editor_selection_object_kind_t::note, object_id_t{101}}}});
    fixture.check_published(result, "Edit note");
    CHECK(fixture.state.selected_note_ids() == std::vector{object_id_t{101}});
    CHECK(fixture.state.cursor == local_position_t{measure_id_t{1}, 240});
    CHECK(result.created_note == object_id_t{101});
    REQUIRE(result.audition);
    CHECK(std::get<editor_object_audition_request_t>(*result.audition).document_revision ==
          fixture.history.document.revision);
}

TEST_CASE("Editor edit finisher applies no-op effects without an undo record",
          "[core][edit-commit]") {
    auto fixture = edit_fixture_t::from();
    auto context = fixture.context();
    const auto revision = fixture.history.document.revision;
    auto transaction = document_command_transaction_t(fixture.history);
    transaction.document();
    const auto result = commit_editor_edit(context, transaction,
                                           {.label = "No change",
                                            .has_document_changes = false,
                                            .selection = std::vector{object_id_t{101}},
                                            .cursor = local_position_t{measure_id_t{1}, 240}});
    REQUIRE(result);
    CHECK_FALSE(result.document_changed);
    CHECK(fixture.history.document.revision == revision);
    CHECK(fixture.history.undo.empty());
    CHECK(fixture.state.selected_note_ids() == std::vector{object_id_t{101}});
    CHECK(fixture.state.cursor == local_position_t{measure_id_t{1}, 240});
}

TEST_CASE("An immediate editor edit rejects no-op effects after a failed stage",
          "[core][edit-commit]") {
    auto fixture = edit_fixture_t::from();
    auto context = fixture.context();
    const auto result = run_editor_edit(context, [](document_command_transaction_t& transaction)
        -> attempt_t<editor_edit_effect_t> {
        (void)transaction.stage([](song_document_t&) -> attempt_t<document_edit_effect_t> {
            return {.diagnostics = {error(diagnostic_code_t::invalid_binding, "Stage rejected")}};
        });
        return {.value = editor_edit_effect_t{.has_document_changes = false,
                                              .selection = std::vector{object_id_t{101}}}};
    });
    CHECK_FALSE(result);
    REQUIRE(result.diagnostics.size() == 1);
    CHECK(result.diagnostics.front().code == diagnostic_code_t::invalid_binding);
    CHECK(fixture.state.selected_note_ids().empty());
    CHECK(fixture.history.undo.empty());
}

TEST_CASE("Editor edit finisher restamps a surviving capture", "[core][edit-commit]") {
    auto fixture = edit_fixture_t::from();
    auto context = fixture.context();
    capture_gesture(context, hold_gesture_t{pending_hold_t{.position = {measure_id_t{1}, 240},
                                                           .lane = lane_id_t{1}}});
    const auto before = fixture.state.gesture_stamp<hold_gesture_t>()->revision;
    auto transaction = document_command_transaction_t(fixture.history);
    transaction.document().charts.front().measures.front().notes.front().label = "Changed";
    const auto result = commit_editor_edit(context, transaction, {.label = "Keep capture"});
    REQUIRE(result);
    REQUIRE(fixture.state.gesture_stamp<hold_gesture_t>());
    CHECK(fixture.state.gesture_stamp<hold_gesture_t>()->revision > before);
    CHECK(fixture.state.gesture_stamp<hold_gesture_t>()->revision ==
          fixture.history.document.revision);
    REQUIRE(result.view);
    CHECK(result.view->active_gesture.has_value());
}

TEST_CASE("Editor deletion effects retain canvas selection", "[core][edit-commit]") {
    auto fixture = edit_fixture_t::from();
    auto context = fixture.context();
    fixture.state.set_selected_notes({object_id_t{101}});
    fixture.state.set_selected_objects({{editor_selection_object_kind_t::note, object_id_t{101}}});
    fixture.state.selected_canvas_measure = 0;
    auto transaction = document_command_transaction_t(fixture.history);
    transaction.document().charts.front().measures.front().notes.front().label = "Changed";
    const auto result = commit_editor_edit(
        context, transaction, {.label = "Clear objects", .selection = clear_editor_selection_t{}});
    REQUIRE(result);
    CHECK(fixture.state.selected_note_ids().empty());
    CHECK(fixture.state.selected_object_ids().empty());
    CHECK(fixture.state.selected_canvas_measure == 0);
}

TEST_CASE("Editor command finisher accepts declared empty-diagnostic no-ops",
          "[core][edit-commit]") {
    auto fixture = edit_fixture_t::from();
    auto context = fixture.context();
    bool called{};
    const auto result = commit_editor_edit(
        context, {.noop_policy = command_noop_policy_t::accept_without_diagnostics}, [&] {
            called = true;
            return document_command_result_t{.revision = fixture.history.document.revision};
        });
    REQUIRE(result);
    CHECK(called);
    CHECK_FALSE(result.document_changed);
    CHECK(fixture.history.undo.empty());
}

TEST_CASE("Editor command publication can retain its no-view contract", "[core][edit-commit]") {
    auto fixture = edit_fixture_t::from();
    auto context = fixture.context();
    fixture.state.active_lane = lane_id_t{};
    auto transaction = document_command_transaction_t(fixture.history);
    transaction.document().charts.front().measures.front().notes.front().label = "Changed";
    const auto result = commit_editor_edit(
        context, transaction,
        {.label = "Command only", .view_policy = editor_edit_view_policy_t::omit});
    REQUIRE(result);
    CHECK(result.document_changed);
    CHECK_FALSE(result.view);
    CHECK(result.diagnostics.empty());
}

TEST_CASE("Tap staging returns data and effect without publishing history",
          "[core][edit-staging]") {
    auto fixture = edit_fixture_t::from();
    const auto before = write_native_project(fixture.history.document);
    auto staged = stage_editor_tap_placement(
        fixture.history, fixture.state, place_tap_action_t{.position = {measure_id_t{1}, 240}});
    REQUIRE(staged.value);
    REQUIRE(staged.value->document);
    CHECK(staged.value->effect.created_note == object_id_t{102});
    const auto* note = staged.value->document->charts.front().find_note(object_id_t{102});
    REQUIRE(note);
    CHECK(note->position == local_position_t{measure_id_t{1}, 240});
    CHECK(staged.value->effect.label == "Place note");
    fixture.check_unpublished(before.value);
}

TEST_CASE("Delete staging returns its selection effect without publishing history",
          "[core][edit-staging]") {
    auto fixture = edit_fixture_t::from();
    fixture.state.set_selected_notes({object_id_t{101}});
    const auto before = write_native_project(fixture.history.document);
    auto staged = stage_editor_selection_delete(fixture.history, fixture.state);
    REQUIRE(staged.value);
    REQUIRE(staged.value->document);
    CHECK(staged.value->document->charts.front().find_note(object_id_t{101}) == nullptr);
    CHECK(std::holds_alternative<clear_editor_selection_t>(staged.value->effect.selection));
    CHECK(staged.value->effect.label == "Delete selected chart objects");
    CHECK(fixture.state.selected_note_ids() == std::vector{object_id_t{101}});
    fixture.check_unpublished(before.value);
}

TEST_CASE("Staging retains the public action's invalid-view diagnostics", "[core][edit-staging]") {
    auto fixture = edit_fixture_t::from();
    fixture.state.active_lane = lane_id_t{};
    auto public_history = fixture.history;
    auto public_state = fixture.state;
    const auto expected =
        dispatch_editor_action(public_history, public_state, delete_editor_selection_action_t{});
    const auto staged = stage_editor_selection_delete(fixture.history, fixture.state);
    CHECK_FALSE(staged.value);
    REQUIRE_FALSE(staged.diagnostics.empty());
    CHECK(staged.diagnostics.front().code == diagnostic_code_t::unknown_lane);
    CHECK(staged.diagnostics == expected.diagnostics);
}

TEST_CASE("Editor staging retains transaction rejection without publishing",
          "[core][edit-staging]") {
    auto fixture = edit_fixture_t::from();
    auto context = fixture.context();
    const auto before = write_native_project(fixture.history.document);
    const auto staged = prepare_editor_edit(
        context,
        [&](document_command_transaction_t& transaction) -> attempt_t<editor_edit_effect_t> {
            transaction.document().charts.front().measures.front().notes.front().label = "Rejected";
            reject(transaction.outcome(), diagnostic_code_t::collision, "Rejected stage");
            return {.value = editor_edit_effect_t{.label = "Rejected edit"}};
        });
    CHECK_FALSE(staged.value);
    REQUIRE(staged.diagnostics.size() == 1);
    CHECK(staged.diagnostics.front().code == diagnostic_code_t::collision);
    fixture.check_unpublished(before.value);
}

TEST_CASE("Pointer note placement leaves the cursor where it was", "[core][edit-commit]") {
    auto fixture = edit_fixture_t::from();
    const auto placed = dispatch_editor_action(fixture.history, fixture.state,
                                               place_tap_action_t{.position = {measure_id_t{1}, 480}});
    fixture.check_published(placed, "Place note");
    CHECK(placed.created_note);
    CHECK(fixture.state.cursor == local_position_t{measure_id_t{1}, 0});
    REQUIRE(placed.view);
    CHECK(placed.view->cursor == fixture.state.cursor);
}

TEST_CASE("Pointer note removal leaves the cursor where it was", "[core][edit-commit]") {
    auto fixture = edit_fixture_t::from();
    REQUIRE(dispatch_editor_action(fixture.history, fixture.state, move_edit_cursor_action_t{interaction_direction_t::forward}));
    const auto cursor = fixture.state.cursor;
    REQUIRE(cursor != local_position_t{measure_id_t{1}, 0});
    const auto removed = dispatch_editor_action(fixture.history, fixture.state,
                                                place_tap_action_t{.position = {measure_id_t{1}, 0}});
    REQUIRE(removed);
    CHECK(removed.document_changed);
    CHECK_FALSE(removed.created_note);
    CHECK(fixture.state.cursor == cursor);
}

namespace {
// Three measures: lanes 1 and 2 in the first, lanes 1 and 3 from the second on.
auto make_two_layout_fixture(local_position_t cursor) -> std::pair<document_history_t, editor_interaction_state_t> {
    const auto layout = [](std::uint64_t id, measure_id_t measure, lane_id_t other) {
        return lane_layout_segment_t{.id = object_id_t{id}, .position = {measure, 0},
            .layout = {.profile_id = "edit-test", .lanes = {{.id = lane_id_t{1}, .name = "Key"}, {.id = other, .name = "Other"}}}};
    };
    auto history = document_history_t::from(
        {.id = song_id_t{1},
         .charts = {{.id = chart_id_t{1}, .divisions_per_standard_measure = 960,
                     .measures = {{.id = measure_id_t{1}}, {.id = measure_id_t{2}}, {.id = measure_id_t{3}}},
                     .lane_layouts = {layout(100, measure_id_t{1}, lane_id_t{2}), layout(101, measure_id_t{2}, lane_id_t{3})}}}});
    const std::array snaps{std::uint64_t{4}};
    auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1}, cursor, snaps, 4);
    REQUIRE(setup);
    return {std::move(history), std::move(*setup.state)};
}

// Drags a measure's opening bar line to `to` with the pointer.
void drag_bar_line(document_history_t& history, editor_interaction_state_t& state, measure_id_t bar,
                   local_position_t to) {
    const std::array<editor_interaction_action_t, 4> drag{
        select_editor_objects_action_t{{{editor_selection_object_kind_t::bar_line, object_id_t{bar.value}}}},
        begin_bar_line_move_gesture_action_t{bar},
        update_bar_line_move_gesture_action_t{to},
        update_bar_line_move_gesture_action_t{to, proposal_operation_t::apply}};
    for (const auto& action : drag) REQUIRE(dispatch_editor_action(history, state, action));
}
} // namespace

TEST_CASE("A pointer hold keeps a lane the cursor's layout lacks out of the active lane", "[core][edit-commit]") {
    auto [history, state] = make_two_layout_fixture({measure_id_t{1}, 0});
    REQUIRE(dispatch_editor_action(history, state,
        begin_alt_pointer_hold_gesture_action_t{.lane = lane_id_t{3}, .position = {measure_id_t{2}, 0}}));
    CHECK(state.active_lane == lane_id_t{1});
    const auto committed = dispatch_editor_action(history, state,
        release_alt_pointer_hold_gesture_action_t{.position = {measure_id_t{2}, 480}});
    REQUIRE(committed);
    CHECK(committed.document_changed);
    CHECK(state.active_lane == lane_id_t{1});
    CHECK(state.cursor == local_position_t{measure_id_t{1}, 0});
}

TEST_CASE("A pointer bar-line drag keeps the cursor on its chart row", "[core][edit-commit]") {
    auto [history, state] = make_two_layout_fixture({measure_id_t{2}, 720});
    drag_bar_line(history, state, measure_id_t{2}, {measure_id_t{2}, 240});
    CHECK(history.undo.size() == 1);
    const auto index = measure_index_t::from(history.document.charts.front()).value();
    CHECK(index.entries[1].absolute_begin_row == 1200);
    CHECK(index.row_of(state.cursor) == std::optional<std::uint64_t>{1680});
}

namespace {
// One authored BMS measure holding a note, with the cursor on virtual row 1440 past it.
auto make_virtual_cursor_fixture() -> std::pair<document_history_t, editor_interaction_state_t> {
    auto history = document_history_t::from(song_document_t{.id = song_id_t{1},
        .charts = {{.id = chart_id_t{1}, .source_family = format_family_t::bms, .divisions_per_standard_measure = 960,
                    .measures = {{.id = measure_id_t{1}, .notes = {{.id = object_id_t{101}, .position = {measure_id_t{1}, 0},
                                                                     .lane = lane_id_t{1}}}}},
                    .lane_layouts = {{.id = object_id_t{100}, .position = {measure_id_t{1}, 0},
                                      .layout = {.profile_id = "edit-test", .lanes = {{.id = lane_id_t{1}, .name = "Key"}}}}}}}});
    const std::array snaps{std::uint64_t{4}};
    auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1}, {measure_id_t{1}, 0}, snaps, 4);
    REQUIRE(setup);
    auto state = std::move(*setup.state);
    state.virtual_bms_cursor_row = 1'440;
    return {std::move(history), std::move(state)};
}
} // namespace

TEST_CASE("A pointer note move works while the cursor sits on a virtual BMS row", "[core][edit-commit][virtual-canvas]") {
    auto [history, state] = make_virtual_cursor_fixture();
    REQUIRE(dispatch_editor_action(history, state, begin_note_move_gesture_action_t{object_id_t{101}}));
    const auto committed = dispatch_editor_action(history, state,
        update_note_move_gesture_action_t{.reference_position = {measure_id_t{1}, 480}, .operation = proposal_operation_t::apply});
    REQUIRE(committed);
    CHECK(history.document.charts.front().measures.front().notes.front().position == local_position_t{measure_id_t{1}, 480});
    CHECK(state.virtual_bms_cursor_row == std::optional<std::uint64_t>{1'440});
}

TEST_CASE("A pointer bar-line drag carries the active lane into the cursor's new layout", "[core][edit-commit]") {
    // The cursor at row 1080 is in lane 3; dragging bar line 2 to row 1200 puts that row in
    // measure 1, whose layout has no lane 3.
    auto [history, state] = make_two_layout_fixture({measure_id_t{2}, 120});
    REQUIRE(dispatch_editor_action(history, state, select_editor_lane_action_t{lane_id_t{3}}));
    drag_bar_line(history, state, measure_id_t{2}, {measure_id_t{2}, 240});
    CHECK(state.active_lane != lane_id_t{3});
    CHECK(std::holds_alternative<editor_interaction_view_model_t>(inspect_editor_interaction(history, state)));
}

TEST_CASE("A pointer bar-line drag keeps the cursor's fractional row", "[core][edit-commit]") {
    auto [history, state] = make_two_layout_fixture({measure_id_t{2}, 720});
    state.cursor_subrow = .75;
    drag_bar_line(history, state, measure_id_t{2}, {measure_id_t{2}, 240});
    CHECK(measure_index_t::from(history.document.charts.front()).value().row_of(state.cursor) == std::optional<std::uint64_t>{1680});
    CHECK(state.cursor_subrow == .75);
}

TEST_CASE("A pointer bar-line drag picks an editable lane when the cursor's old address is gone", "[core][edit-commit]") {
    // Row 1440 was measure 2's row 480; after the drag measure 2 holds 240 rows and row 1440 is
    // in measure 1, whose layout has no lane 3.
    auto [history, state] = make_two_layout_fixture({measure_id_t{2}, 480});
    REQUIRE(dispatch_editor_action(history, state, select_editor_lane_action_t{lane_id_t{3}}));
    drag_bar_line(history, state, measure_id_t{2}, {measure_id_t{2}, 720});
    CHECK(state.active_lane == lane_id_t{1});
    CHECK(std::holds_alternative<editor_interaction_view_model_t>(inspect_editor_interaction(history, state)));
}

TEST_CASE("A pointer tap goes in its clicked lane even where the cursor's layout lacks it", "[core][edit-commit]") {
    auto [history, state] = make_two_layout_fixture({measure_id_t{1}, 0});
    const auto placed = dispatch_editor_action(history, state,
        place_tap_action_t{.position = {measure_id_t{2}, 0}, .lane = lane_id_t{3}});
    REQUIRE(placed.created_note);
    CHECK(history.document.charts.front().find_note(*placed.created_note)->lane == lane_id_t{3});
    CHECK(state.active_lane == lane_id_t{1});
}

TEST_CASE("A two-click pointer hold ends in its clicked lane away from the cursor's layout", "[core][edit-commit]") {
    auto [history, state] = make_two_layout_fixture({measure_id_t{1}, 0});
    state.armed_note_kind = note_kind_t::hold;
    REQUIRE(dispatch_editor_action(history, state,
        place_tap_action_t{.position = {measure_id_t{2}, 0}, .lane = lane_id_t{3}}));
    const auto committed = dispatch_editor_action(history, state, commit_hold_action_t{{measure_id_t{2}, 480}});
    REQUIRE(committed.created_note);
    CHECK(history.document.charts.front().find_note(*committed.created_note)->lane == lane_id_t{3});
    CHECK(state.active_lane == lane_id_t{1});
}

TEST_CASE("A kept virtual cursor becomes authored when an edit authors its measure", "[core][edit-commit][virtual-canvas]") {
    auto [history, state] = make_virtual_cursor_fixture();
    const auto kept = kept_editor_cursor_t::from(history, state);
    auto transaction = document_command_transaction_t(history);
    transaction.document().charts.front().measures.push_back({.id = measure_id_t{2}});
    REQUIRE(transaction.commit("Author measure 2").applied);
    settle_kept_editor_cursor(history, state, kept);
    CHECK_FALSE(state.virtual_bms_cursor_row);
    CHECK(state.cursor == local_position_t{measure_id_t{2}, 480});
    CHECK(std::holds_alternative<editor_interaction_view_model_t>(inspect_editor_interaction(history, state)));
}

TEST_CASE("A pointer bar-line drag that shortens the chart keeps the viewport inside it", "[core][edit-commit]") {
    auto [history, state] = make_two_layout_fixture({measure_id_t{1}, 0});
    state.bar_line_time = bar_line_time_t::propagate;
    const auto& chart = history.document.charts.front();
    const auto before = maximum_viewport_scroll(chart, measure_index_t::from(chart).value(), state.pixels_per_standard_measure,
        state.viewport_height_pixels, state.viewport_end_margin_fraction, state.cut_axis.get());
    REQUIRE(before);
    set_viewport_scroll_pixels(state, *before);
    // Measure 3 opens 240 rows earlier and carries the rest of the chart with it.
    drag_bar_line(history, state, measure_id_t{3}, {measure_id_t{2}, 720});
    CHECK(state.viewport_scroll_pixels < *before);
    CHECK(std::holds_alternative<editor_interaction_view_model_t>(inspect_editor_interaction(history, state)));
}

TEST_CASE("A pointer bar-line drag keeps a cursor whose row moved past the authored end on the virtual tail",
          "[core][edit-commit][virtual-canvas]") {
    auto [history, state] = make_two_layout_fixture({measure_id_t{3}, 840});
    REQUIRE(has_chart_virtual_tail(history.document.charts.front()));
    state.bar_line_time = bar_line_time_t::propagate;
    // The chart's authored end moves from row 2880 to 2640, past which row 2760 is virtual.
    drag_bar_line(history, state, measure_id_t{3}, {measure_id_t{2}, 720});
    CHECK(state.virtual_bms_cursor_row == std::optional<std::uint64_t>{2'760});
    CHECK(std::holds_alternative<editor_interaction_view_model_t>(inspect_editor_interaction(history, state)));
}

TEST_CASE("A cursor a bar-line drag makes virtual gets an authored address the shorter chart still has",
          "[core][edit-commit][virtual-canvas]") {
    auto [history, state] = make_two_layout_fixture({measure_id_t{2}, 840});
    auto transaction = document_command_transaction_t(history);
    transaction.document().charts.front().measures.back().definition = {{1, 4}, meter_t{1, 4}};
    REQUIRE(transaction.commit("Shorten measure 3").applied);
    state.bar_line_time = bar_line_time_t::propagate;
    // Measure 2 shrinks to 480 rows and the chart to 1680, so row 1800 is virtual and the old
    // address, measure 2 row 840, is gone.
    drag_bar_line(history, state, measure_id_t{3}, {measure_id_t{2}, 480});
    CHECK(state.virtual_bms_cursor_row == std::optional<std::uint64_t>{1'800});
    CHECK(std::holds_alternative<editor_interaction_view_model_t>(inspect_editor_interaction(history, state)));
}

TEST_CASE("A virtual cursor whose authored fallback an edit shortens away stays virtual with a valid fallback",
          "[core][edit-commit][virtual-canvas]") {
    auto [history, state] = make_two_layout_fixture({measure_id_t{2}, 840});
    state.virtual_bms_cursor_row = 3'000;
    state.cursor_subrow = .5;
    const auto kept = kept_editor_cursor_t::from(history, state);
    auto transaction = document_command_transaction_t(history);
    transaction.document().charts.front().measures[1].definition = {{1, 2}, meter_t{2, 4}};
    REQUIRE(transaction.commit("Shorten measure 2").applied);
    settle_kept_editor_cursor(history, state, kept);
    CHECK(state.virtual_bms_cursor_row == std::optional<std::uint64_t>{3'000});
    CHECK(state.cursor_subrow == .5);
    CHECK(std::holds_alternative<editor_interaction_view_model_t>(inspect_editor_interaction(history, state)));
}
