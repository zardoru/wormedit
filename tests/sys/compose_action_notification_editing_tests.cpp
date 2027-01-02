// Areas, measures, recipes, bookmarks and layers through the Compose dispatcher.

#include "compose_action_notification_fixture.h"
#include "session_window_overloads.h"
#include "sys/app/application_command_state.h"
#include "sys/app/semantic_layer_state.h"
#include "sys/compose/input/compose_input.h"
#include "sys/compose/views/recipe_form.h"
#include "ui/compose_screen_axis.h"

#include <wormedit/core/command.h>
#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/core/workspace.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string>
#include <utility>
#include <vector>

using namespace wormedit;
using namespace wormedit::sys;
using namespace wormedit::compose_action_notification_test;

TEST_CASE("Compose layer creation accepts a supplied name in the atomic undo action", "[compose-action-notifications]") {
    action_notification_fixture_t fixture;
    auto action = fixture.action(WORM_UI_COMPOSE_ACTION_ADD_SEMANTIC_LAYER);
    action.compose.layer.name = "Chorus";
    require_action(fixture.dispatch(action) == "Semantic layer added.");
    require_action(fixture.history.document.charts.front().semantic_layers.size() == 1);
    check_action(fixture.history.document.charts.front().semantic_layers.front().name == "Chorus");
    require_action(undo_document_command(fixture.history));
    check_action(fixture.history.document.charts.front().semantic_layers.empty());
}

TEST_CASE("Compose area navigation and validation keep typed source and unchanged history", "[compose-action-notifications]") {
    action_notification_fixture_t fixture;
    SECTION("clear is a hint") {
        fixture.state.retained_selection_range = position_span_t{{measure_id_t{1}, 0}, {measure_id_t{1}, 480}};
        check_action(fixture.dispatch(fixture.action(WORM_UI_COMPOSE_ACTION_AREA_RANGE_CLEAR)) == "Selected area cleared.");
        check_action_false(fixture.state.retained_selection_range.has_value());
        const auto entries = fixture.entries();
        require_action(entries.empty());
        require_action(fixture.center.current_line() != nullptr);
        check_action(fixture.center.current_line()->severity == notification_severity_t::hint);
        check_action(fixture.center.current_line()->source == notification_source_t::input);
    }
    SECTION("invalid geometry is rejected") {
        auto action = fixture.action(WORM_UI_COMPOSE_ACTION_AREA_RANGE_SET);
        action.compose.area.begin_row = 960;
        action.compose.area.end_row = 960;
        const auto revision = fixture.history.document.revision;
        check_action_false(fixture.dispatch(action).empty());
        const auto entries = fixture.entries();
        require_action(entries.size() == 1);
        check_action(entries.front().severity == notification_severity_t::warning);
        check_action(fixture.history.document.revision == revision);
        check_action_false(fixture.state.retained_selection_range.has_value());
    }
    check_action(fixture.history.undo.empty());
}

TEST_CASE("Compose bookmark seek feedback is finished once and respects muting",
          "[compose-action-notifications]") {
    action_notification_fixture_t fixture;
    fixture.history.document.charts.front().bookmarks = {{.id = object_id_t{4},
        .anchor = marker_anchor_t::beat, .position = local_position_t{measure_id_t{1}, 480}}};
    test_transport_t transport{fixture.application, true};
    transport.seek_frame = [&](std::uint64_t) {
        return compose_action_outcome_t::from(
            std::string{"Playback cursor moved."}, notification_severity_t::hint,
            notification_source_t::audio, compose_feedback_delivery_t::notification);
    };
    auto action = fixture.action(WORM_UI_COMPOSE_ACTION_GO_TO_BOOKMARK);
    action.compose.marker.bookmark_id.value = 4;
    const auto post_notifications = GENERATE(true, false);
    check_action(fixture.dispatch(action, post_notifications) == "Playback cursor moved.");
    const auto entries = fixture.entries();
    require_action(entries.size() == (post_notifications ? 1 : 0));
    if (!post_notifications)
        return;
    check_action(entries.front().count == 1);
    check_action(entries.front().source == notification_source_t::audio);
    check_action(fixture.history.undo.empty());
}

