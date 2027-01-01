#include "sys/app/application_edit_inputs.h"
#include "compose_event_fixture.h"
#include "compose_ui_window_overloads.h"
#include "nuklear_event_harness.h"
#include "nuklear_event_steps.h"
#include "sys/app/application_command_state.h"
#include "sys/app/application_timing_stage.h"
#include "sys/compose/views/compose_view.h"
#include "sys/project/workspace_view.h"
#include "sys/timing/timing_edit_runtime.h"
#include "sys/timing/timing_view.h"
#include "ui/frontend/compose_bga_catalog_view.h"
#include "ui/frontend/compose_sounds_view.h"
#include "ui/nuklear/app/frontend_compose_input.h"
#include "ui/nuklear/compose/compose_area_menu.h"
#include "ui/nuklear/compose/compose_bga_catalog_state.h"
#include "ui/nuklear/compose/compose_canvas.h"
#include "ui/nuklear/compose/compose_input_internal.h"
#include "ui/nuklear/compose/compose_sounds_state.h"
#include "ui/nuklear/compose/compose_state.h"
#include <wormedit/core/command.h>
#include <wormedit/core/resource_assignment.h>
#include <wormedit/formats/native_project.h>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <algorithm>
#include <array>
#include <cstdio>
#include <string>
#include <string_view>
#include <utility>

using namespace wormedit::test;
using namespace wormedit;
using namespace wormedit::sys;

TEST_CASE("Timing marker double clicks use the drawn per-kind partition with or without BGA",
          "[frontend-state][event-harness][timing-geometry][T563]") {
    const auto ordinal = GENERATE(0, 1, 2, 3, 4, 5, 7);
    const auto all_lanes = GENERATE(true, false);
    const auto with_bga = GENERATE(true, false);
    nuklear_event_harness_t harness{1600, 900};
    auto& view = harness.view().compose;
    view.timing_lane_visibility_mask = all_lanes ? 0xff : static_cast<std::uint8_t>(1U << ordinal);
    view.viewport_width_pixels = 900;
    view.viewport_height_pixels = 600;
    const auto right = 42 + wormedit::ui::compose_timing_width(view.timing_lane_visibility_mask);
    view.playable_field_left_pixels = right + (with_bga ? 48 : 0);
    view.playable_field_right_pixels = 850;
    view.bga_lane_visible = with_bga;
    view.bga_lane_bounds = {right, 0, right + 48, 600};
    const auto lane = static_cast<wormedit::timing_lane_kind_t>(ordinal);
    wormedit::ui::compose_timing_marker_view_t marker{.object_id = {991}, .marker_y_pixels = 200,
        .marker_left_fraction = 0, .marker_right_fraction = 1, .lane = lane, .short_label = "123.45"};
    view.timing_markers = {marker};
    auto& state = worm_ui_nuklear_compose_state();
    state.dock_layout.layout.show(wormedit::dock_panel_t::inspector, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::layers, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::sounds, false);
    (void)harness.frame();
    const auto viewport = compose_canvas_viewport_for_testing();
    REQUIRE(viewport);
    const auto extent = wormedit::ui::compose_timing_lane_extent(view, lane);
    REQUIRE(extent);
    const auto x = viewport->x + static_cast<float>((extent->first + extent->second) * .5 /
                                                    view.viewport_width_pixels) * viewport->width;
    const auto y = viewport->y + 200.0f / 600 * viewport->height;
    auto down = mouse_button(true, x, y), up = mouse_button(false, x, y);
    down.button.clicks = up.button.clicks = 2;
    const auto action = harness.frame(std::array{mouse_motion(x, y), down, up});
    expect_draw(action.get().timing.stage_action == wormedit::ui::timing_stage_action_t::begin);
    expect_draw(action.get().timing.lane == lane);
    expect_draw(action.get().timing.object_id.value == 991);
    expect_draw(action.get().timing.chart_id.value == harness.view().timing.chart_id.value);
    expect_draw(action.get().timing.document_revision == harness.view().timing.document_revision);
    view.timing_lane_visibility_mask = 0;
    expect_draw(!(compose_timing_marker_at(view, 0, 0)));
    expect_draw(!(compose_timing_marker_at(view, (extent->first + extent->second) * .5, 200)));
}

