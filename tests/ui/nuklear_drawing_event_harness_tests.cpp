#include "compose_event_fixture.h"
#include "nuklear_event_harness.h"
#include "nuklear_event_steps.h"
#include "sys/app/application_command_state.h"
#include "sys/compose/compose_sound_selection.h"
#include "ui/frontend/compose_bga_catalog_view.h"
#include "ui/frontend/compose_sounds_view.h"
#include "ui/nuklear/app/frontend_compose_input.h"
#include "ui/nuklear/compose/compose_area_menu.h"
#include "ui/nuklear/compose/compose_bga_catalog_state.h"
#include "ui/nuklear/compose/compose_canvas.h"
#include "ui/nuklear/compose/compose_input_internal.h"
#include "ui/nuklear/compose/compose_note_menu.h"
#include "ui/nuklear/compose/compose_sounds_state.h"
#include "ui/nuklear/compose/compose_state.h"
#include <wormedit/core/command.h>
#include <wormedit/core/command_registry.h>
#include <wormedit/core/lane_profiles.h>
#include <wormedit/formats/native_project.h>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>

using namespace wormedit::test;
using namespace wormedit;
using namespace wormedit::sys;

namespace {

auto has_draw_source_payload(const std::vector<workspace_action_snapshot_t>& frames,
                             wormedit::resource_role_t role, std::uint64_t id) -> bool {
    for (const auto& frame : frames)
        for (std::size_t index = 0; index < frame.get().input.compose_inputs.size(); ++index) {
            const auto& input = frame.get().input.compose_inputs[index];
            if (input.kind == WORM_UI_COMPOSE_INPUT_DRAW_SOURCE &&
                input.resource_role == role && input.resource_id.value == id) return true;
        }
    return false;
}

} // namespace

TEST_CASE("Sound dock row sets the Draw source without activating a brush",
          "[frontend-state][event-harness][draw]") {
    nuklear_event_harness_t harness{1280, 900};
    REQUIRE(harness.ready());
    auto& view = harness.view().compose;
    const std::array<wormedit::ui::compose_keysound_row_view_t, 1> rows{{
        {.resource_id = wormedit::resource_id_t{1400}, .slot = "01", .name = "kick.wav"}}};
    view.sounds->keysounds.assign(std::begin(rows), std::end(rows));
    view.sounds->keysounds.resize(view.sounds->keysound_total_count = rows.size());
    view.sounds->keysounds_available = true;
    (void)harness.frame();
    auto& state = worm_ui_nuklear_compose_state();
    state.dock_layout.layout.show(wormedit::dock_panel_t::sounds, true);
    (void)harness.frame();
    const auto row = harness.drawn_text_center("kick.wav");
    REQUIRE(row.has_value());
    const auto selected = click_at(harness, row->first, row->second, true);
    expect_draw(has_draw_source_payload(selected, wormedit::resource_role_t::sample, 1400));
    expect_draw(state.pointer_capture.draw_source.is_sound() && state.pointer_capture.draw_source.id.value == 1400);
    expect_draw(!view.note_paint_mode_active);
    expect_draw(state.resource_picker.resource_pointer_mode == worm_ui_nuklear_compose_resource_pointer_mode_t::off);
}

TEST_CASE("BGA dock row carries its source payload without enabling resource placement",
          "[frontend-state][event-harness][draw][bga]") {
    nuklear_event_harness_t harness{1280, 900};
    REQUIRE(harness.ready());
    auto& view = harness.view().compose;
    const std::array<std::uint64_t, 1> ids{1400};
    const std::array<wormedit::ui::compose_bga_row_view_t, 1> rows{{
        {.resource_id = wormedit::resource_id_t{1400}, .slot = "01", .name = "clip.png"}}};
    view.bga_catalog->rows.assign(std::begin(rows), std::end(rows));
    view.bga_catalog->rows.resize(view.bga_catalog->total_matching = rows.size());
    view.bga_catalog->matching_ids.assign(std::begin(ids), std::end(ids));
    view.bga_catalog->advance_ids.assign(std::begin(ids), std::end(ids));
    view.bga_catalog->advance_ids.resize(ids.size());
    view.bga_catalog->search = "";
    (void)harness.frame();
    auto& state = worm_ui_nuklear_compose_state();
    state.dock_layout.layout.show(wormedit::dock_panel_t::images, true);
    (void)harness.frame();
    REQUIRE(state.bga_catalog->bga_list_valid);
    const auto clip = harness.drawn_text_center("clip.png");
    REQUIRE(clip);
    const auto selected = click_at(harness, clip->first, clip->second, true);
    expect_draw(has_draw_source_payload(selected, wormedit::resource_role_t::bga, 1400));
    expect_draw(!view.note_paint_mode_active);
    expect_draw(state.resource_picker.resource_pointer_mode == worm_ui_nuklear_compose_resource_pointer_mode_t::off);
}

namespace {

auto harness_tool_chord(const wormedit::ui::shortcut_input_t& shortcuts, SDL_Scancode scancode) -> bool {
    return shortcuts.events.size() == 1 &&
           shortcuts.events[0].hid_usage == static_cast<wormedit::shortcut_key_t>(static_cast<std::uint16_t>(scancode)) &&
           shortcuts.events[0].modifiers == std::to_underlying(wormedit::shortcut_modifier_t::alt) &&
           !shortcuts.events[0].repeat && shortcuts.window_focused &&
           !shortcuts.text_entry_active && !shortcuts.ime_composition_active;
}

auto tool_route_matches(const workspace_action_snapshot_t& frame, SDL_Scancode scancode,
                        std::string_view expected,
                        const wormedit::command_registry_t& registry) -> bool {
    const auto& action = frame.get();
    const auto dispatched = route_harness_shortcut(action.input.shortcuts, registry);
    return harness_tool_chord(action.input.shortcuts, scancode) &&
           dispatched.value.status == wormedit::command_dispatch_status_t::invoked &&
           dispatched.value.command == wormedit::command_id_t{std::string(expected)} &&
           action.compose.kind == WORM_UI_COMPOSE_ACTION_NONE &&
           action.input.compose_inputs.size() == 0;
}

} // namespace

TEST_CASE("Compose Alt tool shortcuts route through the ready command registry",
          "[frontend-state][event-harness][command-registry][tools]") {
    auto registry = wormedit::command_registry_t::from(
        [](const wormedit::command_invocation_context_t&) {
            return wormedit::dispatch_outcome_t{.value = true};
        });
    nuklear_event_harness_t harness;
    REQUIRE(harness.ready());
    (void)harness.frame();

    constexpr std::array routes{
        std::tuple{SDL_SCANCODE_1, SDLK_1, "edit.tool_select"},
        std::tuple{SDL_SCANCODE_2, SDLK_2, "edit.tool_draw"},
        std::tuple{SDL_SCANCODE_3, SDLK_3, "edit.tool_layer"},
    };
    for (const auto& [scan, key, expected] : routes) {
        const auto press = key_event(SDL_EVENT_KEY_DOWN, key, scan);
        const auto action = harness.frame(std::span{&press, 1}, SDL_KMOD_LALT);
        expect_draw(tool_route_matches(action, scan, expected, registry));
    }
}

