#include "nuklear_event_steps.h"
#include "nuklear_event_harness.h"
#include "ui/nuklear/resources/sound_import_runtime.h"
#include <wormedit/core/command_registry.h>
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <array>
#include <cstdio>
#include <source_location>
#include <string>
#include <string_view>
#include <utility>

namespace wormedit::test {

auto key_event(SDL_EventType type, SDL_Keycode key, SDL_Scancode scancode, bool repeat)
    -> SDL_Event {
    SDL_Event event{};
    event.type = type;
    event.key.type = type;
    event.key.windowID = 0;
    event.key.key = key;
    event.key.scancode = scancode;
    event.key.down = type == SDL_EVENT_KEY_DOWN;
    event.key.repeat = repeat;
    return event;
}

void expect_lane_key(bool value, std::source_location source) {
    INFO("Lane key expectation at " << source.line());
    REQUIRE(value);
}

auto ctrl_space_frame(nuklear_event_harness_t& harness, bool down, bool repeat)
    -> workspace_action_snapshot_t {
    const auto event = key_event(down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP,
                                 SDLK_SPACE, SDL_SCANCODE_SPACE, repeat);
    return harness.frame(std::span{&event, 1}, SDL_KMOD_CTRL);
}

auto right_click_at(nuklear_event_harness_t& harness, float x, float y)
    -> std::vector<workspace_action_snapshot_t> {
    auto down = mouse_button(true, x, y);
    auto up = mouse_button(false, x, y);
    down.button.button = SDL_BUTTON_RIGHT;
    up.button.button = SDL_BUTTON_RIGHT;
    std::array<event_step_t, 2> script{};
    script[0].events = {mouse_motion(x, y), down};
    script[1].events = {mouse_motion(x, y), up};
    return harness.run_script(script);
}

void check_layer_menu(bool condition) { CHECK(condition); }

void hover_at(nuklear_event_harness_t& harness, float x, float y) {
    const std::array events{mouse_motion(x, y)};
    (void)harness.frame(events);
}

void check_tooltip_text(const nuklear_event_harness_t& harness, const char* text) {
    INFO(harness.drawn_text());
    CHECK(harness.drawn_text().find(text) != std::string::npos);
}

void check_no_tooltip_text(const nuklear_event_harness_t& harness, const char* text) {
    CHECK(harness.drawn_text().find(text) == std::string::npos);
}

auto find_compose_input(const std::vector<workspace_action_snapshot_t>& frames,
                        WormUiComposeInputKind kind) -> const wormedit::ui::compose_input_action_t* {
    for (const auto& frame : frames)
        for (size_t index = 0; index < frame.get().input.compose_inputs.size(); ++index)
            if (frame.get().input.compose_inputs[index].kind == kind)
                return &frame.get().input.compose_inputs[index];
    return nullptr;
}

void stage_grouped_import(nuklear_event_harness_t& harness) {
    const std::array<wormedit::ui::sound_import_item_t, 3> items{{
        {"/tmp/kick01.wav", "kick01.wav", wormedit::sound_kind_t::keysound, false},
        {"/tmp/kick02.wav", "kick02.wav", wormedit::sound_kind_t::keysound, false},
        {"/tmp/loose.wav", "loose.wav", wormedit::sound_kind_t::sample, false}}};
    const auto& view = harness.view();
    REQUIRE(worm_ui_frontend_stage_sound_import(view.project_id.value, view.selected_chart_id.value,
        view.document_revision, items.data(), items.size(), nullptr, 0, true, ""));
    (void)harness.frame();  // A dialog fits its content on its second frame.
}

void click_label(nuklear_event_harness_t& harness, const char* label) {
    const auto center = harness.drawn_text_center(label);
    REQUIRE(center);
    (void)click_at(harness, center->first, center->second);
    (void)harness.frame();
}

auto click_button(nuklear_event_harness_t& harness, const char* label)
    -> std::vector<workspace_action_snapshot_t> {
    const auto center = harness.drawn_text_center(label);
    REQUIRE(center);
    return click_at(harness, center->first, center->second);
}

void section_import_require(bool value) { REQUIRE(value); }

auto has_draw_input(const std::vector<workspace_action_snapshot_t>& frames,
                    WormUiComposeInputKind kind, std::uint8_t intent) -> bool {
    const auto* input = find_compose_input(frames, kind);
    return input && input->paint_intent == intent;
}

auto draw_right_event(bool down, float x, float y) -> SDL_Event {
    auto event = mouse_button(down, x, y);
    event.button.button = SDL_BUTTON_RIGHT;
    return event;
}

auto right_draw_script(nuklear_event_harness_t& harness, float x, float y,
                       float end_x, float end_y) -> std::vector<workspace_action_snapshot_t> {
    const auto press = draw_right_event(true, x, y);
    const auto motion = mouse_motion(end_x, end_y);
    const auto release = draw_right_event(false, end_x, end_y);
    std::array<event_step_t, 3> steps{};
    steps[0].events = {mouse_motion(x, y), press};
    steps[1].events = {motion};
    steps[2].events = {mouse_motion(end_x, end_y), release};
    return harness.run_script(steps);
}

void expect_draw(bool condition, std::source_location source) {
    INFO("Assertion caller line " << source.line());
    CHECK(condition);
}

auto route_harness_shortcut(const wormedit::ui::shortcut_input_t& shortcuts,
                            const wormedit::command_registry_t& registry)
    -> wormedit::command_dispatch_outcome_t {
    if (shortcuts.events.size() != 1) {
        return {};
    }
    const auto& source = shortcuts.events[0];
    auto focus = wormedit::command_focus_t{
        .text_entry_active = shortcuts.text_entry_active,
        .ime_composition_active = shortcuts.ime_composition_active,
        .workspace_active = shortcuts.window_focused,
        .active_tab = wormedit::workspace_tab_t::compose,
        .visible_tabs = {wormedit::workspace_tab_t::compose},
    };
    return wormedit::dispatch_shortcut(
        registry,
        {.chord = {.key = static_cast<wormedit::shortcut_key_t>(source.hid_usage),
                   .modifiers = source.modifiers},
         .auto_repeat = source.repeat},
        focus, wormedit::shortcut_primary_modifier_t::control);
}

void hover_overview_label(nuklear_event_harness_t& harness, std::pair<float, float> point) {
    std::array<event_step_t, 2> script{};
    script[0].events = {mouse_motion(point.first, point.second)};
    script[1].events = {mouse_motion(point.first + 1.0f, point.second)};
    (void)harness.run_script(script);
}

void cover_with_tap_tool(nuklear_event_harness_t& harness, std::pair<float, float> point,
                         float width, float height) {
    wormedit::ui::testing_rect_view_t tap{};
    REQUIRE(worm_ui_frontend_window_bounds_for_testing("Tap timing", &tap));
    const auto title_x = tap.x + 60;
    const auto title_y = tap.y + 30;
    const auto destination_x = std::clamp(point.first - 150.0f, 0.0f, width - tap.width) + 60;
    const auto destination_y = std::clamp(point.second - 100.0f, 0.0f, height - tap.height) + 30;
    std::array<event_step_t, 3> drag{};
    drag[0].events = {mouse_motion(title_x, title_y), mouse_button(true, title_x, title_y)};
    drag[1].events = {mouse_motion(destination_x, destination_y)};
    drag[2].events = {mouse_motion(destination_x, destination_y),
                      mouse_button(false, destination_x, destination_y)};
    (void)harness.run_script(drag);
    (void)harness.frame();
}

void require_project_access(bool condition, std::source_location source) {
    INFO("Project access expectation at " << source.line());
    REQUIRE(condition);
}

} // namespace wormedit::test