TEST_CASE("Staged timing drags begin inside the timing lane and reject neighboring BGA",
          "[frontend-state][event-harness][timing-geometry][T563]") {
    const bool bga_press = GENERATE(false, true);
    nuklear_event_harness_t harness{1600, 900};
    auto& view = harness.view().compose;
    view.viewport_width_pixels = 900;
    view.viewport_height_pixels = 600;
    view.timing_lane_visibility_mask = 3;
    view.bga_lane_visible = true;
    view.bga_lane_bounds = {170, 0, 218, 600};
    view.playable_field_left_pixels = 218;
    view.playable_field_right_pixels = 800;
    view.timing_stage_active = true;
    view.timing_stage_lane = wormedit::timing_lane_kind_t::scroll;
    view.timing_stage_y_pixels = 200;
    auto& timing = harness.view().timing;
    timing.stage_active = true;
    timing.stage_lane = wormedit::timing_lane_kind_t::scroll;
    timing.stage_existing_object_id = wormedit::object_id_t{991};
    auto& state = worm_ui_nuklear_compose_state();
    state.dock_layout.layout.show(wormedit::dock_panel_t::inspector, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::layers, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::sounds, false);
    (void)harness.frame();
    const auto viewport = compose_canvas_viewport_for_testing();
    REQUIRE(viewport);
    const auto x = viewport->x + (bga_press ? 194.0f : 138.0f) / 900 * viewport->width;
    const auto y = viewport->y + 200.0f / 600 * viewport->height;
    (void)harness.frame(std::array{mouse_motion(x, y), mouse_button(true, x, y)});
    expect_draw(state.timing_drag.timing_stage_drag_active == !bga_press);
    const auto action = harness.frame(std::array{mouse_motion(x, y + 20)});
    expect_draw(action.get().timing.stage_action == (bga_press ? wormedit::ui::timing_stage_action_t::none
                                                        : wormedit::ui::timing_stage_action_t::move));
    if (!bga_press) expect_draw(action.get().timing.object_id.value == 991);
}

TEST_CASE("Timing focus projects the same Move to BGM capability as its command",
          "[frontend-state][event-harness][gesture-verbs]") {
    auto song = t424_song();
    song.charts.front().source_family = GENERATE(wormedit::format_family_t::bms, wormedit::format_family_t::bmson);
    t422_fixture_t f{std::move(song)};
    expect_t422(f.harness.view().compose.move_to_bgm_available);
    f.application.project.compose_view.compose_timing_focus = true;
    f.project();
    (void)f.harness.frame();
    expect_t422(!f.harness.view().compose.move_to_bgm_available);
}

namespace {
auto timing_placement_point(t422_fixture_t& fixture, timing_lane_kind_t lane, std::uint64_t row)
    -> std::pair<float, float> {
    (void)fixture.harness.frame();
    const auto viewport = compose_canvas_viewport_for_testing();
    expect_t422(viewport.has_value());
    const auto& view = fixture.harness.view().compose;
    const auto extent = compose_timing_lane_inner_extent(view, lane);
    expect_t422(extent.has_value());
    return {viewport->x + static_cast<float>((extent->first + extent->second) * .5 *
                viewport->width / view.viewport_width_pixels),
        viewport->y + static_cast<float>(compose_area_y(view, row) * viewport->height /
                view.viewport_height_pixels)};
}

void place_and_pick_timing_event(t422_fixture_t& fixture, timing_lane_kind_t lane, std::uint64_t row) {
    const auto position = fixture.history.indices(chart_id_t{1})->measures->position_at(row);
    expect_t422(position.has_value());
    auto& timing = fixture.harness.view().timing;
    timing.chart_id = chart_id_t{1};
    timing.document_revision = fixture.history.document.revision;
    timing.initial_bpm_editable = true;
    const auto [x, y] = timing_placement_point(fixture, lane, row);
    auto down = mouse_button(true, x, y), up = mouse_button(false, x, y);
    down.button.clicks = up.button.clicks = 2;
    const auto captured = fixture.harness.frame(std::array{mouse_motion(x, y), down, up});
    expect_t422(captured.get().timing.stage_action == ui::timing_stage_action_t::begin);
    auto stage = begin_timing_stage(captured.get().timing, fixture.history, *fixture.binding.value, false, 4);
    expect_t422(stage.value.has_value());
    CAPTURE(row, stage.report()->position.measure.value, stage.report()->position.row);
    expect_t422(stage.report()->position == *position);
    expect_t422(apply_proposal(fixture.history, stage, false).applied);
    cancel_inline_timing();
    fixture.project();
    (void)fixture.harness.frame();
    const auto& view = fixture.harness.view().compose;
    const auto marker = std::ranges::find_if(view.timing_markers, [lane, row](const auto& value) {
        return value.lane == lane && value.chart_row == row;
    });
    expect_t422(marker != view.timing_markers.end());
    const auto id = marker->object_id;
    const auto extent = compose_timing_lane_inner_extent(view, lane);
    expect_t422(compose_timing_marker_at(view, (extent->first + extent->second) * .5,
        compose_area_y(view, row)) != nullptr);
    const auto point = timing_placement_point(fixture, lane, row);
    const std::array press{mouse_motion(point.first, point.second), mouse_button(true, point.first, point.second)};
    const auto selected = fixture.harness.frame(press);
    (void)fixture.dispatch(selected);
    const auto release = mouse_button(false, point.first, point.second);
    (void)fixture.dispatch(fixture.harness.frame(std::span{&release, 1}));
    expect_t422(std::ranges::any_of(fixture.interaction->selected_object_ids(), [id](const auto& object) {
        return object.id == id;
    }));
    timing.document_revision = fixture.history.document.revision;
    const auto reopened = fixture.harness.frame(std::array{mouse_motion(x, y), down, up});
    expect_t422(reopened.get().timing.object_id == id);
    auto editing = begin_timing_stage(reopened.get().timing, fixture.history, *fixture.binding.value, false, 4);
    expect_t422(editing.value.has_value());
    expect_t422(editing.report()->existing_event == id);
    cancel_inline_timing();
}
} // namespace

