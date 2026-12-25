#include "nuklear_event_harness.h"
#include "ui/frontend/audio_slices_view.h"
#include "ui/frontend/compose_sounds_view.h"
#include "ui/nuklear/audio/audio_state.h"
#include "ui/nuklear/compose/compose_sounds_state.h"
#include "ui/nuklear/compose/compose_state.h"
#include <catch2/catch_test_macros.hpp>
#include <array>
#include <source_location>
#include <utility>

namespace {
using wormedit::asset_id_t;
using wormedit::resource_id_t;

void check(bool condition, std::source_location at = std::source_location::current()) {
    INFO("expectation at line " << at.line());
    CHECK(condition);
}

// Audio Slices with the chart's sounds in Compose's list.
struct fixture_t {
    nuklear_event_harness_t harness{1280, 900};

    fixture_t() {
        auto& workspace = harness.view();
        workspace.active_tab = wormedit::workspace_tab_t::audio_slices;
        workspace.compose.visible = false;
        auto& audio = *workspace.audio_slices;
        audio.visible = true;
        audio.usage_song_id = workspace.project_id;
        audio.document_revision = workspace.document_revision;
        audio.has_chart = true;
        audio.chart_id = workspace.selected_chart_id;
        audio.offset_denominator = 1;
        auto& sounds = *workspace.compose.sounds;
        sounds.host = wormedit::ui::sound_list_host_t::audio_slices;
        sounds.stamp = {.chart_id = workspace.selected_chart_id, .project_id = workspace.project_id,
                        .document_revision = workspace.document_revision};
        sounds.keysounds_available = true;
        sounds.keysound_ids_available = true;
        sounds.keysound_section_projection_available = true;
        for (const auto& [id, name] : {std::pair{101U, "Kick"}, std::pair{102U, "Snare"}, std::pair{103U, "Hat"}}) {
            audio.sound_rows.push_back({.resource_id = resource_id_t{id}, .asset_id = asset_id_t{id}, .name = name,
                                        .kind = wormedit::sound_kind_t::keysound});
            sounds.keysounds.push_back({.resource_id = resource_id_t{id}, .slot = "01", .name = name});
            sounds.keysound_display_rows.push_back(
                {.kind = WORM_UI_COMPOSE_KEYSOUND_SOUND_ROW, .resource_id = resource_id_t{id}});
            sounds.keysound_listed_resource_ids.push_back(id);
            sounds.keysound_all_resource_ids.push_back(id);
        }
        sounds.keysound_total_count = sounds.keysound_display_total_count = sounds.keysounds.size();
        (void)harness.frame();
        (void)harness.frame();
    }

    auto click(const char* label, SDL_Keymod modifiers = SDL_KMOD_NONE) -> std::array<workspace_action_snapshot_t, 2> {
        const auto at = harness.drawn_text_center(label);
        INFO(label);
        REQUIRE(at);
        SDL_Event down{};
        down.type = down.button.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
        down.button.button = SDL_BUTTON_LEFT;
        down.button.down = true;
        down.button.clicks = 1;
        down.button.x = at->first;
        down.button.y = at->second;
        SDL_Event up = down;
        up.type = up.button.type = SDL_EVENT_MOUSE_BUTTON_UP;
        up.button.down = false;
        SDL_Event motion{};
        motion.type = motion.motion.type = SDL_EVENT_MOUSE_MOTION;
        motion.motion.x = at->first;
        motion.motion.y = at->second;
        const std::array press{motion, down};
        const std::array release{motion, up};
        return {harness.frame(press, modifiers), harness.frame(release, modifiers)};
    }
    auto press(SDL_Keycode code, SDL_Scancode scan) -> workspace_action_snapshot_t {
        SDL_Event event{};
        event.type = event.key.type = SDL_EVENT_KEY_DOWN;
        event.key.down = true;
        event.key.key = code;
        event.key.scancode = scan;
        auto result = harness.frame({&event, 1});
        event.type = event.key.type = SDL_EVENT_KEY_UP;
        event.key.down = false;
        (void)harness.frame({&event, 1});
        return result;
    }
    static auto dock_selection() -> const worm_ui_keysound_selection_t& {
        return worm_ui_nuklear_compose_state().sounds->catalog.keysound_selection;
    }
};
} // namespace

