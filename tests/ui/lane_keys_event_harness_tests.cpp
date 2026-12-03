#include "nuklear_event_harness.h"
#include "sys/preferences/lane_keys_runtime.h"
#include <wormedit/core/lane_profiles.h>
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <array>
#include <span>
#include <source_location>

using namespace wormedit;
using namespace wormedit::sys;
namespace {
void check_lane_keys(bool value, std::source_location where = std::source_location::current()) {
    INFO("lane-key check at " << where.line());
    CHECK(value);
}
struct lane_keys_fixture_t {
    nuklear_event_harness_t harness;
    document_history_t history;
    program_preferences_runtime_t program;
    lane_keys_runtime_t runtime;
    lane_keys_fixture_t(int width = 1280, int height = 900, bool double_play = false) : harness{width, height} {
        REQUIRE(harness.ready());
        const auto profile = double_play ? make_bms_14k_profile() : make_bms_7k_profile();
        history = document_history_t::from({.id = song_id_t{1}, .revision = 3,
            .charts = {{.id = chart_id_t{2}, .source_family = format_family_t::bms,
                .measures = {{.id = measure_id_t{3}}},
                .lane_layouts = {{.id = object_id_t{4}, .position = {measure_id_t{3}, 0},
                                  .layout = profile.layout}}, .input_profile = profile.input}}});
        REQUIRE(runtime.open(history.document, chart_id_t{2}, {measure_id_t{3}, 0}, program.preferences));
        harness.view().lane_keys = &runtime.view();
        (void)harness.frame();
        (void)harness.frame();
    }
    auto click(std::string_view label) -> ui::lane_keys_action_t {
        INFO("click " << label);
        const auto center = harness.drawn_text_center(label);
        REQUIRE(center);
        ui::lane_keys_action_t action;
        for (const auto& frame : test::click_at(harness, center->first, center->second))
            if (frame.get().lane_keys.kind != ui::lane_keys_action_kind_t::none)
                action = frame.get().lane_keys;
        return action;
    }
    void dispatch(const ui::lane_keys_action_t& action) {
        (void)runtime.dispatch(action, program);
        (void)harness.frame();
    }
    void select_lane() {
        const auto tooltip = "Bind " + runtime.view().lanes[1].name;
        for (const auto& frame : harness.click_widget(tooltip))
            (void)runtime.dispatch(frame.get().lane_keys, program);
        (void)harness.frame();
    }
    void key(SDL_Keycode code, SDL_Scancode scancode) {
        SDL_Event event{};
        event.type = SDL_EVENT_KEY_DOWN;
        event.key.key = code;
        event.key.scancode = scancode;
        event.key.down = true;
        const auto snapshot = harness.frame(std::span{&event, 1});
        const auto& action = snapshot.get();
        check_lane_keys(action.input.compose_inputs.size() == 0);
        check_lane_keys(action.input.compose_viewport_inputs.size() == 0);
        runtime.capture(action.input.shortcuts.events);
        (void)runtime.dispatch(action.lane_keys, program);
        event.type = SDL_EVENT_KEY_UP;
        event.key.down = false;
        (void)harness.frame(std::span{&event, 1});
    }
    auto selected_usage() const -> std::uint16_t {
        const auto& view = runtime.view();
        const auto lane = std::ranges::find(view.lanes, view.selected, &ui::lane_key_lane_view_t::id);
        REQUIRE(lane != view.lanes.end());
        return lane->usage;
    }
};
}