TEST_CASE("Timing insertion stays at the clicked row and remains pickable across export cuts",
          "[frontend-state][event-harness][timing-placement][export-cut]") {
    const bool cuts = GENERATE(false, true);
    const bool downscroll = GENERATE(false, true);
    const auto lane = GENERATE(timing_lane_kind_t::bpm, timing_lane_kind_t::scroll,
        timing_lane_kind_t::speed, timing_lane_kind_t::stop, timing_lane_kind_t::delay,
        timing_lane_kind_t::warp, timing_lane_kind_t::anchor);
    CAPTURE(cuts, downscroll, lane);
    t422_fixture_t fixture{make_timing_placement_song(cuts)};
    fixture.application.preferences.editor_preferences.scroll_directions[
        static_cast<std::size_t>(editor_mode_family_t::keyboard)] = downscroll ? 2 : 1;
    fixture.interaction->viewport_scroll_pixels = cuts ? 24 : 1560;
    fixture.project();
    expect_t422(fixture.harness.view().compose.downscroll == downscroll);
    place_and_pick_timing_event(fixture, lane, 9840);
    place_and_pick_timing_event(fixture, lane, 10080);
    expect_t422(fixture.history.undo.size() == 2);
}

TEST_CASE("Timing stage preserves fine row targets from the drawn cut axis",
          "[frontend-state][event-harness][timing-placement][export-cut]") {
    const bool cuts = GENERATE(false, true);
    const bool downscroll = GENERATE(false, true);
    t422_fixture_t fixture{make_timing_placement_song(cuts)};
    fixture.application.preferences.editor_preferences.scroll_directions.fill(downscroll ? 2 : 1);
    fixture.interaction->viewport_scroll_pixels = cuts ? 24 : 1560;
    fixture.project();
    const auto& view = fixture.harness.view().compose;
    const auto& indices = *fixture.history.indices(chart_id_t{1});
    // The second cut removes rows [8640, 9120); the exact seam picks its surviving end.
    for (const auto row : {std::uint64_t{8639}, std::uint64_t{9120}, std::uint64_t{9121},
             std::uint64_t{9841}, std::uint64_t{9853}, indices.measures->total_rows - 1,
             indices.measures->total_rows, indices.measures->total_rows + 1}) {
        ui::timing_edit_request_t timing{};
        timing.chart_id = chart_id_t{1};
        timing.document_revision = fixture.history.document.revision;
        timing.lane = timing_lane_kind_t::scroll;
        timing.has_target_y = true;
        timing.target = compose_timing_target(view, compose_area_y(view, row));
        const auto stage = begin_timing_stage(timing, fixture.history, *fixture.binding.value, false, 960);
        CAPTURE(cuts, downscroll, row);
        if (row >= indices.measures->total_rows) {
            expect_t422(!(stage.value));
            continue;
        }
        expect_t422(static_cast<bool>(stage.value));
        expect_t422(stage.report()->position == *indices.measures->position_at(row));
        if (row == indices.measures->total_rows - 1) {
            timing.lane = timing_lane_kind_t::warp;
            expect_t422(!(begin_timing_stage(timing, fixture.history, *fixture.binding.value, false, 960).value));
        }
    }
    expect_t422(fixture.history.undo.empty());
}