TEST_CASE("Audio Slices shows Compose's sound list and opens the sound picked in it",
          "[event-harness][sounds-workflow]") {
    fixture_t fixture;
    check(fixture.harness.drawn_text_center("Groups: all").has_value());
    check(fixture.harness.drawn_text_center("Unused").has_value());
    check(!fixture.harness.drawn_text_center("BMS slots").has_value());

    auto actions = fixture.click("Snare");
    const auto& opened = actions[0].get().kind != WORM_UI_WORKSPACE_ACTION_NONE ? actions[0].get() : actions[1].get();
    check(opened.kind == WORM_UI_WORKSPACE_ACTION_SELECT_AUDIO_ASSET);
    check(opened.asset_selection.audio_resource_id == resource_id_t{102});
    check(worm_ui_nuklear_audio_state().selected_resource_id == 102);

    const auto moved = fixture.press(SDLK_DOWN, SDL_SCANCODE_DOWN);
    check(moved.get().asset_selection.audio_resource_id == resource_id_t{103});
    const auto played = fixture.press(SDLK_SPACE, SDL_SCANCODE_SPACE);
    check(played.get().compose.kind == WORM_UI_COMPOSE_ACTION_AUDITION_SOUND);
    check(played.get().compose.resource.id == resource_id_t{103});
}

TEST_CASE("The sound list and Audio Slices follow each other's selection", "[event-harness][sounds-workflow]") {
    fixture_t fixture;
    (void)fixture.click("Kick");
    // Another part of the editor opens a sound: the list goes to it.
    worm_ui_frontend_select_sound_usage_source(fixture.harness.view().project_id.value, 103, 0, 0);
    (void)fixture.harness.frame();
    check(fixture.dock_selection().primary == 103);

    // Clearing the list's selection leaves the open sound alone.
    worm_ui_keysound_clear(worm_ui_nuklear_compose_state().sounds->catalog.keysound_selection);
    (void)fixture.harness.frame();
    check(fixture.dock_selection().primary == 0);
    check(worm_ui_nuklear_audio_state().selected_resource_id == 103);
}

TEST_CASE("Folding the sounds away widens the waveform and still follows the open sound",
          "[event-harness][sounds-workflow]") {
    fixture_t fixture;
    (void)fixture.click("Kick");
    auto& audio = *fixture.harness.view().audio_slices;
    const auto open = [&](std::uint64_t sound) {
        audio.has_selected_asset = audio.waveform_available = true;
        audio.selected_asset_id = asset_id_t{sound};
        audio.selected_resource_id = resource_id_t{sound};
        audio.total_frames = audio.waveform_end_frame = 480'000;
        audio.sample_rate = 48'000;
        audio.waveform_rows.resize(8);
        (void)fixture.harness.frame();
    };
    const auto toggle = [&](const char* tooltip) {
        (void)fixture.harness.click_widget(tooltip);
        (void)fixture.harness.frame();
    };
    open(101);
    const auto& viewport = worm_ui_nuklear_audio_state().waveform_viewport;
    const auto beside_list = viewport.pixel_width;
    toggle("Hide the sounds, for a wider waveform");
    check(!fixture.harness.drawn_text_center("Properties"));
    check(viewport.pixel_width > beside_list + 200);

    // Compose's list picks another sound, which opens here.
    auto& dock = worm_ui_nuklear_compose_state().sounds->catalog.keysound_selection;
    dock = {.selected = {103}, .anchor = 103, .primary = 103};
    const auto followed = fixture.harness.frame();
    check(followed.get().asset_selection.audio_resource_id == resource_id_t{103});

    toggle("Show the sounds");
    check(fixture.harness.drawn_text_center("Properties").has_value());
    check(viewport.pixel_width == beside_list);

    // Without a sound the list is the way on, so it shows.
    toggle("Hide the sounds, for a wider waveform");
    audio.has_selected_asset = audio.waveform_available = false;
    audio.waveform_rows.clear();
    (void)fixture.harness.frame();
    check(fixture.harness.drawn_text_center("Properties").has_value());
}
