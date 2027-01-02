// Quantize presets and the editing grid they share.

#include "application_dispatch_fixture.h"
#include "compose_action_notification_fixture.h"
#include "sys/app/application_command_state.h"
#include "sys/commands/application_command_dispatch.h"
#include "sys/compose/actions/compose_quantize.h"

#include <wormedit/core/command.h>
#include <wormedit/core/interaction_dispatch.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cstdint>
#include <optional>
#include <vector>

using namespace wormedit;
using namespace wormedit::sys;
using namespace wormedit::compose_action_notification_test;

TEST_CASE("Compose area quantize preserves actual core rejection severity", "[compose-action-notifications]") {
    action_notification_fixture_t fixture;
    fixture.state.set_selected_notes({object_id_t{999}});
    auto action = fixture.action(WORM_UI_COMPOSE_ACTION_AREA_QUANTIZE);
    action.compose.quantize.divisions = 4;
    const auto revision = fixture.history.document.revision;
    const auto message = fixture.dispatch(action);
    require_action_false(message.empty());
    const auto entries = fixture.entries();
    require_action(entries.size() == 1);
    check_action(entries.front().message == message);
    check_action(entries.front().severity == notification_severity_t::error);
    check_action(entries.front().source == notification_source_t::edit);
    check_action(fixture.history.document.revision == revision);
    check_action(fixture.history.undo.empty());
}

TEST_CASE("Compose area quantize records the applied report rows", "[compose-action-notifications]") {
    action_notification_fixture_t fixture;
    auto& notes = fixture.history.document.charts.front().measures.front().notes;
    notes.push_back({.id = object_id_t{10}, .position = {measure_id_t{1}, 250},
                     .lane = lane_id_t{1}, .kind = note_kind_t::tap});
    fixture.state.set_selected_notes({object_id_t{10}});
    auto action = fixture.action(WORM_UI_COMPOSE_ACTION_AREA_QUANTIZE);
    action.compose.quantize.divisions = 4;
    require_action(fixture.dispatch(action) == "Selected objects quantized.");
    require_action(fixture.application.project.quantize.quantize_applied_report.has_value());
    check_action(fixture.application.project.quantize.quantize_applied_report->rows.size() == 1);
    check_action(fixture.application.project.quantize.quantize_applied_report->total_rows == 1);
}

namespace {
void seed_quantize_rename(action_notification_fixture_t& fixture) {
    fixture.history.document.quantization_presets = {
        {.name = "Default", .divisions = 16},
        {.name = "Trills",
         .divisions = 24,
         .space = quantization_space_t::authored_measure,
         .tie = quantization_tie_t::later,
         .holds = quantization_hold_t::start_only}};
    fixture.application.project.quantize.quantize_editor =
        application_command_state_t::quantize_editor_t{
                                                       .stamp = chart_stamp_t::from(fixture.history.document, fixture.state.chart),
                                                       .request = {.divisions = 16},
                                                       .preset_index = 0};
}

} // namespace

TEST_CASE("Compose quantize preset rename preserves settings and commits one undo",
          "[compose-action-notifications][quantize]") {
    action_notification_fixture_t fixture;
    seed_quantize_rename(fixture);
    const auto presets = fixture.history.document.quantization_presets;
    const auto revision = fixture.history.document.revision;
    auto action = fixture.action(WORM_UI_COMPOSE_ACTION_RENAME_QUANTIZE_PRESET);
    action.compose.quantize.preset_name = "Renamed";
    check_action(fixture.dispatch(action) == "Quantization preset renamed.");
    auto expected = presets;
    expected.front().name = "Renamed";
    check_action(fixture.history.document.quantization_presets == expected);
    check_action(fixture.history.document.revision == revision + 1);
    check_action(fixture.history.undo.size() == 1);
    check_action(fixture.application.project.quantize.quantize_editor->preset_index == 0);
    check_action(undo_document_command(fixture.history));
    check_action(fixture.history.document.quantization_presets == presets);
}

TEST_CASE(
    "Compose quantize preset rename rejects invalid names indices and stale revisions atomically",
    "[compose-action-notifications][quantize]") {
    action_notification_fixture_t fixture;
    seed_quantize_rename(fixture);
    const auto presets = fixture.history.document.quantization_presets;
    const auto revision = fixture.history.document.revision;
    auto action = fixture.action(WORM_UI_COMPOSE_ACTION_RENAME_QUANTIZE_PRESET);
    action.compose.quantize.preset_name = "Renamed";
    SECTION("empty name") {
        action.compose.quantize.preset_name.clear();
    }
    SECTION("duplicate name") {
        action.compose.quantize.preset_name = "Trills";
    }
    SECTION("unterminated overlength name") {
        action.compose.quantize.preset_name.assign(65, 'x');
    }
    SECTION("stale index") {
        action.compose.quantize.preset_index = presets.size();
    }
    SECTION("stale revision") {
        ++action.stamp.document_revision;
    }
    check_action(!fixture.dispatch(action).empty());
    check_action(fixture.history.document.quantization_presets == presets);
    check_action(fixture.history.document.revision == revision);
    check_action(fixture.history.undo.empty());
}