namespace {
struct timing_stage_workflow_t {
    t422_fixture_t editor;
    runtime::timing_edit_t timing;
    timing_scene_cache_t cache;

    timing_stage_workflow_t(bool cuts, bool downscroll) : editor(make_timing_placement_song(cuts)) {
        editor.application.preferences.editor_preferences.scroll_directions.fill(downscroll ? 2 : 1);
        editor.interaction->viewport_scroll_pixels = cuts ? 24 : 1560;
        project();
    }

    void project() {
        editor.project(timing.stage_view());
        populate_timing_view_for_compose(editor.flattened, editor.history, *editor.binding.value,
            cache, 1800, 1400, {.chart = chart_id_t{1}, .supported_denominators = {4},
                               .active_denominator = 4}, timing.stage_view());
        editor.harness.view().timing = editor.flattened.view.timing;
        editor.harness.view().timing.initial_bpm_editable = editor.flattened.view.timing.scene_available;
    }

    void dispatch(const workspace_action_snapshot_t& snapshot) {
        timing.dispatch(snapshot.get().timing, {.history = editor.history, .workspace = *editor.binding.value,
            .notifications = editor.sink}, false, 4);
        project();
    }

    void open(timing_lane_kind_t lane, std::uint64_t row, object_id_t existing = {}) {
        const auto [x, y] = timing_placement_point(editor, lane, row);
        auto down = mouse_button(true, x, y), up = mouse_button(false, x, y);
        down.button.clicks = up.button.clicks = 2;
        const auto captured = editor.harness.frame(std::array{mouse_motion(x, y), down, up});
        expect_t422(captured.get().timing.stage_action == ui::timing_stage_action_t::begin);
        expect_t422(captured.get().timing.object_id == existing);
        dispatch(captured);
        expect_t422(timing.stage_view());
        expect_t422(static_cast<bool>(timing.stage_view()->value));
        expect_t422(timing.stage_view()->report()->existing_event.value_or(object_id_t{}) == existing);
        expect_t422(editor.history.indices(chart_id_t{1})->measures->row_of(
            timing.stage_view()->report()->position) == row);
        (void)editor.harness.frame();
        expect_t422(worm_ui_nuklear_compose_state().inline_timing.inline_timing_open);
    }

    void confirm(const char* value) {
        SDL_Event text{};
        text.type = text.text.type = SDL_EVENT_TEXT_INPUT;
        text.text.text = value;
        dispatch(editor.harness.frame(std::span{&text, 1}));
        const auto enter = key_event(SDL_EVENT_KEY_DOWN, SDLK_RETURN, SDL_SCANCODE_RETURN);
        const auto committed = editor.harness.frame(std::span{&enter, 1});
        expect_t422(committed.get().timing.stage_action == ui::timing_stage_action_t::confirm);
        dispatch(committed);
        expect_t422(!(timing.has_pending_edit()));
        const auto release = key_event(SDL_EVENT_KEY_UP, SDLK_RETURN, SDL_SCANCODE_RETURN);
        (void)editor.harness.frame(std::span{&release, 1});
        expect_t422(!(worm_ui_nuklear_compose_state().inline_timing.inline_timing_open));
    }

    auto marker(timing_lane_kind_t lane, std::uint64_t row) -> object_id_t {
        const auto& view = editor.harness.view().compose;
        const auto found = std::ranges::find_if(view.timing_markers, [=](const auto& value) {
            return value.lane == lane && value.chart_row == row;
        });
        expect_t422(found != view.timing_markers.end());
        expect_t422(std::ranges::count_if(view.timing_markers, [=](const auto& value) {
            return value.lane == lane && value.chart_row == row;
        }) == 1);
        return found->object_id;
    }

