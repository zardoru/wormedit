// Cursor, wheel, page and measure travel, and scroll direction.

#include "compose_action_notification_fixture.h"
#include "session_window_overloads.h"
#include "sys/app/application_command_state.h"
#include "sys/compose/input/compose_input.h"
#include "ui/compose_screen_axis.h"

#include <wormedit/core/interaction_cursor_pose.h>
#include <wormedit/core/interaction_dispatch.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cstdint>
#include <optional>
#include <string>

using namespace wormedit;
using namespace wormedit::sys;
using namespace wormedit::compose_action_notification_test;

TEST_CASE("Lane-key placement and the first snap move survive sharing an input batch",
          "[compose-input][lane-keys][batch-stamp][regression]") {
    const auto shared_frame = GENERATE(false, true);
    const auto forward = GENERATE(false, true);
    bga_input_fixture_t f;
    f.state.cursor = {measure_id_t{1}, 240};
    f.application.project.compose_gesture.set_paint_tool(wormedit::sys::paint_tool_t::note);
    auto action = f.input(WORM_UI_COMPOSE_INPUT_LANE_KEY_PRESS);
    action.input.compose_inputs[0] = {.kind = WORM_UI_COMPOSE_INPUT_LANE_KEY_PRESS,
                                .lane_id = {1}};
    const auto begun = f.dispatch_input(action);
    INFO(begun);
    require_action(f.state.hold());
    action.input.compose_inputs[0].kind = WORM_UI_COMPOSE_INPUT_LANE_KEY_RELEASE;
    if (!shared_frame) {
        const auto released = f.dispatch_input(action);
        INFO(released);
        action = f.input(WORM_UI_COMPOSE_INPUT_NAVIGATION_PRESS);
        action.input.compose_inputs.clear();
    }
    action.input.compose_inputs.push_back({.kind = WORM_UI_COMPOSE_INPUT_NAVIGATION_PRESS,
        .navigation_action = forward ? wormedit::editor_navigation_action_t::cursor_forward
                                     : wormedit::editor_navigation_action_t::cursor_backward});
    const auto status = f.dispatch_input(action);
    INFO(status);
    check_action(f.state.cursor == local_position_t{measure_id_t{1}, forward ? 480U : 0U});
    check_action_false(f.state.is_pending());
    require_action(f.history.document.charts.front().measures.front().notes.size() == 1);
    const auto& note = f.history.document.charts.front().measures.front().notes.front();
    check_action(note.position == local_position_t{measure_id_t{1}, 240});
    check_action(!note.end);
    check_action(f.history.undo.size() == 1);
    action = f.input(WORM_UI_COMPOSE_INPUT_NAVIGATION_RELEASE);
    action.input.compose_inputs[0].navigation_action = forward ? wormedit::editor_navigation_action_t::cursor_forward
                                                        : wormedit::editor_navigation_action_t::cursor_backward;
    (void)f.dispatch_input(action);
    check_action_false(f.navigation.is_active());
}