TEST_CASE("Unavailable Draw tool readiness rejects the routed shortcut",
          "[frontend-state][event-harness][command-registry][tools]") {
    auto registry = wormedit::command_registry_t::from(
        [](const wormedit::command_invocation_context_t&) {
            return wormedit::dispatch_outcome_t{.value = true};
        });
    REQUIRE(wormedit::update_command_state(registry, {"edit.tool_draw"}, false,
                                            std::nullopt).value);
    nuklear_event_harness_t harness;
    REQUIRE(harness.ready());
    (void)harness.frame();
    const auto press = key_event(SDL_EVENT_KEY_DOWN, SDLK_2, SDL_SCANCODE_2);
    const auto action = harness.frame(std::span{&press, 1}, SDL_KMOD_LALT);
    const auto dispatched = route_harness_shortcut(action.get().input.shortcuts, registry);
    expect_draw(harness_tool_chord(action.get().input.shortcuts, SDL_SCANCODE_2) &&
          dispatched.value.status == wormedit::command_dispatch_status_t::disabled &&
          dispatched.value.command == wormedit::command_id_t{"edit.tool_draw"});
}

namespace {
auto move_event_input(const workspace_action_snapshot_t& frame, WormUiComposeInputKind kind)
    -> const wormedit::ui::compose_input_action_t& {
    const auto& action = frame.get();
    for (std::size_t index = 0; index < action.input.compose_inputs.size(); ++index)
        if (action.input.compose_inputs[index].kind == kind)
            return action.input.compose_inputs[index];
    FAIL("Expected move input kind " << static_cast<int>(kind));
    return action.input.compose_inputs[0];
}
struct move_event_fixture_t {
    nuklear_event_harness_t harness{1280, 900};
    std::array<wormedit::ui::compose_note_view_t, 3> notes{};
    std::array<wormedit::ui::compose_hold_view_t, 1> holds{};
    explicit move_event_fixture_t(bool hide_panels = false) {
        if (hide_panels) {
            auto& state = worm_ui_nuklear_compose_state();
            state.dock_layout.layout.show(wormedit::dock_panel_t::inspector, false);
            state.dock_layout.layout.show(wormedit::dock_panel_t::sounds, false);
            state.dock_layout.layout.show(wormedit::dock_panel_t::layers, false);
            state.dock_layout.layout.show(wormedit::dock_panel_t::images, false);
        }
        expect_lane_key(harness.ready());
        const std::array motion{mouse_motion(300, 400)};
        const auto hover = harness.frame(motion);
        expect_lane_key(hover.get().input.compose_has_pointer_hover);
        const auto x = hover.get().input.compose_pointer_hover_x_pixels;
        const auto y = hover.get().input.compose_pointer_hover_y_pixels;
        notes[0] = {.bounds = {x - 15, y - 5, x + 15, y + 5},
                    .note_id = {101},
                    .lane_id = {1},
                    .kind = wormedit::note_kind_t::hold,
                    .selected = true};
        auto& view = harness.view().compose;
        view.note_endpoints.assign(notes.data(), notes.data() + 1);
        view.selected_note_count = 1;
        (void)harness.frame();
    }
    auto start() -> workspace_action_snapshot_t {
        const std::array down{mouse_motion(300, 400), mouse_button(true, 300, 400)};
        (void)harness.frame(down);
        return move(420);
    }
    auto move(float y) -> workspace_action_snapshot_t {
        const std::array motion{mouse_motion(300, y)};
        return harness.frame(motion);
    }
    auto release(float y) -> workspace_action_snapshot_t {
        const std::array up{mouse_motion(300, y), mouse_button(false, 300, y)};
        return harness.frame(up);
    }
    void project(const workspace_action_snapshot_t& frame, bool conflict) {
        const auto& input = move_event_input(frame, WORM_UI_COMPOSE_INPUT_NOTE_MOVE_UPDATE);
        notes[0].proposal_origin = true;
        notes[1] = notes[0];
        notes[1].proposal_origin = false;
        notes[1].proposal_ghost = true;
        notes[1].bounds = {input.x_pixels - 15, input.y_pixels - 5, input.x_pixels + 15,
                           input.y_pixels + 5};
        notes[1].move_conflict = conflict ? wormedit::note_move_conflict_t::occupied : wormedit::note_move_conflict_t::none;
        notes[2] = {.bounds = notes[1].bounds,
                    .note_id = {201},
                    .lane_id = {1},
                    .move_conflict_occupant = conflict};
        holds[0] = {
            .bounds = {input.x_pixels - 5, input.y_pixels - 45, input.x_pixels + 5, input.y_pixels},
            .note_id = {101},
            .lane_id = {1},
            .proposal_ghost = true,
            .move_conflict = conflict ? wormedit::note_move_conflict_t::occupied : wormedit::note_move_conflict_t::none};
        auto& view = harness.view().compose;
        view.note_endpoints.assign(notes.begin(), notes.end());
        view.hold_bodies.assign(holds.data(), holds.data() + holds.size());
        view.move_conflict_count = conflict ? 1 : 0;
        (void)harness.frame();
    }
};
} // namespace

TEST_CASE("Select mode starts an unselected note drag without a separate selection click",
          "[frontend-state][event-harness][move][direct-drag]") {
    move_event_fixture_t fixture;
    auto& view = fixture.harness.view().compose;
    view.note_endpoints.front().selected = false;
    view.selected_note_count = 0;
    const auto begun = fixture.start();
    (void)move_event_input(begun, WORM_UI_COMPOSE_INPUT_NOTE_MOVE_BEGIN);
    (void)move_event_input(begun, WORM_UI_COMPOSE_INPUT_NOTE_MOVE_UPDATE);
    const auto released = fixture.release(440);
    (void)move_event_input(released, WORM_UI_COMPOSE_INPUT_NOTE_MOVE_RELEASE);
    expect_lane_key(!worm_ui_nuklear_compose_state().note_move.note_move_active);
    expect_lane_key(std::ranges::none_of(begun.get().input.compose_inputs, [](const auto& input) {
        return input.kind == WORM_UI_COMPOSE_INPUT_POINTER_CLICK;
    }));
}

TEST_CASE("Native note drag continues through red hold ghosts and recovers before release",
          "[frontend-state][event-harness][move][t420]") {
    move_event_fixture_t fixture;
    const auto begun = fixture.start();
    (void)move_event_input(begun, WORM_UI_COMPOSE_INPUT_NOTE_MOVE_BEGIN);
    const auto first_y = move_event_input(begun, WORM_UI_COMPOSE_INPUT_NOTE_MOVE_UPDATE).y_pixels;
    fixture.project(begun, true);
    expect_lane_key(fixture.harness.drawn_text().find("1 notes would overlap") !=
                    std::string::npos);
    const auto through = fixture.move(440);
    expect_lane_key(move_event_input(through, WORM_UI_COMPOSE_INPUT_NOTE_MOVE_UPDATE).y_pixels !=
                    first_y);
    fixture.project(through, true);
    expect_lane_key(worm_ui_nuklear_compose_state().note_move.note_move_active);
    const auto recovered = fixture.move(460);
    fixture.project(recovered, false);
    expect_lane_key(fixture.harness.drawn_text().find("notes would overlap") == std::string::npos);
    const auto released = fixture.release(460);
    const auto& final = move_event_input(released, WORM_UI_COMPOSE_INPUT_NOTE_MOVE_RELEASE);
    expect_lane_key(final.y_pixels ==
                    move_event_input(recovered, WORM_UI_COMPOSE_INPUT_NOTE_MOVE_UPDATE).y_pixels);
    expect_lane_key(!worm_ui_nuklear_compose_state().note_move.note_move_active);
}