    auto value(timing_lane_kind_t lane, object_id_t id) -> timing_lane_value_t {
        const auto preview = timing_lane_pseudonote_preview_t::propose(editor.history, chart_id_t{1},
            timing_lane_event_ref_t{lane, id}, false);
        expect_t422(static_cast<bool>(preview.value));
        return preview.report()->value;
    }
};
} // namespace

TEST_CASE("Timing edits confirm changed values through the application stage and retain identity through history",
          "[frontend-state][event-harness][timing-placement][export-cut]") {
    const bool cuts = GENERATE(false, true);
    const bool downscroll = GENERATE(false, true);
    const auto lane = GENERATE(timing_lane_kind_t::bpm, timing_lane_kind_t::scroll);
    CAPTURE(cuts, downscroll, lane);
    timing_stage_workflow_t workflow{cuts, downscroll};
    workflow.open(lane, 9840);
    workflow.confirm(lane == timing_lane_kind_t::bpm ? "150" : "1.8");
    const auto id = workflow.marker(lane, 9840);
    const auto first_value = workflow.value(lane, id);
    expect_t422(first_value == (lane == timing_lane_kind_t::bpm
        ? timing_lane_value_t{timing_bpm_value_t{{150, 1}}}
        : timing_lane_value_t{timing_scroll_value_t{{9, 5}}}));
    const auto point = timing_placement_point(workflow.editor, lane, 9840);
    for (const auto& frame : click_at(workflow.editor.harness, point.first, point.second))
        (void)workflow.editor.dispatch(frame);
    expect_t422(std::ranges::any_of(workflow.editor.interaction->selected_object_ids(), [=](const auto& object) {
        return object.id == id;
    }));
    workflow.open(lane, 9840, id);
    workflow.confirm(lane == timing_lane_kind_t::bpm ? "180" : "0.25");
    const auto changed_value = workflow.value(lane, id);
    expect_t422(changed_value == (lane == timing_lane_kind_t::bpm
        ? timing_lane_value_t{timing_bpm_value_t{{180, 1}}}
        : timing_lane_value_t{timing_scroll_value_t{{1, 4}}}));
    expect_t422(changed_value != first_value);
    expect_t422(workflow.marker(lane, 9840) == id);
    expect_t422(workflow.editor.history.undo.size() == 2);
    expect_t422(static_cast<bool>(undo_document_command(workflow.editor.history)));
    workflow.project();
    expect_t422(workflow.value(lane, id) == first_value);
    expect_t422(workflow.marker(lane, 9840) == id);
    expect_t422(static_cast<bool>(redo_document_command(workflow.editor.history)));
    workflow.project();
    expect_t422(workflow.value(lane, id) == changed_value);
    expect_t422(workflow.marker(lane, 9840) == id);
    workflow.editor.notifications.drain_inbox(notification_time_t{0});
    expect_t422(std::ranges::none_of(workflow.editor.notifications.snapshot(notification_capacity), [](const auto& message) {
        return message.severity == notification_severity_t::error ||
               message.severity == notification_severity_t::warning;
    }));
}

TEST_CASE("Production timing span release edits once and rejected release retires capture",
          "[frontend-state][event-harness][drag-capture]") {
    const auto locked_at_release = GENERATE(false, true);
    const auto downscroll = GENERATE(false, true);
    auto song = t422_song();
    song.charts.front().speeds.push_back({.id = object_id_t{220},
        .position = {measure_id_t{1}, 240}, .multiplier = {2, 1}, .transition_beats = {1, 1}});
    t422_fixture_t f{std::move(song)};
    f.interaction->clear_object_selection();
    f.interaction->pixels_per_standard_measure = 768;
    f.application.preferences.editor_preferences.scroll_directions.fill(downscroll ? 2 : 1);
    f.project();
    const auto before = t422_native_bytes(f.history.document);
    const auto p = timing_pointer(f, wormedit::timing_lane_kind_t::speed, 480);
    placement_press(f, p);
    expect_t422(worm_ui_nuklear_compose_state().timing_drag.kiai_drag_active);
    if (locked_at_release) f.application.project.timing_recipe.timing_locked = true;
    // Do not reproject here: exercise the application's rejection after a real UI release.
    const auto end = timing_pointer(f, wormedit::timing_lane_kind_t::speed, 720);
    placement_release(f, end);
    expect_t422(!worm_ui_nuklear_compose_state().timing_drag.kiai_drag_active);
    expect_t422(!worm_ui_nuklear_compose_state().timing_drag.span_capture.active);
    expect_t422(f.history.undo.size() == (locked_at_release ? 0 : 1));
    if (locked_at_release) expect_t422(t422_native_bytes(f.history.document) == before);
    else {
        const auto& speed = f.history.document.charts.front().speeds.front();
        expect_t422(speed.position == local_position_t{measure_id_t{1}, 240});
        expect_t422(speed.transition_beats == rational_t{2, 1});
        expect_t422(static_cast<bool>(undo_document_command(f.history)));
        expect_t422(f.history.document.charts.front().speeds.front().transition_beats == rational_t{1, 1});
    }
}

