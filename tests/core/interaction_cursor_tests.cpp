#include "../support/stale_action_assertions.h"
#include "ui/compose_screen_axis.h"
#include "interaction_test_fixture.h"
#include <wormedit/core/interaction_cursor_pose.h>
#include <wormedit/core/interaction_queries.h>
#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/core/virtual_canvas.h>
#include <wormedit/formats/native_project.h>
#include "sys/compose/compose_scroll_geometry.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <array>
#include <cstdint>
#include <limits>
#include <span>
#include <source_location>
#include <string>
#include <utility>

using namespace wormedit;
using namespace wormedit::interaction_test;

namespace {
void check_fractional_snap_cursor(std::uint64_t row, double subrow,
                                  interaction_direction_t direction, std::uint64_t expected) {
    auto history = document_history_t::from(make_song());
    auto state = make_state(history);
    place_cursor_on_picked_row(state, {measure_id_t{1}, row});
    set_cursor_subrow(state, subrow);
    const auto moved = dispatch_editor_action(history, state, move_edit_cursor_action_t{direction});
    expect_cursor_gesture(moved.accepted);
    expect_cursor_gesture(state.cursor == local_position_t{
        measure_id_t{expected / 960 + 1}, expected % 960});
    expect_cursor_gesture(state.cursor_subrow == 0.0);
    expect_cursor_gesture(history.undo.empty());
}
} // namespace

TEST_CASE("Space range cache expiry remains separate from absent geometry",
          "[unit][core][interaction][captured-geometry-stamp]") {
    const auto missing = GENERATE(false, true);
    auto history = document_history_t::from(make_song());
    auto state = make_state(history);
    REQUIRE(dispatch_editor_action(history, state, space_range_selection_action_t{}));
    REQUIRE(static_cast<bool>(state.gesture<wormedit::pending_space_range_selection_t>()));
    if (missing) state.gesture<wormedit::pending_space_range_selection_t>()->hit_index.reset();
    else {
        auto cache = std::make_shared<editor_hit_test_index_t>(*state.gesture<wormedit::pending_space_range_selection_t>()->hit_index);
        ++cache->document_revision;
        state.gesture<wormedit::pending_space_range_selection_t>()->hit_index = std::move(cache);
    }
    const auto inspected = inspect_editor_interaction(history, state);
    const auto* diagnostics = std::get_if<diagnostic_list_t>(&inspected);
    REQUIRE(diagnostics != nullptr);
    if (missing)
        CHECK(diagnostics->front().message == "Space range selection is stale after a document edit");
    else
        test::check_stale_action_message(*diagnostics, "Editor gesture");
    expect_cursor_gesture(history.undo.empty());
}

TEST_CASE("Playhead following rejects captured chart and revision expiry without movement",
          "[unit][core][interaction][captured-geometry-stamp]") {
    const auto different_chart = GENERATE(false, true);
    auto history = document_history_t::from(make_song());
    auto state = make_state(history);
    const auto cursor = state.cursor;
    const auto& chart = history.document.charts.front();
    const auto index = measure_index_t::from(chart).value();
    editor_measure_geometry_t geometry{chart.id, history.document.revision, &index};
    if (different_chart) geometry.chart = chart_id_t{99};
    else ++geometry.document_revision;
    const auto result = follow_editor_playhead(history, state, geometry, state.cursor, 0.0);
    test::check_stale_action_message(result.diagnostics, "Playhead geometry");
    expect_cursor_gesture(!result.accepted);
    expect_cursor_gesture(state.cursor == cursor);
    expect_cursor_gesture(history.undo.empty());
}

TEST_CASE("Snap cursor navigation uses strict ceil floor of the fractional cursor",
          "[unit][core][interaction][alt-wheel]") {
    check_fractional_snap_cursor(480, 7.0, interaction_direction_t::backward, 480);
    check_fractional_snap_cursor(480, 7.0, interaction_direction_t::forward, 720);
    check_fractional_snap_cursor(137, 0.25, interaction_direction_t::backward, 0);
    check_fractional_snap_cursor(137, 0.25, interaction_direction_t::forward, 240);
    check_fractional_snap_cursor(480, -7.0, interaction_direction_t::backward, 240);
    check_fractional_snap_cursor(480, -7.0, interaction_direction_t::forward, 480);
    check_fractional_snap_cursor(480, 300.0, interaction_direction_t::backward, 720);
    check_fractional_snap_cursor(480, 300.0, interaction_direction_t::forward, 960);
    check_fractional_snap_cursor(480, 0.0, interaction_direction_t::backward, 240);
    check_fractional_snap_cursor(480, 0.0, interaction_direction_t::forward, 720);
}

TEST_CASE("Latched cursor range begins one snap wide follows navigation and commits",
          "[unit][core][interaction][ctrl-space]") {
    auto song = make_song();
    song.charts.front().measures.front().notes = {
        {.id = object_id_t{501}, .position = {measure_id_t{1}, 480}, .lane = lane_id_t{1}},
        {.id = object_id_t{502}, .position = {measure_id_t{1}, 720}, .lane = lane_id_t{1}}};
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    place_cursor_on_picked_row(state, {measure_id_t{1}, 480});
    const space_range_selection_action_t toggle{.minimum_snap_width = true};
    const auto started = dispatch_editor_action(history, state, toggle);
    expect_cursor_gesture(started.accepted);
    const auto& initial = *started.view->gesture<wormedit::space_range_selection_preview_t>();
    expect_cursor_gesture(initial.first_row == 480 && initial.last_row == 720);
    expect_cursor_gesture(*initial.notes == std::vector<object_id_t>{object_id_t{501}});
    const auto moved = dispatch_editor_action(history, state,
        jump_edit_cursor_action_t{{measure_id_t{2}, 240}, history.document.revision});
    expect_cursor_gesture(moved.accepted);
    expect_cursor_gesture(moved.view->gesture<wormedit::space_range_selection_preview_t>()->first_row == 480);
    expect_cursor_gesture(moved.view->gesture<wormedit::space_range_selection_preview_t>()->last_row == 1200);
    const auto committed = dispatch_editor_action(history, state, toggle);
    expect_cursor_gesture(committed.accepted && !state.gesture<wormedit::pending_space_range_selection_t>());
    expect_cursor_gesture(state.retained_canvas_selection_range == canvas_row_span_t{480, 1200});
    expect_cursor_gesture(state.selected_note_ids() == std::vector<object_id_t>{object_id_t{501}, object_id_t{502}});
    expect_cursor_gesture(history.undo.empty());
}