TEST_CASE("Lane-key placement does not consume the first snap move after a viewport round trip",
          "[compose-input][lane-keys][fractional-cursor][regression]") {
    const auto forward = GENERATE(false, true);
    const auto height = GENERATE(900.0, 1440.0);
    bga_input_fixture_t f;
    f.state.active_snap_denominator = 8;
    f.state.supported_snap_denominators = {4, 8};
    place_cursor_on_picked_row(f.state, {measure_id_t{1}, 120});
    set_cursor_scale(f.state, default_pixels_per_standard_measure * 1.1);
    configure_cursor_viewport(f.state, height, editor_field_scroll_direction_t::up);
    const auto& chart = f.history.document.charts.front();
    const auto index = measure_index_t::from(chart).value();
    set_viewport_scroll_pixels(f.state,
        120 * (f.state.pixels_per_standard_measure / chart.divisions_per_standard_measure)
            - *f.state.fixed_cursor_screen_y_pixels);
    require_action(synchronize_editor_cursor_to_viewport(chart, index, f.state));
    require_action(f.state.cursor == local_position_t{measure_id_t{1}, 120});
    check_action(f.state.cursor_subrow == 0.0);
    f.application.project.compose_gesture.set_paint_tool(wormedit::sys::paint_tool_t::note);
    auto action = f.input(WORM_UI_COMPOSE_INPUT_LANE_KEY_PRESS);
    action.input.compose_inputs[0] = {.kind = WORM_UI_COMPOSE_INPUT_LANE_KEY_PRESS, .lane_id = {1}};
    (void)f.dispatch_input(action);
    action = f.input(WORM_UI_COMPOSE_INPUT_LANE_KEY_RELEASE);
    action.input.compose_inputs[0].lane_id = {1};
    (void)f.dispatch_input(action);
    require_action(f.history.undo.size() == 1);
    action = f.input(WORM_UI_COMPOSE_INPUT_NAVIGATION_PRESS);
    action.input.compose_inputs[0].navigation_action = forward ? wormedit::editor_navigation_action_t::cursor_forward
                                                        : wormedit::editor_navigation_action_t::cursor_backward;
    const auto status = f.dispatch_input(action);
    INFO(status);
    check_action(f.state.cursor == local_position_t{measure_id_t{1}, forward ? 240U : 0U});
    check_action(f.state.cursor_subrow == 0.0);
    check_action(f.history.undo.size() == 1);
}

TEST_CASE("Playing Compose navigation uses beats while stopped editing retains its snap",
          "[compose-action-notifications][playhead-skip]") {
    bga_input_fixture_t f;
    f.state.active_snap_denominator = 16;
    f.state.supported_snap_denominators = {4, 16};
    f.application.project.transport.preview_playhead_absolute_row = 240;
    test_transport_t transport{f.application, true};
    std::uint64_t sought{};
    transport.seek_frame = [&](std::uint64_t frame) {
        sought = frame;
        return compose_action_outcome_t::from(std::string{}, notification_severity_t::hint,
                                              notification_source_t::input);
    };
    auto action = f.input(WORM_UI_COMPOSE_INPUT_NAVIGATION_PRESS);
    action.input.compose_inputs[0].navigation_action = wormedit::editor_navigation_action_t::cursor_forward;
    (void)f.dispatch_input(action);
    check_action(f.application.project.transport.preview_playhead_absolute_row == 480);
    check_action(sought > 0);
    check_action((f.state.cursor == local_position_t{measure_id_t{1}, 0}));
    check_action(f.state.active_snap_denominator == 16);
    transport.playing = false;
    f.navigation.cancel();
    (void)f.dispatch_input(action);
    check_action((f.state.cursor == local_position_t{measure_id_t{1}, 60}));
    f.check_unchanged(1);
}

TEST_CASE("Compose navigation during area selection moves the stopped cursor or playing head",
          "[compose-action-notifications][selection-navigation]") {
    const auto playing = GENERATE(false, true);
    bga_input_fixture_t f;
    require_action(dispatch_editor_action(f.history, f.state,
        begin_editor_area_selection_action_t{.x_pixels = 10, .y_pixels = 1,
            .field_width_pixels = 100}).accepted);
    f.application.project.transport.preview_playhead_absolute_row = 240;
    test_transport_t transport{f.application, playing};
    std::uint64_t sought{};
    transport.seek_frame = [&](std::uint64_t frame) {
        sought = frame;
        return compose_action_outcome_t::from(std::string{}, notification_severity_t::hint,
                                              notification_source_t::input);
    };
    auto action = f.input(WORM_UI_COMPOSE_INPUT_NAVIGATION_PRESS);
    action.input.compose_inputs[0].navigation_action = wormedit::editor_navigation_action_t::cursor_forward;
    (void)f.dispatch_input(action);
    if (playing) {
        check_action(sought > 0);
        check_action(f.application.project.transport.preview_playhead_absolute_row == 480);
        check_action((f.state.cursor == local_position_t{measure_id_t{1}, 0}));
    } else {
        check_action((f.state.cursor == local_position_t{measure_id_t{1}, 240}));
    }
    require_action(f.state.gesture<pending_editor_area_selection_t>() != nullptr);
    action.input.compose_inputs[0].kind = WORM_UI_COMPOSE_INPUT_NAVIGATION_RELEASE;
    (void)f.dispatch_input(action);
    check_action(!f.navigation.is_active());
    check_action(f.state.gesture<pending_editor_area_selection_t>() != nullptr);
    f.check_unchanged(1);
}