TEST_CASE("Compose area recipe mutation records one success and one undo", "[compose-action-notifications]") {
    action_notification_fixture_t fixture;
    fixture.application.project.compose_view.compose_timing_lane_visibility_mask = 0;
    fixture.state.retained_selection_range = position_span_t{{measure_id_t{1}, 0}, {measure_id_t{1}, 480}};
    check_action(fixture.dispatch(fixture.action(WORM_UI_COMPOSE_ACTION_AREA_ADD_SV_RECIPE)) ==
          "SV recipe added over the selected area.");
    const auto entries = fixture.entries();
    require_action(entries.size() == 1);
    check_action(entries.front().severity == notification_severity_t::success);
    check_action(entries.front().source == notification_source_t::edit);
    check_action(entries.front().count == 1);
    check_action(fixture.history.undo.size() == 1);
    require_action(fixture.history.document.charts.front().sv_recipes.size() == 1);
    check_action(fixture.application.project.timing_recipe.recipe_selected ==
                 fixture.history.document.charts.front().sv_recipes.back().id.value);
    check_action(fixture.application.project.compose_view.compose_timing_lane_visibility_mask ==
                 (1U << static_cast<unsigned>(timing_lane_kind_t::scroll)));
    require_action(undo_document_command(fixture.history));
    check_action(fixture.history.document.charts.front().sv_recipes.empty());
}

TEST_CASE("Compose measure navigation posts a hint without editing", "[compose-action-notifications]") {
    action_notification_fixture_t fixture;
    fixture.state.cursor = {measure_id_t{1}, 480};
    auto action = fixture.action(WORM_UI_COMPOSE_ACTION_GO_TO_MEASURE);
    action.compose.measure.number = 1;
    const auto message = fixture.dispatch(action);
    INFO(message);
    check_action(message == "Compose cursor moved to the requested measure.");
    const auto entries = fixture.entries();
    require_action(entries.empty());
    require_action(fixture.center.current_line() != nullptr);
    check_action(fixture.center.current_line()->severity == notification_severity_t::hint);
    check_action(fixture.center.current_line()->source == notification_source_t::input);
    check_action((fixture.state.cursor == local_position_t{measure_id_t{1}, 0}));
    check_action(fixture.history.undo.empty());
}

TEST_CASE("Compose NONE area-clear request retains its quiet controller behavior", "[compose-action-notifications]") {
    action_notification_fixture_t fixture;
    fixture.state.retained_selection_range = position_span_t{{measure_id_t{1}, 0}, {measure_id_t{1}, 480}};
    auto action = fixture.action(WORM_UI_COMPOSE_ACTION_NONE);
    action.compose.area.clear_requested = true;
    check_action(fixture.dispatch(action).empty());
    check_action_false(fixture.state.retained_selection_range.has_value());
    check_action(fixture.entries().empty());
    check_action(fixture.history.undo.empty());
}

TEST_CASE("Compose measure helpers publish their actual edit and validation outcomes", "[compose-action-notifications]") {
    action_notification_fixture_t fixture;
    SECTION("insert mutation") {
        check_action(fixture.invoke_registered("measures.insert_after"));
        const auto entries = fixture.entries();
        require_action(entries.size() == 1);
        check_action(entries.front().severity == notification_severity_t::success);
        check_action(entries.front().source == notification_source_t::edit);
        check_action(fixture.history.undo.size() == 1);
        check_action(fixture.history.document.charts.front().measures.size() == 2);
        require_action(undo_document_command(fixture.history));
        check_action(fixture.history.document.charts.front().measures.size() == 1);
    }
    SECTION("invalid meter") {
        const auto revision = fixture.history.document.revision;
        check_action(fixture.dispatch(fixture.action(WORM_UI_COMPOSE_ACTION_SET_MEASURE_METER)) ==
            "A meter needs a non-zero numerator and denominator.");
        const auto entries = fixture.entries();
        require_action(entries.size() == 1);
        check_action(entries.front().severity == notification_severity_t::warning);
        check_action(entries.front().source == notification_source_t::edit);
        check_action(fixture.history.document.revision == revision);
        check_action(fixture.history.undo.empty());
    }
}

