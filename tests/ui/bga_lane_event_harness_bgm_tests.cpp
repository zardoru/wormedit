#include "bga_lane_event_harness_fixture.h"
#include "nuklear_event_harness.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <iterator>
#include <ranges>
#include <span>

using namespace wormedit::test::bga_lane;
using wormedit::test::mouse_button;
using wormedit::test::mouse_motion;

TEST_CASE("dragging a selected note onto the BGM area moves it to a BGM lane instead of canceling",
          "[frontend-state][event-harness][note-to-bgm]") {
    stem_lane_fixture_t f;
    auto& view = f.harness.view().compose;
    view.note_paint_mode_active = false;
    wormedit::ui::compose_note_view_t note{.bounds = {200, 296, 260, 304}, .note_id = {77}, .lane_id = {3}, .selected = true};
    view.note_endpoints = {note};
    (void)f.harness.frame();
    const auto from = f.at(230, 300);
    const auto to = f.at(662, 300);
    const std::array down{mouse_motion(from.first, from.second), mouse_button(true, from.first, from.second)};
    (void)f.harness.frame(down);
    const std::array drag{mouse_motion(to.first, to.second)};
    const auto dragging = f.harness.frame(drag);
    CHECK(any_input_of({dragging, dragging}, WORM_UI_COMPOSE_INPUT_NOTE_MOVE_UPDATE));
    const std::array up{mouse_motion(to.first, to.second), mouse_button(false, to.first, to.second)};
    const auto released = f.harness.frame(up);
    const auto& inputs = released.get();
    const auto drop = std::ranges::find_if(std::span(inputs.input.compose_inputs),
        [](const auto& input) { return input.kind == WORM_UI_COMPOSE_INPUT_NOTE_MOVE_RELEASE; });
    REQUIRE(drop != std::span(inputs.input.compose_inputs).end());
    CHECK((drop->lane_id.value == 45 && drop->note_move_to_bgm));
    CHECK_FALSE(any_input_of({released, released}, WORM_UI_COMPOSE_INPUT_CANCEL_GESTURE));
}

TEST_CASE("dragging a selected BGM marker onto a playfield lane asks to move it into that lane",
          "[frontend-state][event-harness][bgm-to-lane]") {
    stem_lane_fixture_t f;
    auto& view = f.harness.view().compose;
    view.note_paint_mode_active = false;
    wormedit::ui::compose_lane_view_t lane{.bounds = {100, 0, 150, 600}, .lane_id = {3}};
    view.lanes = {lane};
    f.marker.selected = true;
    view.bgm_events = {f.marker};
    view.selected_bgm_event_id.value = 501;
    (void)f.harness.frame();
    const auto from = f.at(622, 28);
    const auto to = f.at(125, 300);
    const std::array down{mouse_motion(from.first, from.second), mouse_button(true, from.first, from.second)};
    (void)f.harness.frame(down);
    const std::array drag{mouse_motion(to.first, to.second)};
    (void)f.harness.frame(drag);
    const std::array up{mouse_motion(to.first, to.second), mouse_button(false, to.first, to.second)};
    const auto released = f.harness.frame(up);
    const auto& inputs = released.get();
    const auto drop = std::ranges::find_if(std::span(inputs.input.compose_inputs),
        [](const auto& input) { return input.kind == WORM_UI_COMPOSE_INPUT_BGM_MOVE_TO_LANE; });
    REQUIRE(drop != std::span(inputs.input.compose_inputs).end());
    CHECK(drop->lane_id.value == 3);
    CHECK(drop->object_id.value == 501);
}