TEST_CASE("Lane-key dialog captures a physical key and Backspace unbinds it before Apply",
          "[frontend-state][event-harness][lane-keys]") {
    lane_keys_fixture_t fixture;
    fixture.select_lane();
    check_lane_keys(fixture.runtime.view().capturing);
    fixture.key(SDLK_A, SDL_SCANCODE_A);
    check_lane_keys(fixture.selected_usage() == SDL_SCANCODE_A);
    check_lane_keys(fixture.program.preferences.lane_keys.layouts.empty());
    fixture.select_lane();
    fixture.key(SDLK_BACKSPACE, SDL_SCANCODE_BACKSPACE);
    check_lane_keys(fixture.selected_usage() == 0);
    fixture.dispatch(fixture.click("Apply"));
    check_lane_keys(!fixture.runtime.view().visible);
    REQUIRE_FALSE(fixture.program.preferences.lane_keys.layouts.empty());
    const auto& saved = fixture.program.preferences.lane_keys.layouts.begin()->second;
    check_lane_keys(saved.keys[1] == 0);
    check_lane_keys(fixture.history.undo.empty());
    check_lane_keys(fixture.history.document.revision == 3);
}

TEST_CASE("Lane-key duplicates disable Apply and choosing a preset restores valid bindings",
          "[frontend-state][event-harness][lane-keys]") {
    lane_keys_fixture_t fixture;
    fixture.select_lane();
    fixture.key(SDLK_1, SDL_SCANCODE_1);
    check_lane_keys(!fixture.runtime.view().can_apply);
    check_lane_keys(fixture.click("Apply").kind == ui::lane_keys_action_kind_t::none);
    check_lane_keys(fixture.program.preferences.lane_keys.layouts.empty());
    fixture.dispatch(fixture.click("Custom"));
    fixture.dispatch(fixture.click("Wormedit default"));
    check_lane_keys(fixture.runtime.view().can_apply);
    fixture.dispatch(fixture.click("Apply"));
    auto second = fixture.history.document.charts.front();
    for (auto& lane : second.lane_layouts.front().layout.lanes) lane.id.value += 100;
    for (auto& binding : second.input_profile.bindings) binding.lane.value += 100;
    lane_key_profile_cache_t cache;
    const auto& resolved = cache.resolve(fixture.program.preferences.lane_keys,
        second.lane_layouts.front().layout, second.input_profile);
    check_lane_keys(resolved.bindings.front().lane.value == second.input_profile.bindings.front().lane.value);
    check_lane_keys(resolved.bindings.front().key == physical_key_t::digit_1);
}

TEST_CASE("Lane-key capture refuses editing keys and Escape keeps the current key",
          "[frontend-state][event-harness][lane-keys]") {
    lane_keys_fixture_t fixture;
    fixture.select_lane();
    const auto before = fixture.selected_usage();
    fixture.key(SDLK_SPACE, SDL_SCANCODE_SPACE);
    check_lane_keys(fixture.selected_usage() == before);
    check_lane_keys(fixture.runtime.view().diagnostic.find("letter or digit") != std::string::npos);
    fixture.key(SDLK_ESCAPE, SDL_SCANCODE_ESCAPE);
    check_lane_keys(!fixture.runtime.view().capturing);
    check_lane_keys(fixture.runtime.view().visible);
    fixture.dispatch(fixture.click("Cancel"));
    check_lane_keys(!fixture.runtime.view().visible);
    check_lane_keys(fixture.program.preferences.lane_keys.layouts.empty());
}

TEST_CASE("Lane-key draft closes if its captured layout disappears", "[frontend-state][event-harness][lane-keys]") {
    lane_keys_fixture_t fixture;
    fixture.history.document.charts.front().lane_layouts.clear();
    fixture.runtime.refresh(fixture.history.document);
    check_lane_keys(!fixture.runtime.view().visible);
    check_lane_keys(fixture.program.preferences.lane_keys.layouts.empty());
}