TEST_CASE("Tab measure navigation moves cursor immediately and scrolls over several frames",
          "[compose-action-notifications][navigation-travel]") {
    bga_input_fixture_t f;
    auto& chart = f.history.document.charts.front();
    chart.measures.push_back({.id = measure_id_t{2}});
    f.state.pixels_per_standard_measure = 600;
    f.state.viewport_scroll_pixels = -100;
    auto action = f.input(WORM_UI_COMPOSE_INPUT_NAVIGATION_STEP);
    action.input.compose_inputs[0].navigation_action = wormedit::editor_navigation_action_t::page_forward;
    (void)f.dispatch_input(action);
    check_action((f.state.cursor == local_position_t{measure_id_t{2}, 0}));
    check_action(f.cache.navigation_travel.target.has_value());
    const auto target = *f.cache.navigation_travel.target;
    check_action(f.state.viewport_scroll_pixels == -100);
    action.input.compose_inputs.resize(0);
    (void)f.dispatch_input(action, 0.02);
    check_action(f.state.viewport_scroll_pixels > -100 && f.state.viewport_scroll_pixels < target);
    (void)f.dispatch_input(action, 0.1);
    check_action(f.state.viewport_scroll_pixels == target);
    check_action(!f.cache.navigation_travel.target);
    f.check_unchanged(1);
}

TEST_CASE("Measure travel cancels on external scroll zoom revision chart and playback changes",
          "[compose-action-notifications][navigation-travel]") {
    const auto interrupt = GENERATE(0, 1, 2, 3, 4, 5);
    editor_interaction_state_t state;
    state.chart = chart_id_t{1}; state.pixels_per_standard_measure = 128;
    state.viewport_scroll_pixels = 128;
    compose_navigation_travel_t travel;
    travel.begin(state, 1, 0);
    if (interrupt == 0) state.viewport_scroll_pixels = 7;
    if (interrupt == 1) state.pixels_per_standard_measure = 256;
    if (interrupt == 2) state.chart = chart_id_t{2};
    if (interrupt == 5) place_cursor_at(state, {measure_id_t{1}, 240});
    const auto previous = state.viewport_scroll_pixels;
    travel.advance(state, interrupt == 3 ? 2 : 1, interrupt == 4, 0.02);
    check_action(!travel.target);
    check_action(state.viewport_scroll_pixels == (interrupt == 4 ? 128 : previous));
}

TEST_CASE("Playback wheel skips one beat in chart direction independently of snap",
          "[compose-action-notifications][playhead-skip]") {
    const auto forward = GENERATE(false, true);
    const auto downscroll = GENERATE(false, true);
    const auto inverted = GENERATE(false, true);
    bga_input_fixture_t f;
    f.state.active_snap_denominator = 16;
    f.application.preferences.editor_preferences.invert_scroll_wheel = inverted;
    f.application.preferences.editor_preferences.scroll_directions.fill(downscroll ? 2 : 1);
    f.application.project.transport.preview_playhead_absolute_row = 480;
    test_transport_t transport{f.application, true};
    transport.seek_frame = [](std::uint64_t) {
        return compose_action_outcome_t::from(std::string{}, notification_severity_t::hint,
                                              notification_source_t::input);
    };
    auto action = f.input(WORM_UI_COMPOSE_INPUT_NAVIGATION_RELEASE);
    action.input.compose_inputs.resize(0);
    action.input.compose_viewport_inputs.resize(1);
    action.input.compose_viewport_inputs[0] = {
        .kind = WORM_UI_COMPOSE_VIEWPORT_INPUT_COARSE_WHEEL,
        .delta_y = ((forward != downscroll) != inverted) ? 1.0 : -1.0,
        .cursor_x_pixels = 200, .cursor_y_pixels = 200};
    (void)f.dispatch_input(action);
    check_action(f.application.project.transport.preview_playhead_absolute_row == (forward ? 720 : 240));
    check_action(f.state.active_snap_denominator == 16);
    f.check_unchanged(1);
}