TEST_CASE("Latched range commits without movement and Escape cancels its preview",
          "[unit][core][interaction][ctrl-space]") {
    auto history = document_history_t::from(make_song());
    auto state = make_state(history);
    const space_range_selection_action_t toggle{.minimum_snap_width = true};
    expect_cursor_gesture(dispatch_editor_action(history, state, toggle).accepted);
    expect_cursor_gesture(dispatch_editor_action(history, state, toggle).accepted);
    expect_cursor_gesture(state.retained_canvas_selection_range == canvas_row_span_t{840, 1080});
    const auto before = state.retained_canvas_selection_range;
    expect_cursor_gesture(dispatch_editor_action(history, state, toggle).accepted);
    expect_cursor_gesture(dispatch_editor_action(history, state, cancel_editor_gesture_action_t{}).accepted);
    expect_cursor_gesture(!state.gesture<wormedit::pending_space_range_selection_t>());
    expect_cursor_gesture(state.retained_canvas_selection_range == before);
}

TEST_CASE("turning edit snap off places taps on the exact pointer row",
          "[unit][core][interaction][snap]") {
    auto history = document_history_t::from(make_song());
    auto state = make_state(history);
    state.snap_enabled = false;
    const auto placed =
        dispatch_editor_action(history, state, place_tap_action_t{{measure_id_t{2}, 121}});
    REQUIRE(placed);
    REQUIRE(note_count(history) == 1);
    CHECK(history.document.charts.front().measures.back().notes.front().position ==
          local_position_t{measure_id_t{2}, 121});

    state.snap_enabled = true;
    const auto snapped =
        dispatch_editor_action(history, state, place_tap_action_t{{measure_id_t{2}, 241}});
    REQUIRE(snapped);
    CHECK(history.document.charts.front().measures.back().notes.size() == 2);
}

TEST_CASE(
    "headless editor actions cycle exact snaps, step across measures, and place undoable taps",
    "[unit][core][interaction]") {
    auto history = document_history_t::from(make_song());
    auto state = make_state(history);
    constexpr std::array snaps{std::uint64_t{4}, std::uint64_t{8}, std::uint64_t{6}};
    const auto initial = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1},
                                                 {measure_id_t{1}, 840}, snaps, 4);
    REQUIRE(initial);
    const auto before_anchor = editor_position_y_pixels(history.document.charts.front(),
                                                        *initial.view, {measure_id_t{1}, 840});
    const auto before_next_measure = editor_position_y_pixels(history.document.charts.front(),
                                                              *initial.view, {measure_id_t{2}, 0});
    REQUIRE(before_anchor.has_value());
    REQUIRE(before_next_measure.has_value());
    CHECK(*before_next_measure - *before_anchor == 24.0);

    const auto zoomed = dispatch_editor_action(history, state, adjust_editor_zoom_action_t{2.0});
    REQUIRE(zoomed);
    REQUIRE(zoomed.view.has_value());
    CHECK(zoomed.view->pixels_per_standard_measure == 384.0);
    const auto cursor_screen_y = 840.0 * zoomed.view->pixels_per_standard_measure / 960.0 -
                                 zoomed.view->viewport_scroll_pixels;
    CHECK(cursor_screen_y == 168.0);
    CHECK(zoomed.view->cursor == local_position_t{measure_id_t{1}, 840});
    CHECK(history.document.revision == 1);
    const auto zoomed_anchor = editor_position_y_pixels(history.document.charts.front(),
                                                        *zoomed.view, {measure_id_t{1}, 840});
    const auto zoomed_next_measure = editor_position_y_pixels(history.document.charts.front(),
                                                              *zoomed.view, {measure_id_t{2}, 0});
    REQUIRE(zoomed_anchor.has_value());
    REQUIRE(zoomed_next_measure.has_value());
    CHECK(*zoomed_anchor == *before_anchor);
    CHECK(*zoomed_next_measure - *zoomed_anchor == 48.0);

    const auto moved = dispatch_editor_action(
        history, state, move_edit_cursor_action_t{interaction_direction_t::forward});
    REQUIRE(moved);
    REQUIRE(moved.view.has_value());
    CHECK(moved.view->cursor == local_position_t{measure_id_t{2}, 0});
    CHECK(moved.view->active_lane_name == "Key 1");
    CHECK(moved.view->can_move_backward);
    CHECK(moved.view->can_move_forward);
    CHECK(history.document.revision == 1);

    const auto max_zoom = dispatch_editor_action(
        history, state, adjust_editor_zoom_action_t{maximum_pixels_per_standard_measure});
    REQUIRE(max_zoom);
    REQUIRE(max_zoom.view.has_value());
    CHECK(max_zoom.view->pixels_per_standard_measure == maximum_pixels_per_standard_measure);
    CHECK(max_zoom.view->viewport_scroll_pixels != zoomed.view->viewport_scroll_pixels);

    const auto cycled = dispatch_editor_action(history, state, cycle_edit_snap_action_t{interaction_direction_t::forward});
    (void)dispatch_editor_action(history, state, cycle_edit_snap_action_t{interaction_direction_t::forward});
    REQUIRE(cycled.view.has_value());
    CHECK(cycled.view->active_snap_denominator == 6); // by value: 1/4 -> 1/6 -> 1/8
    CHECK(state.active_snap_denominator == 8);
    CHECK(cycled.view->supported_snap_denominators == std::vector<std::uint64_t>{4, 8, 6});

    const auto placed =
        dispatch_editor_action(history, state, place_tap_action_t{{measure_id_t{2}, 121}});
    REQUIRE(placed);
    CHECK(placed.document_changed);
    REQUIRE(placed.view.has_value());
    CHECK(placed.view->cursor == local_position_t{measure_id_t{2}, 0}); // a pointer edit keeps the cursor
    CHECK(placed.view->document_revision == 2);
    REQUIRE(note_count(history) == 1);
    const auto& note = history.document.charts.front().measures.back().notes.front();
    CHECK(note.position == local_position_t{measure_id_t{2}, 120});
    CHECK(note.lane == lane_id_t{1});
    CHECK(note.kind == note_kind_t::tap);

    REQUIRE(undo_document_command(history));
    CHECK(note_count(history) == 0);
    CHECK(history.document.revision == 1);
    REQUIRE(redo_document_command(history));
    CHECK(note_count(history) == 1);
    CHECK(history.document.revision == 2);

    const auto removed =
        dispatch_editor_action(history, state, place_tap_action_t{{measure_id_t{2}, 120}});
    REQUIRE(removed);
    CHECK(removed.document_changed);
    CHECK(note_count(history) == 0);
    CHECK(history.document.revision == 3);
    REQUIRE(undo_document_command(history));
    CHECK(note_count(history) == 1);
    CHECK(history.document.revision == 2);
}

