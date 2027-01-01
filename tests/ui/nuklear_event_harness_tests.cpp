#include "compose_ui_window_overloads.h"
#include "nuklear_event_harness.h"
#include "nuklear_event_steps.h"
#include "ui/frontend/audio_slices_view.h"
#include "ui/frontend/compose_sounds_view.h"
#include "ui/frontend/metadata_view.h"
#include "ui/frontend/setup_view.h"
#include "ui/nuklear/app/frontend_compose_input.h"
#include "ui/nuklear/compose/compose_sounds_state.h"
#include "ui/nuklear/compose/compose_state.h"
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <algorithm>
#include <array>
#include <cstdio>
#include <source_location>
#include <string>
#include <string_view>
#include <utility>

using namespace wormedit::test;
using namespace wormedit;
using namespace wormedit::sys;

TEST_CASE("Drawn text bounds preserve labels beyond the retired runtime text buffer",
          "[frontend-state][event-harness][runtime]") {
    nuklear_event_harness_t harness{1280, 900};
    auto& view = harness.view();
    view.setup->visible = false;
    view.metadata->visible = false;
    view.compose.visible = false;
    view.audio_slices->visible = false;
    view.compare.visible = false;
    const std::string label(180, 'i');
    view.summary_lines = {label.c_str()};
    (void)harness.frame();
    // Nuklear clips labels to the available width before emitting text commands.
    // Compare the bounds snapshot with the actual command, not the model label.
    const std::string_view drawn = harness.drawn_text();
    const auto begin = drawn.find(std::string_view{label}.substr(0, 128));
    REQUIRE(begin != std::string_view::npos);
    const auto end = drawn.find('\n', begin);
    REQUIRE(end != std::string_view::npos);
    const auto drawn_label = drawn.substr(begin, end - begin);
    REQUIRE(drawn_label.size() > 127);
    const auto labels = harness.drawn_text_bounds();
    CHECK(std::ranges::any_of(labels, [&](const auto& item) { return item.text == drawn_label; }));
}
TEST_CASE("Sound layer confirmation waits for a choice and rejects stale documents",
          "[unit][frontend-state][event-harness][sound-note-layers]") {
    nuklear_event_harness_t harness{1280, 900};
    auto& view = harness.view().compose;
    view.sounds->keysounds_available = true;
    (void)harness.frame();
    auto& state = worm_ui_nuklear_compose_state();
    state.sounds->slots.sound_layer_confirmation_open = true;
    state.sounds->slots.sound_layer_confirmation_project = view.project_id.value;
    state.sounds->slots.sound_layer_confirmation_chart = view.chart_id.value;
    state.sounds->slots.sound_layer_confirmation_revision = view.document_revision;
    state.sounds->slots.sound_layer_confirmation_layer = 7;
    state.sounds->slots.sound_layer_confirmation_resources = {1};
    CHECK(harness.frame().get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    CHECK(harness.drawn_text().find("Keep existing layers") != std::string::npos);
    CHECK(harness.drawn_text().find("Overwrite") != std::string::npos);
    ++view.document_revision;
    CHECK(harness.frame().get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    CHECK_FALSE(state.sounds->slots.sound_layer_confirmation_open);
}
TEST_CASE("Compare tab shows its single-difficulty hint without edit actions",
          "[unit][frontend-state][event-harness][compare]") {
    nuklear_event_harness_t harness{1280, 900};
    auto& view = harness.view();
    view.active_tab = wormedit::workspace_tab_t::compare_validate;
    view.setup->visible = false;
    view.metadata->visible = false;
    view.compose.visible = false;
    view.audio_slices->visible = false;
    view.compare.visible = true;
    view.compare.has_two_difficulties = false;
    const auto initial = harness.frame();
    CHECK(initial.get().kind == WORM_UI_WORKSPACE_ACTION_NONE);
    CHECK(harness.drawn_text().find("Choose two difficulties to compare.") != std::string::npos);
    SDL_Event press{};
    press.type = SDL_EVENT_KEY_DOWN;
    press.key.type = SDL_EVENT_KEY_DOWN;
    press.key.key = SDLK_DELETE;
    press.key.scancode = SDL_SCANCODE_DELETE;
    press.key.down = true;
    const auto result = harness.frame(std::span{&press, 1});
    CHECK(result.get().kind == WORM_UI_WORKSPACE_ACTION_NONE);
    CHECK(result.get().input.compose_inputs.size() == 0);
}
namespace {

struct sdl_event_scope_t {
    SDL_Keymod previous{SDL_GetModState()};
    ~sdl_event_scope_t() {
        SDL_SetModState(previous);
        SDL_QuitSubSystem(SDL_INIT_EVENTS);
    }
};

void check_number_key_placement(bool paint_mode, int selection = 0) {
    nuklear_event_harness_t harness;
    expect_lane_key(harness.ready());
    constexpr std::array<SDL_Scancode, 10> keys{SDL_SCANCODE_1, SDL_SCANCODE_2,
        SDL_SCANCODE_3, SDL_SCANCODE_4, SDL_SCANCODE_5, SDL_SCANCODE_6,
        SDL_SCANCODE_7, SDL_SCANCODE_8, SDL_SCANCODE_9, SDL_SCANCODE_0};
    std::array<wormedit::ui::compose_lane_key_binding_t, 10> bindings{};
    for (std::size_t index = 0; index < keys.size(); ++index)
        bindings[index] = {.scancode = static_cast<std::uint32_t>(keys[index]), .lane_id = {index + 1}};
    auto& view = harness.view().compose;
    view.lane_key_bindings.assign(bindings.begin(), bindings.end());
    view.lane_key_bindings.resize(bindings.size());
    view.note_paint_mode_active = paint_mode;
    view.selected_note_count = selection == 1 ? 1 : 0;
    view.selected_bgm_event_count = selection == 2 ? 1 : 0;
    (void)harness.frame();
    for (std::size_t index = 0; index < keys.size(); ++index) {
        INFO("paint mode " << paint_mode << ", lane " << index + 1);
        const auto press = key_event(SDL_EVENT_KEY_DOWN, index == 9 ? SDLK_0 : SDLK_1 + index, keys[index]);
        const auto down = harness.frame(std::span{&press, 1});
        if (!paint_mode && selection == 0) {
            expect_lane_key(down.get().input.compose_inputs.size() == 0);
            expect_lane_key(!worm_ui_nuklear_compose_state().range_selection.lane_hold_active);
            const auto release = key_event(SDL_EVENT_KEY_UP, press.key.key, keys[index]);
            expect_lane_key(harness.frame(std::span{&release, 1}).get().input.compose_inputs.size() == 0);
            continue;
        }
        expect_lane_key(down.get().input.compose_inputs.size() == 1);
        expect_lane_key(down.get().input.compose_inputs[0].kind == WORM_UI_COMPOSE_INPUT_LANE_KEY_PRESS);
        expect_lane_key(down.get().input.compose_inputs[0].lane_id.value == index + 1);
        expect_lane_key(harness.frame().get().input.compose_inputs.size() == 0);
        const auto release = key_event(SDL_EVENT_KEY_UP, press.key.key, keys[index]);
        const auto up = harness.frame(std::span{&release, 1});
        expect_lane_key(up.get().input.compose_inputs.size() == 1);
        expect_lane_key(up.get().input.compose_inputs[0].kind == WORM_UI_COMPOSE_INPUT_LANE_KEY_RELEASE);
        expect_lane_key(up.get().input.compose_inputs[0].lane_id.value == index + 1);
    }
}

void check_sound_layer_confirmation_choice(bool overwrite) {
    nuklear_event_harness_t harness{1280, 900};
    auto& view = harness.view().compose;
    view.sounds->keysounds_available = true;
    (void)harness.frame();
    auto& state = worm_ui_nuklear_compose_state();
    state.sounds->slots.sound_layer_confirmation_open = true;
    state.sounds->slots.sound_layer_confirmation_project = view.project_id.value;
    state.sounds->slots.sound_layer_confirmation_chart = view.chart_id.value;
    state.sounds->slots.sound_layer_confirmation_revision = view.document_revision;
    state.sounds->slots.sound_layer_confirmation_layer = 7;
    state.sounds->slots.sound_layer_confirmation_resources = {1, 2};
    (void)harness.frame();
    const auto choice = harness.drawn_text_center(overwrite ? "Overwrite" : "Keep existing layers");
    REQUIRE(choice.has_value());
    const auto frames = click_at(harness, choice->first, choice->second);
    const auto found = std::ranges::find_if(frames, [](const auto& frame) {
        return frame.get().compose.kind == WORM_UI_COMPOSE_ACTION_ADD_SOUND_LAYER;
    });
    REQUIRE(found != frames.end());
    CHECK(found->get().compose.resource.sound_overwrite_note_layers == overwrite);
    CHECK(found->get().compose.layer.id.value == 7);
    CHECK(found->get().compose.resource.sound_resource_ids.size() == 2);

    CHECK_FALSE(state.sounds->slots.sound_layer_confirmation_open);
}

auto check_no_toolbar_document_actions(const std::vector<workspace_action_snapshot_t>& frames)
    -> void {
    for (const auto& snapshot : frames)
        CHECK(snapshot.get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
}

auto delete_shortcut_has_compose_context(const wormedit::ui::workspace_action_t& action) -> bool {
    return action.input.shortcuts.events.size() == 1 &&
           action.input.shortcuts.events[0].hid_usage ==
               static_cast<wormedit::shortcut_key_t>(static_cast<std::uint16_t>(SDL_SCANCODE_DELETE)) &&
           !action.input.shortcuts.events[0].repeat && action.input.shortcuts.window_focused &&
           !action.input.shortcuts.text_entry_active && !action.input.shortcuts.ime_composition_active;
}

} // namespace

TEST_CASE("Headless 10K lane keys create only with Draw and preserve Select reassignment",
          "[frontend-state][event-harness][lane-keys][regression]") {
    check_number_key_placement(false);
    check_number_key_placement(true);
    check_number_key_placement(false, 1);
    check_number_key_placement(false, 2);
}

TEST_CASE("Sound layer popup buttons dispatch keep and overwrite choices",
          "[unit][frontend-state][event-harness][sound-note-layers]") {
    check_sound_layer_confirmation_choice(false);
    check_sound_layer_confirmation_choice(true);
}

TEST_CASE("Headless frontend routes a wheel event over Compose to viewport input",
          "[unit][frontend-state][frontend][event-harness]") {
    nuklear_event_harness_t harness;
    REQUIRE(harness.ready());
    CHECK((SDL_WasInit(SDL_INIT_VIDEO) & SDL_INIT_VIDEO) == 0);
    REQUIRE(harness.frame().get().kind == WORM_UI_WORKSPACE_ACTION_NONE);

    SDL_Event wheel{};
    wheel.type = SDL_EVENT_MOUSE_WHEEL;
    wheel.wheel.type = SDL_EVENT_MOUSE_WHEEL;
    wheel.wheel.windowID = 0;
    wheel.wheel.x = 0.0f;
    wheel.wheel.y = 1.0f;
    wheel.wheel.mouse_x = 480.0f;
    wheel.wheel.mouse_y = 400.0f;
    const std::array events{wheel};
    const auto action = harness.frame(events);

    REQUIRE(action.get().input.compose_viewport_inputs.size() == 1);
    CHECK(action.get().input.compose_viewport_inputs[0].kind ==
          WORM_UI_COMPOSE_VIEWPORT_INPUT_COARSE_WHEEL);
    CHECK(action.get().input.compose_viewport_inputs[0].delta_y != 0.0);
}

TEST_CASE("Headless frontend emits Delete shortcut press with focused Compose context",
          "[unit][frontend-state][frontend][event-harness]") {
    nuklear_event_harness_t harness;
    REQUIRE(harness.ready());
    static_cast<void>(harness.frame());

    const auto press = key_event(SDL_EVENT_KEY_DOWN, SDLK_DELETE, SDL_SCANCODE_DELETE);
    const auto pressed = harness.frame(std::span{&press, 1});
    CHECK(delete_shortcut_has_compose_context(pressed.get()));
}

TEST_CASE("Headless frontend captures Ctrl+S as a registered shortcut",
          "[frontend-state][event-harness][save-shortcut]") {
    nuklear_event_harness_t harness;
    (void)harness.frame();
    const auto save = key_event(SDL_EVENT_KEY_DOWN, SDLK_S, SDL_SCANCODE_S);
    const auto pressed = harness.frame(std::span{&save, 1}, SDL_KMOD_CTRL);
    REQUIRE(pressed.get().input.shortcuts.events.size() == 1);
    CHECK(pressed.get().input.shortcuts.events[0].hid_usage == static_cast<wormedit::shortcut_key_t>(SDL_SCANCODE_S));
    CHECK(pressed.get().input.shortcuts.events[0].modifiers == std::to_underlying(wormedit::shortcut_modifier_t::control));
    CHECK_FALSE(pressed.get().input.shortcuts.events[0].repeat);
}

TEST_CASE("Headless frontend marks repeated Ctrl+S for registry suppression",
          "[frontend-state][event-harness][save-shortcut]") {
    nuklear_event_harness_t harness;
    (void)harness.frame();
    const auto save = key_event(SDL_EVENT_KEY_DOWN, SDLK_S, SDL_SCANCODE_S, true);
    const auto repeated = harness.frame(std::span{&save, 1}, SDL_KMOD_CTRL);
    REQUIRE(repeated.get().input.shortcuts.events.size() == 1);
    CHECK(repeated.get().input.shortcuts.events[0].repeat);
}

TEST_CASE("Queued Save reuses File Save and fires only once",
          "[frontend-state][event-harness][save-shortcut]") {
    nuklear_event_harness_t harness;
    auto& view = harness.view();
    view.project_has_native_path = true;
    (void)harness.frame();
    CHECK(worm_ui_frontend_request_save_project(view.project_id.value));
    CHECK(harness.frame().get().kind == WORM_UI_WORKSPACE_ACTION_SAVE_PROJECT);
    CHECK(harness.frame().get().kind != WORM_UI_WORKSPACE_ACTION_SAVE_PROJECT);
}

TEST_CASE("Queued Save is discarded when its project changes",
          "[frontend-state][event-harness][save-shortcut]") {
    nuklear_event_harness_t harness;
    auto& view = harness.view();
    view.project_has_native_path = true;
    (void)harness.frame();
    CHECK(worm_ui_frontend_request_save_project(view.project_id.value));
    ++view.project_id.value;
    CHECK(harness.frame().get().kind != WORM_UI_WORKSPACE_ACTION_SAVE_PROJECT);
    CHECK(harness.frame().get().kind != WORM_UI_WORKSPACE_ACTION_SAVE_PROJECT);
}

TEST_CASE("Queued Save is discarded when a modal intervenes",
          "[frontend-state][event-harness][save-shortcut]") {
    nuklear_event_harness_t harness;
    auto& view = harness.view();
    view.project_has_native_path = true;
    (void)harness.frame();
    CHECK(worm_ui_frontend_request_save_project(view.project_id.value));
    view.close_confirmation.visible = true;
    CHECK(harness.frame().get().kind != WORM_UI_WORKSPACE_ACTION_SAVE_PROJECT);
    view.close_confirmation.visible = false;
    CHECK(harness.frame().get().kind != WORM_UI_WORKSPACE_ACTION_SAVE_PROJECT);
}

TEST_CASE("Headless frontend routes Alt digit to Compose while Select remains active",
          "[frontend-state][event-harness][palette-shortcuts]") {
    nuklear_event_harness_t harness;
    REQUIRE(harness.ready());
    (void)harness.frame();
    const auto press = key_event(SDL_EVENT_KEY_DOWN, SDLK_2, SDL_SCANCODE_2);
    const auto action = harness.frame(std::span{&press, 1}, SDL_KMOD_LALT);
    REQUIRE(action.get().input.shortcuts.events.size() == 1);
    CHECK(action.get().input.shortcuts.events[0].hid_usage == static_cast<wormedit::shortcut_key_t>(SDL_SCANCODE_2));
    CHECK_FALSE(action.get().input.shortcuts.text_entry_active);
    CHECK_FALSE(harness.view().compose.note_paint_mode_active);
}

TEST_CASE("Headless frontend routes Alt1 after the Hold shortcut", "[frontend-state][event-harness]") {
    nuklear_event_harness_t harness;
    REQUIRE(harness.ready());
    (void)harness.frame();
    const auto hold = key_event(SDL_EVENT_KEY_DOWN, SDLK_3, SDL_SCANCODE_3);
    const auto painting = harness.frame(std::span{&hold, 1}, SDL_KMOD_LALT);
    REQUIRE(painting.get().input.shortcuts.events.size() == 1);
    CHECK(painting.get().input.shortcuts.events[0].hid_usage == static_cast<wormedit::shortcut_key_t>(SDL_SCANCODE_3));
    harness.view().compose.note_paint_mode_active = true;
    (void)harness.frame();
    const auto select = key_event(SDL_EVENT_KEY_DOWN, SDLK_1, SDL_SCANCODE_1);
    const auto selecting = harness.frame(std::span{&select, 1}, SDL_KMOD_LALT);
    REQUIRE(selecting.get().input.shortcuts.events.size() == 1);
    CHECK(selecting.get().input.shortcuts.events[0].hid_usage == static_cast<wormedit::shortcut_key_t>(SDL_SCANCODE_1));
    CHECK_FALSE(selecting.get().input.shortcuts.text_entry_active);
}

TEST_CASE("Headless frontend ignores Delete shortcut release",
          "[unit][frontend-state][frontend][event-harness]") {
    nuklear_event_harness_t harness;
    REQUIRE(harness.ready());
    static_cast<void>(harness.frame());
    const auto release = key_event(SDL_EVENT_KEY_UP, SDLK_DELETE, SDL_SCANCODE_DELETE);
    const auto released = harness.frame(std::span{&release, 1});
    CHECK(released.get().input.shortcuts.events.size() == 0);
}

TEST_CASE("Headless frontend marks repeated Delete shortcut press",
          "[unit][frontend-state][frontend][event-harness]") {
    nuklear_event_harness_t harness;
    REQUIRE(harness.ready());
    static_cast<void>(harness.frame());
    const auto repeat = key_event(SDL_EVENT_KEY_DOWN, SDLK_DELETE, SDL_SCANCODE_DELETE, true);
    const auto repeated = harness.frame(std::span{&repeat, 1});
    REQUIRE(repeated.get().input.shortcuts.events.size() == 1);
    CHECK(repeated.get().input.shortcuts.events[0].repeat);
}

TEST_CASE("Headless frontend tab click emits a workspace tab action",
          "[unit][frontend-state][frontend][event-harness]") {
    nuklear_event_harness_t harness;
    REQUIRE(harness.ready());
    static_cast<void>(harness.frame());

    constexpr float tab_x = 80.0f;
    constexpr float tab_y = 54.0f;
    std::array<event_step_t, 2> script{};
    script[0].events.push_back(mouse_motion(tab_x, tab_y));
    script[0].events.push_back(mouse_button(true, tab_x, tab_y));
    script[1].events.push_back(mouse_motion(tab_x, tab_y));
    script[1].events.push_back(mouse_button(false, tab_x, tab_y));
    const auto actions = harness.run_script(script);

    REQUIRE(actions.size() == script.size());
    CHECK(actions[0].get().kind == WORM_UI_WORKSPACE_ACTION_SWITCH_TAB);
    CHECK(actions[0].get().tab == wormedit::workspace_tab_t::setup);
}

TEST_CASE("Headless frontend suppresses Delete shortcut while new-project wizard is open",
          "[unit][frontend-state][frontend][event-harness]") {
    nuklear_event_harness_t harness;
    REQUIRE(harness.ready());
    static_cast<void>(harness.frame());

    REQUIRE(worm_ui_frontend_request_new_project());
    static_cast<void>(harness.frame());
    const auto delete_key = key_event(SDL_EVENT_KEY_DOWN, SDLK_DELETE, SDL_SCANCODE_DELETE);
    const auto modal_key_action = harness.frame(std::span{&delete_key, 1});
    CHECK(modal_key_action.get().input.shortcuts.events.size() == 0);
}

TEST_CASE("Headless frontend new-project wizard cancel closes and permits reopening",
          "[unit][frontend-state][frontend][event-harness]") {
    nuklear_event_harness_t harness;
    REQUIRE(harness.ready());
    static_cast<void>(harness.frame());
    REQUIRE(worm_ui_frontend_request_new_project());
    static_cast<void>(harness.frame());
    static_cast<void>(harness.frame());  // The dialog fits its content on its second frame.

    const auto cancel = harness.drawn_text_center("Cancel");
    REQUIRE(cancel);
    const auto cancel_actions = click_at(harness, cancel->first, cancel->second);
    CHECK(cancel_actions[0].get().kind == WORM_UI_WORKSPACE_ACTION_NONE);
    CHECK(worm_ui_frontend_request_new_project());
}

TEST_CASE("Headless frontend new-project wizard creates the default 7K layout",
          "[unit][frontend-state][frontend][event-harness]") {
    nuklear_event_harness_t harness;
    REQUIRE(harness.ready());
    static_cast<void>(harness.frame());
    REQUIRE(worm_ui_frontend_request_new_project());
    static_cast<void>(harness.frame());
    static_cast<void>(harness.frame());  // The dialog fits its content on its second frame.

    const auto create = harness.drawn_text_center("Create project");
    REQUIRE(create);
    const auto create_actions = click_at(harness, create->first, create->second);
    CHECK(create_actions[0].get().kind == WORM_UI_WORKSPACE_ACTION_NEW_PROJECT);
    CHECK(std::string_view{create_actions[0].get().project_open.layout_id} == "osu-mania-7k");
}

namespace {

void check_wheel_zoom(const workspace_action_snapshot_t& snapshot, bool zoom) {
    const auto& action = snapshot.get();
    REQUIRE(action.input.compose_viewport_inputs.size() == 1);
    CHECK(action.input.compose_viewport_inputs[0].zoom_modifier == zoom);
    CHECK(action.input.compose_viewport_inputs[0].delta_y != 0.0);
}

void check_modifier_fixture_isolation() {
    CHECK(SDL_GetModState() == SDL_KMOD_ALT);
    nuklear_event_harness_t next;
    REQUIRE(next.ready());
    static_cast<void>(next.frame());
    CHECK(SDL_GetModState() == SDL_KMOD_ALT);
}

void check_snapshot_tags(const wormedit::ui::workspace_action_t& action) {
    REQUIRE(action.metadata.search_tags.size() == 3);
    CHECK(std::string{*action.metadata.search_tags[0]} == "original tag");
    CHECK(std::string{*action.metadata.search_tags[1]}.empty());
    CHECK(!action.metadata.search_tags[2]);
}

} // namespace

namespace {
void expect_latched_input(bool value, std::source_location where = std::source_location::current()) {
    INFO("Latched input expectation at " << where.line());
    REQUIRE(value);
}

void check_cursor_wheel_direction(bool downscroll) {
    nuklear_event_harness_t harness;
    harness.view().compose.downscroll = downscroll;
    (void)harness.frame();
    SDL_Event wheel{};
    wheel.type = SDL_EVENT_MOUSE_WHEEL;
    wheel.wheel.y = 0.125f;
    wheel.wheel.mouse_x = 480;
    wheel.wheel.mouse_y = 400;
    const auto first = harness.frame(std::span{&wheel, 1}, SDL_KMOD_ALT);
    expect_latched_input(first.get().input.compose_viewport_inputs.size() == 0);
    expect_latched_input(first.get().input.compose_inputs.size() == 1);
    expect_latched_input(first.get().input.compose_inputs[0].kind == (downscroll
        ? WORM_UI_COMPOSE_INPUT_MOVE_CURSOR_FORWARD : WORM_UI_COMPOSE_INPUT_MOVE_CURSOR_BACKWARD));
    wheel.wheel.y = -0.125f;
    expect_latched_input(harness.frame(std::span{&wheel, 1}, SDL_KMOD_ALT).get().input.compose_inputs.size() == 0);
    const auto release = key_event(SDL_EVENT_KEY_UP, SDLK_LALT, SDL_SCANCODE_LALT);
    (void)harness.frame(std::span{&release, 1});
    const auto next = harness.frame(std::span{&wheel, 1}, SDL_KMOD_ALT);
    expect_latched_input(next.get().input.compose_inputs.size() == 1);
    expect_latched_input(next.get().input.compose_inputs[0].kind == (downscroll
        ? WORM_UI_COMPOSE_INPUT_MOVE_CURSOR_BACKWARD : WORM_UI_COMPOSE_INPUT_MOVE_CURSOR_FORWARD));
}
} // namespace

TEST_CASE("Headless Alt wheel latches fractional motion and respects field orientation",
          "[unit][frontend-state][frontend][event-harness][alt-wheel]") {
    check_cursor_wheel_direction(false);
    check_cursor_wheel_direction(true);
}

TEST_CASE("Headless Ctrl Space toggles range selection independently of key release",
          "[unit][frontend-state][frontend][event-harness][ctrl-space]") {
    nuklear_event_harness_t harness;
    (void)harness.frame();
    const auto started = ctrl_space_frame(harness);
    expect_latched_input(started.get().input.compose_inputs.size() == 1);
    expect_latched_input(started.get().input.compose_inputs[0].kind == WORM_UI_COMPOSE_INPUT_LATCHED_RANGE_SELECTION);
    expect_latched_input(worm_ui_nuklear_compose_state().range_selection.space_range_latched);
    expect_latched_input(ctrl_space_frame(harness, true, true).get().input.compose_inputs.size() == 0);
    expect_latched_input(ctrl_space_frame(harness, false).get().input.compose_inputs.size() == 0);
    (void)harness.frame();
    expect_latched_input(worm_ui_nuklear_compose_state().range_selection.space_range_latched);
    const auto ended = ctrl_space_frame(harness);
    expect_latched_input(ended.get().input.compose_inputs.size() == 1);
    expect_latched_input(ended.get().input.compose_inputs[0].kind == WORM_UI_COMPOSE_INPUT_LATCHED_RANGE_SELECTION);
    expect_latched_input(!worm_ui_nuklear_compose_state().range_selection.space_range_hold_active);
}

TEST_CASE("Headless Escape and focus loss cancel latched selection",
          "[unit][frontend-state][frontend][event-harness][ctrl-space]") {
    nuklear_event_harness_t harness;
    (void)harness.frame();
    (void)ctrl_space_frame(harness);
    const auto escape = key_event(SDL_EVENT_KEY_DOWN, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE);
    const auto cancelled = harness.frame(std::span{&escape, 1});
    expect_latched_input(cancelled.get().input.compose_inputs.size() != 0);
    expect_latched_input(!worm_ui_nuklear_compose_state().range_selection.space_range_latched);
    (void)ctrl_space_frame(harness);
    SDL_Event lost{};
    lost.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    (void)harness.frame(std::span{&lost, 1});
    expect_latched_input(!worm_ui_nuklear_compose_state().range_selection.space_range_latched);
}

TEST_CASE("Headless frontend isolates scripted Ctrl wheel zoom and release",
          "[unit][frontend-state][frontend][event-harness]") {
    REQUIRE(SDL_Init(SDL_INIT_EVENTS));
    const sdl_event_scope_t restore;
    SDL_SetModState(SDL_KMOD_ALT);
    {
        nuklear_event_harness_t harness;
        REQUIRE(harness.ready());
        static_cast<void>(harness.frame());
        SDL_Event wheel{};
        wheel.type = SDL_EVENT_MOUSE_WHEEL;
        wheel.wheel.y = 1.0f;
        wheel.wheel.mouse_x = 480.0f;
        wheel.wheel.mouse_y = 400.0f;
        const std::array<event_step_t, 4> script{{
            {{key_event(SDL_EVENT_KEY_DOWN, SDLK_LCTRL, SDL_SCANCODE_LCTRL)}, SDL_KMOD_LCTRL},
            {{wheel}, SDL_KMOD_LCTRL},
            {{key_event(SDL_EVENT_KEY_UP, SDLK_LCTRL, SDL_SCANCODE_LCTRL)}, SDL_KMOD_NONE},
            {{wheel}, SDL_KMOD_NONE},
        }};
        const auto actions = harness.run_script(script);
        check_wheel_zoom(actions[1], true);
        check_wheel_zoom(actions[3], false);
        CHECK(SDL_GetModState() == SDL_KMOD_ALT);
        const auto normal = harness.frame(std::span{&wheel, 1});
        check_wheel_zoom(normal, false);
        CHECK(SDL_GetModState() == SDL_KMOD_ALT);
    }
    check_modifier_fixture_isolation();
}

TEST_CASE("Action snapshots own metadata payloads across copies moves and destruction",
          "[unit][frontend-state][frontend][event-harness]") {
    using text_member_t = std::optional<std::string> wormedit::ui::metadata_edit_request_t::*;
    constexpr std::array<text_member_t, 11> fields{
        &wormedit::ui::metadata_edit_request_t::chart_rating_numerator_text,
        &wormedit::ui::metadata_edit_request_t::chart_rating_denominator_text,
        &wormedit::ui::metadata_edit_request_t::audio_offset_numerator_text,
        &wormedit::ui::metadata_edit_request_t::audio_offset_denominator_text,
        &wormedit::ui::metadata_edit_request_t::title,
        &wormedit::ui::metadata_edit_request_t::artist,
        &wormedit::ui::metadata_edit_request_t::chart_name,
        &wormedit::ui::metadata_edit_request_t::chart_author,
        &wormedit::ui::metadata_edit_request_t::format_name,
        &wormedit::ui::metadata_edit_request_t::format_value,
        &wormedit::ui::metadata_edit_request_t::output_path,
    };
    const auto make_snapshot = [&] {
        wormedit::ui::workspace_action_t action{};
        std::array<std::string, 11> strings;
        for (std::size_t i = 0; i < fields.size(); ++i) {
            strings[i] = std::to_string(i) + std::string(100, 'x');
            action.metadata.*fields[i] = strings[i].c_str();
        }
        std::string tag = "original tag";
        action.metadata.search_tags = {tag, std::string{}, std::nullopt};
        action.input.compose_viewport_inputs.resize(1);
        action.input.compose_viewport_inputs[0].zoom_modifier = true;
        auto snapshot = workspace_action_snapshot_t{action};
        strings.fill("overwritten");
        tag.assign("changed");
        return snapshot;
    };
    auto original = make_snapshot();
    auto copy = original;
    auto moved = std::move(copy);
    auto assigned = workspace_action_snapshot_t{{}};
    assigned = moved;
    auto move_assigned = workspace_action_snapshot_t{{}};
    move_assigned = std::move(assigned);
    std::vector<workspace_action_snapshot_t> history;
    history.push_back(std::move(move_assigned));
    original = workspace_action_snapshot_t{{}};
    moved = workspace_action_snapshot_t{{}};
    for (int i = 0; i < 32; ++i) history.push_back(workspace_action_snapshot_t{{}});
    const auto& action = history.front().get();
    for (std::size_t i = 0; i < fields.size(); ++i)
        CHECK(std::string{*(action.metadata.*fields[i])} == std::to_string(i) + std::string(100, 'x'));
    check_snapshot_tags(action);
    CHECK(action.input.compose_viewport_inputs[0].zoom_modifier);
    CHECK(!history.back().get().metadata.title);
    CHECK(history.back().get().metadata.search_tags.empty());
}

namespace {

auto edit_metadata_title(nuklear_event_harness_t& harness, const char* value)
    -> std::vector<workspace_action_snapshot_t> {
    // The title field follows its label in the fixed label column; the Song section's Apply is
    // the first one drawn. Locate both so form margins can change without moving this test.
    const auto title = harness.drawn_text_center("Title");
    REQUIRE(title);
    static_cast<void>(click_at(harness, 450.0f, title->second));
    SDL_Event text{};
    text.type = SDL_EVENT_TEXT_INPUT;
    // These ASCII fixture strings use one codepoint per backend text event.
    for (const char* next = value; *next; ++next) {
        const char codepoint[]{*next, '\0'};
        text.text.text = codepoint;
        static_cast<void>(harness.frame(std::span{&text, 1}));
    }
    const auto apply = harness.drawn_text_center("Apply");
    REQUIRE(apply);
    auto actions = click_at(harness, apply->first, apply->second);
    REQUIRE(actions[0].get().metadata.kind == WORM_UI_METADATA_EDIT_SONG);
    return actions;
}

} // namespace

TEST_CASE("Headless metadata text history survives later compose and frontend shutdown",
          "[unit][frontend-state][frontend][event-harness]") {
    std::vector<workspace_action_snapshot_t> history;
    {
        nuklear_event_harness_t harness;
        REQUIRE(harness.ready());
        auto& view = harness.view();
        view.compose.visible = false;
        view.active_tab = wormedit::workspace_tab_t::metadata;
        view.metadata->visible = true;
        view.metadata->song_fields_editable = true;
        view.metadata->search_tags_editable = true;
        view.metadata->title = "";
        view.metadata->artist = "Artist";

        static_cast<void>(harness.frame());
        history = edit_metadata_title(harness, "First");
        REQUIRE(std::string{*history[0].get().metadata.title} == "First");
        // Simulate the next projected view, then edit the same frontend buffer.
        view.metadata->title = "First";

        ++view.metadata->document_revision;
        static_cast<void>(harness.frame());
        const auto later = edit_metadata_title(harness, "Second");
        CHECK(std::string{*later[0].get().metadata.title} == "FirstSecond");
        CHECK(std::string{*history[0].get().metadata.title} == "First");
    }
    auto copied = history;
    history.clear();
    auto moved = std::move(copied);
    CHECK(std::string{*moved[0].get().metadata.title} == "First");
    CHECK(std::string{*moved[0].get().metadata.artist} == "Artist");
}

namespace {

constexpr std::array project_chart_text_fields{
    &wormedit::ui::project_chart_action_t::author,
    &wormedit::ui::project_chart_action_t::rating_numerator,
    &wormedit::ui::project_chart_action_t::rating_denominator,
};

auto project_chart_snapshot_from_local_buffers() -> workspace_action_snapshot_t {
    wormedit::ui::workspace_action_t source{};
    std::array<std::string, 3> strings{"Chart author", std::string(100, '9'), "7"};
    for (std::size_t i = 0; i < strings.size(); ++i)
        source.project_chart.*project_chart_text_fields[i] = strings[i].c_str();
    auto snapshot = workspace_action_snapshot_t{source};
    for (auto& value : strings) value[0] = '!';
    // Check while the source still lives: the shallow-copy negative control
    // fails safely here before any borrowed pointer could become dangling.
    for (std::size_t i = 0; i < strings.size(); ++i)
        REQUIRE((snapshot.get().project_chart.*project_chart_text_fields[i])[0] != '!');
    return snapshot;
}

void check_project_chart_snapshot(const workspace_action_snapshot_t& snapshot) {
    const auto& chart = snapshot.get().project_chart;
    CHECK(std::string{chart.author} == "Chart author");
    CHECK(std::string{chart.rating_numerator} == std::string(100, '9'));
    CHECK(std::string{chart.rating_denominator} == "7");
}

void check_project_chart_null_and_empty() {
    for (const auto member : project_chart_text_fields) {
        wormedit::ui::workspace_action_t source{};
        const workspace_action_snapshot_t absent{source};
        CHECK((absent.get().project_chart.*member).empty());
        char empty[]{'\0', '\0'};
        source.project_chart.*member = empty;
        const workspace_action_snapshot_t present{source};
        empty[0] = 'x';
        REQUIRE((present.get().project_chart.*member).empty());
        CHECK(std::string{present.get().project_chart.*member}.empty());
    }
}

} // namespace

TEST_CASE("Action snapshots own nested project chart text through source destruction",
          "[unit][frontend-state][frontend][event-harness]") {
    auto original = project_chart_snapshot_from_local_buffers();
    auto copied = original;
    auto moved = std::move(copied);
    auto assigned = workspace_action_snapshot_t{{}};
    assigned = moved;
    auto move_assigned = workspace_action_snapshot_t{{}};
    move_assigned = std::move(assigned);
    std::vector<workspace_action_snapshot_t> history;
    history.push_back(std::move(move_assigned));
    original = workspace_action_snapshot_t{{}};
    moved = workspace_action_snapshot_t{{}};
    for (int i = 0; i < 32; ++i) history.push_back(workspace_action_snapshot_t{{}});
    check_project_chart_snapshot(history.front());
    check_project_chart_null_and_empty();
}

TEST_CASE("Compose toolbar color views change frontend state without document actions",
          "[unit][frontend-state][frontend][event-harness]") {
    const auto width = GENERATE(900, 1280);
    nuklear_event_harness_t harness{width, 900};
    harness.view().compose.measure_lane.visible = GENERATE(false, true);
    REQUIRE(harness.ready());
    (void)harness.frame();
    using View = worm_ui_nuklear_compose_color_view_t;
    const auto revision = harness.view().compose.document_revision;
    constexpr std::array views{View::snap, View::layer, View::normal};
    constexpr std::array tips{"Snap view: beat snap colors",
                              "Layer view: semantic layer colors", "Normal view: layout colors"};
    for (std::size_t index = 0; index < views.size(); ++index) {
        const auto clicks = harness.click_widget(tips[index]);
        CHECK(worm_ui_nuklear_compose_state().input_queue.color_view == views[index]);
        check_no_toolbar_document_actions(clicks);
        CHECK(harness.view().compose.document_revision == revision);
    }
}

TEST_CASE("Compare fields route wheel input as one shared read-only scroll action",
          "[unit][frontend-state][event-harness][compare]") {
    nuklear_event_harness_t harness{1280, 900};
    REQUIRE(harness.ready());
    auto& workspace = harness.view();
    workspace.active_tab = wormedit::workspace_tab_t::compare_validate;
    workspace.setup->visible = false;
    workspace.metadata->visible = false;
    workspace.compose.visible = false;
    workspace.audio_slices->visible = false;
    auto& compare = workspace.compare;
    wormedit::ui::compose_view_t first{}, second{};
    first.viewport_width_pixels = second.viewport_width_pixels = 640;
    first.viewport_height_pixels = second.viewport_height_pixels = 600;
    first.status_text = "First field";
    second.status_text = "Second field";
    compare.visible = true;
    compare.has_two_difficulties = true;
    compare.first_pane = &first;
    compare.second_pane = &second;
    const std::array<std::uint64_t, 2> ids{10, 20};
    const std::array<const char*, 2> names{"Easy", "Hard"};
    compare.charts = {{.id = wormedit::chart_id_t{ids[0]}, .label = names[0]},
                      {.id = wormedit::chart_id_t{ids[1]}, .label = names[1]}};
    compare.first_chart_id = wormedit::chart_id_t{ids[0]};
    compare.second_chart_id = wormedit::chart_id_t{ids[1]};
    compare.first_difficulty = names[0];
    compare.second_difficulty = names[1];
    (void)harness.frame();

    SDL_Event wheel{};
    wheel.type = SDL_EVENT_MOUSE_WHEEL;
    wheel.wheel.type = SDL_EVENT_MOUSE_WHEEL;
    wheel.wheel.y = -1.0f;
    wheel.wheel.mouse_x = 320.0f;
    wheel.wheel.mouse_y = 420.0f;
    const std::array<SDL_Event, 2> wheel_script{mouse_motion(320.0f, 420.0f), wheel};
    const auto action = harness.frame(wheel_script);
    CHECK(action.get().kind == WORM_UI_WORKSPACE_ACTION_COMPARE_SCROLL);
    CHECK(action.get().compare.scroll_delta != 0.0);
    CHECK(action.get().input.compose_inputs.size() == 0);
}

namespace {
struct compare_diagnostic_fixture_t {
    std::array<const char*, 2> labels{"[3] Missing note resource", "[7] Chart warning"};
    std::array<std::uint64_t, 2> rows{17, 0};
    std::array<std::uint64_t, 2> measures{5, 0};
    std::array<std::uint8_t, 2> has_rows{1, 0};
};

void configure_compare_diagnostic_view(nuklear_event_harness_t& harness,
                                       const compare_diagnostic_fixture_t& fixture) {
    auto& workspace = harness.view();
    workspace.active_tab = wormedit::workspace_tab_t::compare_validate;
    workspace.setup->visible = false;
    workspace.metadata->visible = false;
    workspace.compose.visible = false;
    workspace.audio_slices->visible = false;
    auto& compare = workspace.compare;
    compare.visible = true;
    compare.diagnostics.clear();
    for (std::size_t index = 0; index < fixture.labels.size(); ++index)
        compare.diagnostics.push_back({.label = fixture.labels[index], .row = fixture.rows[index],
            .measure = wormedit::measure_id_t{fixture.measures[index]},
            .has_row = fixture.has_rows[index] != 0});
    compare.diagnostic_chart_id = wormedit::chart_id_t{42};
}

auto click_compare_diagnostic(nuklear_event_harness_t& harness)
    -> std::pair<float, std::vector<workspace_action_snapshot_t>> {
    for (float y = 80; y <= 260; y += 2) {
        auto candidate = click_at(harness, 640, y);
        if (!candidate.empty() && candidate[0].get().kind ==
                                      WORM_UI_WORKSPACE_ACTION_COMPARE_DIAGNOSTIC_JUMP)
            return {y, std::move(candidate)};
    }
    return {-1.0f, {}};
}

void check_clickable_compare_diagnostic(const std::vector<workspace_action_snapshot_t>& clickable) {
    REQUIRE(clickable.size() == 2);
    CHECK(clickable[0].get().compare.diagnostic_row == 17);
    CHECK(clickable[0].get().compare.diagnostic_measure.value == 5);
    CHECK(clickable[0].get().compare.diagnostic_chart.value == 42);
}

void check_rowless_compare_diagnostic(nuklear_event_harness_t& harness, float y) {
    // The diagnostic rows are control_compact (24) tall plus spacing; aim at the middle of the second.
    const auto rowless = click_at(harness, 640, y + 40.0f);
    REQUIRE(rowless.size() == 2);
    CHECK(rowless[0].get().kind != WORM_UI_WORKSPACE_ACTION_COMPARE_DIAGNOSTIC_JUMP);
}

void check_compare_diagnostic_actions(nuklear_event_harness_t& harness) {
    const auto [y, clickable] = click_compare_diagnostic(harness);
    REQUIRE(y >= 0.0f);
    check_clickable_compare_diagnostic(clickable);
    check_rowless_compare_diagnostic(harness, y);
}
} // namespace

TEST_CASE("Compare validation diagnostics jump only when a row is available",
          "[unit][frontend-state][event-harness][compare]") {
    nuklear_event_harness_t harness{1280, 900};
    REQUIRE(harness.ready());
    const compare_diagnostic_fixture_t fixture;
    configure_compare_diagnostic_view(harness, fixture);
    (void)harness.frame();
    check_compare_diagnostic_actions(harness);
}

TEST_CASE("Import action snapshots own item strings and group member indexes",
          "[frontend-state][event-harness][sound-import]") {
    std::string path = "/tmp/kick01.wav", name = "Kick", group_name = "Drums";
    wormedit::ui::sound_import_item_t item{path.c_str(), name.c_str(), wormedit::sound_kind_t::keysound, false};
    std::array<std::size_t, 1> members{0};
    wormedit::ui::sound_import_group_t group{group_name.c_str(), wormedit::sound_group_id_t{22}, {members.begin(), members.end()}};
    wormedit::ui::workspace_action_t action{};
    action.sound_import.items = {item};
    action.sound_import.groups = {group};
    workspace_action_snapshot_t snapshot{action};
    path = name = group_name = "overwritten";
    members[0] = 99;
    action.sound_import.items[0].path = "overwritten";
    action.sound_import.items[0].name.clear();
    action.sound_import.groups[0].name.clear();
    action.sound_import.groups[0].member_indices[0] = 99;
    CHECK(std::string{snapshot.get().sound_import.items[0].path} == "/tmp/kick01.wav");
    CHECK(std::string{snapshot.get().sound_import.items[0].name} == "Kick");
    CHECK(std::string{snapshot.get().sound_import.groups[0].name} == "Drums");
    CHECK(snapshot.get().sound_import.groups[0].member_indices[0] == 0);
    CHECK(snapshot.get().sound_import.groups[0].existing_group_id.value == 22);
}

TEST_CASE("Headless Compose keeps backward wheel navigation available during trailing audio",
          "[frontend-state][event-harness][playhead-tail]") {
    nuklear_event_harness_t harness;
    REQUIRE(harness.ready());
    auto& view = harness.view();
    view.transport_available = true;
    view.transport_playing = true;
    view.transport_frame = 9 * 44100;
    view.transport_end_frame = 12 * 44100;
    view.transport_sample_rate = 44100;
    static_cast<void>(harness.frame());
    SDL_Event wheel{};
    wheel.type = SDL_EVENT_MOUSE_WHEEL;
    wheel.wheel.y = 1.0f;
    wheel.wheel.mouse_x = 480.0f;
    wheel.wheel.mouse_y = 400.0f;
    const auto tail_action = harness.frame(std::span{&wheel, 1});
    REQUIRE(tail_action.get().input.compose_viewport_inputs.size() == 1);
    CHECK(tail_action.get().input.compose_viewport_inputs[0].kind ==
          WORM_UI_COMPOSE_VIEWPORT_INPUT_COARSE_WHEEL);
    CHECK(tail_action.get().input.compose_viewport_inputs[0].delta_y != 0.0);
    view.transport_playing = false;
    const auto stopped_action = harness.frame(std::span{&wheel, 1});
    REQUIRE(stopped_action.get().input.compose_viewport_inputs.size() == 1);
    CHECK(stopped_action.get().input.compose_viewport_inputs[0].delta_y != 0.0);
}

TEST_CASE("Selecting the silent source emits a source payload and keeps Draw active",
          "[frontend-state][event-harness][draw]") {
    nuklear_event_harness_t harness;
    REQUIRE(harness.ready());
    auto& view = harness.view().compose;
    view.note_paint_mode_active = true;
    (void)harness.frame();
    auto& state = worm_ui_nuklear_compose_state();
    state.pointer_capture.draw_source = {wormedit::ui::draw_source_kind_t::sound, {40}};
    wormedit::ui::workspace_action_t picked{};
    worm_ui_nuklear_pick_draw_source(state, picked, {});
    expect_draw(picked.input.compose_inputs.size() == 1);
    expect_draw(picked.input.compose_inputs[0].kind == WORM_UI_COMPOSE_INPUT_DRAW_SOURCE);
    expect_draw(!picked.input.compose_inputs[0].resource_role &&
                picked.input.compose_inputs[0].resource_id.value == 0);
    const auto click = click_at(harness, 300, 400);
    expect_draw(has_draw_input(click, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN, 1));
    const auto* begin = find_compose_input(click, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN);
    expect_draw(begin && begin->resource_id.value == 0);
    expect_draw(view.note_paint_mode_active);
}

namespace {

struct close_dialog_fixture_t {
    nuklear_event_harness_t harness{1280, 900};
    close_dialog_fixture_t(bool application = false, const char* status = "") {
        REQUIRE(harness.ready());
        auto& view = harness.view();
        view.close_confirmation = {.visible = true, .application = application, .has_native_path = true,
                                   .project_id = wormedit::song_id_t{5}, .revision = 9, .status_text = status};
        (void)harness.frame();
        (void)harness.frame();
    }
    // The first non-empty close decision across the frames of one gesture.
    static auto decision_of(const std::vector<workspace_action_snapshot_t>& frames)
        -> std::optional<wormedit::ui::workspace_action_t> {
        for (const auto& frame : frames)
            if (frame.get().close.decision != WORM_UI_CLOSE_NONE) return frame.get();
        return std::nullopt;
    }
    auto click_button(const char* label) {
        const auto center = harness.drawn_text_center(label);
        REQUIRE(center);
        return click_at(harness, center->first, center->second);
    }
    auto press_key(SDL_Keycode key, SDL_Scancode scancode) {
        const auto down = key_event(SDL_EVENT_KEY_DOWN, key, scancode);
        std::vector<workspace_action_snapshot_t> frames{harness.frame(std::span{&down, 1})};
        const auto up = key_event(SDL_EVENT_KEY_UP, key, scancode);
        frames.push_back(harness.frame(std::span{&up, 1}));
        return frames;
    }
};

} // namespace

TEST_CASE("Unsaved changes shows the shared dialog text and no notification text",
          "[frontend-state][event-harness][dialog][close-confirmation]") {
    {
    close_dialog_fixture_t project;
    const auto& text = project.harness.drawn_text();
    CHECK(text.find("Unsaved changes") != std::string::npos);
    CHECK(text.find("Save your changes before closing this project?") != std::string::npos);
    CHECK(text.find("Discard changes") != std::string::npos);
    CHECK(text.find("Cancel") != std::string::npos);
    CHECK(text.find("Save failed") == std::string::npos);
    }
    close_dialog_fixture_t application{true};
    CHECK(application.harness.drawn_text().find("Save your changes before quitting WormEdit?") !=
          std::string::npos);
}

TEST_CASE("Unsaved changes buttons emit their decisions with the stamps",
          "[frontend-state][event-harness][dialog][close-confirmation]") {
    {
        close_dialog_fixture_t f;
        const auto decided = close_dialog_fixture_t::decision_of(f.click_button("Cancel"));
        REQUIRE(decided);
        CHECK(decided->close.decision == WORM_UI_CLOSE_CANCEL);
        CHECK(decided->close.project_id.value == 5);
        CHECK(decided->close.revision == 9);
    }
    {
        close_dialog_fixture_t f;
        const auto decided = close_dialog_fixture_t::decision_of(f.click_button("Discard changes"));
        REQUIRE(decided);
        CHECK(decided->close.decision == WORM_UI_CLOSE_DISCARD);
    }
    {
        close_dialog_fixture_t f;
        const auto decided = close_dialog_fixture_t::decision_of(f.click_button("Save"));
        REQUIRE(decided);
        CHECK(decided->close.decision == WORM_UI_CLOSE_SAVE);
        CHECK(decided->kind == WORM_UI_WORKSPACE_ACTION_SAVE_PROJECT);
        CHECK(decided->close.project_id.value == 5);
        CHECK(decided->close.revision == 9);
    }
}

TEST_CASE("Unsaved changes maps Escape to cancel and Enter to save",
          "[frontend-state][event-harness][dialog][close-confirmation]") {
    {
        close_dialog_fixture_t f;
        const auto decided = close_dialog_fixture_t::decision_of(f.press_key(SDLK_ESCAPE, SDL_SCANCODE_ESCAPE));
        REQUIRE(decided);
        CHECK(decided->close.decision == WORM_UI_CLOSE_CANCEL);
    }
    {
        close_dialog_fixture_t f;
        const auto decided = close_dialog_fixture_t::decision_of(f.press_key(SDLK_RETURN, SDL_SCANCODE_RETURN));
        REQUIRE(decided);
        CHECK(decided->close.decision == WORM_UI_CLOSE_SAVE);
        CHECK(decided->kind == WORM_UI_WORKSPACE_ACTION_SAVE_PROJECT);
    }
}

TEST_CASE("Unsaved changes shows a status line only for a failed save",
          "[frontend-state][event-harness][dialog][close-confirmation]") {
    close_dialog_fixture_t f{false, "Save failed: disk full"};
    CHECK(f.harness.drawn_text().find("Save failed: disk full") != std::string::npos);
}

TEST_CASE("Opening progress exposes Cancel on loaded and empty workspaces",
          "[frontend-state][event-harness][file-jobs]") {
    nuklear_event_harness_t harness{960, 720};
    REQUIRE(harness.ready());
    harness.view().project_loaded = GENERATE(true, false);
    harness.view().file_jobs.opening = {.active = true, .completed = 32, .total = 64,
                                       .label = "Reading chart"};
    (void)harness.frame();
    (void)harness.frame();
    REQUIRE(harness.drawn_text().find("Reading chart") != std::string::npos);
    const auto button = harness.drawn_text_center("Cancel");
    REQUIRE(button);
    const auto actions = wormedit::test::click_at(harness, button->first, button->second);
    REQUIRE(std::ranges::any_of(actions, [](const auto& action) {
        return action.get().file_jobs.cancel_open;
    }));
}

TEST_CASE("Export and preview progress emit their respective cancellation actions",
          "[frontend-state][event-harness][file-jobs]") {
    nuklear_event_harness_t harness{960, 900};
    require_project_access(static_cast<bool>(harness.ready()));
    const bool preview = GENERATE(false, true);
    auto& jobs = harness.view().file_jobs;
    auto& job = preview ? jobs.preview : jobs.exporting;
    job = {.active = true, .completed = 1, .total = 3, .label = "Checking artifacts"};
    (void)harness.frame();
    (void)harness.frame();
    const auto button = harness.drawn_text_center("Cancel");
    require_project_access(static_cast<bool>(button));
    const auto actions = wormedit::test::click_at(harness, button->first, button->second);
    require_project_access(static_cast<bool>(std::ranges::any_of(actions, [preview](const auto& action) {
        const auto& cancel = action.get().file_jobs;
        return preview ? cancel.cancel_preview : cancel.cancel_export;
    })));
    require_project_access(std::ranges::all_of(actions, [](const auto& action) {
        return action.get().input.compose_inputs.size() == 0;
    }));
    job.cancelling = true;
    (void)harness.frame();
    const auto disabled = wormedit::test::click_at(harness, button->first, button->second);
    require_project_access(static_cast<bool>(std::ranges::none_of(disabled, [](const auto& action) {
        return action.get().file_jobs.cancel_export || action.get().file_jobs.cancel_preview;
    })));
}

TEST_CASE("Recovery scrolls owned candidates beyond the four visible row budget",
          "[frontend-state][event-harness][recovery]") {
    nuklear_event_harness_t harness{1280, 900};
    REQUIRE(harness.ready());
    auto& view = harness.view();
    view.setup->visible = false;
    view.recovery_panel_visible = true;
    view.recovery_has_actionable_candidate = true;
    view.recovery_heading = "Project recovery";
    std::array<std::string, 8> paths;
    for (std::size_t index = 0; index < paths.size(); ++index) {
        paths[index] = "recovery-row-" + std::to_string(index);
        view.recovery_candidates.push_back({.path_label = paths[index].c_str(),
            .summary = "Retained candidate",
            .actions = {wormedit::native_project_recovery_action_t::inspect_read_only},
            .row_index = index, .candidate_index = index});
    }
    (void)harness.frame();
    CHECK(view.has_scrollable_recovery());
    CHECK(harness.drawn_text().find("recovery-row-7") == std::string::npos);
    SDL_Event wheel{};
    wheel.type = SDL_EVENT_MOUSE_WHEEL;
    wheel.wheel.type = SDL_EVENT_MOUSE_WHEEL;
    wheel.wheel.y = -20.0f;
    wheel.wheel.mouse_x = 200.0f;
    wheel.wheel.mouse_y = 180.0f;
    const std::array<SDL_Event, 2> scroll{mouse_motion(200.0f, 180.0f), wheel};
    (void)harness.frame(scroll);
    (void)harness.frame();
    CHECK(harness.drawn_text().find("recovery-row-7") != std::string::npos);
}

TEST_CASE("Owned shortcut batches retain the admission limit and discard overflow",
          "[frontend-state][event-harness][input-admission]") {
    const bool overflow = GENERATE(false, true);
    nuklear_event_harness_t harness;
    REQUIRE(harness.ready());
    (void)harness.frame();
    const std::vector events(wormedit::ui::shortcut_event_admission_limit + (overflow ? 1 : 0),
        key_event(SDL_EVENT_KEY_DOWN, SDLK_F12, SDL_SCANCODE_F12));
    const auto output = harness.frame(events);
    CHECK(output.get().input.shortcuts.overflowed == overflow);
    CHECK(output.get().input.shortcuts.events.size() == (overflow ? 0 : wormedit::ui::shortcut_event_admission_limit));
}