TEST_CASE("Interrupted Tab travel settles at the chosen cursor without changing history",
          "[compose-action-notifications][navigation-travel]") {
    const auto interrupt = GENERATE(WORM_UI_COMPOSE_INPUT_NAVIGATION_CANCEL,
                                    WORM_UI_COMPOSE_INPUT_CANCEL_GESTURE);
    bga_input_fixture_t f;
    f.history.document.charts.front().measures.push_back({.id = measure_id_t{2}});
    f.state.pixels_per_standard_measure = 600;
    f.state.viewport_scroll_pixels = -100;
    auto action = f.input(WORM_UI_COMPOSE_INPUT_NAVIGATION_STEP);
    action.input.compose_inputs[0].navigation_action = wormedit::editor_navigation_action_t::page_forward;
    (void)f.dispatch_input(action);
    require_action(f.cache.navigation_travel.target.has_value());
    const auto destination = *f.cache.navigation_travel.target;
    action.input.compose_inputs[0].kind = interrupt;
    (void)f.dispatch_input(action);
    check_action(!f.cache.navigation_travel.target);
    check_action(f.state.viewport_scroll_pixels == destination);
    check_action((f.state.cursor == local_position_t{measure_id_t{2}, 0}));
    f.check_unchanged(1);
}

TEST_CASE("An edit during Tab travel finishes at the chosen cursor after advancing history",
          "[compose-action-notifications][navigation-travel]") {
    bga_input_fixture_t f;
    f.history.document.charts.front().measures.push_back({.id = measure_id_t{2}});
    f.state.pixels_per_standard_measure = 600;
    f.state.viewport_scroll_pixels = -100;
    auto action = f.input(WORM_UI_COMPOSE_INPUT_NAVIGATION_STEP);
    action.input.compose_inputs[0].navigation_action = wormedit::editor_navigation_action_t::page_forward;
    (void)f.dispatch_input(action);
    require_action(f.cache.navigation_travel.target.has_value());
    const auto destination = *f.cache.navigation_travel.target;
    action.input.compose_inputs[0].kind = WORM_UI_COMPOSE_INPUT_DELETE_SELECTION;
    (void)f.dispatch_input(action);
    check_action(f.history.document.revision == 2);
    check_action(f.history.undo.size() == 1);
    check_action(f.history.document.charts.front().bga_events.empty());
    check_action(!f.cache.navigation_travel.target);
    check_action(f.state.viewport_scroll_pixels == destination);
    check_action((f.state.cursor == local_position_t{measure_id_t{2}, 0}));
}

TEST_CASE("Page navigation distance and minimum match while stopped and playing",
          "[compose-action-notifications][navigation-travel][playhead-skip]") {
    const auto playing = GENERATE(false, true);
    const auto doubled = GENERATE(false, true);
    const auto short_measures = GENERATE(false, true);
    bga_input_fixture_t f;
    auto& chart = f.history.document.charts.front();
    chart.measures.push_back({.id = measure_id_t{2}});
    chart.measures.push_back({.id = measure_id_t{3}});
    chart.measures.push_back({.id = measure_id_t{4}});
    if (short_measures) {
        chart.measures[1].definition = {{1, 960}, std::nullopt};
        chart.measures[2].definition = {{1, 960}, std::nullopt};
    }
    place_cursor_at(f.state, {measure_id_t{1}, 959});
    test_transport_t transport{f.application, playing};
    f.application.project.transport.preview_playhead_absolute_row = 959;
    transport.seek_frame = [](std::uint64_t) {
        return compose_action_outcome_t::from(std::string{}, notification_severity_t::hint,
                                              notification_source_t::input);
    };
    auto action = f.input(doubled ? WORM_UI_COMPOSE_INPUT_NAVIGATION_STEP
                                  : WORM_UI_COMPOSE_INPUT_NAVIGATION_PRESS);
    action.input.compose_inputs[0].navigation_action = doubled
        ? wormedit::editor_navigation_action_t::double_page_forward : wormedit::editor_navigation_action_t::page_forward;
    (void)f.dispatch_input(action);
    const auto index = measure_index_t::from(chart).value();
    const auto expected = short_measures ? (doubled ? 1919 : 1439) : (doubled ? 2879 : 1919);
    if (playing) check_action(f.application.project.transport.preview_playhead_absolute_row == expected);
    else check_action(index.row_of(f.state.cursor) == expected);
    f.check_unchanged(1);
}