TEST_CASE("cursor paging preserves fractional measure rows and keeps the cursor visible",
          "[unit][core][interaction][navigation]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.measures = {
        {.id = measure_id_t{1}, .definition = {{1, 1}, meter_t{4, 4}}},
        {.id = measure_id_t{2}, .definition = {{3, 2}, meter_t{3, 2}}},
        {.id = measure_id_t{3}, .definition = {{1, 2}, meter_t{1, 2}}},
    };
    auto history = document_history_t::from(std::move(song));
    constexpr std::array snaps{std::uint64_t{4}, std::uint64_t{8}};
    auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1},
                                         {measure_id_t{1}, 320}, snaps, 4, 192.0);
    REQUIRE(setup);
    auto state = std::move(*setup.state);

    const auto first_page = dispatch_editor_action(
        history, state, page_edit_cursor_action_t{interaction_direction_t::forward, 1});
    REQUIRE(first_page);
    REQUIRE(first_page.view.has_value());
    CHECK(first_page.view->cursor == local_position_t{measure_id_t{2}, 480});
    CHECK(first_page.view->viewport_scroll_pixels > 0.0);
    const auto second_page = dispatch_editor_action(
        history, state, page_edit_cursor_action_t{interaction_direction_t::forward, 1});
    REQUIRE(second_page);
    CHECK(second_page.view->cursor == local_position_t{measure_id_t{3}, 160});
    const auto back = dispatch_editor_action(
        history, state, page_edit_cursor_action_t{interaction_direction_t::backward, 1});
    REQUIRE(back);
    CHECK(back.view->cursor == local_position_t{measure_id_t{2}, 480});

    REQUIRE(dispatch_editor_action(
        history, state,
        jump_edit_cursor_action_t{{measure_id_t{1}, 1}, history.document.revision}));
    const auto tie_earlier = dispatch_editor_action(
        history, state, page_edit_cursor_action_t{interaction_direction_t::forward, 2});
    REQUIRE(tie_earlier);
    CHECK(tie_earlier.view->cursor == local_position_t{measure_id_t{3}, 0});
    const auto clamped = dispatch_editor_action(
        history, state, page_edit_cursor_action_t{interaction_direction_t::forward, 99});
    REQUIRE(clamped);
    CHECK(clamped.view->cursor == local_position_t{measure_id_t{3}, 0});
    const auto invalid = dispatch_editor_action(
        history, state, page_edit_cursor_action_t{interaction_direction_t::forward, 0});
    CHECK_FALSE(invalid);
    CHECK(has_code(invalid.diagnostics, diagnostic_code_t::invalid_resolution));
}

TEST_CASE("cursor navigation moves a mobile head through a central comfort band",
          "[unit][core][interaction][navigation]") {
    auto history = document_history_t::from(make_song());
    constexpr std::array snaps{std::uint64_t{4}};
    auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1},
                                         {measure_id_t{1}, 0}, snaps, 4, 96.0);
    REQUIRE(setup);
    auto state = *setup.state;

    const auto first = dispatch_editor_action(
        history, state, move_edit_cursor_action_t{interaction_direction_t::forward});
    REQUIRE(first);
    REQUIRE(first.view.has_value());
    CHECK(first.view->viewport_scroll_pixels == 0.0);

    const auto second = dispatch_editor_action(
        history, state, move_edit_cursor_action_t{interaction_direction_t::forward});
    REQUIRE(second);
    REQUIRE(second.view.has_value());
    CHECK(second.view->viewport_scroll_pixels > 0.0);
    const auto second_y = editor_position_y_pixels(history.document.charts.front(), *second.view,
                                                    second.view->cursor);
    REQUIRE(second_y);
    CHECK(*second_y <= second.view->viewport_height_pixels * 0.8);

    REQUIRE(dispatch_editor_action(
        history, state, move_edit_cursor_action_t{interaction_direction_t::backward}));
    const auto returned = dispatch_editor_action(
        history, state, move_edit_cursor_action_t{interaction_direction_t::backward});
    REQUIRE(returned);
    CHECK(returned.view->cursor == local_position_t{measure_id_t{1}, 0});
    CHECK(returned.view->viewport_scroll_pixels == Catch::Approx(-19.2));
    const auto origin_y = editor_position_y_pixels(history.document.charts.front(), *returned.view,
                                                    returned.view->cursor);
    REQUIRE(origin_y);
    CHECK(*origin_y == Catch::Approx(19.2));
}