TEST_CASE("Compose quantize preset rename to the existing name is a history no-op",
          "[compose-action-notifications][quantize]") {
    action_notification_fixture_t fixture;
    seed_quantize_rename(fixture);
    const auto revision = fixture.history.document.revision;
    auto action = fixture.action(WORM_UI_COMPOSE_ACTION_RENAME_QUANTIZE_PRESET);
    action.compose.quantize.preset_name = "Default";
    check_action(fixture.dispatch(action) == "Quantization preset name was unchanged.");
    check_action(fixture.history.document.revision == revision);
    check_action(fixture.history.undo.empty());
}

TEST_CASE("Quantize grid and editing snap are one shared grid",
          "[unit][sys][compose-action][quantize-snap]") {
    action_notification_fixture_t fixture;
    fixture.state.supported_snap_denominators = {4, 8, 16};
    auto grid = [&](std::uint64_t divisions) {
        auto value = fixture.action(WORM_UI_COMPOSE_ACTION_SET_QUANTIZE_SETTINGS);
        value.compose.quantize.divisions = divisions;
        return value;
    };
    const auto revision = fixture.history.document.revision;

    (void)fixture.dispatch(grid(16));
    check_action(fixture.state.active_snap_denominator == 16);
    check_action(fixture.application.project.compose_view.requested_snap_denominators.at(1) == 16);
    check_action(fixture.application.project.quantize.quantize_editor->request.divisions == 16);

    // A grid the chart cannot snap to sets only the quantize target.
    fixture.entries();
    (void)fixture.dispatch(grid(12));
    check_action(fixture.state.active_snap_denominator == 16);
    check_action(fixture.application.project.quantize.quantize_editor->request.divisions == 12);

    // Previous snap moves the quantize target with it and keeps the other settings.
    fixture.application.project.quantize.quantize_editor->request.tie = quantization_tie_t::later;
    std::optional<editor_interaction_state_t> compose = fixture.state;
    std::optional<timing_lane_pseudonote_outcome_t> preview;
    const auto result = invoke_application_command(
        {.kind = application_command_kind_t::navigation_previous_snap}, fixture.history,
        fixture.workspace, compose, preview, fixture.application, fixture.sink);
    require_action(result.value);
    check_action(compose->active_snap_denominator == 8);
    check_action(fixture.application.project.quantize.quantize_editor->request.divisions == 8);
    check_action(fixture.application.project.quantize.quantize_editor->request.tie == quantization_tie_t::later);
    check_action(fixture.history.document.revision == revision);
    check_action(fixture.history.undo.empty());
}

TEST_CASE("Quantize Space is the editing grid's space too",
          "[unit][sys][compose-action][quantize-snap][authored-snap]") {
    action_notification_fixture_t fixture;
    fixture.state.supported_snap_denominators = {4, 8, 16};
    auto settings = fixture.action(WORM_UI_COMPOSE_ACTION_SET_QUANTIZE_SETTINGS);
    settings.compose.quantize.divisions = 4;
    settings.compose.quantize.space = quantization_space_t::authored_measure;
    (void)fixture.dispatch(settings);
    const auto& chart = fixture.history.document.charts.front();
    check_action(fixture.state.active_snap_space == quantization_space_t::authored_measure);
    check_action(edit_snap_grid(chart, fixture.state) ==
                 snap_grid_t{.denominator = 4, .space = quantization_space_t::authored_measure});
    check_action(fixture.application.project.compose_view.snap_space ==
                 quantization_space_t::authored_measure);

    // Changing the grid from the snap badge keeps the space on both sides.
    auto snap = fixture.action(WORM_UI_COMPOSE_ACTION_SET_EDIT_SNAP);
    snap.compose.quantize.snap_denominator = 8;
    (void)fixture.dispatch(snap);
    check_action(fixture.state.active_snap_space == quantization_space_t::authored_measure);
    check_action(fixture.application.project.quantize.quantize_editor->request.space ==
                 quantization_space_t::authored_measure);

    // Turning snapping off lands on single standard rows whatever the space.
    fixture.state.snap_enabled = false;
    check_action(edit_snap_grid(chart, fixture.state) ==
                 snap_grid_t{.denominator = chart.divisions_per_standard_measure});

    settings.compose.quantize.space = quantization_space_t::standard_measure;
    (void)fixture.dispatch(settings);
    check_action(fixture.state.active_snap_space == quantization_space_t::standard_measure);
}

