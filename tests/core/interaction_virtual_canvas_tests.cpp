#include "interaction_test_fixture.h"
#include <wormedit/core/interaction_cursor_pose.h>
#include <wormedit/core/interaction_queries.h>
#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/core/virtual_canvas.h>
#include <wormedit/formats/native_project.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <iterator>
#include <limits>
#include <span>
#include <utility>

using namespace wormedit;
using namespace wormedit::interaction_test;

TEST_CASE("first tap in virtual BMS #999 commits geometry and note as one undo step",
          "[unit][core][interaction][virtual-canvas]") {
    auto song = make_song();
    song.charts.front().source_family = format_family_t::bms;
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    const auto before = history.document.revision;
    const auto placed = dispatch_editor_action(
        history, state, place_virtual_bms_tap_action_t{959'050, lane_id_t{1}});
    REQUIRE(placed);
    CHECK(placed.document_changed);
    CHECK(history.document.revision > before);
    CHECK(history.undo.size() == 1);
    const auto& chart = history.document.charts.front();
    REQUIRE(chart.measures.size() == 1'000);
    CHECK(chart.measures.front().id == measure_id_t{1});
    CHECK(chart.measures[1].id == measure_id_t{2});
    CHECK(chart.measures.back().id == measure_id_t{1'000});
    REQUIRE(chart.measures.back().notes.size() == 1);
    CHECK((chart.measures.back().notes.front().position ==
           local_position_t{measure_id_t{1'000}, 0}));
    CHECK((state.cursor == local_position_t{measure_id_t{1}, 840})); // a pointer edit keeps the cursor
    CHECK(std::ranges::all_of(chart.measures.begin(), std::prev(chart.measures.end()),
                              [](const auto& measure) { return measure.notes.empty(); }));
    CHECK(undo_document_command(history));
    CHECK(history.document.charts.front().measures.size() == 2);
    CHECK(redo_document_command(history));
    CHECK(history.document.charts.front().measures.size() == 1'000);
}

namespace {
void check_native_tail_commit(document_history_t& history, std::size_t authored) {
    const auto& chart = history.document.charts.front();
    REQUIRE(chart.measures.size() == native_unanchored_virtual_measure_count);
    CHECK(chart.measures.back().notes.size() == 1);
    CHECK(history.undo.size() == 1);
    CHECK(undo_document_command(history));
    CHECK(history.document.charts.front().measures.size() == authored);

}
} // namespace

TEST_CASE("non-BMS chart without BGM places taps in its virtual tail as one undo step",
          "[unit][core][interaction][virtual-canvas]") {
    auto song = make_song();
    song.charts.front().source_family = GENERATE(format_family_t::native_project,
        format_family_t::osu_mania, format_family_t::stepmania, format_family_t::quaver);
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    const auto built = build_virtual_canvas(history.document.charts.front());
    REQUIRE(std::holds_alternative<virtual_canvas_t>(built));
    const auto& canvas = std::get<virtual_canvas_t>(built);
    REQUIRE(canvas.measure_count == native_unanchored_virtual_measure_count);
    const auto last = canvas.measure_at(canvas.measure_count - 1);
    REQUIRE(last);
    const auto authored = history.document.charts.front().measures.size();
    const auto placed = dispatch_editor_action(
        history, state, place_virtual_bms_tap_action_t{last->begin_row, lane_id_t{1}});
    REQUIRE(placed);
    const auto& chart = history.document.charts.front();
    check_native_tail_commit(history, authored);

    CHECK_FALSE(dispatch_editor_action(
        history, state, place_virtual_bms_tap_action_t{canvas.total_rows, lane_id_t{1}}));
}

TEST_CASE("invalid virtual BMS taps leave document and cursor untouched",
          "[unit][core][interaction][virtual-canvas]") {
    auto song = make_song();
    song.charts.front().source_family = format_family_t::bms;
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    const auto cursor = state.cursor;
    CHECK_FALSE(dispatch_editor_action(
        history, state, place_virtual_bms_tap_action_t{960'000, lane_id_t{1}}));
    CHECK_FALSE(dispatch_editor_action(
        history, state, place_virtual_bms_tap_action_t{2'400, lane_id_t{99}}));
    CHECK_FALSE(dispatch_editor_action(
        history, state,
        place_virtual_bms_tap_action_t{2'400, lane_id_t{1}, resource_id_t{99}}));
    CHECK(history.document.charts.front().measures.size() == 2);
    CHECK(history.undo.empty());
    CHECK(state.cursor == cursor);
}

TEST_CASE("BMS view scrolls through #999 without authoring empty measures",
          "[unit][core][interaction][virtual-canvas]") {
    auto song = make_song();
    song.charts.front().source_family = format_family_t::bms;
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    const auto scrolled =
        dispatch_editor_action(history, state, scroll_editor_view_action_t{1'000'000.0});
    REQUIRE(scrolled);
    REQUIRE(scrolled.view);
    CHECK(scrolled.view->viewport_scroll_pixels ==
          960'000.0 * state.pixels_per_standard_measure / 960.0 -
              state.viewport_height_pixels * editor_cursor_edge_margin_fraction);
    CHECK(history.document.charts.front().measures.size() == 2);
    CHECK(history.undo.empty());
}

TEST_CASE("undoing a virtual BMS edit recovers the cursor without moving the viewport",
          "[unit][core][interaction][virtual-canvas]") {
    auto song = make_song();
    song.charts.front().source_family = format_family_t::bms;
    song.charts.front().semantic_layers = {{.id = layer_id_t{3}, .name = "Phrase"}};
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    const auto scrolled =
        dispatch_editor_action(history, state, scroll_editor_view_action_t{1'000'000.0});
    REQUIRE(scrolled);
    const auto saved_scroll = state.viewport_scroll_pixels;
    state.virtual_bms_cursor_row = 959'040; // the tap authors the measure under the cursor
    REQUIRE(dispatch_editor_action(
        history, state, place_virtual_bms_tap_action_t{959'040, lane_id_t{1}}));
    state.bga_lane_visible = false;
    state.bga_revealed_lane_mask = 0b1010;
    state.armed_note_layers = GENERATE(std::vector<layer_id_t>{}, std::vector{layer_id_t{3}});
    state.solo_semantic_layer = layer_id_t{3};
    state.snap_enabled = false;
    state.y_lock = true;
    state.bar_line_time = bar_line_time_t::propagate;
    state.scratch_on_right = {true, false};
    state.active_snap_space = quantization_space_t::authored_measure;
    REQUIRE(undo_document_command(history));
    expect_cursor_gesture(std::holds_alternative<diagnostic_list_t>(inspect_editor_interaction(history, state)));
    const auto recovered = recover_editor_interaction(history, state);
    REQUIRE(recovered);
    CHECK(recovered.state->cursor.measure == measure_id_t{1});
    CHECK(recovered.view->viewport_scroll_pixels == saved_scroll);
    expect_cursor_gesture(!recovered.state->bga_lane_visible);
    expect_cursor_gesture(!recovered.view->bga_lane_visible);
    expect_cursor_gesture(recovered.state->bga_revealed_lane_mask == state.bga_revealed_lane_mask);
    expect_cursor_gesture(recovered.view->bga_revealed_lane_mask == state.bga_revealed_lane_mask);
    expect_cursor_gesture(recovered.state->armed_note_layers == state.armed_note_layers);
    expect_cursor_gesture(recovered.state->solo_semantic_layer == state.solo_semantic_layer);
    expect_cursor_gesture(recovered.view->solo_semantic_layer == state.solo_semantic_layer);
    expect_cursor_gesture(!recovered.state->snap_enabled);
    expect_cursor_gesture(!recovered.view->snap_enabled);
    expect_cursor_gesture(recovered.state->y_lock);
    expect_cursor_gesture(recovered.view->y_lock);
    expect_cursor_gesture(recovered.state->bar_line_time == state.bar_line_time);
    expect_cursor_gesture(recovered.state->scratch_on_right == state.scratch_on_right);
    expect_cursor_gesture(recovered.view->scratch_on_right == state.scratch_on_right);
    expect_cursor_gesture(recovered.state->active_snap_space == state.active_snap_space);
    CHECK(history.document.charts.front().measures.size() == 2);
    CHECK(history.undo.empty());
}

TEST_CASE("interaction recovery clears stale chart state and reconfigures snaps",
          "[unit][core][interaction][interaction-recovery]") {
    auto history = document_history_t::from(make_song());
    auto state = make_state(history);
    expect_cursor_gesture(static_cast<bool>(dispatch_editor_action(
        history, state, begin_hold_action_t{{measure_id_t{1}, 720}})));
    expect_cursor_gesture(state.is_pending());
    restore_cursor_pose(state, {.cursor = {measure_id_t{99}, 42},
                               .virtual_bms_cursor_row = 1'000'000'000,
                               .cursor_subrow = .5});
    state.active_lane = lane_id_t{99};
    state.supported_snap_denominators = {7, 8, 6, 8, 0};
    state.active_snap_denominator = 7;
    state.set_selected_notes({object_id_t{999}});
    state.set_selected_objects({{editor_selection_object_kind_t::note, object_id_t{999}}});
    state.retained_selection_range = position_span_t{{measure_id_t{99}, 0}, {measure_id_t{99}, 42}};
    state.retained_canvas_selection_range = canvas_row_span_t{0, 1'000'000'000};
    state.selected_canvas_measure = 1'000'000;
    state.selection_checked_revision = history.document.revision;

    const auto recovered = recover_editor_interaction(history, state);
    expect_cursor_gesture(static_cast<bool>(recovered));
    expect_cursor_gesture(recovered.state->cursor == local_position_t{measure_id_t{1}, 0});
    expect_cursor_gesture(recovered.state->active_lane == lane_id_t{1});
    expect_cursor_gesture(!recovered.state->virtual_bms_cursor_row);
    expect_cursor_gesture(recovered.state->cursor_subrow == 0.0);
    expect_cursor_gesture(!recovered.state->is_pending());
    expect_cursor_gesture(recovered.state->selected_note_ids().empty());
    expect_cursor_gesture(recovered.state->selected_object_ids().empty());
    expect_cursor_gesture(!recovered.state->retained_selection_range);
    expect_cursor_gesture(!recovered.state->retained_canvas_selection_range);
    expect_cursor_gesture(!recovered.state->selected_canvas_measure);
    expect_cursor_gesture(!recovered.state->selection_checked_revision);
    expect_cursor_gesture(recovered.state->supported_snap_denominators == std::vector<std::uint64_t>{8, 6});
    expect_cursor_gesture(recovered.state->active_snap_denominator == 8);
    expect_cursor_gesture(recovered.state->active_snap_was_fallback);
    expect_cursor_gesture(state.is_pending());
    expect_cursor_gesture(history.undo.empty());
}

TEST_CASE("interaction recovery validates carried viewport and note kind",
          "[unit][core][interaction][interaction-recovery]") {
    auto song = make_song();
    song.charts.front().source_family = format_family_t::bms;
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    place_cursor_on_picked_row(state, {measure_id_t{99}, 0});
    state.viewport_height_pixels = 100.0;

    SECTION("valid values survive including scale and anchor boundaries") {
        const auto scale = GENERATE(minimum_pixels_per_standard_measure,
                                    maximum_pixels_per_standard_measure);
        const auto anchor = GENERATE(0.0, 100.0);
        set_cursor_scale(state, scale);
        set_viewport_scroll_pixels(state, 123.0);
        set_cursor_screen_anchor(state, anchor, editor_field_scroll_direction_t::down);
        state.armed_note_kind = note_kind_t::invisible;
        const auto recovered = recover_editor_interaction(history, state);
        expect_cursor_gesture(static_cast<bool>(recovered));
        expect_cursor_gesture(recovered.state->pixels_per_standard_measure == scale);
        expect_cursor_gesture(recovered.state->viewport_scroll_pixels == 123.0);
        expect_cursor_gesture(recovered.state->fixed_cursor_screen_y_pixels == anchor);
        expect_cursor_gesture(recovered.state->scroll_direction == editor_field_scroll_direction_t::down);
        expect_cursor_gesture(recovered.state->armed_note_kind == note_kind_t::invisible);
    }
    SECTION("invalid values fall back to safe defaults") {
        set_cursor_scale(state, GENERATE(std::numeric_limits<double>::quiet_NaN(),
            minimum_pixels_per_standard_measure - 1.0, maximum_pixels_per_standard_measure + 1.0));
        set_viewport_scroll_pixels(state, std::numeric_limits<double>::infinity());
        set_cursor_screen_anchor(state, GENERATE(-1.0, 101.0,
            std::numeric_limits<double>::quiet_NaN()), editor_field_scroll_direction_t::down);
        state.armed_note_kind = note_kind_t::roll;
        const auto recovered = recover_editor_interaction(history, state);
        expect_cursor_gesture(static_cast<bool>(recovered));
        expect_cursor_gesture(recovered.state->pixels_per_standard_measure == default_pixels_per_standard_measure);
        expect_cursor_gesture(recovered.state->viewport_scroll_pixels == 0.0);
        expect_cursor_gesture(!recovered.state->fixed_cursor_screen_y_pixels);
        expect_cursor_gesture(recovered.state->armed_note_kind == note_kind_t::tap);
    }
    SECTION("finite scroll is clamped to the canvas extent") {
        const auto [scroll, expected] = GENERATE(std::pair{-100'000.0, -20.0},
                                                std::pair{1'000'000.0, 191'980.0});
        set_viewport_scroll_pixels(state, scroll);
        const auto recovered = recover_editor_interaction(history, state);
        expect_cursor_gesture(static_cast<bool>(recovered));
        expect_cursor_gesture(recovered.state->viewport_scroll_pixels == expected);
    }
}

TEST_CASE("BMS cursor crosses authored boundary and pages through virtual #999",
          "[unit][core][interaction][virtual-canvas]") {
    auto song = make_song();
    song.charts.front().source_family = format_family_t::bms;
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    const auto authored = dispatch_editor_action(
        history, state,
        jump_edit_cursor_action_t{{measure_id_t{2}, 720}, history.document.revision});
    REQUIRE(authored);
    const auto virtual_start = dispatch_editor_action(
        history, state, move_edit_cursor_action_t{interaction_direction_t::forward});
    REQUIRE(virtual_start);
    REQUIRE(virtual_start.view);
    CHECK(state.virtual_bms_cursor_row == 1'920);
    CHECK(virtual_start.view->virtual_bms_cursor_row == 1'920);
    const auto last = dispatch_editor_action(
        history, state,
        page_edit_cursor_action_t{interaction_direction_t::forward, 1'000});
    REQUIRE(last);
    CHECK(state.virtual_bms_cursor_row == 959'040);
    CHECK(last.view->can_move_forward);
    expect_cursor_gesture(static_cast<bool>(dispatch_editor_action(
        history, state, begin_lane_key_hold_gesture_action_t{lane_id_t{1}})));
    const auto moved = dispatch_editor_action(
        history, state, move_edit_cursor_action_t{interaction_direction_t::forward});
    REQUIRE(moved);
    REQUIRE(moved.view);
    REQUIRE(!moved.view->pending_canvas_keyboard_holds.empty());
    CHECK(moved.view->pending_canvas_keyboard_holds.front().anchor_row == 959'040);
    CHECK(state.virtual_bms_cursor_row == 959'280);
    REQUIRE(dispatch_editor_action(history, state, cancel_editor_gesture_action_t{}));
    CHECK_FALSE(state.hold());
    REQUIRE(dispatch_editor_action(
        history, state, move_edit_cursor_action_t{interaction_direction_t::backward}));
    CHECK(history.document.charts.front().measures.size() == 2);
    CHECK(history.undo.empty());
    CHECK_FALSE(dispatch_editor_action(history, state,
                                       place_tap_action_t{{measure_id_t{2}, 720}}));
    const auto previous = dispatch_editor_action(
        history, state,
        page_edit_cursor_action_t{interaction_direction_t::backward, 998});
    REQUIRE(previous);
    CHECK_FALSE(state.virtual_bms_cursor_row);
    CHECK((state.cursor == local_position_t{measure_id_t{2}, 0}));
    REQUIRE(dispatch_editor_action(
        history, state,
        page_edit_cursor_action_t{interaction_direction_t::forward, 998}));
    REQUIRE(state.virtual_bms_cursor_row);
    const auto placed = dispatch_editor_action(
        history, state,
        place_virtual_bms_tap_action_t{*state.virtual_bms_cursor_row, lane_id_t{1}});
    REQUIRE(placed);
    CHECK_FALSE(state.virtual_bms_cursor_row);
    CHECK(history.document.charts.front().measures.size() == 1'000);
}

TEST_CASE("BMS paging preserves fractional position across an imported short measure",
          "[unit][core][interaction][virtual-canvas]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.source_family = format_family_t::bms;
    chart.measures.front().definition = {{1, 2}, meter_t{2, 4}};
    auto history = document_history_t::from(std::move(song));
    constexpr std::array snaps{std::uint64_t{4}};
    auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1},
                                         {measure_id_t{1}, 240}, snaps, 4);
    REQUIRE(setup);
    auto state = *setup.state;
    const auto forward = dispatch_editor_action(
        history, state,
        page_edit_cursor_action_t{interaction_direction_t::forward, 2});
    REQUIRE(forward);
    CHECK(state.virtual_bms_cursor_row == 1'920);
    const auto backward = dispatch_editor_action(
        history, state,
        page_edit_cursor_action_t{interaction_direction_t::backward, 2});
    REQUIRE(backward);
    CHECK_FALSE(state.virtual_bms_cursor_row);
    CHECK((state.cursor == local_position_t{measure_id_t{1}, 240}));
    CHECK(history.document.charts.front().measures.size() == 2);
}

TEST_CASE("virtual BMS hold spans rows in one undoable command",
          "[unit][core][interaction][virtual-canvas]") {
    auto song = make_song();
    song.charts.front().source_family = format_family_t::bms;
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    const auto placed = dispatch_editor_action(
        history, state,
        place_virtual_bms_hold_action_t{959'040, 959'520, lane_id_t{1}});
    REQUIRE(placed);
    CHECK(placed.document_changed);
    CHECK(history.undo.size() == 1);
    REQUIRE(history.document.charts.front().measures.size() == 1'000);
    const auto& notes = history.document.charts.front().measures.back().notes;
    REQUIRE(notes.size() == 1);
    CHECK(notes.front().kind == note_kind_t::hold);
    CHECK((notes.front().position == local_position_t{measure_id_t{1'000}, 0}));
    CHECK((notes.front().end == local_position_t{measure_id_t{1'000}, 480}));
    CHECK((state.cursor == local_position_t{measure_id_t{1}, 840})); // a pointer edit keeps the cursor
    REQUIRE(undo_document_command(history));
    CHECK(history.document.charts.front().measures.size() == 2);
    REQUIRE(redo_document_command(history));
    CHECK(history.document.charts.front().measures.back().notes.size() == 1);
}

TEST_CASE("virtual BMS lane key may move the cursor before confirming a hold",
          "[unit][core][interaction][virtual-canvas]") {
    auto song = make_song();
    song.charts.front().source_family = format_family_t::bms;
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    REQUIRE(dispatch_editor_action(
        history, state,
        jump_edit_cursor_action_t{{measure_id_t{2}, 720}, history.document.revision}));
    REQUIRE(dispatch_editor_action(
        history, state, move_edit_cursor_action_t{interaction_direction_t::forward}));
    REQUIRE(state.virtual_bms_cursor_row);
    const auto anchor = *state.virtual_bms_cursor_row;
    expect_cursor_gesture(static_cast<bool>(dispatch_editor_action(
        history, state, begin_lane_key_hold_gesture_action_t{lane_id_t{1}})));
    const auto moved = dispatch_editor_action(
        history, state, move_edit_cursor_action_t{interaction_direction_t::forward});
    REQUIRE(moved);
    REQUIRE(moved.view);
    REQUIRE(!moved.view->pending_canvas_keyboard_holds.empty());
    CHECK(moved.view->pending_canvas_keyboard_holds.front().anchor_row == anchor);
    REQUIRE(state.virtual_bms_cursor_row);
    const auto end = *state.virtual_bms_cursor_row;
    CHECK(end == anchor + 240);
    state.clear();
    const auto placed = dispatch_editor_action(
        history, state, place_virtual_bms_hold_action_t{anchor, end, lane_id_t{1}});
    REQUIRE(placed);
    CHECK_FALSE(state.virtual_bms_cursor_row);
    REQUIRE(history.document.charts.front().measures[2].notes.size() == 1);
    CHECK(history.document.charts.front().measures[2].notes.front().kind == note_kind_t::hold);
}

TEST_CASE("virtual BMS hold extends backward into authored geometry and merges a tap",
          "[unit][core][interaction][virtual-canvas]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.source_family = format_family_t::bms;
    chart.measures[1].notes.push_back({.id = object_id_t{200},
                                       .position = {measure_id_t{2}, 720},
                                       .lane = lane_id_t{1}});
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    const auto placed = dispatch_editor_action(
        history, state,
        place_virtual_bms_hold_action_t{1'920, 1'680, lane_id_t{1}});
    REQUIRE(placed);
    CHECK(history.undo.size() == 1);
    CHECK(history.document.charts.front().measures[1].notes.size() == 1);
    const auto& hold = history.document.charts.front().measures[1].notes.front();
    CHECK(hold.kind == note_kind_t::hold);
    CHECK((hold.position == local_position_t{measure_id_t{2}, 720}));
    CHECK((hold.end == local_position_t{measure_id_t{3}, 0}));
    REQUIRE(undo_document_command(history));
    CHECK(history.document.charts.front().measures.size() == 2);
    CHECK(history.document.charts.front().measures[1].notes.front().id == object_id_t{200});
}

TEST_CASE("virtual BMS hold preview shows transitive authored unions before commit",
          "[unit][core][interaction][virtual-canvas][hold-preview]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.source_family = format_family_t::bms;
    chart.measures[1].notes.push_back({.id = object_id_t{200},
                                       .position = {measure_id_t{2}, 600},
                                       .lane = lane_id_t{1},
                                       .kind = note_kind_t::hold,
                                       .end = local_position_t{measure_id_t{2}, 900}});
    chart.measures[1].notes.push_back({.id = object_id_t{201},
                                       .position = {measure_id_t{2}, 480},
                                       .lane = lane_id_t{1},
                                       .kind = note_kind_t::hold,
                                       .end = local_position_t{measure_id_t{2}, 600}});
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    REQUIRE(dispatch_editor_action(
        history, state,
        jump_edit_cursor_action_t{{measure_id_t{2}, 720}, history.document.revision}));
    REQUIRE(dispatch_editor_action(
        history, state, move_edit_cursor_action_t{interaction_direction_t::forward}));
    REQUIRE(state.virtual_bms_cursor_row == 1'920);
    expect_cursor_gesture(static_cast<bool>(dispatch_editor_action(
        history, state, begin_lane_key_hold_gesture_action_t{lane_id_t{1}})));
    const auto moved = dispatch_editor_action(
        history, state, move_edit_cursor_action_t{interaction_direction_t::backward});
    REQUIRE(moved);
    REQUIRE(moved.view);
    REQUIRE(!moved.view->pending_canvas_keyboard_holds.empty());
    const auto& preview = moved.view->pending_canvas_keyboard_holds.front();
    CHECK(preview.end_row == 1'680);
    CHECK(preview.head_row == 1'440);
    CHECK(preview.tail_row == 1'920);
    REQUIRE(preview.removals);
    CHECK((*preview.removals == std::vector<object_id_t>{object_id_t{200}, object_id_t{201}}));
    CHECK(preview.adds_note);
    CHECK(history.document.charts.front().measures.size() == 2);
    CHECK(history.undo.empty());
    state.clear();
    REQUIRE(dispatch_editor_action(
        history, state, place_virtual_bms_hold_action_t{1'920, 1'680, lane_id_t{1}}));
    REQUIRE(history.document.charts.front().measures[1].notes.size() == 1);
    const auto& placed = history.document.charts.front().measures[1].notes.front();
    CHECK((placed.position == local_position_t{measure_id_t{2}, 480}));
    CHECK((placed.end == local_position_t{measure_id_t{3}, 0}));
}

TEST_CASE("virtual BMS hold rejects a protected authored collision atomically",
          "[unit][core][interaction][virtual-canvas]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.source_family = format_family_t::bms;
    chart.measures[1].notes.push_back({.id = object_id_t{200},
                                       .position = {measure_id_t{2}, 720},
                                       .lane = lane_id_t{1},
                                       .label = "protected"});
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    const auto cursor = state.cursor;
    CHECK_FALSE(dispatch_editor_action(
        history, state,
        place_virtual_bms_hold_action_t{1'920, 1'680, lane_id_t{1}}));
    CHECK(history.document.charts.front().measures.size() == 2);
    CHECK(history.undo.empty());
    CHECK(state.cursor == cursor);
}

TEST_CASE("virtual BMS hold preview rejects a protected authored collision",
          "[unit][core][interaction][virtual-canvas][hold-preview]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.source_family = format_family_t::bms;
    chart.measures[1].notes.push_back({.id = object_id_t{200},
                                       .position = {measure_id_t{2}, 720},
                                       .lane = lane_id_t{1},
                                       .label = "protected"});
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    REQUIRE(dispatch_editor_action(
        history, state,
        jump_edit_cursor_action_t{{measure_id_t{2}, 720}, history.document.revision}));
    REQUIRE(dispatch_editor_action(
        history, state, move_edit_cursor_action_t{interaction_direction_t::forward}));
    expect_cursor_gesture(static_cast<bool>(dispatch_editor_action(
        history, state, begin_lane_key_hold_gesture_action_t{lane_id_t{1}})));
    const auto rejected = dispatch_editor_action(
        history, state, move_edit_cursor_action_t{interaction_direction_t::backward});
    CHECK_FALSE(rejected);
    CHECK(has_code(rejected.diagnostics, diagnostic_code_t::collision));
    CHECK(state.virtual_bms_cursor_row == 1'920);
    CHECK(history.document.charts.front().measures.size() == 2);
    CHECK(history.undo.empty());
}

TEST_CASE("area selection in virtual BMS space excludes authored boundary events",
          "[unit][core][interaction][virtual-canvas][selection]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.source_family = format_family_t::bms;
    chart.bgm_source_lanes.push_back({.id = object_id_t{300}, .name = "BGM"});
    chart.measures[1].bgm_events.push_back({.id = object_id_t{201},
                                            .position = {measure_id_t{2}, 959},
                                            .source_lane = object_id_t{300}});
    auto history = document_history_t::from(std::move(song));
    constexpr std::array snaps{std::uint64_t{4}};
    auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1},
                                         {measure_id_t{2}, 720}, snaps, 4, 192.0);
    REQUIRE(setup);
    auto state = *setup.state;
    REQUIRE(dispatch_editor_action(
        history, state, move_edit_cursor_action_t{interaction_direction_t::forward}));
    state.viewport_scroll_pixels = 384.0;
    REQUIRE(dispatch_editor_action(
        history, state,
        begin_editor_area_selection_action_t{
            110.0, 50.0, 100.0, 200.0, editor_area_selection_mode_t::replace,
            true, {.notes = false, .bgm = true}}));
    const auto empty = dispatch_editor_action(
        history, state,
        update_editor_area_selection_action_t{.x_pixels = 190.0,
                                              .y_pixels = 100.0,
                                              .pointer_captured = true,
                                              .operation = wormedit::proposal_operation_t::apply});
    REQUIRE(empty);
    CHECK(state.selected_object_ids().empty());
    CHECK_FALSE(state.retained_selection_range);
    CHECK((state.retained_canvas_selection_range == canvas_row_span_t{2'160, 2'400}));

    state.viewport_scroll_pixels = 360.0;
    REQUIRE(dispatch_editor_action(
        history, state,
        begin_editor_area_selection_action_t{
            110.0, 0.0, 100.0, 200.0, editor_area_selection_mode_t::replace,
            true, {.notes = false, .bgm = true}}));
    const auto crossing = dispatch_editor_action(
        history, state,
        update_editor_area_selection_action_t{.x_pixels = 190.0,
                                              .y_pixels = 50.0,
                                              .pointer_captured = true,
                                              .operation = wormedit::proposal_operation_t::apply});
    REQUIRE(crossing);
    CHECK((state.selected_object_ids() == std::vector<editor_selection_object_t>{
                                         {editor_selection_object_kind_t::bgm_event,
                                          object_id_t{201}}}));
    CHECK((state.retained_canvas_selection_range == canvas_row_span_t{1'680, 2'160}));
    CHECK(history.document.charts.front().measures.size() == 2);
}

TEST_CASE("Space selection crosses into virtual BMS measures without authoring them",
          "[unit][core][interaction][virtual-canvas][selection]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.source_family = format_family_t::bms;
    chart.measures[1].notes.push_back({.id = object_id_t{201},
                                       .position = {measure_id_t{2}, 720},
                                       .lane = lane_id_t{1}});
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    REQUIRE(dispatch_editor_action(
        history, state,
        jump_edit_cursor_action_t{{measure_id_t{2}, 720}, history.document.revision}));
    REQUIRE(dispatch_editor_action(history, state, space_range_selection_action_t{}));
    const auto moved = dispatch_editor_action(
        history, state, move_edit_cursor_action_t{interaction_direction_t::forward});
    REQUIRE(moved);
    REQUIRE(moved.view->gesture<wormedit::space_range_selection_preview_t>());
    CHECK(moved.view->gesture<wormedit::space_range_selection_preview_t>()->first_row == 1'680);
    CHECK(moved.view->gesture<wormedit::space_range_selection_preview_t>()->last_row == 1'920);
    CHECK(*moved.view->gesture<wormedit::space_range_selection_preview_t>()->notes ==
          std::vector<object_id_t>{object_id_t{201}});
    const auto committed = dispatch_editor_action(
        history, state, space_range_selection_action_t{});
    REQUIRE(committed);
    CHECK(state.selected_note_ids() == std::vector<object_id_t>{object_id_t{201}});
    CHECK((state.retained_canvas_selection_range == canvas_row_span_t{1'680, 1'920}));
    CHECK_FALSE(state.retained_selection_range);
    CHECK(history.document.charts.front().measures.size() == 2);
    CHECK(history.undo.empty());

    REQUIRE(dispatch_editor_action(
        history, state,
        page_edit_cursor_action_t{interaction_direction_t::forward, 997}));
    REQUIRE(state.virtual_bms_cursor_row);
    CHECK(*state.virtual_bms_cursor_row == 959'040);
    REQUIRE(dispatch_editor_action(history, state, space_range_selection_action_t{}));
    REQUIRE(dispatch_editor_action(
        history, state,
        page_edit_cursor_action_t{interaction_direction_t::backward, 1}));
    const auto empty = dispatch_editor_action(
        history, state, space_range_selection_action_t{});
    REQUIRE(empty);
    CHECK(state.selected_note_ids().empty());
    CHECK((state.retained_canvas_selection_range == canvas_row_span_t{958'080, 959'040}));
    CHECK_FALSE(state.retained_selection_range);
    CHECK(history.document.charts.front().measures.size() == 2);
}

TEST_CASE("BMS measure rail selects #999 without materializing it",
          "[unit][core][interaction][virtual-canvas][selection]") {
    auto song = make_song();
    song.charts.front().source_family = format_family_t::bms;
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    const auto selected = dispatch_editor_action(
        history, state, select_bms_canvas_measure_action_t{999});
    REQUIRE(selected);
    REQUIRE(selected.view);
    CHECK(state.selected_canvas_measure == 999);
    CHECK(selected.view->selected_canvas_measure == 999);
    CHECK(state.virtual_bms_cursor_row == 959'040);
    CHECK((state.retained_canvas_selection_range ==
           canvas_row_span_t{959'040, 959'999}));
    CHECK_FALSE(state.retained_selection_range);
    CHECK(history.document.charts.front().measures.size() == 2);
    CHECK(history.undo.empty());
    CHECK_FALSE(dispatch_editor_action(
        history, state, select_bms_canvas_measure_action_t{1'000}));
    CHECK(state.selected_canvas_measure == 999);

    const auto authored = dispatch_editor_action(
        history, state, select_bms_canvas_measure_action_t{0});
    REQUIRE(authored);
    CHECK_FALSE(state.virtual_bms_cursor_row);
    CHECK(state.selected_canvas_measure == 0);
    CHECK((state.cursor == local_position_t{measure_id_t{1}, 0}));
    CHECK((state.retained_canvas_selection_range == canvas_row_span_t{0, 959}));
    CHECK(history.document.charts.front().measures.size() == 2);
}

TEST_CASE("held BMS lane keys extend into unmaterialized measures and commit independently",
          "[unit][core][interaction][gesture][hold][virtual-canvas]") {
    auto song = make_song();
    song.charts.front().source_family = format_family_t::bms;
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    const auto jump = dispatch_editor_action(
        history, state, jump_edit_cursor_action_t{{measure_id_t{2}, 720},
                                                   history.document.revision});

    const auto first_press = dispatch_editor_action(
        history, state, begin_lane_key_hold_gesture_action_t{lane_id_t{1}});
    const auto second_press = dispatch_editor_action(
        history, state, begin_lane_key_hold_gesture_action_t{lane_id_t{2}});
    const auto moved = dispatch_editor_action(
        history, state, page_edit_cursor_action_t{interaction_direction_t::forward, 2});
    const auto preview_valid = state.virtual_bms_cursor_row &&
                               state.additional_keyboard_holds().size() == 1 && moved.view &&
                               moved.view->pending_canvas_keyboard_holds.size() == 2 &&
                               history.document.charts.front().measures.size() == 2;
    const auto back = dispatch_editor_action(
        history, state, page_edit_cursor_action_t{interaction_direction_t::backward, 2});
    const auto returned_to_authored = !state.virtual_bms_cursor_row && state.hold() &&
                                      !state.hold()->preview_canvas_row;
    const auto forward = dispatch_editor_action(
        history, state, page_edit_cursor_action_t{interaction_direction_t::forward, 2});

    const auto first = dispatch_editor_action(
        history, state, release_lane_key_hold_gesture_action_t{lane_id_t{1}});
    const auto first_committed = first.document_changed &&
                                 history.document.charts.front().measures.size() == 4 &&
                                 state.hold() && state.hold()->lane == lane_id_t{2};
    const auto second = dispatch_editor_action(
        history, state, release_lane_key_hold_gesture_action_t{lane_id_t{2}});
    const auto* first_note = find_note(history, object_id_t{101});
    const auto* second_note = find_note(history, object_id_t{102});
    const std::array checks{
        bool(jump), bool(first_press), bool(second_press), bool(moved), preview_valid,
        bool(back), returned_to_authored, bool(forward), bool(first), first_committed,
        bool(second), second.document_changed, !state.hold(),
        first_note && first_note->end && first_note->end->measure == measure_id_t{4},
        second_note && second_note->end && second_note->end->measure == measure_id_t{4},
    };
    CHECK(std::ranges::all_of(checks, [](bool value) { return value; }));
}

TEST_CASE("two BMS lane keys can begin on a virtual measure",
          "[unit][core][interaction][gesture][hold][virtual-canvas]") {
    auto song = make_song();
    song.charts.front().source_family = format_family_t::bms;
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    const auto jump = dispatch_editor_action(
        history, state, jump_edit_cursor_action_t{{measure_id_t{2}, 720},
                                                   history.document.revision});
    const auto entered_virtual = dispatch_editor_action(
        history, state, move_edit_cursor_action_t{interaction_direction_t::forward});
    const auto virtual_cursor = state.virtual_bms_cursor_row.has_value();
    const auto first_press = dispatch_editor_action(
        history, state, begin_lane_key_hold_gesture_action_t{lane_id_t{1}});
    const auto second_press = dispatch_editor_action(
        history, state, begin_lane_key_hold_gesture_action_t{lane_id_t{2}});
    const auto moved = dispatch_editor_action(
        history, state, move_edit_cursor_action_t{interaction_direction_t::forward});
    const auto two_previews = moved.view &&
                              moved.view->pending_canvas_keyboard_holds.size() == 2;
    const auto first_release = dispatch_editor_action(
        history, state, release_lane_key_hold_gesture_action_t{lane_id_t{2}});
    const auto second_release = dispatch_editor_action(
        history, state, release_lane_key_hold_gesture_action_t{lane_id_t{1}});
    const std::array checks{
        bool(jump), bool(entered_virtual), virtual_cursor, bool(first_press),
        bool(second_press), bool(moved), two_previews, bool(first_release),
        bool(second_release), history.document.charts.front().measures.size() == 3,
        note_count(history) == 2,
    };
    CHECK(std::ranges::all_of(checks, [](bool value) { return value; }));
}

TEST_CASE("BMS canvas hold commit reuses measures materialized by another lane",
          "[unit][core][interaction][virtual-canvas][hold]") {
    auto song = make_song();
    song.charts.front().source_family = format_family_t::bms;
    song.charts.front().measures.push_back({.id = measure_id_t{3}});
    song.charts.front().measures.push_back({.id = measure_id_t{4}});
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    const auto placed = dispatch_editor_action(
        history, state, place_virtual_bms_hold_action_t{960, 2'160, lane_id_t{1}});
    const auto* note = find_note(history, object_id_t{101});
    const std::array checks{bool(placed), placed.document_changed,
                            history.document.charts.front().measures.size() == 4,
                            note && note->end == local_position_t{measure_id_t{3}, 240}};
    CHECK(std::ranges::all_of(checks, [](bool value) { return value; }));
}

TEST_CASE("virtual cursor action capabilities preserve navigation selection and zoom",
          "[core][interaction][action-capabilities]") {
    auto song = make_song();
    song.charts.front().source_family = format_family_t::bms;
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    state.virtual_bms_cursor_row = 1920;
    const std::array<editor_interaction_action_t, 8> actions{
        move_edit_cursor_action_t{}, page_edit_cursor_action_t{},
        select_bms_canvas_measure_action_t{3}, cycle_edit_snap_action_t{},
        set_edit_snap_action_t{.denominator = 4}, select_editor_notes_action_t{},
        select_editor_lane_action_t{lane_id_t{2}}, adjust_editor_zoom_action_t{1.25}};
    for (const auto& action : actions) {
        const auto result = dispatch_editor_action(history, state, action);
        feedback_require(result);
        feedback_check(result.view.has_value());
        feedback_check(!(result.document_changed));
        feedback_check(state.virtual_bms_cursor_row.has_value());
    }
    feedback_check(state.active_lane == lane_id_t{2});
    feedback_check(history.undo.empty());
    feedback_check(history.document.charts.front().measures.size() == 2);
}

TEST_CASE("virtual cursor rejects ordinary edits before normalizing kind or building a view",
          "[core][interaction][action-capabilities]") {
    auto song = make_song();
    song.charts.front().source_family = format_family_t::bms;
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    state.virtual_bms_cursor_row = 1920;
    state.armed_note_kind = note_kind_t::roll; // Not supported by BMS: view preparation would reset it.
    state.active_snap_denominator = 0; // A view error must not replace the capability diagnostic.
    const auto before = write_native_project(history.document);
    const std::array<editor_interaction_action_t, 3> actions{
        delete_editor_selection_action_t{}, place_tap_action_t{{measure_id_t{1}, 0}},
        assign_selected_objects_to_lane_action_t{lane_id_t{2}}};
    for (const auto& action : actions) {
        const auto result = dispatch_editor_action(history, state, action);
        feedback_check(!(result));
        feedback_require(!(result.diagnostics.empty()));
        feedback_check(result.diagnostics.front().message == "this edit requires a materialized cursor measure");
        feedback_check(state.armed_note_kind == note_kind_t::roll);
    }
    feedback_check(write_native_project(history.document).value == before.value);
    feedback_check(history.undo.empty());
}

TEST_CASE("virtual cursor delete permits either selection representation",
          "[core][interaction][action-capabilities]") {
    const auto typed_selection = GENERATE(false, true);
    auto song = make_song();
    song.charts.front().source_family = format_family_t::bms;
    song.charts.front().measures.front().notes.push_back(
        {.id = object_id_t{101}, .position = {measure_id_t{1}, 0}, .lane = lane_id_t{1}});
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    state.virtual_bms_cursor_row = 1920;
    if (typed_selection)
        state.set_selected_objects({{editor_selection_object_kind_t::note, object_id_t{101}}});
    else
        state.set_selected_notes({object_id_t{101}});
    const auto result = dispatch_editor_action(history, state, delete_editor_selection_action_t{});
    feedback_require(result);
    feedback_check(result.document_changed);
    feedback_check(note_count(history) == 0);
    feedback_check(history.undo.size() == 1);
    feedback_check(state.virtual_bms_cursor_row == 1920);
}