TEST_CASE("editor y mapping preserves exact rows through zoom and scroll",
          "[unit][core][interaction][mapping]") {
    auto history = document_history_t::from(make_song());
    constexpr std::array snaps{std::uint64_t{4}};
    auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1}, {measure_id_t{1}, 0},
                                         snaps, 4, 192.0);
    REQUIRE(setup);
    auto state = std::move(*setup.state);

    const auto scrolled = dispatch_editor_action(history, state, scroll_editor_view_action_t{48.0});
    REQUIRE(scrolled);
    REQUIRE(scrolled.view.has_value());
    const auto before_zoom = editor_position_y_pixels(history.document.charts.front(),
                                                      *scrolled.view, {measure_id_t{1}, 480});
    REQUIRE(before_zoom.has_value());
    CHECK(*before_zoom == 48.0);
    CHECK(editor_position_at_y_pixels(history.document.charts.front(), *scrolled.view,
                                      *before_zoom) == local_position_t{measure_id_t{1}, 480});

    const auto zoomed =
        dispatch_editor_action(history, state, adjust_editor_zoom_action_t{2.0, 48.0});
    REQUIRE(zoomed);
    REQUIRE(zoomed.view.has_value());
    const auto after_zoom = editor_position_y_pixels(history.document.charts.front(), *zoomed.view,
                                                     {measure_id_t{1}, 480});
    REQUIRE(after_zoom.has_value());
    CHECK(*after_zoom == 48.0);
    CHECK(editor_position_at_y_pixels(history.document.charts.front(), *zoomed.view, *after_zoom) ==
          local_position_t{measure_id_t{1}, 480});
}

TEST_CASE("interaction rejects invalid targets and occupied non-tap notes atomically",
          "[unit][core][interaction][negative]") {
    auto song = make_song();
    song.charts.front().measures.front().notes.push_back({
        .id = object_id_t{101},
        .position = {measure_id_t{1}, 240},
        .lane = lane_id_t{1},
        .kind = note_kind_t::hold,
        .end = local_position_t{measure_id_t{1}, 720},
        .label = "protected",
    });
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);

    const auto invalid =
        dispatch_editor_action(history, state, place_tap_action_t{{measure_id_t{99}, 0}});
    CHECK_FALSE(invalid);
    CHECK(has_code(invalid.diagnostics, diagnostic_code_t::row_out_of_range));
    CHECK(history.document.revision == 1);
    CHECK(history.undo.empty());
    CHECK(history.redo.empty());
    CHECK(state.cursor == local_position_t{measure_id_t{1}, 840});

    const auto invalid_zoom =
        dispatch_editor_action(history, state, adjust_editor_zoom_action_t{0.0});
    CHECK_FALSE(invalid_zoom);
    CHECK(state.pixels_per_standard_measure == default_pixels_per_standard_measure);
    CHECK(history.document.revision == 1);

    const auto occupied =
        dispatch_editor_action(history, state, place_tap_action_t{{measure_id_t{1}, 480}});
    CHECK_FALSE(occupied);
    CHECK(has_code(occupied.diagnostics, diagnostic_code_t::collision));
    CHECK(history.document.revision == 1);
    CHECK(history.undo.empty());
    CHECK(history.document.charts.front().measures.front().notes.front().kind == note_kind_t::hold);

    history.document.charts.front().measures.front().notes.front().end =
        local_position_t{measure_id_t{2}, 240};
    const auto cross_measure_body =
        dispatch_editor_action(history, state, place_tap_action_t{{measure_id_t{2}, 0}});
    CHECK_FALSE(cross_measure_body);
    CHECK(has_code(cross_measure_body.diagnostics, diagnostic_code_t::collision));
    CHECK(history.document.revision == 1);
}

TEST_CASE("interaction setup rejects unavailable lanes and falls back to supported exact snaps",
          "[unit][core][interaction]") {
    auto history = document_history_t::from(make_song());
    constexpr std::array snaps{std::uint64_t{7}, std::uint64_t{6}, std::uint64_t{8}};

    const auto fallback = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{2},
                                                  {measure_id_t{1}, 0}, snaps, 7);
    REQUIRE(fallback);
    CHECK(fallback.state->active_snap_denominator == 6);
    CHECK(fallback.state->active_snap_was_fallback);
    CHECK(fallback.view->active_lane_name == "Scratch");

    const auto missing_lane = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{99},
                                                      {measure_id_t{1}, 0}, snaps, 8);
    CHECK_FALSE(missing_lane);
    CHECK(has_code(missing_lane.diagnostics, diagnostic_code_t::unknown_lane));

    const auto invalid_cursor = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1},
                                                        {measure_id_t{2}, 960}, snaps, 8);
    CHECK_FALSE(invalid_cursor);
    CHECK(has_code(invalid_cursor.diagnostics, diagnostic_code_t::row_out_of_range));
}