TEST_CASE("Transform commands retain success and rejection metadata", "[compose-action-notifications]") {
    action_notification_fixture_t fixture;
    const auto shifts = GENERATE(true, false);
    if (shifts) {
        fixture.history.document.charts.front().measures.front().notes = {{.id = object_id_t{4},
            .position = {measure_id_t{1}, 240}, .lane = lane_id_t{1}}};
        fixture.state.set_selected_notes({object_id_t{4}});
        check_action(fixture.invoke_registered("transform.shift-later"));
        check_action(fixture.history.document.charts.front().measures.front().notes.front().position.row == 480);
        require_action(undo_document_command(fixture.history));
        check_action(fixture.history.document.charts.front().measures.front().notes.front().position.row == 240);
    } else {
        check_action_false(fixture.invoke_registered(
            GENERATE("transform.mirror-lanes", "transform.rotate-left", "transform.random-lanes")));
        check_action(fixture.history.undo.empty());
    }
    const auto entries = fixture.entries();
    require_action(entries.size() == 1);
    check_action(entries.front().severity == (shifts ? notification_severity_t::success
                                                     : notification_severity_t::warning));
    check_action(entries.front().source == notification_source_t::edit);
}

TEST_CASE("Compose label search navigates with a hint and preserves document history", "[compose-action-notifications]") {
    action_notification_fixture_t fixture;
    fixture.history.document.charts.front().measures.front().notes = {{.id = object_id_t{4},
        .position = {measure_id_t{1}, 240}, .lane = lane_id_t{1}, .label = "Chorus"}};
    auto action = fixture.action(WORM_UI_COMPOSE_ACTION_SEARCH_NOTE_LABEL);
    action.compose.marker.note_label = "Chorus";
    check_action(fixture.dispatch(action) == "Selected 1 note(s) with that label.");
    const auto entries = fixture.entries();
    require_action(entries.empty());
    require_action(fixture.center.current_line() != nullptr);
    check_action(fixture.center.current_line()->severity == notification_severity_t::hint);
    check_action(fixture.center.current_line()->source == notification_source_t::input);
    check_action(fixture.state.cursor.row == 240);
    check_action(fixture.state.selected_note_ids() == std::vector{object_id_t{4}});
    check_action(fixture.history.undo.empty());
}

