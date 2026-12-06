#include "nuklear_event_harness.h"
#include "ui/nuklear/compose/compose_sounds_state.h"
#include "ui/frontend/compose_sounds_view.h"
#include "ui/nuklear/compose/compose_state.h"
#include "ui/nuklear/compose/compose_sounds_panel.h"
#include "ui/nuklear/compose/compose_ui_window_of.h"

#include <catch2/catch_test_macros.hpp>
#include <array>

namespace {
void enable_slots(nuklear_event_harness_t& harness) {
    (void)harness.frame();
    worm_ui_nuklear_compose_state().sounds->filters.keysound_slots_mode = true;
    harness.view().compose.sounds->sound_slots_projected = true;
    (void)harness.frame();
}
void stage_batch(nuklear_event_harness_t& harness, const char* reason = "") {
    const auto& view = harness.view().compose;
    const std::array<wormedit::ui::sound_slot_import_item_t, 2> items{{
        {"/tmp/sound2.wav", "sound2.wav", {}, "", false},
        {"/tmp/sound10.wav", "sound10.wav", {}, "", false}}};
    REQUIRE(worm_ui_frontend_stage_sound_slot_batch(view.project_id.value, view.chart_id.value,
        view.document_revision, 35, items.data(), items.size(), reason));
    (void)harness.frame();
    (void)harness.frame();  // A dialog fits its content on its second frame.
}
auto click(nuklear_event_harness_t& harness, const char* text) -> workspace_action_snapshot_t {
    const auto center = harness.drawn_text_center(text);
    REQUIRE(center);
    SDL_Event motion{};
    motion.type = SDL_EVENT_MOUSE_MOTION;
    motion.motion.x = center->first;
    motion.motion.y = center->second;
    SDL_Event press{};
    press.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    press.button.button = SDL_BUTTON_LEFT;
    press.button.down = true;
    press.button.x = center->first;
    press.button.y = center->second;
    const std::array down{motion, press};
    const auto pressed = harness.frame(down);
    press.type = SDL_EVENT_MOUSE_BUTTON_UP;
    press.button.down = false;
    const auto released = harness.frame(std::array{motion, press});
    return pressed.get().compose.kind != WORM_UI_COMPOSE_ACTION_NONE ? pressed : released;
}
void check_confirmed_batch(const wormedit::ui::workspace_action_t& action) {
    REQUIRE(action.compose.kind == WORM_UI_COMPOSE_ACTION_CONFIRM_SOUND_SLOT_BATCH);
    CHECK(action.compose.resource.sound_slot == 35);
    REQUIRE(action.sound_import.items.size() == 2);

    CHECK(std::string{action.sound_import.items[0].path} == "/tmp/sound2.wav");
    CHECK(std::string{action.sound_import.items[1].path} == "/tmp/sound10.wav");
}
}

TEST_CASE("WAV batch review keeps ordered paths and original starting slot through confirmation",
          "[event-harness][sound-slot-batch]") {
    nuklear_event_harness_t harness{960, 720};
    REQUIRE(harness.ready());
    enable_slots(harness);
    stage_batch(harness);
    worm_ui_nuklear_compose_state().sounds->catalog.keysound_selected_slot = 100;
    const auto snapshot = click(harness, "Assign files");
    check_confirmed_batch(snapshot.get());
    worm_ui_frontend_sound_slot_batch_result(true, "Imported");
    CHECK_FALSE(worm_ui_nuklear_compose_state().sounds->slots.keysound_slot_batch.open);
}