TEST_CASE("interaction crosses lane-layout transitions and exposes explicit lane selection",
          "[unit][core][interaction][layout]") {
    auto song = make_song();
    song.charts.front().lane_layouts.push_back({
        .id = object_id_t{101},
        .position = {measure_id_t{2}, 0},
        .layout =
            {
                .profile_id = "interaction-test-second",
                .lanes = {{.id = lane_id_t{3}, .name = "New Key 1", .display_order = 0}},
            },
    });
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);

    const auto crossed = dispatch_editor_action(
        history, state, move_edit_cursor_action_t{interaction_direction_t::forward});
    REQUIRE(crossed);
    REQUIRE(crossed.view.has_value());
    CHECK(crossed.view->cursor == local_position_t{measure_id_t{2}, 0});
    CHECK(crossed.view->active_lane == lane_id_t{3});
    CHECK(crossed.view->active_lane_name == "New Key 1");

    const auto unavailable =
        dispatch_editor_action(history, state, select_editor_lane_action_t{lane_id_t{1}});
    CHECK_FALSE(unavailable);
    CHECK(state.active_lane == lane_id_t{3});
    CHECK(history.document.revision == 1);
}

TEST_CASE("exact cursor jumps preserve authored rows and transition lanes atomically",
          "[unit][core][interaction][navigation][layout]") {
    auto song = make_song();
    song.charts.front().lane_layouts.push_back({
        .id = object_id_t{101},
        .position = {measure_id_t{2}, 0},
        .layout =
            {
                .profile_id = "jump-target-layout",
                .lanes = {{.id = lane_id_t{3}, .name = "New Key 1", .display_order = 0}},
            },
    });
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);

    const auto unsnapped = dispatch_editor_action(
        history, state,
        jump_edit_cursor_action_t{{measure_id_t{1}, 137}, history.document.revision});
    REQUIRE(unsnapped);
    REQUIRE(unsnapped.view.has_value());
    CHECK(unsnapped.view->cursor == local_position_t{measure_id_t{1}, 137});
    CHECK(unsnapped.view->active_lane == lane_id_t{1});
    CHECK(history.document.revision == 1);

    const auto crossed = dispatch_editor_action(
        history, state,
        jump_edit_cursor_action_t{{measure_id_t{2}, 301}, history.document.revision});
    REQUIRE(crossed);
    REQUIRE(crossed.view.has_value());
    CHECK(crossed.view->cursor == local_position_t{measure_id_t{2}, 301});
    CHECK(crossed.view->active_lane == lane_id_t{3});
    CHECK(crossed.view->active_lane_name == "New Key 1");
    CHECK(history.document.revision == 1);
}

TEST_CASE("exact cursor jumps reject stale and out-of-chart targets without changing state",
          "[unit][core][interaction][navigation][negative]") {
    auto history = document_history_t::from(make_song());
    auto state = make_state(history);
    const auto original = state;
    const auto queried_revision = history.document.revision;
    auto externally_edited = history.document;
    externally_edited.metadata.title = "Changed after marker query";
    REQUIRE(commit_document_command(history, std::move(externally_edited), "Rename song"));

    const auto stale = dispatch_editor_action(
        history, state, jump_edit_cursor_action_t{{measure_id_t{1}, 120}, queried_revision});
    CHECK_FALSE(stale);
    CHECK(has_code(stale.diagnostics, diagnostic_code_t::invalid_id));
    test::check_stale_action_message(stale.diagnostics, "Cursor jump");
    CHECK(state.cursor == original.cursor);
    CHECK(state.active_lane == original.active_lane);

    const auto missing_measure = dispatch_editor_action(
        history, state,
        jump_edit_cursor_action_t{{measure_id_t{99}, 0}, history.document.revision});
    CHECK_FALSE(missing_measure);
    CHECK(has_code(missing_measure.diagnostics, diagnostic_code_t::row_out_of_range));
    CHECK(state.cursor == original.cursor);
    CHECK(state.active_lane == original.active_lane);

    const auto out_of_range = dispatch_editor_action(
        history, state,
        jump_edit_cursor_action_t{{measure_id_t{2}, 960}, history.document.revision});
    CHECK_FALSE(out_of_range);
    CHECK(has_code(out_of_range.diagnostics, diagnostic_code_t::row_out_of_range));
    CHECK(state.cursor == original.cursor);
    CHECK(state.active_lane == original.active_lane);
    CHECK(history.document.revision == queried_revision + 1);
}