TEST_CASE("Snap badge changes supported editing grid without editing the document or quantize policies", "[unit][sys][compose-action][snap-grid]") {
    action_notification_fixture_t fixture;
    fixture.state.supported_snap_denominators = {4, 8, 16};
    auto settings = fixture.action(WORM_UI_COMPOSE_ACTION_SET_QUANTIZE_SETTINGS);
    settings.compose.quantize.divisions = 4;
    (void)fixture.dispatch(settings);
    fixture.application.project.quantize.quantize_editor->request.tie = quantization_tie_t::later;
    auto snap = fixture.action(WORM_UI_COMPOSE_ACTION_SET_EDIT_SNAP);
    snap.compose.quantize.snap_denominator = 8;
    const auto revision = fixture.history.document.revision;
    (void)fixture.dispatch(snap);
    check_action(fixture.state.active_snap_denominator == 8);
    check_action(fixture.application.project.compose_view.requested_snap_denominators.at(1) == 8);
    check_action(fixture.application.project.quantize.quantize_editor->request.divisions == 8);
    check_action(fixture.application.project.quantize.quantize_editor->request.tie == quantization_tie_t::later);
    snap.compose.quantize.snap_denominator = 7;
    (void)fixture.dispatch(snap);
    check_action(fixture.state.active_snap_denominator == 8);
    snap.compose.quantize.snap_denominator = 16;
    ++snap.stamp.document_revision;
    (void)fixture.dispatch(snap);
    check_action(fixture.state.active_snap_denominator == 8);
    check_action(fixture.history.document.revision == revision && fixture.history.undo.empty());
}

TEST_CASE("Snap badge refuses active gestures and paste previews", "[unit][sys][compose-action][snap-grid]") {
    for (const bool paste : {false, true}) {
        action_notification_fixture_t fixture;
        fixture.state.supported_snap_denominators = {4, 8};
        if (paste) fixture.application.project.clipboard.paste_session = application_command_state_t::paste_session_t{};
        else fixture.capture_hold();
        auto snap = fixture.action(WORM_UI_COMPOSE_ACTION_SET_EDIT_SNAP);
        snap.compose.quantize.snap_denominator = 8;
        (void)fixture.dispatch(snap);
        check_action(fixture.state.active_snap_denominator == 4);
        check_action(fixture.application.project.compose_view.requested_snap_denominators.empty());
        check_action(fixture.history.undo.empty());
    }
}

TEST_CASE("Find fitting snap includes hold ends and BGM and changes only session grid", "[unit][compose-actions][fitting-snap]") {
    action_notification_fixture_t f;
    auto& chart=f.history.document.charts.front();
    chart.measures.front().notes={{.id=object_id_t{7},.position={measure_id_t{1},192},.lane=lane_id_t{1},
        .kind=note_kind_t::hold,.end=local_position_t{measure_id_t{1},384}}};
    f.state.set_selected_notes({object_id_t{7}});
    auto action=f.action(WORM_UI_COMPOSE_ACTION_FIND_FITTING_SNAP);
    (void)f.dispatch(action);
    check_action(f.state.active_snap_denominator==5);
    check_action(f.application.project.quantize.quantize_editor->request.divisions==5);
    chart.bgm_source_lanes={{.id=object_id_t{9}}};
    chart.measures.front().bgm_events={{.id=object_id_t{10},.position={measure_id_t{1},48},.source_lane=object_id_t{9}}};
    f.state.set_selected_objects({{editor_selection_object_kind_t::bgm_event,object_id_t{10}}});
    (void)f.dispatch(action);
    check_action(f.state.active_snap_denominator==20);
    check_action(f.application.project.compose_view.requested_snap_denominators.at(1)==20);
    check_action(f.history.document.revision==1 && f.history.undo.empty());
    check_action(chart.measures.front().notes.front().position.row==192);
}