TEST_CASE("Compose recipe form preview and edit preserve typed helper outcomes", "[compose-action-notifications]") {
    action_notification_fixture_t fixture;
    auto& recipes = fixture.history.document.charts.front().sv_recipes;
    recipes.push_back({.id = recipe_id_t{1}, .name = "Recipe",
        .range = {{measure_id_t{1}, 0}, {measure_id_t{1}, 480}}, .output = sv_recipe_output_t::sv,
        .curve = sv_recipe_curve_t::linear,
        .parameters = {.value_from = {1, 1}, .value_to = {2, 1}}});
    auto action = fixture.action(WORM_UI_COMPOSE_ACTION_PREVIEW_SV_RECIPE_FORM);
    action.compose.recipe.recipe_id.value = 1;
    action.compose.recipe.form = wormedit::ui::timing_recipe_form_t::from(recipes.front());
    auto expected = notification_severity_t::hint;
    auto source = notification_source_t::input;
    SECTION("valid preview") {
        check_action(fixture.dispatch(action) == "SV recipe preview updated.");
        check_action(fixture.history.undo.empty());
    }
    SECTION("invalid syntax") {
        std::snprintf(action.compose.recipe.form.value_to.text, sizeof(action.compose.recipe.form.value_to.text), "%s", "bad");
        check_action(fixture.dispatch(action) == "Values must be numbers or fractions such as 0.5 or 1/2, and counts whole numbers.");
        expected = notification_severity_t::warning;
        source = notification_source_t::edit;
        check_action(fixture.history.undo.empty());
    }
    SECTION("committed form") {
        action.compose.kind = WORM_UI_COMPOSE_ACTION_APPLY_SV_RECIPE_FORM;
        std::snprintf(action.compose.recipe.form.value_to.text, sizeof(action.compose.recipe.form.value_to.text), "%s", "3");
        check_action(fixture.dispatch(action) == "SV recipe updated.");
        expected = notification_severity_t::success;
        source = notification_source_t::edit;
        check_action(fixture.history.undo.size() == 1);
        require_action(undo_document_command(fixture.history));
        check_action((fixture.history.document.charts.front().sv_recipes.front().parameters.value_to == signed_rational_t{2, 1}));
    }
    const auto entries = fixture.entries();
    if (expected == notification_severity_t::hint) {
        require_action(entries.empty());
        require_action(fixture.center.current_line() != nullptr);
        check_action(fixture.center.current_line()->severity == expected);
        check_action(fixture.center.current_line()->source == source);
    } else {
        require_action(entries.size() == 1);
        check_action(entries.front().severity == expected);
        check_action(entries.front().source == source);
    }
}

TEST_CASE("Compose bookmark rename separates no-op from validation without changing legacy flags", "[compose-action-notifications]") {
    action_notification_fixture_t fixture;
    fixture.history.document.charts.front().bookmarks = {{.id = object_id_t{4},
        .label = "Intro", .anchor = marker_anchor_t::beat,
        .position = local_position_t{measure_id_t{1}, 240}}};
    auto action = fixture.action(WORM_UI_COMPOSE_ACTION_RENAME_BOOKMARK);
    action.compose.marker.bookmark_id.value = 4;
    action.compose.marker.label = "Intro";
    auto severity = notification_severity_t::info;
    SECTION("unchanged label") { check_action(fixture.dispatch(action) == "Bookmark label was unchanged."); }
    SECTION("missing bookmark") {
        action.compose.marker.bookmark_id.value = 999;
        check_action(fixture.dispatch(action) == "That bookmark is no longer available.");
        severity = notification_severity_t::warning;
    }
    const auto entries = fixture.entries();
    require_action(entries.size() == 1);
    check_action(entries.front().severity == severity);
    check_action(entries.front().source == notification_source_t::edit);
    check_action(fixture.history.undo.empty());
    check_action(fixture.history.document.charts.front().bookmarks.front().label == "Intro");
}

TEST_CASE("Compose bookmark rename mutation precedes its failed rebind notification", "[compose-action-notifications]") {
    action_notification_fixture_t fixture;
    fixture.history.document.charts.front().bookmarks = {{.id = object_id_t{4},
        .label = "Intro", .anchor = marker_anchor_t::beat,
        .position = local_position_t{measure_id_t{1}, 240}}};
    fixture.workspace.song = song_id_t{99};
    auto action = fixture.action(WORM_UI_COMPOSE_ACTION_RENAME_BOOKMARK);
    action.compose.marker.bookmark_id.value = 4;
    action.compose.marker.label = "Outro";
    check_action(fixture.dispatch(action) == "workspace cannot be rebound to a different song identity");
    const auto entries = fixture.entries();
    require_action(entries.size() == 2);
    check_action(entries.front().severity == notification_severity_t::error);
    check_action(entries.front().source == notification_source_t::document);
    check_action(entries.back().message == "Bookmark renamed.");
    check_action(entries.back().severity == notification_severity_t::success);
    check_action(entries.back().source == notification_source_t::edit);
    check_action(entries.front().count == 1);
    check_action(entries.back().count == 1);
    check_action(fixture.history.undo.size() == 1);
    check_action(fixture.history.document.charts.front().bookmarks.front().label == "Outro");
    require_action(undo_document_command(fixture.history));
    check_action(fixture.history.document.charts.front().bookmarks.front().label == "Intro");
}