TEST_CASE("pointer zoom anchors chart rows and viewport scrolling clamps to content",
          "[unit][core][interaction][viewport]") {
    auto song = make_song();
    // A timed BGM bounds the chart; without one the native chart has a virtual tail.
    song.audio_assets.push_back({.id = asset_id_t{9001},
                                 .stream = {.sample_rate = 48'000, .channels = 2,
                                            .frame_count = 48'000}});
    song.resources.push_back({.id = resource_id_t{9001}, .asset = asset_id_t{9001},
                              .roles = {resource_role_t::bgm}});
    auto history = document_history_t::from(std::move(song));
    constexpr std::array snaps{std::uint64_t{4}, std::uint64_t{8}, std::uint64_t{6}};
    auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1}, {measure_id_t{1}, 0},
                                         snaps, 4, 400.0);
    REQUIRE(setup);
    auto state = *setup.state;

    const auto zoomed =
        dispatch_editor_action(history, state, adjust_editor_zoom_action_t{2.0, 100.0});
    REQUIRE(zoomed);
    REQUIRE(zoomed.view.has_value());
    CHECK(zoomed.view->viewport_scroll_pixels == 100.0);
    const auto anchored = editor_position_y_pixels(history.document.charts.front(), *zoomed.view,
                                                   {measure_id_t{1}, 500});
    REQUIRE(anchored.has_value());
    CHECK(*anchored == 100.0);

    const auto bottom =
        dispatch_editor_action(history, state, scroll_editor_view_action_t{10'000.0});
    REQUIRE(bottom);
    // The last row may scroll up to the 20% edge margin, like the first row.
    CHECK(bottom.view->viewport_scroll_pixels == Catch::Approx(688.0));
    const auto top = dispatch_editor_action(history, state, scroll_editor_view_action_t{-10'000.0});
    REQUIRE(top);
    CHECK(top.view->viewport_scroll_pixels == Catch::Approx(-80.0));

    state.pixels_per_standard_measure = std::numeric_limits<double>::quiet_NaN();
    const auto invalid = dispatch_editor_action(
        history, state, move_edit_cursor_action_t{interaction_direction_t::forward});
    CHECK_FALSE(invalid);
    CHECK(has_code(invalid.diagnostics, diagnostic_code_t::invalid_resolution));
}

TEST_CASE("Compose wheel direction and first-measure anchor follow field orientation",
          "[unit][core][interaction][viewport][first-measure]") {
    using wormedit::sys::compose_cursor_screen_anchor;
    using wormedit::ui::compose_wheel_scroll_delta;
    CHECK(compose_wheel_scroll_delta(48.0, false) == 48.0);
    CHECK(compose_wheel_scroll_delta(48.0, true) == -48.0);
    CHECK(compose_cursor_screen_anchor(400.0, false) == Catch::Approx(80.0));
    CHECK(compose_cursor_screen_anchor(400.0, true) == Catch::Approx(320.0));
    using wormedit::ui::compose_visual_navigation_direction;
    CHECK(compose_visual_navigation_direction(false, true) == interaction_direction_t::backward);
    CHECK(compose_visual_navigation_direction(false, false) == interaction_direction_t::forward);
    CHECK(compose_visual_navigation_direction(true, true) == interaction_direction_t::forward);
    CHECK(compose_visual_navigation_direction(true, false) == interaction_direction_t::backward);

    auto history = document_history_t::from(make_song());
    constexpr std::array snaps{std::uint64_t{4}};
    for (const bool downscroll : {false, true}) {
        const auto initial = editor_interaction_state_t::from(
            history, chart_id_t{1}, lane_id_t{1}, {measure_id_t{1}, 0}, snaps, 4, 400.0);
        REQUIRE(initial);
        auto initial_state = *initial.state;
        const auto placed_at_edge = dispatch_editor_action(
            history, initial_state,
            scroll_editor_view_action_t{
                -80.0, compose_cursor_screen_anchor(400.0, downscroll),
                downscroll ? editor_field_scroll_direction_t::down
                           : editor_field_scroll_direction_t::up});
        REQUIRE(placed_at_edge);
        CHECK(placed_at_edge.view->cursor == local_position_t{measure_id_t{1}, 0});
        CHECK(placed_at_edge.view->viewport_scroll_pixels == Catch::Approx(-80.0));

        const auto setup = editor_interaction_state_t::from(
            history, chart_id_t{1}, lane_id_t{1}, {measure_id_t{2}, 0}, snaps, 4, 400.0);
        REQUIRE(setup);
        auto state = *setup.state;
        const auto scrolled = dispatch_editor_action(
            history, state,
            scroll_editor_view_action_t{
                -10'000.0, compose_cursor_screen_anchor(state.viewport_height_pixels, downscroll),
                downscroll ? editor_field_scroll_direction_t::down
                           : editor_field_scroll_direction_t::up});
        REQUIRE(scrolled);
        REQUIRE(scrolled.view);
        CHECK(scrolled.view->cursor == local_position_t{measure_id_t{1}, 0});
        CHECK(scrolled.view->viewport_scroll_pixels == Catch::Approx(-80.0));
    }
}

TEST_CASE("fractional fixed-cursor scrolling keeps the drawn cursor on its screen line",
          "[unit][core][interaction][viewport][fixed-cursor]") {
    auto history = document_history_t::from(make_song());
    constexpr std::array snaps{std::uint64_t{4}};
    const auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1},
                                               {measure_id_t{1}, 0}, snaps, 4, 192.0);
    REQUIRE(setup);
    auto state = *setup.state;
    const auto& chart = history.document.charts.front();
    const auto index = measure_index_t::from(chart).value();
    const auto pixels_per_row = state.pixels_per_standard_measure / chart.divisions_per_standard_measure;
    for (const double pixels : {48.0, 7.3, 0.4, 13.9, 5.55}) {
        const auto scrolled = dispatch_editor_action(
            history, state,
            scroll_editor_view_action_t{pixels, 48.0, editor_field_scroll_direction_t::up});
        REQUIRE(scrolled);
        const auto drawn_row = static_cast<double>(*index.row_of(state.cursor)) + state.cursor_subrow;
        CHECK(drawn_row * pixels_per_row - state.viewport_scroll_pixels == Catch::Approx(48.0).margin(0.01));
        CHECK(scrolled.view->cursor_subrow == state.cursor_subrow);
    }
}

TEST_CASE("fixed cursor scrolling follows the snap beneath a stationary viewport line",
          "[unit][core][interaction][viewport][fixed-cursor]") {
    auto history = document_history_t::from(make_song());
    constexpr std::array snaps{std::uint64_t{4}};
    const auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1},
                                               {measure_id_t{1}, 0}, snaps, 4, 192.0);
    REQUIRE(setup);
    auto up_state = *setup.state;
    const auto up = dispatch_editor_action(
        history, up_state,
        scroll_editor_view_action_t{48.0, 48.0, editor_field_scroll_direction_t::up});
    REQUIRE(up);
    CHECK(up.view->viewport_scroll_pixels == 48.0);
    CHECK(up.view->cursor == local_position_t{measure_id_t{1}, 480});
    CHECK(editor_position_y_pixels(history.document.charts.front(), *up.view, up.view->cursor) ==
          48.0);
    const auto up_step = dispatch_editor_action(
        history, up_state, move_edit_cursor_action_t{interaction_direction_t::forward});
    REQUIRE(up_step);
    CHECK(up_step.view->cursor == local_position_t{measure_id_t{1}, 720});
    CHECK(up_step.view->viewport_scroll_pixels == 96.0);
    CHECK(up_step.view->fixed_cursor_screen_y_pixels == 48.0);

    auto down_state = *setup.state;
    const auto down = dispatch_editor_action(
        history, down_state,
        scroll_editor_view_action_t{48.0, 48.0, editor_field_scroll_direction_t::down});
    REQUIRE(down);
    CHECK(down.view->viewport_scroll_pixels == 48.0);
    CHECK(down.view->cursor == local_position_t{measure_id_t{2}, 0});
    const auto down_up_y = editor_position_y_pixels(history.document.charts.front(),
                                                    *down.view, down.view->cursor);
    REQUIRE(down_up_y);
    CHECK(down.view->viewport_height_pixels - *down_up_y == 48.0);
    const auto down_step = dispatch_editor_action(
        history, down_state, move_edit_cursor_action_t{interaction_direction_t::forward});
    REQUIRE(down_step);
    CHECK(down_step.view->cursor == local_position_t{measure_id_t{2}, 240});
    CHECK(down_step.view->viewport_scroll_pixels == 96.0);
    CHECK(down_step.view->scroll_direction == editor_field_scroll_direction_t::down);

    const auto page = dispatch_editor_action(
        history, up_state, page_edit_cursor_action_t{interaction_direction_t::forward, 1});
    REQUIRE(page);
    CHECK(page.view->cursor == local_position_t{measure_id_t{2}, 720});
    CHECK(page.view->viewport_scroll_pixels == 288.0);

    const auto previous = down_state;
    const auto invalid = dispatch_editor_action(
        history, down_state,
        scroll_editor_view_action_t{24.0, 193.0, editor_field_scroll_direction_t::down});
    CHECK_FALSE(invalid);
    CHECK(down_state.cursor == previous.cursor);
    CHECK(down_state.viewport_scroll_pixels == previous.viewport_scroll_pixels);
}

TEST_CASE("fixed cursor scrolling reaches virtual BMS rows without materializing measures",
          "[unit][core][interaction][viewport][fixed-cursor][virtual-canvas]") {
    auto song = make_song();
    song.charts.front().source_family = format_family_t::bms;
    auto history = document_history_t::from(std::move(song));
    constexpr std::array snaps{std::uint64_t{4}};
    const auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1},
                                               {measure_id_t{1}, 0}, snaps, 4, 192.0);
    REQUIRE(setup);
    auto state = *setup.state;
    const auto moved = dispatch_editor_action(
        history, state,
        scroll_editor_view_action_t{400.0, 48.0, editor_field_scroll_direction_t::up});
    REQUIRE(moved);
    CHECK(moved.view->viewport_scroll_pixels == 400.0);
    CHECK(moved.view->virtual_bms_cursor_row == 2'160);
    CHECK(history.document.charts.front().measures.size() == 2);
    CHECK(history.undo.empty());
}