TEST_CASE("Measure key release freezes the viewport and discards all remaining travel",
          "[compose-action-notifications][navigation-travel]") {
    const auto doubled = GENERATE(false, true);
    bga_input_fixture_t f;
    auto& chart = f.history.document.charts.front();
    chart.measures.push_back({.id = measure_id_t{2}});
    chart.measures.push_back({.id = measure_id_t{3}});
    f.state.pixels_per_standard_measure = 600;
    f.state.viewport_scroll_pixels = -100;
    auto action = f.input(WORM_UI_COMPOSE_INPUT_NAVIGATION_STEP);
    action.input.compose_inputs[0].navigation_action = doubled
        ? wormedit::editor_navigation_action_t::double_page_forward : wormedit::editor_navigation_action_t::page_forward;
    (void)f.dispatch_input(action);
    require_action(f.cache.navigation_travel.target.has_value());
    auto idle = action;
    idle.input.compose_inputs.resize(0);
    (void)f.dispatch_input(idle, 0.02);
    const auto stopped_scroll = f.state.viewport_scroll_pixels;
    const auto stopped_cursor = f.state.cursor;
    action.input.compose_inputs[0].kind = WORM_UI_COMPOSE_INPUT_NAVIGATION_RELEASE;
    (void)f.dispatch_input(action);
    check_action(!f.cache.navigation_travel.target);
    (void)f.dispatch_input(idle, 0.1);
    check_action(f.state.viewport_scroll_pixels == stopped_scroll);
    check_action(f.state.cursor == stopped_cursor);
    f.check_unchanged(1);
}

TEST_CASE("Large measure travel reaches only the latest destination within 75 milliseconds",
          "[compose-action-notifications][navigation-travel]") {
    editor_interaction_state_t state;
    state.chart = chart_id_t{1};
    state.pixels_per_standard_measure = 100;
    state.viewport_scroll_pixels = 2000;
    compose_navigation_travel_t travel;
    travel.begin(state, 1, 0);
    travel.advance(state, 1, false, 0.02);
    const auto intermediate = state.viewport_scroll_pixels;
    check_action(intermediate > 0 && intermediate < 2000);
    state.viewport_scroll_pixels = 4000;
    travel.begin(state, 1, intermediate);
    travel.advance(state, 1, false, 0.075);
    check_action(state.viewport_scroll_pixels == 4000);
    check_action(!travel.target);
    travel.advance(state, 1, false, 0.1);
    check_action(state.viewport_scroll_pixels == 4000);
}