TEST_CASE("Native note drag releases while red without substituting a prior valid target",
          "[frontend-state][event-harness][move][t420]") {
    move_event_fixture_t fixture;
    const auto begun = fixture.start();
    fixture.project(begun, true);
    const auto moved = fixture.move(440);
    fixture.project(moved, true);
    const auto released = fixture.release(440);
    const auto& final = move_event_input(released, WORM_UI_COMPOSE_INPUT_NOTE_MOVE_RELEASE);
    expect_lane_key(final.y_pixels ==
                    move_event_input(moved, WORM_UI_COMPOSE_INPUT_NOTE_MOVE_UPDATE).y_pixels);
    expect_lane_key(!worm_ui_nuklear_compose_state().note_move.note_move_active);
}

namespace {

struct bgm_draw_fixture_t {
    nuklear_event_harness_t harness{1280, 900};
    std::array<wormedit::ui::compose_bgm_lane_view_t, 2> lanes{};
    float left{}, top{}, lane_x{};

    explicit bgm_draw_fixture_t(bool bmson = false, bool stem = false) {
        REQUIRE(harness.ready());
        auto& state = worm_ui_nuklear_compose_state();
        state.dock_layout.layout.show(wormedit::dock_panel_t::inspector, false);
        state.dock_layout.layout.show(wormedit::dock_panel_t::sounds, false);
        state.dock_layout.layout.show(wormedit::dock_panel_t::layers, false);
        state.dock_layout.layout.show(wormedit::dock_panel_t::images, false);
        auto& view = harness.view().compose;
        view.scene_available = true;
        view.note_paint_mode_active = true;
        view.bmson_tools_available = view.sounds->show_bmson_tools = bmson;
        (void)harness.frame();
        const auto viewport = compose_canvas_viewport_for_testing();
        REQUIRE(viewport.has_value());
        left = viewport->x;
        top = viewport->y;
        view.viewport_width_pixels = viewport->width;
        view.viewport_height_pixels = viewport->height;
        lane_x = viewport->width * 0.6f;
        lanes[0] = {.bounds = {lane_x, 0, lane_x + 40, viewport->height}, .source_lane_id = wormedit::object_id_t{71},
                    .stem = stem};
        lanes[1] = {.bounds = {lane_x + 44, 0, lane_x + 84, viewport->height},
                    .source_lane_id = wormedit::object_id_t{72}};
        view.bgm_lanes.assign(lanes.begin(), lanes.end());

        view.draw_source = state.pointer_capture.draw_source = {wormedit::ui::draw_source_kind_t::sound, {40}};
        state.resource_picker.resource_pointer_mode = worm_ui_nuklear_compose_resource_pointer_mode_t::off;
        (void)harness.frame();
    }
    [[nodiscard]] auto point(float dx, float y) const -> std::pair<float, float> {
        return {left + lane_x + dx, top + y};
    }
};

auto count_inputs(const std::vector<workspace_action_snapshot_t>& frames,
                  WormUiComposeInputKind kind) -> std::size_t {
    std::size_t count{};
    for (const auto& frame : frames)
        for (size_t index = 0; index < frame.get().input.compose_inputs.size(); ++index)
            count += frame.get().input.compose_inputs[index].kind == kind;
    return count;
}

auto bgm_draw_drag(bgm_draw_fixture_t& f, float start_dx, float end_dx)
    -> std::vector<workspace_action_snapshot_t> {
    const auto from = f.point(start_dx, 100);
    const auto mid = f.point(start_dx, 140);
    const auto to = f.point(end_dx, 180);
    std::array<event_step_t, 3> steps{};
    steps[0].events = {mouse_motion(from.first, from.second), mouse_button(true, from.first, from.second)};
    steps[1].events = {mouse_motion(mid.first, mid.second)};
    steps[2].events = {mouse_motion(to.first, to.second), mouse_button(false, to.first, to.second)};
    return f.harness.run_script(steps);
}

} // namespace

TEST_CASE("Draw with a sound drags one BGM stroke tagged with the pressed lane",
          "[frontend-state][event-harness][draw][bgm-draw]") {
    bgm_draw_fixture_t f;
    const auto frames = bgm_draw_drag(f, 20, 60);
    expect_draw(count_inputs(frames, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN) == 1);
    expect_draw(count_inputs(frames, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_RELEASE) == 1);
    expect_draw(count_inputs(frames, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_UPDATE) >= 1);
    expect_draw(count_inputs(frames, WORM_UI_COMPOSE_INPUT_AREA_SELECTION_BEGIN) == 0);
    for (const auto& frame : frames)
        for (size_t index = 0; index < frame.get().input.compose_inputs.size(); ++index) {
            const auto& input = frame.get().input.compose_inputs[index];
            if (input.kind != WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN &&
                input.kind != WORM_UI_COMPOSE_INPUT_NOTE_PAINT_UPDATE &&
                input.kind != WORM_UI_COMPOSE_INPUT_NOTE_PAINT_RELEASE) continue;
            expect_draw(input.resource_role == wormedit::resource_role_t::bgm);
            expect_draw(input.lane_id.value == 71 && input.resource_id.value == 40 && input.paint_intent == 1);
        }
}

TEST_CASE("Draw right-drag on a BGM lane erases that lane in one stroke",
          "[frontend-state][event-harness][draw][bgm-draw]") {
    bgm_draw_fixture_t f;
    const auto from = f.point(60, 100);
    const auto to = f.point(20, 180);
    const auto frames = right_draw_script(f.harness, from.first, from.second, to.first, to.second);
    expect_draw(count_inputs(frames, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN) == 1);
    expect_draw(count_inputs(frames, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_RELEASE) == 1);
    for (const auto& frame : frames)
        for (size_t index = 0; index < frame.get().input.compose_inputs.size(); ++index) {
            const auto& input = frame.get().input.compose_inputs[index];
            if (input.kind != WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN &&
                input.kind != WORM_UI_COMPOSE_INPUT_NOTE_PAINT_UPDATE &&
                input.kind != WORM_UI_COMPOSE_INPUT_NOTE_PAINT_RELEASE) continue;
            expect_draw(input.resource_role == wormedit::resource_role_t::bgm);
            expect_draw(input.lane_id.value == 72 && input.resource_id.value == 0 && input.paint_intent == 2);
        }
}

TEST_CASE("Draw without a sound source does nothing on a BGM lane",
          "[frontend-state][event-harness][draw][bgm-draw]") {
    bgm_draw_fixture_t f;
    auto& state = worm_ui_nuklear_compose_state();
    state.pointer_capture.draw_source = {};
    f.harness.view().compose.draw_source = {};
    (void)f.harness.frame();
    const auto frames = bgm_draw_drag(f, 20, 60);
    for (const auto kind : {WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_UPDATE,
                            WORM_UI_COMPOSE_INPUT_NOTE_PAINT_RELEASE, WORM_UI_COMPOSE_INPUT_AREA_SELECTION_BEGIN,
                            WORM_UI_COMPOSE_INPUT_POINTER_CLICK, WORM_UI_COMPOSE_INPUT_RESOURCE_POINTER_PLACE})
        expect_draw(count_inputs(frames, kind) == 0);
}

TEST_CASE("Draw on a BMSON stem lane never starts a BGM stroke",
          "[frontend-state][event-harness][draw][bgm-draw][bmson-stem]") {
    bgm_draw_fixture_t f{true, true};
    const auto frames = bgm_draw_drag(f, 20, 20);
    expect_draw(count_inputs(frames, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN) == 0);
    expect_draw(count_inputs(frames, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_UPDATE) == 0);
    expect_draw(count_inputs(frames, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_RELEASE) == 0);
}