TEST_CASE("Find fitting snap rejects empty stale and gesturing selection", "[unit][compose-actions][fitting-snap]") {
    action_notification_fixture_t f;
    auto action=f.action(WORM_UI_COMPOSE_ACTION_FIND_FITTING_SNAP);
    (void)f.dispatch(action);
    check_action(f.state.active_snap_denominator==4);
    f.history.document.charts.front().measures.front().notes={{.id=object_id_t{7},
        .position={measure_id_t{1},192},.lane=lane_id_t{1}}};
    f.state.set_selected_notes({object_id_t{7}});
    action.stamp.document_revision=0;
    (void)f.dispatch(action);
    check_action(f.state.active_snap_denominator==4);
    action.stamp.document_revision=1;
    action.stamp.project_id.value=99;
    (void)f.dispatch(action);
    check_action(f.state.active_snap_denominator==4);
    action.stamp.project_id.value=f.history.document.id.value;
    f.capture_hold();
    (void)f.dispatch(action);
    check_action(f.state.supported_snap_denominators==std::vector<std::uint64_t>{4});
    check_action(f.history.undo.empty());
}

TEST_CASE("Registered quantize rebind failure posts the edit and one error while rejecting the command",
          "[compose-action-notifications][compose-outcome]") {
    action_notification_fixture_t fixture;
    fixture.history.document.charts.front().measures.front().notes = {
        {.id = object_id_t{4}, .position = {measure_id_t{1}, 130}, .lane = lane_id_t{1}}};
    fixture.state.set_selected_notes({object_id_t{4}});
    fixture.workspace.song = song_id_t{99};
    check_action_false(fixture.invoke_registered("edit.apply_quantize"));
    check_action(fixture.history.undo.size() == 1);
    const auto entries = fixture.entries();
    require_action(entries.size() == 2);
    check_action(entries.front().severity == notification_severity_t::error);
    check_action(entries.front().source == notification_source_t::document);
    check_action(entries.back().severity == notification_severity_t::success);
    check_action(entries.back().source == notification_source_t::edit);
}

TEST_CASE("Quantization preset mutations bind the workspace to the edited history",
          "[compose-action-notifications][compose-outcome]") {
    action_notification_fixture_t fixture;
    const auto kind = GENERATE(WORM_UI_COMPOSE_ACTION_SAVE_QUANTIZE_PRESET,
                               WORM_UI_COMPOSE_ACTION_DELETE_QUANTIZE_PRESET,
                               WORM_UI_COMPOSE_ACTION_RENAME_QUANTIZE_PRESET);
    if (kind != WORM_UI_COMPOSE_ACTION_SAVE_QUANTIZE_PRESET)
        fixture.history.document.quantization_presets = {{.name = "Original", .divisions = 4}};
    auto action = fixture.action(kind);
    action.compose.quantize.preset_name = "Updated";
    action.compose.quantize.divisions = 4;
    action.compose.quantize.preset_index = 0;
    fixture.dispatch(action);
    check_action(fixture.history.undo.size() == 1);
    check_action(fixture.workspace.document_revision == fixture.history.document.revision);
    check_action(fixture.workspace.history.undo_depth == 1);
    const auto entries = fixture.entries();
    require_action(entries.size() == 1);
    check_action(entries.front().severity == notification_severity_t::success);
}

TEST_CASE("Compose quantize special route records one report and one bound mutation",
          "[compose-action-notifications][route-parity]") {
    const auto timing_focus = GENERATE(false, true);
    action_notification_fixture_t fixture;
    fixture.history.document.charts.front().measures.front().notes = {
        {.id = object_id_t{4}, .position = {measure_id_t{1}, 130}, .lane = lane_id_t{1}}};
    fixture.state.set_selected_notes({object_id_t{4}});
    fixture.state.retained_selection_range =
        position_span_t{{measure_id_t{1}, 0}, {measure_id_t{1}, 480}};
    fixture.application.project.compose_view.compose_timing_focus = timing_focus;
    auto action = fixture.action(WORM_UI_COMPOSE_ACTION_AREA_QUANTIZE);
    action.compose.area.clear_requested = true;
    action.compose.quantize.divisions = 4;
    const auto message = fixture.dispatch(action);
    check_action(fixture.history.undo.size() == (timing_focus ? 0 : 1));
    check_action(fixture.state.retained_selection_range.has_value() == timing_focus);
    check_action(fixture.application.project.quantize.quantize_applied_report.has_value() == !timing_focus);
    if (!timing_focus) {
        check_action(message == "Selected objects quantized.");
        check_action(fixture.history.document.charts.front().measures.front().notes.front().position.row == 240);
        check_action(fixture.workspace.document_revision == fixture.history.document.revision);
        check_action(fixture.workspace.history.undo_depth == 1);
        check_action(fixture.application.project.quantize.quantize_applied_report->total_rows == 1);
    } else {
        check_action(message == compose_quantize_idle_message);
        check_action(fixture.history.document.charts.front().measures.front().notes.front().position.row == 130);
    }
    const auto entries = fixture.entries();
    require_action(entries.size() == 1);
    check_action(entries.front().message == message);
    check_action(entries.front().count == 1);
}