TEST_CASE("Compose audio offset is a document edit with one success notification", "[compose-action-notifications]") {
    action_notification_fixture_t fixture;
    auto action = fixture.action(WORM_UI_COMPOSE_ACTION_APPLY_AUDIO_OFFSET);
    action.compose.chart.audio_offset_numerator = 1;
    action.compose.chart.audio_offset_denominator = 4;
    check_action(fixture.dispatch(action) == "Audio offset changed.");
    const auto entries = fixture.entries();
    require_action(entries.size() == 1);
    check_action(entries.front().severity == notification_severity_t::success);
    check_action(entries.front().source == notification_source_t::edit);
    check_action(fixture.history.undo.size() == 1);
    require_action(undo_document_command(fixture.history));
}

TEST_CASE("Add SPEEDS span from an area writes the length in beats as one undo step",
          "[compose-action-notifications][speeds]") {
    action_notification_fixture_t fixture;
    // Rows 240..720 of a 960-row measure: half a measure, which is two beats.
    fixture.state.retained_selection_range = position_span_t{{measure_id_t{1}, 240}, {measure_id_t{1}, 720}};
    check_action(fixture.dispatch(fixture.action(WORM_UI_COMPOSE_ACTION_AREA_ADD_SPEED_SPAN)) ==
                 "SPEEDS span added over the selected area.");
    require_action(fixture.history.undo.size() == 1);
    const auto& speeds = fixture.history.document.charts.front().speeds;
    require_action(speeds.size() == 1);
    check_action(speeds.front().position == local_position_t{measure_id_t{1}, 240});
    check_action(speeds.front().transition_beats == rational_t{2, 1});
    check_action_false(speeds.front().transition_is_seconds);
    const auto entries = fixture.entries();
    require_action(entries.size() == 1);
    check_action(entries.front().severity == notification_severity_t::success);
    require_action(undo_document_command(fixture.history));
    check_action(fixture.history.document.charts.front().speeds.empty());
}

TEST_CASE("Area SPEEDS duration reduces a wide row product",
          "[compose-action-notifications][speeds][wide-area]") {
    action_notification_fixture_t fixture;
    fixture.history.document.charts.front().divisions_per_standard_measure = std::uint64_t{1} << 63;
    fixture.state.retained_selection_range =
        position_span_t{{measure_id_t{1}, 0}, {measure_id_t{1}, std::uint64_t{1} << 62}};
    (void)fixture.dispatch(fixture.action(WORM_UI_COMPOSE_ACTION_AREA_ADD_SPEED_SPAN));
    const auto& speeds = fixture.history.document.charts.front().speeds;
    require_action(speeds.size() == 1);
    check_action(speeds.front().transition_beats == rational_t{2, 1});
    require_action(fixture.history.undo.size() == 1);
    require_action(undo_document_command(fixture.history));
    check_action(fixture.history.document.charts.front().speeds.empty());
}

TEST_CASE("Add SPEEDS span without an area changes nothing", "[compose-action-notifications][speeds]") {
    action_notification_fixture_t fixture;
    const auto revision = fixture.history.document.revision;
    (void)fixture.dispatch(fixture.action(WORM_UI_COMPOSE_ACTION_AREA_ADD_SPEED_SPAN));
    check_action(fixture.history.document.revision == revision);
    check_action(fixture.history.undo.empty());
    const auto entries = fixture.entries();
    require_action(entries.size() == 1);
    check_action(entries.front().severity == notification_severity_t::warning);
}