TEST_CASE("Applying a captured lane key also changes a second chart with different lane IDs",
          "[frontend-state][event-harness][lane-keys]") {
    lane_keys_fixture_t fixture;
    fixture.select_lane();
    fixture.key(SDLK_A, SDL_SCANCODE_A);
    fixture.dispatch(fixture.click("Apply"));
    auto second = fixture.history.document.charts.front();
    for (auto& lane : second.lane_layouts.front().layout.lanes) lane.id.value += 100;
    for (auto& binding : second.input_profile.bindings) binding.lane.value += 100;
    lane_key_profile_cache_t cache;
    const auto& profile = cache.resolve(fixture.program.preferences.lane_keys,
        second.lane_layouts.front().layout, second.input_profile);
    const auto lane_id = lane_id_t{fixture.runtime.view().selected.value + 100};
    const auto binding = std::ranges::find(profile.bindings, lane_id, &lane_binding_t::lane);
    REQUIRE(binding != profile.bindings.end());
    check_lane_keys(binding->key == physical_key_t::key_a);
    check_lane_keys(second.input_profile != profile);
}

TEST_CASE("Lane-key Reset remains a draft until Apply and Cancel preserves the saved override",
          "[frontend-state][event-harness][lane-keys]") {
    lane_keys_fixture_t fixture;
    fixture.select_lane();
    fixture.key(SDLK_A, SDL_SCANCODE_A);
    fixture.dispatch(fixture.click("Apply"));
    const auto saved = fixture.program.preferences.lane_keys;
    REQUIRE(fixture.runtime.open(fixture.history.document, chart_id_t{2}, {measure_id_t{3}, 0}, fixture.program.preferences));
    (void)fixture.harness.frame();
    fixture.dispatch(fixture.click("Reset to preset"));
    check_lane_keys(fixture.program.preferences.lane_keys == saved);
    fixture.dispatch(fixture.click("Cancel"));
    check_lane_keys(fixture.program.preferences.lane_keys == saved);
    REQUIRE(fixture.runtime.open(fixture.history.document, chart_id_t{2}, {measure_id_t{3}, 0}, fixture.program.preferences));
    (void)fixture.harness.frame();
    fixture.dispatch(fixture.click("Reset to preset"));
    fixture.dispatch(fixture.click("Apply"));
    check_lane_keys(fixture.program.preferences.lane_keys.layouts.empty());
}

TEST_CASE("Lane-key dialog keeps Apply reachable at 800 by 700", "[frontend-state][event-harness][lane-keys]") {
    lane_keys_fixture_t fixture{800, 700};
    const auto center = fixture.harness.drawn_text_center("Apply");
    REQUIRE(center);
    check_lane_keys(center->second < 700);
    check_lane_keys(fixture.click("Apply").kind == ui::lane_keys_action_kind_t::apply);
}

TEST_CASE("DP7 dialog offers the real interleaved preset and applies Wormedit keys in stage order",
          "[frontend-state][event-harness][lane-keys]") {
    lane_keys_fixture_t fixture{1280, 900, true};
    check_lane_keys(fixture.runtime.view().can_interleave);
    check_lane_keys(fixture.runtime.view().preset == ui::lane_key_preset_t::ibmsc);
    fixture.dispatch(fixture.click("iBMSC interleaved (DP)"));
    fixture.dispatch(fixture.click("Wormedit default"));
    check_lane_keys(fixture.runtime.view().lanes[0].usage == SDL_SCANCODE_1);
    check_lane_keys(fixture.runtime.view().lanes[1].usage == SDL_SCANCODE_Q);
    check_lane_keys(fixture.runtime.view().lanes[8].usage == SDL_SCANCODE_Y);
    check_lane_keys(fixture.runtime.view().lanes[8].right_stage);
    check_lane_keys(fixture.runtime.view().can_apply);
    fixture.dispatch(fixture.click("Apply"));
    check_lane_keys(!fixture.runtime.view().visible);
    check_lane_keys(fixture.program.preferences.lane_keys.layouts.size() == 1);
}

namespace {
auto key_frame(nuklear_event_harness_t& harness, SDL_Scancode scancode, SDL_Keycode keycode, bool down,
               SDL_Keymod modifiers = SDL_KMOD_NONE) -> workspace_action_snapshot_t {
    SDL_Event key{};
    key.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    key.key.key = keycode;
    key.key.scancode = scancode;
    key.key.down = down;
    return harness.frame(std::span{&key, 1}, modifiers);
}
} // namespace