TEST_CASE("Speed marker heads translate while tail handles resize through production input",
          "[frontend-state][event-harness][drag-capture]") {
    auto song = t422_song();
    song.charts.front().speeds.push_back({.id = object_id_t{220},
        .position = {measure_id_t{1}, 240}, .multiplier = {2, 1}, .transition_beats = {1, 1}});
    t422_fixture_t f{std::move(song)};
    f.interaction->clear_object_selection();
    f.interaction->pixels_per_standard_measure = 768;
    f.project();
    const auto p = timing_pointer(f, wormedit::timing_lane_kind_t::speed, 240);
    placement_press(f, p);
    const auto& s = worm_ui_nuklear_compose_state();
    expect_t422(s.timing_marker.timing_marker_candidate_active && !s.timing_drag.kiai_drag_active);
    f.project();
    const auto end_point = timing_pointer(f, wormedit::timing_lane_kind_t::speed, 480);
    const auto released = f.harness.frame(std::array{mouse_motion(end_point.first, end_point.second),
        mouse_button(false, end_point.first, end_point.second)});
    const auto status = f.dispatch(released);
    INFO(status);
    CAPTURE(released.get().input.compose_inputs.size(), f.interaction->selected_object_ids().size(),
            s.timing_marker.timing_marker_candidate_active, f.history.document.revision);
    expect_t422(f.history.undo.size() == 1);
    const auto& speed = f.history.document.charts.front().speeds.front();
    expect_t422(speed.position == local_position_t{measure_id_t{1}, 480});
    expect_t422(speed.transition_beats == rational_t{1, 1});
    expect_t422(!s.timing_drag.timing_marker_capture.active);
}

TEST_CASE("Project switches clear dock ownership before selection re-arms a resource",
          "[frontend-state][event-harness][resource-arming]") {
    nuklear_event_harness_t h{1600, 900};
    auto& v = h.view().compose;
    const wormedit::ui::compose_keysound_row_view_t row{.resource_id = wormedit::resource_id_t{40}, .slot = "01", .name = "arm.wav"};
    const wormedit::ui::compose_resource_view_t resource{.resource_id = wormedit::resource_id_t{41}, .asset_id = wormedit::asset_id_t{1},
        .roles = WORM_UI_COMPOSE_RESOURCE_ROLE_SAMPLE, .audio_asset = true,
        .target_index = "02", .name = "new.wav", .source_name = "new.wav"};
    v.sounds->keysounds = {row}; v.sounds->keysounds.resize(v.sounds->keysound_total_count = 1); v.sounds->keysounds_available = true;
    v.selected_note_label_note_id.value = 7; v.selected_assigned_resource_id.value = 41;
    v.resources = {resource}; v.resources.resize(v.resource_total_count = 1);
    (void)h.frame();
    auto& s = worm_ui_nuklear_compose_state(); s.dock_layout.layout.show(wormedit::dock_panel_t::sounds, true);
    (void)h.frame();
    const auto center = h.drawn_text_center("arm.wav");
    expect_t422(center.has_value());
    (void)click_at(h, center->first, center->second, true);
    expect_t422(s.resource_picker.armed_resource_id == 40 && s.sounds->catalog.armed_from_sounds_dock);
    ++h.view().project_id.value; ++v.project_id.value;
    v.selected_note_label_note_id.value = 7; v.selected_assigned_resource_id.value = 41;
    v.resources = {resource}; v.resources.resize(v.resource_total_count = 1);
    (void)h.frame();
    expect_t422(s.resource_picker.armed_resource_id == 41 && !s.sounds->catalog.armed_from_sounds_dock && !s.bga_catalog->armed_from_bga_dock);
}