TEST_CASE("Layer assist toggles are chart stamped session changes without document or Undo edits",
          "[unit][compose-actions][layer-assist]") {
    action_notification_fixture_t f;
    f.history.document.charts.front().semantic_layers = {{.id=layer_id_t{7},.name="Ticks",.locked=true}};
    wormedit::sys::metronome_t metronome;
    metronome.set_available(true);
    f.application.metronome = &metronome;
    std::vector<layer_id_t> configured;
    test_transport_t transport{f.application};
    transport.change_layer_assist = [&](chart_id_t chart, std::span<const layer_id_t> layers) {
        check_action(chart == chart_id_t{1});
        configured.assign(layers.begin(),layers.end());
        return true;
    };
    auto action = f.action(WORM_UI_COMPOSE_ACTION_TOGGLE_LAYER_ASSIST_TICK);
    action.compose.layer.id.value=7;
    (void)f.dispatch(action);
    check_action(configured == std::vector<layer_id_t>{layer_id_t{7}});
    check_action(f.application.project.semantic_layer->layer_assist_layers == configured);
    check_action(f.history.document.revision == 1 && f.history.undo.empty());
    (void)f.dispatch(action);
    check_action(configured.empty() && f.application.project.semantic_layer->layer_assist_layers.empty());
    action.stamp.document_revision=0;
    (void)f.dispatch(action);
    check_action(configured.empty());
    action.stamp.document_revision=1;
    action.stamp.project_id.value=99;
    const auto wrong_project = f.dispatch(action);
    INFO(wrong_project);
    INFO("project IDs " << action.stamp.project_id.value << " / " << f.history.document.id.value);
    check_action(wrong_project.find("different project") != std::string::npos);
    check_action(configured.empty());
    action.stamp.project_id.value=f.history.document.id.value;
    action.compose.layer.id.value=99;
    (void)f.dispatch(action);
    check_action(configured.empty());
}

TEST_CASE("Unavailable and rejected layer assist callbacks leave the current selection untouched",
          "[unit][compose-actions][layer-assist]") {
    action_notification_fixture_t f;
    f.history.document.charts.front().semantic_layers = {{.id=layer_id_t{7},.name="Ticks"}};
    auto action=f.action(WORM_UI_COMPOSE_ACTION_TOGGLE_LAYER_ASSIST_TICK);
    action.compose.layer.id.value=7;
    (void)f.dispatch(action);
    check_action(f.application.project.semantic_layer->layer_assist_layers.empty());
    wormedit::sys::metronome_t metronome;
    metronome.set_available(true);
    test_transport_t transport{f.application};
    f.application.metronome = &metronome;
    (void)f.dispatch(action);
    check_action(f.application.project.semantic_layer->layer_assist_layers.empty());
    check_action(f.history.document.revision==1 && f.history.undo.empty());
}

namespace {
struct measure_lane_input_fixture_t : action_notification_fixture_t {
    viewport_input_controller_t viewport;
    editor_navigation_input_controller_t navigation;
    compose_scene_cache_t cache;
    measure_lane_input_fixture_t() {
        history.document.charts.front().measures.push_back({.id = measure_id_t{2}});
        state.viewport_height_pixels = 600;
    }
    auto input(WormUiComposeInputKind kind, std::uint64_t row = 0, std::uint64_t measure = 0)
        -> compose_input_request_t {
        const auto y = static_cast<double>(row) * state.pixels_per_standard_measure / 960.0 -
                       state.viewport_scroll_pixels;
        return input_request({.kind = kind, .object_id = {measure}, .x_pixels = 20,
            .y_pixels = ui::compose_source_y(y, state.viewport_height_pixels,
                compose_field_downscroll(history.document.charts.front(), application.preferences.editor_preferences))});
    }
    auto dispatch_input(compose_input_request_t value) -> std::string {
        return dispatch_input_with(value, cache, viewport, navigation, 0);
    }
    auto bar_line_selected(std::uint64_t measure) const -> bool {
        return std::ranges::find(state.selected_object_ids(), editor_selection_object_t{
            editor_selection_object_kind_t::bar_line, object_id_t{measure}}) != state.selected_object_ids().end();
    }
};

} // namespace