TEST_CASE("A lane key press reaches its lane instead of a command bound to the same key",
          "[frontend-state][event-harness][lane-keys]") {
    nuklear_event_harness_t harness;
    REQUIRE(harness.ready());
    // DP7's left-hand lanes sit on Q/W/E/R, where osu! hitsound shortcuts also live.
    harness.view().compose.lane_key_bindings = {{.scancode = SDL_SCANCODE_W, .lane_id = {1}}};
    harness.view().compose.note_paint_mode_active = true;
    (void)harness.frame();
    const auto bare = key_frame(harness, SDL_SCANCODE_W, SDLK_W, true);
    check_lane_keys(bare.get().input.shortcuts.events.empty());
    check_lane_keys(std::ranges::any_of(bare.get().input.compose_inputs, [](const auto& input) {
        return input.kind == WORM_UI_COMPOSE_INPUT_LANE_KEY_PRESS;
    }));
    (void)key_frame(harness, SDL_SCANCODE_W, SDLK_W, false);
    // Alt is never a lane modifier, so Alt+W still reaches the command registry.
    const auto alt = key_frame(harness, SDL_SCANCODE_W, SDLK_W, true, SDL_KMOD_ALT);
    check_lane_keys(alt.get().input.shortcuts.events.size() == 1);
}

TEST_CASE("Lane-key dialog captures a key that Compose already uses as a lane key",
          "[frontend-state][event-harness][lane-keys]") {
    lane_keys_fixture_t fixture{1280, 900, true};
    fixture.harness.view().compose.lane_key_bindings = {{.scancode = SDL_SCANCODE_W, .lane_id = {1}}};
    fixture.harness.view().compose.note_paint_mode_active = true;
    (void)fixture.harness.frame();
    fixture.select_lane();
    check_lane_keys(fixture.runtime.view().capturing);
    fixture.key(SDLK_W, SDL_SCANCODE_W);
    check_lane_keys(fixture.selected_usage() == SDL_SCANCODE_W);
    check_lane_keys(!fixture.runtime.view().capturing);
}

TEST_CASE("A lane key Compose ignores in idle Select still reaches its command",
          "[frontend-state][event-harness][lane-keys]") {
    nuklear_event_harness_t harness;
    REQUIRE(harness.ready());
    // Select tool, nothing selected, Note Paint off: the lane handler takes no action.
    harness.view().compose.lane_key_bindings = {{.scancode = SDL_SCANCODE_L, .lane_id = {1}}};
    (void)harness.frame();
    const auto shifted = key_frame(harness, SDL_SCANCODE_L, SDLK_L, true, SDL_KMOD_SHIFT);
    check_lane_keys(shifted.get().input.compose_inputs.empty());
    check_lane_keys(shifted.get().input.shortcuts.events.size() == 1);
}

namespace {
auto lane_key_event(SDL_Scancode scancode, SDL_Keycode keycode, bool down, bool repeat = false) -> SDL_Event {
    SDL_Event key{};
    key.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    key.key.key = keycode;
    key.key.scancode = scancode;
    key.key.down = down;
    key.key.repeat = repeat;
    return key;
}

auto has_lane_press(const workspace_action_snapshot_t& snapshot) -> bool {
    return std::ranges::any_of(snapshot.get().input.compose_inputs, [](const auto& input) {
        return input.kind == WORM_UI_COMPOSE_INPUT_LANE_KEY_PRESS;
    });
}

void paint_on_w(nuklear_event_harness_t& harness) {
    harness.view().compose.lane_key_bindings = {{.scancode = SDL_SCANCODE_W, .lane_id = {1}}};
    harness.view().compose.note_paint_mode_active = true;
    (void)harness.frame();
}
} // namespace