namespace {
auto native_hundred_measure_song() -> song_document_t {
    auto song = make_song();
    auto& chart = song.charts.front();
    while (chart.measures.size() < 100) {
        auto measure = chart.measures.back();
        measure.id = measure_id_t{chart.measures.size() + 1};
        measure.notes.clear();
        chart.measures.push_back(std::move(measure));
    }
    return song;
}
}

TEST_CASE("native canvas navigation preserves authored measures beyond the virtual minimum",
          "[unit][core][interaction][integration-fix]") {
    auto history = document_history_t::from(native_hundred_measure_song());
    auto state = make_state(history);
    CHECK(virtual_tail_measure_limit(history.document.charts.front()) == 100);
    const auto selected = dispatch_editor_action(history, state, select_bms_canvas_measure_action_t{64});
    REQUIRE(selected);
    CHECK(state.cursor.measure == measure_id_t{65});
    CHECK_FALSE(dispatch_editor_action(history, state, select_bms_canvas_measure_action_t{100}));
}

TEST_CASE("Cursor pose helpers round-trip every cursor field",
          "[unit][core][interaction][cursor_write_guard]") {
    auto history = document_history_t::from(make_song());
    auto state = make_state(history);
    state.cursor_subrow = 2.25;
    state.viewport_scroll_pixels = 40.0;
    const auto pose = capture_cursor_pose(state);

    state.virtual_bms_cursor_row = 7;
    state.cursor_subrow = 0.0;
    state.viewport_scroll_pixels = 0.0;
    restore_cursor_pose(state, pose);
    CHECK(capture_cursor_pose(state) == pose);

    state.virtual_bms_cursor_row = 7;
    place_cursor_at(state, pose.cursor);
    CHECK_FALSE(state.virtual_bms_cursor_row);
    CHECK(state.cursor_subrow == 0.0);
}