TEST_CASE("Draw on a BMSON packed column drags one BGM stroke and right-drag erases it",
          "[frontend-state][event-harness][draw][bgm-draw][bmson-stem]") {
    bgm_draw_fixture_t f{true, true};
    const auto frames = bgm_draw_drag(f, 60, 60);
    expect_draw(count_inputs(frames, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN) == 1);
    expect_draw(count_inputs(frames, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_RELEASE) == 1);
    expect_draw(count_inputs(frames, WORM_UI_COMPOSE_INPUT_BMSON_PACKED_DRAW) == 0);
    expect_draw(count_inputs(frames, WORM_UI_COMPOSE_INPUT_BMSON_STEM_POINT_CONTINUE) == 0);
    for (const auto& frame : frames)
        for (size_t index = 0; index < frame.get().input.compose_inputs.size(); ++index) {
            const auto& input = frame.get().input.compose_inputs[index];
            if (input.kind != WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN &&
                input.kind != WORM_UI_COMPOSE_INPUT_NOTE_PAINT_UPDATE &&
                input.kind != WORM_UI_COMPOSE_INPUT_NOTE_PAINT_RELEASE) continue;
            expect_draw(input.resource_role == wormedit::resource_role_t::bgm);
            expect_draw(input.lane_id.value == 72 && input.resource_id.value == 40 && input.paint_intent == 1);
        }
    const auto from = f.point(60, 100);
    const auto to = f.point(60, 180);
    const auto erase = right_draw_script(f.harness, from.first, from.second, to.first, to.second);
    expect_draw(count_inputs(erase, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN) == 1);
    const auto* begin = find_compose_input(erase, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN);
    expect_draw(begin && begin->paint_intent == 2 && begin->lane_id.value == 72 &&
                begin->resource_role == wormedit::resource_role_t::bgm);
}

TEST_CASE("Draw on a BMSON packed column with no usable sound does nothing",
          "[frontend-state][event-harness][draw][bgm-draw][bmson-stem]") {
    bgm_draw_fixture_t f{true, true};
    f.harness.view().compose.draw_source_is_stem = true;
    f.harness.view().compose.draw_source_stem_lane_id.value = 71;
    (void)f.harness.frame();
    const auto stem_source = bgm_draw_drag(f, 60, 60);
    f.harness.view().compose.draw_source_is_stem = false;
    f.harness.view().compose.draw_source_stem_lane_id.value = 0;
    worm_ui_nuklear_compose_state().pointer_capture.draw_source = {};
    f.harness.view().compose.draw_source = {};
    (void)f.harness.frame();
    const auto silent = bgm_draw_drag(f, 60, 60);
    for (const auto* frames : {&stem_source, &silent})
        for (const auto kind : {WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_UPDATE,
                                WORM_UI_COMPOSE_INPUT_NOTE_PAINT_RELEASE, WORM_UI_COMPOSE_INPUT_BMSON_PACKED_DRAW,
                                WORM_UI_COMPOSE_INPUT_AREA_SELECTION_BEGIN})
            expect_draw(count_inputs(*frames, kind) == 0);
}

namespace {

struct stem_edge_fixture_t {
    nuklear_event_harness_t harness{1280, 900};
    wormedit::ui::compose_bgm_lane_view_t lane{};
    float left{}, top{}, edge_x{};

    stem_edge_fixture_t() {
        REQUIRE(harness.ready());
        auto& state = worm_ui_nuklear_compose_state();
        state.dock_layout.layout.show(wormedit::dock_panel_t::inspector, false);
        state.dock_layout.layout.show(wormedit::dock_panel_t::sounds, false);
        state.dock_layout.layout.show(wormedit::dock_panel_t::layers, false);
        state.dock_layout.layout.show(wormedit::dock_panel_t::images, false);
        state.pointer_capture.draw_source = {};
        harness.view().project_id.value = 123;
        auto& view = harness.view().compose;
        view.visible = true;
        view.scene_available = true;
        view.bmson_tools_available = view.sounds->show_bmson_tools = true;
        view.project_id.value = 123;
        view.chart_id.value = 7;
        view.document_revision = 11;
        (void)harness.frame();
        const auto viewport = compose_canvas_viewport_for_testing();
        REQUIRE(viewport.has_value());
        left = viewport->x;
        top = viewport->y;
        view.viewport_width_pixels = viewport->width;
        view.viewport_height_pixels = viewport->height;
        edge_x = viewport->width * 0.6f + 36;
        lane = {.bounds = {edge_x - 36, 0, edge_x, viewport->height}, .source_lane_id = wormedit::object_id_t{44},
                .stem = true, .width_pixels = 36, .resize_edge_pixels = edge_x};
        view.bgm_lanes = {lane};

        (void)harness.frame();
    }
    [[nodiscard]] auto point(float x, float y) const -> std::pair<float, float> {
        return {left + x, top + y};
    }
    [[nodiscard]] auto width() const { return worm_ui_frontend_compose_bgm_lane_width(123, 7, 44); }
    void sync_lane() {
        lane.width_pixels = width();
        lane.bounds.right = lane.bounds.left + lane.width_pixels;
        lane.resize_edge_pixels = lane.bounds.right;
        edge_x = static_cast<float>(lane.resize_edge_pixels);
        harness.view().compose.bgm_lanes = {lane};
    }
    void hover(float x, float y) {
        const auto p = point(x, y);
        const auto move = mouse_motion(p.first, p.second);
        (void)harness.frame(std::span{&move, 1});
    }
    auto press(float x, float y) {
        const auto p = point(x, y);
        const std::array events{mouse_motion(p.first, p.second), mouse_button(true, p.first, p.second)};
        return harness.frame(events);
    }
    void drag_to(float x, float y) {
        const auto p = point(x, y);
        const auto move = mouse_motion(p.first, p.second);
        (void)harness.frame(std::span{&move, 1});
    }
    void release(float x, float y) {
        const auto p = point(x, y);
        const std::array events{mouse_motion(p.first, p.second), mouse_button(false, p.first, p.second)};
        (void)harness.frame(events);
        sync_lane();
    }
};

} // namespace

TEST_CASE("Stem lane edge resizes from any height with a hover highlight",
          "[frontend-state][event-harness][bmson-stem][resize]") {
    stem_edge_fixture_t f;
    auto& state = worm_ui_nuklear_compose_state();
    for (const float y : {6.0f, 300.0f, 560.0f}) {
        f.hover(f.edge_x - 40, y);
        expect_draw(state.stem_lanes.stem_lane_resize_hover_lane == 0);
        f.hover(f.edge_x, y);
        expect_draw(state.stem_lanes.stem_lane_resize_hover_lane == 44 && state.stem_lanes.stem_lane_resize_cursor_requested);
        (void)f.press(f.edge_x, y);
        f.drag_to(f.edge_x + 60, y);
        expect_draw(state.stem_lanes.stem_lane_resize.has_value() && state.stem_lanes.stem_lane_resize_hover_lane == 44);
        expect_draw(std::abs(f.width() - 96.0) < 1.0);
        f.release(f.edge_x + 60, y);
        expect_draw(!state.stem_lanes.stem_lane_resize.has_value());
        const auto resized = f.width();
        (void)f.press(f.edge_x, y);
        f.drag_to(f.edge_x - 1000, y);
        expect_draw(f.width() == 36.0);
        f.release(f.edge_x - 1000, y);
        expect_draw(resized > 36.0);
    }
    f.hover(f.edge_x - 100, 300);
    expect_draw(state.stem_lanes.stem_lane_resize_hover_lane == 0);
}