TEST_CASE("A held lane key keeps its auto-repeats away from commands until release",
          "[frontend-state][event-harness][lane-keys]") {
    nuklear_event_harness_t harness;
    REQUIRE(harness.ready());
    paint_on_w(harness);
    check_lane_keys(key_frame(harness, SDL_SCANCODE_W, SDLK_W, true).get().input.shortcuts.events.empty());
    (void)harness.frame();
    const auto repeat_event = lane_key_event(SDL_SCANCODE_W, SDLK_W, true, true);
    const auto repeat = harness.frame(std::span{&repeat_event, 1});
    check_lane_keys(repeat.get().input.shortcuts.events.empty());
    (void)key_frame(harness, SDL_SCANCODE_W, SDLK_W, false);
    (void)harness.frame();
    // Released and idle again: W is no longer owned, so with Note Paint off it is a shortcut.
    harness.view().compose.note_paint_mode_active = false;
    (void)harness.frame();
    check_lane_keys(key_frame(harness, SDL_SCANCODE_W, SDLK_W, true).get().input.shortcuts.events.size() == 1);
}

TEST_CASE("A lane key pressed and released within one frame stays with the lane",
          "[frontend-state][event-harness][lane-keys]") {
    nuklear_event_harness_t harness;
    REQUIRE(harness.ready());
    paint_on_w(harness);
    const std::array tap{lane_key_event(SDL_SCANCODE_W, SDLK_W, true),
                         lane_key_event(SDL_SCANCODE_W, SDLK_W, false)};
    const auto frame = harness.frame(std::span{tap});
    check_lane_keys(has_lane_press(frame));
    check_lane_keys(frame.get().input.shortcuts.events.empty());
}

TEST_CASE("A lane key stays owned through the edit its own press made",
          "[frontend-state][event-harness][lane-keys]") {
    nuklear_event_harness_t harness;
    REQUIRE(harness.ready());
    // Shift+I moves the selected note to I's lane; the edit advances the revision before key-up.
    harness.view().compose.lane_key_bindings = {{.scancode = SDL_SCANCODE_I, .lane_id = {1}}};
    harness.view().compose.selected_note_count = 1;
    (void)harness.frame();
    const auto press = key_frame(harness, SDL_SCANCODE_I, SDLK_I, true, SDL_KMOD_SHIFT);
    check_lane_keys(has_lane_press(press));
    check_lane_keys(press.get().input.shortcuts.events.empty());
    ++harness.view().compose.document_revision;
    harness.view().compose.selected_note_count = 0;
    (void)harness.frame({}, SDL_KMOD_SHIFT);
    const auto repeat_event = lane_key_event(SDL_SCANCODE_I, SDLK_I, true, true);
    const auto repeat = harness.frame(std::span{&repeat_event, 1}, SDL_KMOD_SHIFT);
    check_lane_keys(repeat.get().input.shortcuts.events.empty());
}

TEST_CASE("A fresh press after a lane key's release in the same frame reaches its command",
          "[frontend-state][event-harness][lane-keys]") {
    nuklear_event_harness_t harness;
    REQUIRE(harness.ready());
    harness.view().compose.lane_key_bindings = {{.scancode = SDL_SCANCODE_L, .lane_id = {1}}};
    harness.view().compose.selected_note_count = 1;
    (void)harness.frame();
    const auto first = key_frame(harness, SDL_SCANCODE_L, SDLK_L, true, SDL_KMOD_SHIFT);
    check_lane_keys(has_lane_press(first));
    // The note was already in L's lane: the selection is used up and nothing else changes.
    harness.view().compose.selected_note_count = 0;
    (void)harness.frame({}, SDL_KMOD_SHIFT);
    const std::array again{lane_key_event(SDL_SCANCODE_L, SDLK_L, false),
                           lane_key_event(SDL_SCANCODE_L, SDLK_L, true)};
    const auto frame = harness.frame(std::span{again}, SDL_KMOD_SHIFT);
    check_lane_keys(!has_lane_press(frame));
    check_lane_keys(frame.get().input.shortcuts.events.size() == 1);
}