TEST_CASE("Measure lane toggles are session view state and hiding drops bar-line selection",
          "[compose-input][measure-lane]") {
    measure_lane_input_fixture_t fixture;
    const auto revision = fixture.history.document.revision;
    INFO(fixture.dispatch(fixture.action(WORM_UI_COMPOSE_ACTION_TOGGLE_MEASURE_LANE)));
    check_action(fixture.application.project.compose_view.measure_lane_visible);
    INFO(fixture.dispatch(fixture.action(WORM_UI_COMPOSE_ACTION_TOGGLE_BAR_LINE_TIME)));
    check_action(fixture.application.project.compose_view.bar_line_time == bar_line_time_t::propagate);
    check_action(fixture.state.bar_line_time == bar_line_time_t::propagate);
    INFO(fixture.dispatch(fixture.action(WORM_UI_COMPOSE_ACTION_TOGGLE_BAR_LINE_TIME)));
    check_action(fixture.state.bar_line_time == bar_line_time_t::keep_song_time);
    INFO(fixture.dispatch_input(fixture.input(WORM_UI_COMPOSE_INPUT_BAR_LINE_SELECT, 0, 2)));
    check_action(fixture.bar_line_selected(2));
    INFO(fixture.dispatch(fixture.action(WORM_UI_COMPOSE_ACTION_TOGGLE_MEASURE_LANE)));
    check_action(!fixture.application.project.compose_view.measure_lane_visible);
    check_action(!fixture.bar_line_selected(2));
    check_action(fixture.history.document.revision == revision);
    check_action(fixture.history.undo.empty());
}

TEST_CASE("Measure lane input selects a bar line only while the lane is shown",
          "[compose-input][measure-lane]") {
    measure_lane_input_fixture_t fixture;
    INFO(fixture.dispatch_input(fixture.input(WORM_UI_COMPOSE_INPUT_BAR_LINE_SELECT, 0, 2)));
    check_action(!fixture.bar_line_selected(2));
    fixture.application.project.compose_view.measure_lane_visible = true;
    INFO(fixture.dispatch_input(fixture.input(WORM_UI_COMPOSE_INPUT_BAR_LINE_SELECT, 0, 2)));
    check_action(fixture.bar_line_selected(2));
    // The chart's first bar line is fixed and cannot be selected.
    INFO(fixture.dispatch_input(fixture.input(WORM_UI_COMPOSE_INPUT_BAR_LINE_SELECT, 0, 1)));
    check_action(!fixture.bar_line_selected(1));
}

TEST_CASE("Draw in the measure lane splits the measure and selects the new bar line",
          "[compose-input][measure-lane]") {
    measure_lane_input_fixture_t fixture;
    fixture.application.project.compose_view.measure_lane_visible = true;
    INFO(fixture.dispatch_input(fixture.input(WORM_UI_COMPOSE_INPUT_BAR_LINE_PLACE, 480)));
    const auto& chart = fixture.history.document.charts.front();
    require_action(chart.measures.size() == 3);
    check_action(fixture.history.undo.size() == 1);
    const auto index = measure_index_t::from(chart).value();
    check_action(index.entries[1].absolute_begin_row == 480);
    check_action(fixture.bar_line_selected(chart.measures[1].id.value));
    // Drawing on an existing bar line changes nothing.
    INFO(fixture.dispatch_input(fixture.input(WORM_UI_COMPOSE_INPUT_BAR_LINE_PLACE, 960)));
    check_action(fixture.history.document.charts.front().measures.size() == 3);
    check_action(fixture.history.undo.size() == 1);
    require_action(undo_document_command(fixture.history));
    check_action(fixture.history.document.charts.front().measures.size() == 2);
}