TEST_CASE("Stem lane edge band leaves stem point presses inside the lane alone",
          "[frontend-state][event-harness][bmson-stem][resize]") {
    stem_edge_fixture_t f;
    auto& state = worm_ui_nuklear_compose_state();
    f.harness.view().compose.note_paint_mode_active = true;
    (void)f.harness.frame();
    const auto from = f.point(f.edge_x - 12, 300);
    const std::array down{mouse_motion(from.first, from.second), mouse_button(true, from.first, from.second)};
    const std::array up{mouse_motion(from.first, from.second), mouse_button(false, from.first, from.second)};
    const std::vector<workspace_action_snapshot_t> frames{f.harness.frame(down), f.harness.frame(up)};
    expect_draw(!state.stem_lanes.stem_lane_resize.has_value());
    expect_draw(count_inputs(frames, WORM_UI_COMPOSE_INPUT_BMSON_STEM_POINT_CONTINUE) == 1);
    expect_draw(f.width() == 36.0);
}

TEST_CASE("Stem lane edge double click resets the width at any height",
          "[frontend-state][event-harness][bmson-stem][resize]") {
    stem_edge_fixture_t f;
    (void)f.press(f.edge_x, 300);
    f.drag_to(f.edge_x + 80, 300);
    f.release(f.edge_x + 80, 300);
    expect_draw(f.width() > 100.0);
    const auto p = f.point(f.edge_x, 420);
    auto down = mouse_button(true, p.first, p.second);
    auto up = mouse_button(false, p.first, p.second);
    down.button.clicks = 2;
    up.button.clicks = 2;
    const std::array events{mouse_motion(p.first, p.second), down, up};
    (void)f.harness.frame(events);
    expect_draw(f.width() == 36.0);
}

TEST_CASE("Backquote shortcuts invoke the registered BGM verbs without legacy inputs",
          "[frontend-state][event-harness][t424]") {
    nuklear_event_harness_t harness;
    std::string invoked;
    const auto registry = wormedit::command_registry_t::from([&](const auto& context) {
        invoked = context.command.value;
        return wormedit::dispatch_outcome_t{.value = true};
    });
    const auto press = key_event(SDL_EVENT_KEY_DOWN, SDLK_GRAVE, SDL_SCANCODE_GRAVE);
    const auto release = key_event(SDL_EVENT_KEY_UP, SDLK_GRAVE, SDL_SCANCODE_GRAVE);
    for (const auto mods : {SDL_KMOD_NONE, SDL_KMOD_SHIFT}) {
        const auto frame = harness.frame(std::span{&press, 1}, mods);
        expect_t422(frame.get().input.compose_inputs.size() == 0);
        expect_t422(route_harness_shortcut(frame.get().input.shortcuts, registry).value.status == wormedit::command_dispatch_status_t::invoked);
        expect_t422(invoked == (mods == SDL_KMOD_NONE ? "edit.move_to_bgm" : "edit.move_next_to_bgm"));
        (void)harness.frame(std::span{&release, 1});
    }
}

TEST_CASE("Native selected-note drag sends live BGM targets and can return to the playfield", "[frontend-state][event-harness][move][bgm-move]") {
    move_event_fixture_t fixture{true};
    auto& view = fixture.harness.view().compose;
    const auto viewport = compose_canvas_viewport_for_testing();
    expect_lane_key(viewport.has_value());
    const auto bgm_x = static_cast<double>(view.viewport_width_pixels) * .75;
    std::array<wormedit::ui::compose_bgm_lane_view_t, 1> lanes{{{.bounds = {bgm_x, 0, bgm_x + 36, view.viewport_height_pixels},
        .source_lane_id = wormedit::object_id_t{71}}}};
    view.bgm_lanes.assign(lanes.begin(), lanes.end());

    view.playable_field_right_pixels = bgm_x;
    (void)fixture.harness.frame();
    (void)fixture.start();
    const auto screen_x = viewport->x + static_cast<float>((bgm_x + 18) * viewport->width / view.viewport_width_pixels);
    const std::array over{mouse_motion(screen_x, 460)};
    const auto entered = fixture.harness.frame(over);
    const auto& input = move_event_input(entered, WORM_UI_COMPOSE_INPUT_NOTE_MOVE_UPDATE);
    INFO("BGM input " << input.note_move_to_bgm << " lane " << input.lane_id.value << " x " << input.x_pixels << " BGM " << bgm_x << " fieldright " << view.playable_field_right_pixels);
    expect_lane_key(input.note_move_to_bgm && input.lane_id.value == 71);
    const auto returned = fixture.move(440);
    expect_lane_key(!move_event_input(returned, WORM_UI_COMPOSE_INPUT_NOTE_MOVE_UPDATE).note_move_to_bgm);
    (void)fixture.harness.frame(over);
    const std::array up{mouse_button(false, screen_x, 460)};
    const auto released = fixture.harness.frame(up);
    expect_lane_key(move_event_input(released, WORM_UI_COMPOSE_INPUT_NOTE_MOVE_RELEASE).note_move_to_bgm);
    expect_lane_key(!worm_ui_nuklear_compose_state().note_move.note_move_active);
}

TEST_CASE("BGM displacement status reports the affected notes during a drag", "[frontend-state][event-harness][move][bgm-move]") {
    move_event_fixture_t fixture;
    fixture.harness.view().compose.move_to_bgm_count = 2;
    (void)fixture.harness.frame();
    expect_lane_key(fixture.harness.drawn_text().find("2 notes will move to BGM") != std::string::npos);
}

TEST_CASE("Combined primary clicks toggle matching sounds twice without editing", "[frontend-state][event-harness][select-same-sound]") {
    const bool visible = GENERATE(true, false);
    t422_fixture_t fixture{t422_song()};
    fixture.interaction->clear_object_selection();
    fixture.project();
    const auto center = t422_note_screen_center(fixture, 101);
    REQUIRE(center);
    const auto primary = wormedit::test::primary_modifier;
    const auto modifiers = static_cast<SDL_Keymod>(primary | (visible ? SDL_KMOD_SHIFT : SDL_KMOD_ALT));
    const auto kind = visible ? WORM_UI_COMPOSE_INPUT_SELECT_SAME_SOUND_VISIBLE : WORM_UI_COMPOSE_INPUT_SELECT_SAME_SOUND_CHART;
    const auto before = t422_native_bytes(fixture.history.document);
    for (int repeat = 0; repeat < 2; ++repeat) {
        const auto [x, y] = *center;
        const std::array down{mouse_motion(x, y), mouse_button(true, x, y)};
        const auto pressed = fixture.harness.frame(down, modifiers);
        for (std::size_t i = 0; i < pressed.get().input.compose_inputs.size(); ++i)
            expect_t422(pressed.get().input.compose_inputs[i].kind == kind);
        (void)fixture.dispatch(pressed);
        const std::array up{mouse_button(false, x, y)};
        const auto released = fixture.harness.frame(up, modifiers);
        for (std::size_t i = 0; i < released.get().input.compose_inputs.size(); ++i)
            expect_t422(released.get().input.compose_inputs[i].kind == kind);
        (void)fixture.dispatch(released);
        expect_t422(repeat == 0 ? !fixture.interaction->selected_note_ids().empty() : fixture.interaction->selected_note_ids().empty());
        expect_t422(t422_native_bytes(fixture.history.document) == before);
        fixture.project();
    }
    expect_t422(!undo_document_command(fixture.history));
}