TEST_CASE("Scroll direction toolbar changes only its family and preserves authored state", "[compose-action-notifications][feedback]") {
    action_notification_fixture_t f;
    const auto family = static_cast<std::size_t>(compose_mode_family(f.history.document.charts.front().lane_layouts.front().layout));
    const bool original = compose_field_downscroll(f.history.document.charts.front(), f.application.preferences.editor_preferences);
    const auto cursor = f.state.cursor;
    const auto zoom = f.state.pixels_per_standard_measure;
    const auto revision = f.history.document.revision;
    (void)f.dispatch(f.action(WORM_UI_COMPOSE_ACTION_TOGGLE_SCROLL_DIRECTION));
    check_action(compose_field_downscroll(f.history.document.charts.front(), f.application.preferences.editor_preferences) != original);
    check_action(f.state.scroll_direction == (original ? editor_field_scroll_direction_t::up : editor_field_scroll_direction_t::down));
    check_action(f.application.preferences.editor_preferences.scroll_directions[family] == (original ? 1 : 2));
    check_action(f.state.cursor == cursor);
    check_action(f.state.pixels_per_standard_measure == zoom);
    check_action(f.history.document.revision == revision);
    check_action(f.history.undo.empty());
    auto stale = f.action(WORM_UI_COMPOSE_ACTION_TOGGLE_SCROLL_DIRECTION);
    stale.stamp.document_revision += 1;
    (void)f.dispatch(stale);
    check_action(compose_field_downscroll(f.history.document.charts.front(), f.application.preferences.editor_preferences) != original);
    (void)f.dispatch(f.action(WORM_UI_COMPOSE_ACTION_TOGGLE_SCROLL_DIRECTION));
    check_action(compose_field_downscroll(f.history.document.charts.front(), f.application.preferences.editor_preferences) == original);
}

TEST_CASE("Direction switching rejects an unfinished hold without changing preferences", "[compose-action-notifications][feedback]") {
    action_notification_fixture_t f;
    f.capture_hold();
    const auto preferences = f.application.preferences.editor_preferences;
    (void)f.dispatch(f.action(WORM_UI_COMPOSE_ACTION_TOGGLE_SCROLL_DIRECTION));
    check_action(f.application.preferences.editor_preferences == preferences);
    check_action((f.state.hold() != nullptr));
    check_action(f.history.document.revision == 1);
    check_action(f.history.undo.empty());
}

TEST_CASE("Field wheel inversion reverses stopped coarse and smooth movement", "[compose-action-notifications][feedback]") {
    const auto downscroll = GENERATE(false, true);
    const auto inverted = GENERATE(false, true);
    const auto kind = GENERATE(WORM_UI_COMPOSE_VIEWPORT_INPUT_COARSE_WHEEL, WORM_UI_COMPOSE_VIEWPORT_INPUT_SMOOTH_WHEEL);
    bga_input_fixture_t f;
    f.application.preferences.editor_preferences.scroll_directions.fill(downscroll ? 2 : 1);
    f.application.preferences.editor_preferences.invert_scroll_wheel = inverted;
    f.state.viewport_scroll_pixels = 600;
    auto action = f.input(WORM_UI_COMPOSE_INPUT_NAVIGATION_RELEASE);
    action.input.compose_inputs.resize(0);
    action.input.compose_viewport_inputs.resize(1);
    action.input.compose_viewport_inputs[0] = {.kind = kind, .delta_y = 1.0,
        .cursor_x_pixels = 200, .cursor_y_pixels = 200};
    (void)f.dispatch_input(action);
    check_action(f.state.viewport_scroll_pixels != 600);
    check_action((f.state.viewport_scroll_pixels > 600) == (inverted == downscroll));
    f.check_unchanged(1);
}

TEST_CASE("Wheel inversion leaves modifier zoom unchanged", "[compose-action-notifications][feedback]") {
    const auto inverted = GENERATE(false, true);
    bga_input_fixture_t f;
    f.application.preferences.editor_preferences.invert_scroll_wheel = inverted;
    const auto zoom = f.state.pixels_per_standard_measure;
    auto action = f.input(WORM_UI_COMPOSE_INPUT_NAVIGATION_RELEASE);
    action.input.compose_inputs.resize(0);
    action.input.compose_viewport_inputs.resize(1);
    action.input.compose_viewport_inputs[0] = {.kind = WORM_UI_COMPOSE_VIEWPORT_INPUT_COARSE_WHEEL,
        .zoom_modifier = true, .delta_y = 1.0, .cursor_x_pixels = 200, .cursor_y_pixels = 200};
    (void)f.dispatch_input(action);
    check_action(f.state.pixels_per_standard_measure < zoom);
    f.check_unchanged(1);
}