TEST_CASE("Lua recipe Apply requires the exact successful worker draft", "[compose-action-notifications][recipe-runtime]") {
    action_notification_fixture_t fixture;
    auto& chart = fixture.history.document.charts.front();
    sv_recipe_t recipe{.id = recipe_id_t{1}, .name = "Lua",
        .range = {{measure_id_t{1}, 0}, {measure_id_t{1}, 480}},
        .curve = sv_recipe_curve_t::lua_expression, .expression_source = "return 1"};
    recipe.lua = sv_recipe_lua_t{.source_reference = "curve.lua"};
    chart.sv_recipes.push_back(recipe);
    auto action = fixture.action(WORM_UI_COMPOSE_ACTION_APPLY_SV_RECIPE_FORM);
    action.compose.recipe.recipe_id = recipe.id;
    action.compose.recipe.form = ui::timing_recipe_form_t::from(recipe);
    auto proposal = recipe_form_preview_t::propose(fixture.history.document, chart, recipe,
        action.compose.recipe.form);
    require_action(proposal.value.has_value());
    const std::vector emissions{sv_recipe_emission_t{0, 1}, sv_recipe_emission_t{480, 1}};
    auto prepared = sv_recipe_prepared_t::from_emissions(chart, recipe, emissions);
    require_action(prepared.diagnostics.empty());
    proposal.report()->prepared.push_back(std::move(prepared.value));
    proposal.report()->requested_form = action.compose.recipe.form;
    SECTION("different source reference") {
        std::snprintf(action.compose.recipe.form.lua_source_reference,
            sizeof(action.compose.recipe.form.lua_source_reference), "other.lua");
    }
    SECTION("last good display after evaluation failure") {
        proposal.diagnostics.push_back({.severity = diagnostic_severity_t::error,
            .code = diagnostic_code_t::invalid_binding, .message = "module failed"});
        proposal.complete(false);
    }
    fixture.application.project.timing_recipe.recipe_preview = std::move(proposal);
    check_action(fixture.dispatch(action) == "Wait for a successful preview of these settings before Apply.");
    check_action(fixture.history.undo.empty());
}

TEST_CASE("switching away from Lua still requires a verified worker draft", "[compose-action-notifications][recipe-runtime]") {
    action_notification_fixture_t fixture;
    auto& chart = fixture.history.document.charts.front();
    sv_recipe_t recipe{.id = recipe_id_t{1}, .name = "Lua",
        .range = {{measure_id_t{1}, 0}, {measure_id_t{1}, 480}},
        .curve = sv_recipe_curve_t::lua_expression, .expression_source = "return 1"};
    chart.sv_recipes.push_back(recipe);
    auto action = fixture.action(WORM_UI_COMPOSE_ACTION_APPLY_SV_RECIPE_FORM);
    action.compose.recipe.recipe_id = recipe.id;
    action.compose.recipe.form = ui::timing_recipe_form_t::from(recipe);
    action.compose.recipe.form.curve = sv_recipe_curve_t::linear;
    check_action(fixture.dispatch(action) == "Wait for a successful preview of these settings before Apply.");
    check_action(fixture.history.undo.empty());
}

TEST_CASE("Compose bookmark rearranging routes through the shared edit finisher", "[compose-action-notifications][bookmark-order]") {
    action_notification_fixture_t fixture;
    fixture.history.document.charts.front().bookmarks = {
        {.id = object_id_t{4}, .label = "Intro", .position = local_position_t{measure_id_t{1}, 240}},
        {.id = object_id_t{5}, .label = "End", .position = local_position_t{measure_id_t{1}, 480}}};
    auto action = fixture.action(WORM_UI_COMPOSE_ACTION_REORDER_BOOKMARK);
    action.compose.marker.bookmark_reorder = {.bookmark = object_id_t{5}, .target = object_id_t{4}};
    CHECK(fixture.dispatch(action) == "Bookmarks rearranged.");
    REQUIRE(fixture.history.document.bookmark_orders.size() == 1);
    CHECK(fixture.history.document.bookmark_orders[0].bookmarks.front() == object_id_t{5});
    CHECK(fixture.history.undo.size() == 1);
}