TEST_CASE("setting the editing snap accepts only supported grids without touching the document",
          "[core][interaction][snap]") {
    auto history = document_history_t::from(make_song());
    auto state = make_state(history);
    const auto revision = history.document.revision;
    const auto before = state.active_snap_denominator;
    const auto other = state.supported_snap_denominators.back() == before
                           ? state.supported_snap_denominators.front()
                           : state.supported_snap_denominators.back();

    const auto set = dispatch_editor_action(history, state, set_edit_snap_action_t{.denominator = other});
    CHECK(set.accepted);
    CHECK(state.active_snap_denominator == other);
    CHECK_FALSE(state.active_snap_was_fallback);

    const auto unsupported = dispatch_editor_action(history, state, set_edit_snap_action_t{.denominator = 7});
    CHECK(unsupported.diagnostics.empty());
    CHECK(state.active_snap_denominator == other);
    CHECK(history.document.revision == revision);
    CHECK(history.undo.empty());
}

namespace {
void require_page_navigation(const auto& value) { REQUIRE(static_cast<bool>(value)); }
void check_page_navigation(bool value) { CHECK(value); }
} // namespace

TEST_CASE("cursor paging minimum crosses tiny measures and clamps at canvas ends",
          "[unit][core][interaction][navigation]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.measures = {
        {.id = measure_id_t{1}},
        {.id = measure_id_t{2}, .definition = {{1, 960}, std::nullopt}},
        {.id = measure_id_t{3}, .definition = {{1, 960}, std::nullopt}},
        {.id = measure_id_t{4}},
    };
    auto history = document_history_t::from(std::move(song));
    constexpr std::array snaps{std::uint64_t{4}};
    auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1},
        {measure_id_t{1}, 959}, snaps, 4, 192.0);
    require_page_navigation(setup);
    auto state = *setup.state;
    require_page_navigation(dispatch_editor_action(history, state,
        page_edit_cursor_action_t{interaction_direction_t::forward, 1, 480}));
    check_page_navigation((state.cursor == local_position_t{measure_id_t{4}, 477}));
    require_page_navigation(dispatch_editor_action(history, state,
        page_edit_cursor_action_t{interaction_direction_t::backward, 1, 480}));
    check_page_navigation((state.cursor == local_position_t{measure_id_t{1}, 959}));
    require_page_navigation(dispatch_editor_action(history, state,
        page_edit_cursor_action_t{interaction_direction_t::backward, 2, 960}));
    check_page_navigation((state.cursor == local_position_t{measure_id_t{1}, 0}));
    check_page_navigation(history.undo.empty());
    check_page_navigation(history.document.revision == 1);
}

namespace {
auto fractional_cursor_song() -> song_document_t {
    auto song = make_song();
    song.charts.front().measures = {
        {.id = measure_id_t{1}, .definition = {.length = {3, 10}}},
        {.id = measure_id_t{2}, .definition = {.length = {1, 16}}},
        {.id = measure_id_t{3}, .definition = {.length = {1, 16}}},
        {.id = measure_id_t{4}},
    };
    return song;
}

void check_fractional_cursor(bool value,
    std::source_location source = std::source_location::current()) {
    INFO("fractional cursor assertion line " << source.line());
    CHECK(value);
}
}

TEST_CASE("cursor navigation visits tiny measure heads without skipping or retaining global phase",
          "[unit][core][interaction][measure-local-snap]") {
    auto history = document_history_t::from(fractional_cursor_song());
    const auto initial_revision = history.document.revision;
    constexpr std::array snaps{std::uint64_t{4}};
    const auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1},
        {measure_id_t{1}, 240}, snaps, 4, 600.0);
    REQUIRE(setup);
    auto state = *setup.state;
    const std::array expected{
        local_position_t{measure_id_t{2}, 0}, local_position_t{measure_id_t{3}, 0},
        local_position_t{measure_id_t{4}, 0}, local_position_t{measure_id_t{4}, 240}};
    for (const auto target : expected) {
        const auto moved = dispatch_editor_action(history, state,
            move_edit_cursor_action_t{interaction_direction_t::forward});
        check_fractional_cursor(moved.accepted);
        check_fractional_cursor(state.cursor == target);
    }
    for (const auto target : {local_position_t{measure_id_t{4}, 0},
                              local_position_t{measure_id_t{3}, 0},
                              local_position_t{measure_id_t{2}, 0},
                              local_position_t{measure_id_t{1}, 240}}) {
        const auto moved = dispatch_editor_action(history, state,
            move_edit_cursor_action_t{interaction_direction_t::backward});
        check_fractional_cursor(moved.accepted);
        check_fractional_cursor(state.cursor == target);
    }
    check_fractional_cursor(history.document.revision == initial_revision);
    check_fractional_cursor(history.undo.empty());
}

TEST_CASE("fixed cursor snapping preserves fractional position across shortened measure origins",
          "[unit][core][interaction][measure-local-snap]") {
    auto history = document_history_t::from(fractional_cursor_song());
    constexpr std::array snaps{std::uint64_t{4}};
    const auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1},
        {measure_id_t{1}, 0}, snaps, 4, 600.0);
    REQUIRE(setup);
    auto state = *setup.state;
    const auto& chart = history.document.charts.front();
    const auto index = measure_index_t::from(chart).value();
    state.pixels_per_standard_measure = 960.0;
    state.fixed_cursor_screen_y_pixels = 100.0;
    state.viewport_scroll_pixels = 258.0; // Raw row 358: ten rows after the third head.
    REQUIRE(synchronize_editor_cursor_to_viewport(chart, index, state));
    check_fractional_cursor(state.cursor == local_position_t{measure_id_t{3}, 0});
    check_fractional_cursor(state.cursor_subrow == Catch::Approx(10.0));
    const auto moved = dispatch_editor_action(history, state,
        move_edit_cursor_action_t{interaction_direction_t::backward});
    REQUIRE(moved);
    check_fractional_cursor(state.cursor == local_position_t{measure_id_t{3}, 0});
    check_fractional_cursor(state.cursor_subrow == 0.0);
}