TEST_CASE("Same sound hover travels with the remappable add shortcut", "[frontend-state][event-harness][select-same-sound]") {
    move_event_fixture_t fixture;
    const std::array motion{mouse_motion(300, 400)};
    const auto hovered = fixture.harness.frame(motion);
    expect_lane_key(hovered.get().compose.resource.sound_hover_object_id.value == 101);
    const auto press = key_event(SDL_EVENT_KEY_DOWN, SDLK_A, SDL_SCANCODE_A);
    const auto modifiers = static_cast<SDL_Keymod>(wormedit::test::primary_modifier | SDL_KMOD_SHIFT);
    const auto frame = fixture.harness.frame(std::span{&press, 1}, modifiers);
    expect_lane_key(frame.get().compose.resource.sound_hover_object_id.value == 101);
    expect_lane_key(frame.get().input.shortcuts.events.size() == 1);
    expect_lane_key(frame.get().input.shortcuts.events[0].hid_usage == static_cast<wormedit::shortcut_key_t>(static_cast<std::uint16_t>(wormedit::shortcut_key_t::a)));
}

TEST_CASE("Same sound combined clicks route BGM markers and stem cut sources", "[frontend-state][event-harness][select-same-sound][bmson]") {
    const bool cut = GENERATE(true, false);
    move_event_fixture_t fixture{true};
    auto& view = fixture.harness.view().compose;
    const auto x = fixture.notes[0].bounds.left + 200;
    const auto y = fixture.notes[0].bounds.top;
    wormedit::ui::compose_bgm_lane_view_t lane{.bounds = {x - 15, 0, x + 15, view.viewport_height_pixels}, .source_lane_id = wormedit::object_id_t{90}, .stem = true};
    wormedit::ui::compose_bgm_event_view_t marker{.bounds = {x - 10, y - 5, x + 10, y + 5}, .event_id = wormedit::object_id_t{201}, .source_lane_id = wormedit::object_id_t{90}};
    wormedit::ui::compose_stem_cut_view_t point{.y_pixels = y, .bgm_lane_id = wormedit::object_id_t{90}, .object_is_note = true, .object_id = wormedit::object_id_t{101}};
    view.bgm_lanes = {lane};

    view.bgm_events = cut ? std::vector<wormedit::ui::compose_bgm_event_view_t>{} : std::vector{marker};

    view.stem_cuts = cut ? std::vector{point} : std::vector<wormedit::ui::compose_stem_cut_view_t>{};

    view.bmson_tools_available = view.sounds->show_bmson_tools = true;
    (void)fixture.harness.frame();
    const auto viewport = compose_canvas_viewport_for_testing();
    REQUIRE(viewport);
    const auto screen_x = viewport->x + static_cast<float>(x * viewport->width / view.viewport_width_pixels);
    const auto screen_y = viewport->y + static_cast<float>(y * viewport->height / view.viewport_height_pixels);
    const auto modifiers = static_cast<SDL_Keymod>(wormedit::test::primary_modifier | SDL_KMOD_ALT);
    const std::array down{mouse_motion(screen_x, screen_y), mouse_button(true, screen_x, screen_y)};
    const auto pressed = fixture.harness.frame(down, modifiers);
    const std::array up{mouse_button(false, screen_x, screen_y)};
    const auto released = fixture.harness.frame(up, modifiers);
    bool found{};
    for (const auto* frame : {&pressed, &released}) {
        for (std::size_t i = 0; i < frame->get().input.compose_inputs.size(); ++i) {
            const auto& input = frame->get().input.compose_inputs[i];
            expect_lane_key(input.kind == WORM_UI_COMPOSE_INPUT_SELECT_SAME_SOUND_CHART);
            expect_lane_key(input.object_id.value == (cut ? 101 : 201));
            found = true;
        }
    }
    expect_lane_key(found);
}

TEST_CASE("Same sound add shortcut keeps selection and Sounds dock fallbacks", "[frontend-state][event-harness][select-same-sound]") {
    auto song = t422_song();
    song.audio_assets.push_back({.id = asset_id_t{2}, .source_path = "snare.wav"});
    song.resources.push_back({.id = resource_id_t{2}, .name = "snare", .asset = asset_id_t{2}, .roles = {resource_role_t::sample}});
    song.charts[0].measures[0].notes[0].sound = resource_id_t{2};
    t422_fixture_t fixture{std::move(song)};
    auto& ui = worm_ui_nuklear_compose_state();
    ui.dock_layout.layout.show(wormedit::dock_panel_t::sounds, true);
    const std::array rows{wormedit::ui::compose_keysound_row_view_t{.resource_id = wormedit::resource_id_t{1}, .slot = "01", .name = "kick"},
        wormedit::ui::compose_keysound_row_view_t{.resource_id = wormedit::resource_id_t{2}, .slot = "02", .name = "snare"}};
    const std::array<std::uint64_t, 2> resources{1, 2};
    auto& view = fixture.harness.view().compose;
    view.sounds->keysounds_available = true;
    view.sounds->keysounds.assign(std::begin(rows), std::end(rows));
    view.sounds->keysounds.resize(view.sounds->keysound_total_count = rows.size());
    view.sounds->keysound_all_resource_ids.assign(resources.begin(), resources.end());
    view.sounds->keysound_listed_resource_ids = view.sounds->keysound_all_resource_ids;
    (void)fixture.harness.frame();
    ui.sounds->catalog.keysound_selection.selected = {2};
    ui.sounds->catalog.keysound_selection.primary = 2;
    expect_lane_key(ui.sounds->dock.sound_list_valid);
    const std::array motion{mouse_motion(ui.sounds->dock.sound_list_x + ui.sounds->dock.sound_list_width / 2,
        ui.sounds->dock.sound_list_y + ui.sounds->dock.sound_list_height / 2)};
    (void)fixture.harness.frame(motion);
    const auto press = key_event(SDL_EVENT_KEY_DOWN, SDLK_A, SDL_SCANCODE_A);
    const auto modifiers = static_cast<SDL_Keymod>(wormedit::test::primary_modifier | SDL_KMOD_SHIFT);
    const auto frame = fixture.harness.frame(std::span{&press, 1}, modifiers);
    expect_lane_key(frame.get().input.shortcuts.events.size() == 1);
    expect_lane_key(frame.get().compose.resource.sound_hover_object_id.value == 0);
    wormedit::ui::keysound_dock_request_t dock{};
    worm_ui_frontend_keysound_dock_request(&dock);
    expect_lane_key(dock.selected_resource_ids.size() == 1 && dock.selected_resource_ids[0].value == 2);
    fixture.application.project.sound_selection.sound_selection_chart = chart_id_t{frame.get().stamp.chart_id.value};
    fixture.application.project.sound_selection.sound_selection_revision = frame.get().stamp.document_revision;
    fixture.application.project.sound_selection.sound_selection_dock = {resource_id_t{dock.selected_resource_ids[0]}};
    fixture.interaction->set_selected_notes({object_id_t{101}});
    const auto& chart = fixture.history.document.charts[0];
    auto keys = compose_sound_selection_keys(fixture.history.document, chart, *fixture.interaction, fixture.application);
    expect_lane_key(keys.size() == 1 && keys[0].value == 1);
    fixture.interaction->clear_object_selection();
    keys = compose_sound_selection_keys(fixture.history.document, chart, *fixture.interaction, fixture.application);
    expect_lane_key(keys.size() == 1 && keys[0].value == 2);
}