TEST_CASE("Context replacement shares pointer resource-role rejection",
          "[frontend-state][event-harness][resource-arming]") {
    const auto bgm_only = GENERATE(false, true);
    auto song = t422_song();
    song.resources.push_back({.id = resource_id_t{2}, .name = "BGM only", .asset = asset_id_t{1},
                              .roles = {bgm_only ? resource_role_t::bgm : resource_role_t::sample}});
    t422_fixture_t f{std::move(song)};
    f.interaction->set_selected_notes({object_id_t{101}});
    f.interaction->set_selected_objects({{editor_selection_object_kind_t::note, object_id_t{101}}});
    f.project();
    auto& s = worm_ui_nuklear_compose_state();
    s.dock_layout.layout.show(wormedit::dock_panel_t::inspector, false);
    s.dock_layout.layout.show(wormedit::dock_panel_t::sounds, false);
    s.dock_layout.layout.show(wormedit::dock_panel_t::layers, false);
    (void)f.harness.frame();
    // A BGM stem can supply this armed sound through the shared Draw source input.
    s.pointer_capture.draw_source = {wormedit::ui::draw_source_kind_t::sound, {2}};
    const auto p = t422_note_screen_center(f, 101);
    expect_t422(p.has_value());
    (void)right_click_at(f.harness, p->first, p->second);
    (void)f.harness.frame();
    const auto replace = f.harness.drawn_text_center("Replace sound with current source");
    expect_t422(replace.has_value());
    bool emitted = false;
    for (const auto& frame : click_at(f.harness, replace->first, replace->second)) {
        if (frame.get().compose.kind != WORM_UI_COMPOSE_ACTION_ASSIGN_RESOURCE_TO_SELECTION) continue;
        emitted = true;
        const auto& emitted_action = frame.get();
        const auto applied = apply_resource_assignment(f.history,
            {.chart = emitted_action.stamp.chart_id,
             .resource = emitted_action.compose.resource.id,
             .objects = f.interaction->selected_object_ids()});
        expect_t422(applied.applied == !bgm_only);
        expect_t422(applied.diagnostics.empty() == !bgm_only);
    }
    expect_t422(emitted);
    expect_t422(t422_note(f.history, 101)->sound == resource_id_t{bgm_only ? 1U : 2U});
    expect_t422(f.history.undo.size() == (bgm_only ? 0 : 1));
}

TEST_CASE("BGA chart switches disarm the complete source even with its dock hidden",
          "[frontend-state][event-harness][resource-arming]") {
    nuklear_event_harness_t h{1600, 900};
    auto& v = h.view().compose;
    const std::array<std::uint64_t, 1> ids{1400};
    const wormedit::ui::compose_bga_row_view_t row{.resource_id = wormedit::resource_id_t{1400}, .slot = "01", .name = "switch.png"};
    v.bga_catalog->rows = {row}; v.bga_catalog->rows.resize(v.bga_catalog->total_matching = 1);
    v.bga_catalog->advance_ids.assign(ids.begin(), ids.end()); v.bga_catalog->matching_ids = v.bga_catalog->advance_ids; v.bga_catalog->advance_ids.resize(1); v.bga_catalog->search = "";
    (void)h.frame();
    auto& s = worm_ui_nuklear_compose_state(); s.dock_layout.layout.show(wormedit::dock_panel_t::images, true);
    (void)h.frame();
    const auto center = h.drawn_text_center("switch.png");
    expect_t422(center.has_value());
    (void)click_at(h, center->first, center->second, true);
    expect_t422(s.resource_picker.armed_resource_id == 1400 && s.bga_catalog->armed_from_bga_dock && s.pointer_capture.draw_source.is_bga());
    s.dock_layout.layout.show(wormedit::dock_panel_t::images, false);
    ++v.chart_id.value; ++h.view().selected_chart_id.value;
    const auto changed = h.frame();
    expect_t422(s.resource_picker.armed_resource_id == 0 && !s.bga_catalog->armed_from_bga_dock && !s.sounds->catalog.armed_from_sounds_dock);
    expect_t422(s.pointer_capture.draw_source.is_none() && s.pointer_capture.draw_source.id.value == 0);
    const std::vector changed_frames{changed};
    const auto* cleared = find_compose_input(changed_frames, WORM_UI_COMPOSE_INPUT_DRAW_SOURCE);
    expect_t422(cleared && cleared->resource_id.value == 0 && !cleared->resource_role);
}