TEST_CASE("Shift lane key routes successive assignment with BGM selected",
          "[frontend-state][event-harness][bgm-to-lane]") {
    nuklear_event_harness_t harness{1280, 800};
    REQUIRE(harness.ready());
    auto& view = harness.view().compose;
    const wormedit::ui::compose_lane_key_binding_t binding{.scancode = SDL_SCANCODE_1, .lane_id = {3}};
    view.lane_key_bindings = {binding};
    view.lane_key_bindings.resize(1);
    view.selected_bgm_event_count = 1;
    (void)harness.frame();
    SDL_Event press{};
    press.type = SDL_EVENT_KEY_DOWN;
    press.key.type = SDL_EVENT_KEY_DOWN;
    press.key.key = SDLK_1;
    press.key.scancode = SDL_SCANCODE_1;
    press.key.down = true;
    const auto shifted = harness.frame(std::span{&press, 1}, SDL_KMOD_SHIFT);
    REQUIRE(shifted.get().input.compose_inputs.size() == 1);
    CHECK(shifted.get().input.compose_inputs[0].kind == WORM_UI_COMPOSE_INPUT_LANE_KEY_PRESS);
    CHECK(shifted.get().input.compose_inputs[0].successive);
    CHECK(shifted.get().input.compose_inputs[0].lane_id.value == 3);
}

TEST_CASE("Mixed selection starts a BGM drag without a singular inspector event",
          "[frontend-state][event-harness][mixed-move]") {
    stem_lane_fixture_t f;
    auto& view = f.harness.view().compose;
    view.note_paint_mode_active = false;
    f.marker.selected = true;
    view.bgm_events = {f.marker};
    view.selected_bgm_event_id.value = 0;
    view.selected_bgm_event_count = 2;
    (void)f.harness.frame();
    const auto from = f.at(622, 28);
    const auto to = f.at(622, 128);
    const std::array down{mouse_motion(from.first, from.second), mouse_button(true, from.first, from.second)};
    (void)f.harness.frame(down);
    const std::array drag{mouse_motion(to.first, to.second)};
    const auto moving = f.harness.frame(drag);
    check_bga(has_input({moving, moving}, WORM_UI_COMPOSE_INPUT_BMSON_BGM_MOVE_BEGIN, 501));
    const std::array up{mouse_motion(to.first, to.second), mouse_button(false, to.first, to.second)};
    const auto released = f.harness.frame(up);
    check_bga(has_input({released, released}, WORM_UI_COMPOSE_INPUT_BMSON_BGM_MOVE_RELEASE, 501));
    check_bga(!any_input_of({released, released}, WORM_UI_COMPOSE_INPUT_BGM_EVENT_CLICK));
}

TEST_CASE("Single ordinary BGM drag sends the destination source lane through release",
          "[frontend-state][event-harness][single-bgm-move]") {
    stem_lane_fixture_t f;
    auto& view = f.harness.view().compose;
    view.note_paint_mode_active = false;
    f.marker.selected = true;
    view.bgm_events = {f.marker};
    f.marker.bmson_slice = false;
    view.bgm_events = {f.marker};
    f.lanes[0].stem = false;
    view.bgm_lanes.assign(std::begin(f.lanes), std::end(f.lanes));
    view.selected_bgm_event_id.value = 501;
    view.selected_bgm_event_count = 1;
    (void)f.harness.frame();
    const auto from = f.at(622, 28);
    const auto to = f.at(662, 128);
    const std::array down{mouse_motion(from.first, from.second), mouse_button(true, from.first, from.second)};
    (void)f.harness.frame(down);
    const std::array drag{mouse_motion(to.first, to.second)};
    const auto moving = f.harness.frame(drag);
    check_bga(has_input({moving, moving}, WORM_UI_COMPOSE_INPUT_BMSON_BGM_MOVE_BEGIN, 501));
    const std::array up{mouse_motion(to.first, to.second), mouse_button(false, to.first, to.second)};
    const auto released = f.harness.frame(up);
    const auto& output = released.get();
    const auto inputs = std::span(output.input.compose_inputs);
    const auto found = std::ranges::find_if(inputs, [](const auto& input) {
        return input.kind == WORM_UI_COMPOSE_INPUT_BMSON_BGM_MOVE_RELEASE;
    });
    REQUIRE(found != inputs.end());
    check_bga(found->object_id.value == 501 && found->lane_id.value == 45);
    check_bga(!any_input_of({released, released}, WORM_UI_COMPOSE_INPUT_BGM_EVENT_CLICK));
}