TEST_CASE("Mixed move conflict status describes the whole selection", "[frontend-state][event-harness][mixed-move]") {
    move_event_fixture_t fixture;
    fixture.harness.view().compose.move_conflict_count = 1;
    fixture.harness.view().compose.selected_bgm_event_count = 1;
    (void)fixture.harness.frame();
    expect_lane_key(fixture.harness.drawn_text().find("Selected objects cannot move here") != std::string::npos);
}

TEST_CASE("Idle Compose hint names BGM movement for the active chart family",
          "[frontend-state][event-harness][status-hint]") {
    const auto bms = GENERATE(false, true);
    const auto bmson = GENERATE(false, true);
    if (bms && bmson) return;
    nuklear_event_harness_t harness{1280, 900};
    auto& view = harness.view().compose;
    view.bms_measure_labels = bms;
    view.bmson_tools_available = view.sounds->show_bmson_tools = bmson;
    (void)harness.frame();
    const auto text = harness.drawn_text();
    const auto expected = bms ? "drag BMS BGM to move"
        : bmson ? "drag BMSON BGM to move" : "drag BGM to move";
    CHECK(text.find(expected) != std::string::npos);
}

TEST_CASE("Compose move and paste hints keep priority over the idle BGM hint",
          "[frontend-state][event-harness][status-hint]") {
    const auto priority = GENERATE(0, 1, 2);
    nuklear_event_harness_t harness{1280, 900};
    auto& view = harness.view().compose;
    view.bms_measure_labels = true;
    view.paste_active = true;
    view.paste_valid = true;
    if (priority == 0) view.move_to_bgm_count = 2;
    if (priority == 1) {
        view.move_conflict_count = 1;
        view.selected_bgm_event_count = 1;
    }
    (void)harness.frame();
    const auto text = harness.drawn_text();
    const auto expected = priority == 0 ? "2 notes will move to BGM"
        : priority == 1 ? "Selected objects cannot move here"
                        : "Paste preview · click or Enter commits · Esc cancels";
    CHECK(text.find(expected) != std::string::npos);
}

TEST_CASE("Real Shift Space events route to the selection loop command", "[frontend-state][event-harness][loop-selection]") {
    nuklear_event_harness_t harness;
    REQUIRE(harness.ready());
    unsigned calls{};
    const auto registry = wormedit::command_registry_t::from([&](const auto& context) {
        ++calls;
        check_layer_menu(context.command == wormedit::command_id_t{"transport.loop_selection"});
        return wormedit::dispatch_outcome_t{.value = true};
    });
    (void)harness.frame();
    const std::array keys{key_event(SDL_EVENT_KEY_DOWN, SDLK_SPACE, SDL_SCANCODE_SPACE)};
    const auto action = harness.frame(keys, SDL_KMOD_SHIFT);
    check_layer_menu(action.get().input.compose_inputs.size() == 0);
    check_layer_menu(route_harness_shortcut(action.get().input.shortcuts, registry).value.status == wormedit::command_dispatch_status_t::invoked);
    check_layer_menu(calls == 1);
}

TEST_CASE("Stem lane resize retains width while projected geometry updates on every held frame", "[frontend-state][event-harness][bmson-stem][resize]") {
    stem_edge_fixture_t f;
    const auto start=f.edge_x;
    (void)f.press(start,300);
    for (const auto distance : {20.0f,40.0f,80.0f}) {
        f.drag_to(start+distance,300);
        f.sync_lane();
        (void)f.harness.frame();
        expect_draw(std::abs(f.width()-(36+distance))<1);
        expect_draw(worm_ui_nuklear_compose_state().stem_lanes.stem_lane_resize.has_value());
    }
    f.release(start+80,300);
    for (int i=0;i<3;++i) { f.sync_lane(); (void)f.harness.frame(); }
    expect_draw(std::abs(f.width()-116)<1);
    expect_draw(!worm_ui_nuklear_compose_state().stem_lanes.stem_lane_resize.has_value());
}

TEST_CASE("Compose reports the canvas width left uncovered by side docks",
          "[frontend-state][event-harness][scratchpad-specialstyle]") {
    nuklear_event_harness_t harness{1600, 900};
    section_import_require(harness.ready());
    auto& state = worm_ui_nuklear_compose_state();
    state.dock_layout.layout.show(wormedit::dock_panel_t::inspector, true);
    auto covered = harness.frame();
    expect_draw(covered.get().input.compose_input_editor_right_pixels > 0);
    expect_draw(covered.get().input.compose_input_editor_right_pixels <
                covered.get().input.compose_input_viewport_width_pixels);
    state.dock_layout.layout.show(wormedit::dock_panel_t::inspector, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::sounds, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::layers, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::images, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::measures, false);
    const auto open = harness.frame();
    expect_draw(open.get().input.compose_input_editor_right_pixels > covered.get().input.compose_input_editor_right_pixels);
    expect_draw(open.get().input.compose_input_editor_right_pixels <= open.get().input.compose_input_viewport_width_pixels);
}

TEST_CASE("SpecialStyle rightmost note remains pickable with side docks open",
          "[frontend-state][event-harness][scratchpad-specialstyle]") {
    auto song = t422_song();
    auto profile = make_osu_mania_profile(16, true);
    section_import_require(profile.has_value());
    song.charts.front().lane_layouts.front().layout = profile->layout;
    song.charts.front().input_profile = profile->input;
    song.charts.front().measures.front().notes[1].lane = lane_id_t{16};
    t422_fixture_t fixture{std::move(song)};
    fixture.interaction->clear_object_selection();
    auto& ui = worm_ui_nuklear_compose_state();
    ui.dock_layout.layout.show(wormedit::dock_panel_t::inspector, true);
    ui.dock_layout.layout.show(wormedit::dock_panel_t::sounds, true);
    for (int frame = 0; frame < 3; ++frame) {
        fixture.project();
        (void)fixture.dispatch(fixture.harness.frame());
    }
    fixture.project();
    const auto center = t422_note_screen_center(fixture, 101);
    section_import_require(center.has_value());
    for (const auto& frame : click_at(fixture.harness, center->first, center->second))
        (void)fixture.dispatch(frame);
    expect_draw(fixture.interaction->selected_note_ids() == std::vector{object_id_t{101}});
}

TEST_CASE("BGM header mute and solo buttons capture press and release over canvas tools",
          "[frontend-state][event-harness][bgm-mix]") {
    const auto solo = GENERATE(false, true);
    const auto stem = GENERATE(false, true);
    nuklear_event_harness_t harness{1600, 900};
    section_import_require(harness.ready());
    auto& view = harness.view().compose;
    wormedit::ui::compose_bgm_lane_view_t lane{};
    lane.bounds = {300, 0, 372, view.viewport_height_pixels};
    lane.source_lane_id = wormedit::object_id_t{77};
    lane.stem = stem;
    lane.filename = stem ? "音楽stem.wav" : "";
    view.bgm_lanes = {lane};

    view.bgm_mix_available = true;
    view.note_paint_mode_active = true;
    (void)harness.frame();
    const auto viewport = compose_canvas_viewport_for_testing();
    section_import_require(viewport.has_value());
    const auto rect = compose_bgm_mix_button_rect(lane, view,
        nk_rect(viewport->x, viewport->y, viewport->width, viewport->height), solo);
    const auto frames = click_at(harness, rect.x + rect.w / 2, rect.y + rect.h / 2);
    const auto* input = find_compose_input(frames,
        solo ? WORM_UI_COMPOSE_INPUT_BGM_SOLO : WORM_UI_COMPOSE_INPUT_BGM_MUTE);
    section_import_require(input != nullptr);
    expect_draw(input->lane_id.value == 77);
    expect_draw(frames.front().get().input.compose_inputs.size() == 1);
    expect_draw(frames.back().get().input.compose_inputs.size() == 0);
    expect_draw(!worm_ui_nuklear_compose_state().stem_lanes.bgm_mix_pointer_active);
    view.bgm_mix_available = false;
    const auto disabled = click_at(harness, rect.x + rect.w / 2, rect.y + rect.h / 2);
    expect_draw(disabled.front().get().input.compose_inputs.size() == 0);
    expect_draw(disabled.back().get().input.compose_inputs.size() == 0);
}