TEST_CASE("Invalid WAV batches stay visible and cannot confirm", "[event-harness][sound-slot-batch]") {
    nuklear_event_harness_t harness{640, 480};
    REQUIRE(harness.ready());
    enable_slots(harness);
    stage_batch(harness, "One file cannot be decoded.");
    const auto snapshot = click(harness, "Assign files");
    CHECK(snapshot.get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    CHECK(worm_ui_nuklear_compose_state().sounds->slots.keysound_slot_batch.open);
    CHECK(harness.drawn_text().find("One file cannot be decoded.") != std::string::npos);
}

TEST_CASE("Escape and a stale document cancel WAV batch review", "[event-harness][sound-slot-batch]") {
    nuklear_event_harness_t harness;
    REQUIRE(harness.ready());
    enable_slots(harness);
    stage_batch(harness);
    SDL_Event escape{};
    escape.type = SDL_EVENT_KEY_DOWN;
    escape.key.key = SDLK_ESCAPE;
    escape.key.down = true;
    (void)harness.frame(std::array{escape});
    CHECK_FALSE(worm_ui_nuklear_compose_state().sounds->slots.keysound_slot_batch.open);
    stage_batch(harness);
    ++harness.view().compose.document_revision;
    (void)harness.frame();
    CHECK_FALSE(worm_ui_nuklear_compose_state().sounds->slots.keysound_slot_batch.open);
}

TEST_CASE("WAV batch dialog Cancel closes it and Enter confirms",
          "[event-harness][sound-slot-batch][dialog]") {
    {
        nuklear_event_harness_t harness{960, 720};
        REQUIRE(harness.ready());
        enable_slots(harness);
        stage_batch(harness);
        (void)click(harness, "Cancel");
        CHECK_FALSE(worm_ui_nuklear_compose_state().sounds->slots.keysound_slot_batch.open);
    }
    {
        nuklear_event_harness_t harness{960, 720};
        REQUIRE(harness.ready());
        enable_slots(harness);
        stage_batch(harness);
        SDL_Event enter{};
        enter.type = SDL_EVENT_KEY_DOWN;
        enter.key.key = SDLK_RETURN;
        enter.key.scancode = SDL_SCANCODE_RETURN;
        enter.key.down = true;
        const auto snapshot = harness.frame(std::array{enter});
        check_confirmed_batch(snapshot.get());
    }
    {
        nuklear_event_harness_t harness{960, 720};
        REQUIRE(harness.ready());
        enable_slots(harness);
        stage_batch(harness, "One file cannot be decoded.");
        SDL_Event enter{};
        enter.type = SDL_EVENT_KEY_DOWN;
        enter.key.key = SDLK_RETURN;
        enter.key.scancode = SDL_SCANCODE_RETURN;
        enter.key.down = true;
        CHECK(harness.frame(std::array{enter}).get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    }
}

namespace {
void check_retained_audition(const wormedit::ui::workspace_action_t& frame,
                            wormedit::ui::request_stamp_t stamp) {
    REQUIRE(frame.compose.kind == WORM_UI_COMPOSE_ACTION_AUDITION_SOUND);
    CHECK(frame.compose.resource.id.value == 42);
    CHECK(frame.stamp.chart_id == stamp.chart_id);
    CHECK(frame.stamp.project_id == stamp.project_id);
    CHECK(frame.stamp.document_revision == stamp.document_revision);
}

void check_queued_draw_source(const wormedit::ui::frame_input_t& input,
                              const compose_sounds_state_t& sounds) {
    REQUIRE(input.compose_inputs.size() == 1);
    CHECK(input.compose_inputs.front().kind == WORM_UI_COMPOSE_INPUT_DRAW_SOURCE);
    CHECK(input.compose_inputs.front().resource_id.value == 55);
    CHECK(sounds.catalog.armed_from_sounds_dock);
}
}

TEST_CASE("Sounds keeps the first Compose request stamp and queues Draw-source input separately",
          "[event-harness][sounds]") {
    using wormedit::ui::nuklear::compose_sounds_actions_t;
    using wormedit::ui::nuklear::compose_sounds_input_t;
    const wormedit::ui::request_stamp_t first_stamp{{7}, {8}, 9};
    const wormedit::ui::request_stamp_t second_stamp{{17}, {18}, 19};
    wormedit::ui::workspace_action_t frame{};
    auto window = wormedit::ui::compose_ui_window_of(frame);
    compose_sounds_actions_t first{window.compose, window.stamp, first_stamp,
                                   window.menu_command_id, window.sound_import};
    compose_sounds_actions_t second{window.compose, window.stamp, second_stamp,
                                    window.menu_command_id, window.sound_import};
    worm_ui_nuklear_compose_state_t state;
    compose_sounds_input_t input{state, window};

    first.audition({42});
    CHECK_FALSE(second.is_available());
    CHECK_FALSE(second.relink_fallback({55}, 1));
    input.arm_draw_sound({55});

    check_retained_audition(frame, first_stamp);
    check_queued_draw_source(frame.input, *state.sounds);
}