TEST_CASE("A modal taking input ends ownership of a held lane key",
          "[frontend-state][event-harness][lane-keys]") {
    nuklear_event_harness_t harness;
    REQUIRE(harness.ready());
    paint_on_w(harness);
    check_lane_keys(has_lane_press(key_frame(harness, SDL_SCANCODE_W, SDLK_W, true)));
    // A project modal opens while W is held; its release and a fresh press go to the modal.
    harness.view().close_confirmation.visible = true;
    (void)harness.frame();
    const std::array in_modal{lane_key_event(SDL_SCANCODE_W, SDLK_W, false),
                              lane_key_event(SDL_SCANCODE_W, SDLK_W, true)};
    (void)harness.frame(std::span{in_modal});
    harness.view().close_confirmation.visible = false;
    harness.view().compose.note_paint_mode_active = false;
    (void)harness.frame();
    const auto repeat_event = lane_key_event(SDL_SCANCODE_W, SDLK_W, true, true);
    const auto repeat = harness.frame(std::span{&repeat_event, 1});
    check_lane_keys(repeat.get().input.shortcuts.events.size() == 1);
}

TEST_CASE("Every held lane key of a wide layout keeps its repeats",
          "[frontend-state][event-harness][lane-keys]") {
    nuklear_event_harness_t harness;
    REQUIRE(harness.ready());
    constexpr int lanes = 17; // wider than a 16-key table; BMSON Generic 24K has more
    auto& bindings = harness.view().compose.lane_key_bindings;
    bindings.clear();
    for (int lane = 0; lane < lanes; ++lane)
        bindings.push_back({.scancode = static_cast<uint32_t>(SDL_SCANCODE_A + lane),
                            .lane_id = {static_cast<uint64_t>(lane + 1)}});
    harness.view().compose.note_paint_mode_active = true;
    (void)harness.frame();
    for (int lane = 0; lane < lanes; ++lane)
        check_lane_keys(has_lane_press(key_frame(harness, static_cast<SDL_Scancode>(SDL_SCANCODE_A + lane),
                                                 static_cast<SDL_Keycode>(SDLK_A + lane), true)));
    const auto last = static_cast<SDL_Scancode>(SDL_SCANCODE_A + lanes - 1);
    const auto repeat_event = lane_key_event(last, static_cast<SDL_Keycode>(SDLK_A + lanes - 1), true, true);
    const auto repeat = harness.frame(std::span{&repeat_event, 1});
    check_lane_keys(repeat.get().input.shortcuts.events.empty());
}

TEST_CASE("Losing focus ends ownership of a held lane key even if focus returns that frame",
          "[frontend-state][event-harness][lane-keys]") {
    nuklear_event_harness_t harness;
    REQUIRE(harness.ready());
    paint_on_w(harness);
    check_lane_keys(has_lane_press(key_frame(harness, SDL_SCANCODE_W, SDLK_W, true)));
    harness.view().compose.note_paint_mode_active = false;
    (void)harness.frame();
    // Focus leaves and comes back in one batch; W's release happened elsewhere and is pressed anew.
    SDL_Event lost{};
    lost.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    lost.window.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    SDL_Event gained{};
    gained.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
    gained.window.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
    const std::array batch{lost, gained, lane_key_event(SDL_SCANCODE_W, SDLK_W, true)};
    const auto fresh = harness.frame(std::span{batch});
    check_lane_keys(fresh.get().input.shortcuts.events.size() == 1);
    const auto repeat_event = lane_key_event(SDL_SCANCODE_W, SDLK_W, true, true);
    const auto repeat = harness.frame(std::span{&repeat_event, 1});
    check_lane_keys(repeat.get().input.shortcuts.events.size() == 1);
}