TEST_CASE("BGM pointer targets use closed head bounds and last nonghost priority",
          "[frontend-state][bgm-geometry]") {
    std::array events{
        wormedit::ui::compose_bgm_event_view_t{.bounds = {20, 100, 60, 400}, .event_id = wormedit::object_id_t{1},
            .has_tail = true, .head_top_pixels = 190, .head_bottom_pixels = 206},
        wormedit::ui::compose_bgm_event_view_t{.bounds = {20, 100, 60, 400}, .event_id = wormedit::object_id_t{2},
            .has_tail = true, .head_top_pixels = 190, .head_bottom_pixels = 206}};
    wormedit::ui::compose_view_t view{};
    view.bgm_events.assign(events.begin(), events.end());

    for (const auto x : {20.0, 60.0})
        for (const auto y : {190.0, 206.0}) expect_draw(compose_bgm_event_at(&view, x, y) == 2);
    expect_draw(compose_bgm_event_at(&view, 40, 300) == 0);
    expect_draw(compose_bgm_event_at(&view, 19.999, 198) == 0);
    expect_draw(compose_bgm_event_at(&view, 60.001, 198) == 0);
    expect_draw(compose_bgm_event_at(&view, 40, 189.999) == 0);
    expect_draw(compose_bgm_event_at(&view, 40, 206.001) == 0);
    view.bgm_events.back().proposal_ghost = true;
    expect_draw(compose_bgm_event_at(&view, 40, 198) == 1);
    view.bgm_events.front().has_tail = false;
    expect_draw(compose_bgm_event_at(&view, 40, 300) == 1);
    expect_draw(compose_bgm_event_at(&view, std::numeric_limits<double>::quiet_NaN(), 198) == 0);
    expect_draw(compose_bgm_event_at(&view, 40, std::numeric_limits<double>::infinity()) == 0);
    expect_draw(compose_bgm_event_at(nullptr, 40, 198) == 0);
}

TEST_CASE("Double-clicking a BGM stem head arms it outside the playable field",
          "[frontend-state][event-harness][scratchpad-stem-arm]") {
    const auto kind = GENERATE(0, 1, 2, 3);
    bgm_draw_fixture_t fixture{true, true};
    auto& view = fixture.harness.view().compose;
    view.note_paint_mode_active = false;
    view.playable_field_right_pixels = fixture.lane_x;
    wormedit::ui::compose_bgm_event_view_t event{};
    event.bounds = {fixture.lane_x + 2, 100, fixture.lane_x + 38, 400};
    event.head_top_pixels = 190;
    event.head_bottom_pixels = 206;
    event.has_tail = true;
    event.event_id = wormedit::object_id_t{73};
    event.source_lane_id = wormedit::object_id_t{71};
    event.has_sound = true;
    event.sound_id = wormedit::resource_id_t{40};
    event.armable_stem = kind != 1;
    event.proposal_ghost = kind == 2;
    view.bgm_events = {event};

    (void)fixture.harness.frame();
    const auto [x, y] = fixture.point(20, kind == 3 ? 300 : 198);
    (void)click_at(fixture.harness, x, y);
    const auto clicks = click_at(fixture.harness, x, y, true);
    const auto* source = find_compose_input(clicks, WORM_UI_COMPOSE_INPUT_DRAW_SOURCE);
    expect_draw((source != nullptr) == (kind == 0));
    expect_draw(!find_compose_input(clicks, WORM_UI_COMPOSE_INPUT_NOTE_DOUBLE_CLICK));
    if (source) expect_draw(source->resource_id.value == 40);
}

TEST_CASE("Production Shift BGM slice click keeps its restart meaning", "[frontend-state][event-harness][pointer-chords]") {
    bgm_draw_fixture_t f{true, true};
    auto& v = f.harness.view().compose;
    v.note_paint_mode_active = false;
    v.playable_field_right_pixels = f.lane_x;
    wormedit::ui::compose_bgm_event_view_t event{};
    event.bounds = {f.lane_x + 2, 190, f.lane_x + 38, 206};
    event.head_top_pixels = 190; event.head_bottom_pixels = 206;
    event.event_id = wormedit::object_id_t{73}; event.source_lane_id = wormedit::object_id_t{71}; event.bmson_slice = true;
    v.bgm_events = {event};
    (void)f.harness.frame();
    const auto [x, y] = f.point(20, 198);
    const std::array press{mouse_motion(x, y), mouse_button(true, x, y)};
    (void)f.harness.frame(press, SDL_KMOD_SHIFT);
    const auto up = mouse_button(false, x, y);
    const auto frame = f.harness.frame(std::span{&up, 1}, SDL_KMOD_SHIFT);
    expect_t422(frame.get().input.compose_inputs.size() == 1);
    expect_t422(frame.get().input.compose_inputs[0].kind == WORM_UI_COMPOSE_INPUT_BMSON_RESTART_TOGGLE);
}

TEST_CASE("Production Alt BGM press cannot acquire a playable pointer hold",
          "[frontend-state][event-harness][pointer-chords]") {
    bgm_draw_fixture_t f{true, true};
    auto& v = f.harness.view().compose;
    v.note_paint_mode_active = false; v.playable_field_right_pixels = f.lane_x;
    wormedit::ui::compose_bgm_event_view_t event{};
    event.bounds = {f.lane_x + 2, 190, f.lane_x + 38, 206};
    event.head_top_pixels = 190; event.head_bottom_pixels = 206;
    event.event_id = wormedit::object_id_t{73}; event.source_lane_id = wormedit::object_id_t{71}; event.bmson_slice = true;
    v.bgm_events = {event};
    (void)f.harness.frame();
    const auto [x, y] = f.point(20, 198);
    const std::array press{mouse_motion(x, y), mouse_button(true, x, y)};
    const auto begin = f.harness.frame(press, SDL_KMOD_ALT);
    expect_t422(begin.get().input.compose_inputs.size() == 0);
    expect_t422(!worm_ui_nuklear_compose_state().pointer_capture.pointer_hold_begin_pending);
    expect_t422(!worm_ui_nuklear_compose_state().pointer_capture.pointer_hold_active);
    const auto up = mouse_button(false, x, y);
    const auto release = f.harness.frame(std::span{&up, 1}, SDL_KMOD_ALT);
    expect_t422(release.get().input.compose_inputs.size() == 1);
    expect_t422(release.get().input.compose_inputs[0].kind == WORM_UI_COMPOSE_INPUT_BGM_EVENT_CLICK);
}
