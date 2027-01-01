#include "ui/frontend/audio_slices_view.h"
#include "../sys/compose_window_overloads_sound.h"
#include "compose_event_fixture.h"
#include "nuklear_event_harness.h"
#include "nuklear_event_steps.h"
#include "sys/compose/actions/compose_sound_actions.h"
#include "ui/frontend/compose_bga_catalog_view.h"
#include "ui/frontend/compose_sounds_view.h"
#include "ui/nuklear/app/frontend_compose_input.h"
#include "ui/nuklear/audio/audio_state.h"
#include "ui/nuklear/compose/compose_bga_catalog_state.h"
#include "ui/nuklear/compose/compose_sounds_state.h"
#include "ui/nuklear/compose/compose_state.h"
#include "ui/nuklear/resources/sound_import_runtime.h"
#include <wormedit/core/command.h>
#include <wormedit/core/resource_assignment.h>
#include <wormedit/formats/native_project.h>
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

namespace {
void check_bga_dock(bool value) { CHECK(value); }
void check_draw_source(bool value) { CHECK(value); }
void check_sound_slot_hidden(const std::string& drawn_text) {
    CHECK(drawn_text.find("0A  kick.wav") == std::string::npos);
}
} // namespace

TEST_CASE("Selecting a sound keeps note painting armed with that sound and preserves advance",
          "[frontend-state][event-harness][sound-paint]") {
    nuklear_event_harness_t harness{1600, 900};
    REQUIRE(harness.ready());
    auto& view = harness.view().compose;
    const std::array<wormedit::ui::compose_keysound_row_view_t, 2> rows{{
        {.resource_id = wormedit::resource_id_t{1400}, .slot = "01", .name = "kick.wav"},
        {.resource_id = wormedit::resource_id_t{1500}, .slot = "02", .name = "kick2.wav"}}};
    view.sounds->keysounds.assign(std::begin(rows), std::end(rows));
    view.sounds->keysounds_available = true;
    (void)harness.frame();
    auto& state = worm_ui_nuklear_compose_state();
    state.dock_layout.layout.show(wormedit::dock_panel_t::sounds, true);
    state.resource_picker.auto_increment_on_place = true;
    view.note_paint_mode_active = true;
    (void)harness.frame();
    const auto kick_row = harness.drawn_text_center("kick.wav");
    REQUIRE(kick_row);
    const auto actions = click_at(harness, kick_row->first, kick_row->second, true);
    CHECK_FALSE(std::ranges::any_of(actions, [](const auto& action) {
        return action.get().compose.kind == WORM_UI_COMPOSE_ACTION_TOGGLE_NOTE_PAINT_MODE;
    }));
    CHECK(state.resource_picker.armed_resource_id == 1400);
    check_draw_source(state.pointer_capture.draw_source.is_sound());
    check_draw_source(state.pointer_capture.draw_source.id.value == 1400);
    CHECK(state.sounds->catalog.armed_from_sounds_dock);
    CHECK(state.resource_picker.resource_pointer_mode == worm_ui_nuklear_compose_resource_pointer_mode_t::off);
    worm_ui_nuklear_advance_resource_picker(1400, 0);
    CHECK(state.resource_picker.armed_resource_id == 1500);
    CHECK(state.sounds->catalog.keysound_selection.primary == 1500);
}

TEST_CASE("BGA dock reuses list selection and arms resources outside the drawer window", "[frontend-state][event-harness][bga]") {
    nuklear_event_harness_t harness{1600, 900};
    REQUIRE(harness.ready());
    auto& view = harness.view().compose;
    const std::array<std::uint64_t, 2> ids{1400, 1500};
    const std::array<wormedit::ui::compose_bga_row_view_t, 2> rows{{
        {.resource_id = wormedit::resource_id_t{1400}, .slot = "01", .name = "clip.png", .use_count = 2},
        {.resource_id = wormedit::resource_id_t{1500}, .slot = "02", .name = "missing.png", .missing = true}}};
    view.bga_catalog->rows.assign(std::begin(rows), std::end(rows)); view.bga_catalog->rows.resize(rows.size());
    view.bga_catalog->total_matching = ids.size(); view.bga_catalog->matching_ids.assign(std::begin(ids), std::end(ids)); view.bga_catalog->search = "";
    view.bga_catalog->advance_ids.assign(std::begin(ids), std::end(ids)); view.bga_catalog->advance_ids.resize(1);
    (void)harness.frame();
    auto& state = worm_ui_nuklear_compose_state();
    state.dock_layout.layout.show(wormedit::dock_panel_t::images, true);
    (void)harness.frame();
    REQUIRE(state.bga_catalog->bga_list_valid);
    check_bga_dock(harness.drawn_text().find("clip.png") != std::string::npos);
    check_bga_dock(harness.drawn_text().find("01  clip.png") == std::string::npos);
    INFO("BGA bounds " << state.bga_catalog->bga_list_x << "," << state.bga_catalog->bga_list_y << "," << state.bga_catalog->bga_list_width << "," << state.bga_catalog->bga_list_height);
    const auto clip = harness.drawn_text_center("clip.png");
    REQUIRE(clip);
    (void)click_at(harness, clip->first, clip->second, true);
    check_bga_dock(state.bga_catalog->bga_selection.primary == 1400);
    check_bga_dock(state.resource_picker.armed_resource_id == 1400);
    check_bga_dock(state.resource_picker.resource_filter == worm_ui_nuklear_compose_resource_filter_t::bga);
    check_bga_dock(state.pointer_capture.draw_source.is_bga());
    check_bga_dock(state.pointer_capture.draw_source.id.value == 1400);
    check_bga_dock(state.resource_picker.resource_pointer_mode == worm_ui_nuklear_compose_resource_pointer_mode_t::off);
    view.bga_catalog->rows.assign(rows.begin() + 1, rows.end()); view.bga_catalog->rows.resize(1); view.bga_catalog->first_row = 1;
    (void)harness.frame();
    check_bga_dock(state.pointer_capture.draw_source.id.value == 1400);
    check_bga_dock(state.resource_picker.resource_pointer_mode == worm_ui_nuklear_compose_resource_pointer_mode_t::off);
    state.dock_layout.layout.show(wormedit::dock_panel_t::images, false);
    (void)harness.frame();
    CHECK_FALSE(state.bga_catalog->bga_list_valid);
}

namespace {
void require_sound_renumber(bool value) { REQUIRE(value); }
void check_sound_renumber(bool value, std::string_view description) {
    INFO(description);
    CHECK(value);
}
auto has_sound_renumber_action(const std::vector<workspace_action_snapshot_t>& frames) -> bool {
    return std::ranges::any_of(frames, [](const auto& frame) {
        return frame.get().compose.kind == WORM_UI_COMPOSE_ACTION_RENUMBER_BMS_IDS;
    });
}
auto has_sound_audition_action(const std::vector<workspace_action_snapshot_t>& frames) -> bool {
    return std::ranges::any_of(frames, [](const auto& frame) {
        return frame.get().compose.kind == WORM_UI_COMPOSE_ACTION_AUDITION_SOUND;
    });
}
} // namespace

TEST_CASE("Sounds dock confirms renumbering the selected BMS resources", "[frontend-state][event-harness][sounds][bms]") {
    nuklear_event_harness_t harness{1280, 900};
    REQUIRE(harness.ready());
    auto& view = harness.view().compose;
    const std::array<wormedit::ui::compose_keysound_row_view_t, 2> rows{{
        {.resource_id = wormedit::resource_id_t{40}, .slot = "0A", .name = "kick2.wav"},
        {.resource_id = wormedit::resource_id_t{50}, .slot = "0B", .name = "kick10.wav"}}};
    view.sounds->keysounds.assign(rows.begin(), rows.end());
    view.sounds->keysound_total_count = rows.size();
    view.sounds->keysounds_available = view.sounds->keysound_ids_available = true;
    (void)harness.frame();
    auto& state = worm_ui_nuklear_compose_state();
    state.sounds->catalog.keysound_search = {'k', 'i', 'c', 'k'};
    (void)harness.frame();
    const auto rendered = harness.drawn_text();
    check_sound_renumber(rendered.find("kick2.wav") < rendered.find("kick10.wav"),
                         "filtered natural name order");
    state.sounds->catalog.keysound_selection.selected = {50};
    state.sounds->catalog.keysound_selection.primary = 50;
    state.sounds->slots.keysound_renumber_confirmation_open = true;
    state.sounds->slots.keysound_renumber_project = view.project_id.value;
    state.sounds->slots.keysound_renumber_chart = view.chart_id.value;
    state.sounds->slots.keysound_renumber_revision = view.document_revision;
    state.sounds->slots.keysound_renumber_resources = {50};
    (void)harness.frame();
    const auto choice = harness.drawn_text_center("Selected");
    REQUIRE(choice.has_value());
    const auto frames = click_at(harness, choice->first, choice->second);
    const auto found = std::ranges::find_if(frames, [](const auto& frame) {
        return frame.get().compose.kind == WORM_UI_COMPOSE_ACTION_RENUMBER_BMS_IDS;
    });
    require_sound_renumber(found != frames.end());
    check_sound_renumber(found->get().compose.resource.sound_resource_ids.size() == 1, "one selected resource");

    require_sound_renumber(found->get().compose.resource.sound_resource_ids.size() != 0);
    check_sound_renumber(found->get().compose.resource.sound_resource_ids[0].value == 50, "selected resource ID");
    check_sound_renumber(!found->get().compose.resource.renumber_all, "selection mode");
    check_sound_renumber(!found->get().compose.resource.renumber_bga, "WAV namespace");
    check_sound_renumber(!state.sounds->slots.keysound_renumber_confirmation_open, "confirmation closes");
}

TEST_CASE("Sounds dock cancels stale or dismissed BMS renumber confirmations", "[frontend-state][event-harness][sounds][bms]") {
    nuklear_event_harness_t harness{1280, 900};
    REQUIRE(harness.ready());
    auto& view = harness.view().compose;
    const std::array<wormedit::ui::compose_keysound_row_view_t, 1> rows{{
        {.resource_id = wormedit::resource_id_t{50}, .slot = "0B", .name = "kick10.wav"}}};
    view.sounds->keysounds.assign(std::begin(rows), std::end(rows));
    view.sounds->keysounds.resize(view.sounds->keysound_total_count = rows.size());
    view.sounds->keysounds_available = view.sounds->keysound_ids_available = true;
    (void)harness.frame();
    auto& state = worm_ui_nuklear_compose_state();
    state.sounds->slots.keysound_renumber_confirmation_open = true;
    state.sounds->slots.keysound_renumber_project = view.project_id.value;
    state.sounds->slots.keysound_renumber_chart = view.chart_id.value;
    state.sounds->slots.keysound_renumber_revision = view.document_revision;
    state.sounds->slots.keysound_renumber_resources = {50};
    ++view.document_revision;
    (void)harness.frame();
    check_sound_renumber(!state.sounds->slots.keysound_renumber_confirmation_open, "stale revision closes popup");
    auto frames = click_at(harness, 760, 298);
    check_sound_renumber(!has_sound_renumber_action(frames), "stale revision sends no action");

    state.sounds->slots.keysound_renumber_confirmation_open = true;
    state.sounds->slots.keysound_renumber_project = view.project_id.value;
    state.sounds->slots.keysound_renumber_chart = view.chart_id.value;
    state.sounds->slots.keysound_renumber_revision = view.document_revision;
    state.sounds->slots.keysound_renumber_resources = {50};
    ++view.chart_id.value;
    (void)harness.frame();
    check_sound_renumber(!state.sounds->slots.keysound_renumber_confirmation_open, "stale chart closes popup");

    state.sounds->slots.keysound_renumber_confirmation_open = true;
    state.sounds->slots.keysound_renumber_project = view.project_id.value;
    state.sounds->slots.keysound_renumber_chart = view.chart_id.value;
    state.sounds->slots.keysound_renumber_revision = view.document_revision;
    state.sounds->slots.keysound_renumber_resources = {50};
    ++view.project_id.value;
    (void)harness.frame();
    check_sound_renumber(!state.sounds->slots.keysound_renumber_confirmation_open, "stale project closes popup");

    state.sounds->slots.keysound_renumber_confirmation_open = true;
    state.sounds->slots.keysound_renumber_project = view.project_id.value;
    state.sounds->slots.keysound_renumber_chart = view.chart_id.value;
    state.sounds->slots.keysound_renumber_revision = view.document_revision;
    state.sounds->slots.keysound_renumber_resources = {50};
    (void)harness.frame();
    const auto cancel = harness.drawn_text_center("Cancel");
    REQUIRE(cancel.has_value());
    frames = click_at(harness, cancel->first, cancel->second);
    check_sound_renumber(!has_sound_renumber_action(frames), "cancel sends no action");
    check_sound_renumber(!state.sounds->slots.keysound_renumber_confirmation_open, "cancel closes popup");
}

TEST_CASE("Sounds dock renumber release does not audition the covered row",
          "[frontend-state][event-harness][sounds][bms]") {
    nuklear_event_harness_t harness{1280, 900};
    REQUIRE(harness.ready());
    auto& view = harness.view().compose;
    const std::array<wormedit::ui::compose_keysound_row_view_t, 1> rows{{
        {.resource_id = wormedit::resource_id_t{50}, .slot = "0B", .name = "kick.wav"}}};
    view.sounds->keysounds.assign(std::begin(rows), std::end(rows));
    view.sounds->keysounds.resize(view.sounds->keysound_total_count = rows.size());
    view.sounds->keysounds_available = view.sounds->keysound_ids_available = true;
    (void)harness.frame();
    auto& state = worm_ui_nuklear_compose_state();
    state.sounds->slots.keysound_renumber_confirmation_open = true;
    state.sounds->slots.keysound_renumber_project = view.project_id.value;
    state.sounds->slots.keysound_renumber_chart = view.chart_id.value;
    state.sounds->slots.keysound_renumber_revision = view.document_revision;
    state.sounds->slots.keysound_renumber_resources.clear();
    (void)harness.frame();
    const auto choice = harness.drawn_text_center("All sounds");
    REQUIRE(choice.has_value());
    const auto frames = click_at(harness, choice->first, choice->second);
    check_sound_renumber(has_sound_renumber_action(frames), "all sounds action dispatched");
    check_sound_renumber(!has_sound_audition_action(frames), "press and release do not audition row");
    const auto renumber = std::ranges::find_if(frames, [](const auto& frame) {
        return frame.get().compose.kind == WORM_UI_COMPOSE_ACTION_RENUMBER_BMS_IDS;
    });
    require_sound_renumber(renumber != frames.end());
    check_sound_renumber(renumber->get().compose.resource.renumber_all, "all sounds mode");
}

TEST_CASE("BGA renumber release does not select the covered image",
          "[frontend-state][event-harness][bga][bms]") {
    nuklear_event_harness_t harness{1280, 900};
    REQUIRE(harness.ready());
    auto& view = harness.view().compose;
    const std::array<std::uint64_t, 1> ids{80};
    const std::array<wormedit::ui::compose_bga_row_view_t, 1> rows{{
        {.resource_id = wormedit::resource_id_t{80}, .slot = "0A", .name = "cover.bmp"}}};
    view.bga_catalog->rows.assign(std::begin(rows), std::end(rows));
    view.bga_catalog->rows.resize(1);
    view.bga_catalog->total_matching = 1;
    view.bga_catalog->matching_ids.assign(std::begin(ids), std::end(ids));
    view.bga_catalog->search = "";
    view.bga_catalog->ids_available = true;
    (void)harness.frame();
    auto& state = worm_ui_nuklear_compose_state();
    state.dock_layout.layout.show(wormedit::dock_panel_t::images, true);
    (void)harness.frame();
    state.bga_catalog->bga_renumber_confirmation_open = true;
    state.bga_catalog->bga_renumber_project = view.project_id.value;
    state.bga_catalog->bga_renumber_chart = view.chart_id.value;
    state.bga_catalog->bga_renumber_revision = view.document_revision;
    state.bga_catalog->bga_renumber_resources.clear();
    (void)harness.frame();
    const auto all_bga = harness.drawn_text_center("All BGA");
    REQUIRE(all_bga.has_value());
    const auto frames = click_at(harness, all_bga->first, all_bga->second);
    check_sound_renumber(has_sound_renumber_action(frames), "all BGA action dispatched");
    const auto renumber = std::ranges::find_if(frames, [](const auto& frame) {
        return frame.get().compose.kind == WORM_UI_COMPOSE_ACTION_RENUMBER_BMS_IDS;
    });
    require_sound_renumber(renumber != frames.end());
    check_sound_renumber(renumber->get().compose.resource.renumber_all, "all images mode");
    check_sound_renumber(renumber->get().compose.resource.renumber_bga, "BMP namespace");
    check_sound_renumber(state.bga_catalog->bga_selection.primary == 0, "covered image stays unselected");
    check_sound_renumber(state.bga_catalog->bga_selection.selected.empty(), "covered image absent from selection");
}

namespace {
void check_modal_blocks_chart_inputs(const std::vector<workspace_action_snapshot_t>& frames) {
    for (const auto& frame : frames) {
        for (std::size_t index = 0; index < frame.get().input.compose_inputs.size(); ++index) {
            const auto kind = frame.get().input.compose_inputs[index].kind;
            INFO("compose input kind enum value: " << static_cast<int>(kind));
            CHECK((kind == WORM_UI_COMPOSE_INPUT_CANCEL_GESTURE ||
                   kind == WORM_UI_COMPOSE_INPUT_NAVIGATION_CANCEL));
        }
    }
    // A modal may cancel an existing pointer gesture, but no chart action such
    // as note selection, placement, or movement can escape to the canvas.
}
} // namespace

TEST_CASE("BGA renumber popup blocks Compose note input outside its bounds",
          "[frontend-state][event-harness][bga][modal]") {
    nuklear_event_harness_t harness{1280, 900};
    REQUIRE(harness.ready());
    auto& workspace = harness.view();
    auto& view = workspace.compose;
    const std::array hover_motion{mouse_motion(300, 400)};
    const auto hover = harness.frame(hover_motion);
    REQUIRE(hover.get().input.compose_has_pointer_hover);
    wormedit::ui::compose_note_view_t note{};
    note.bounds = {hover.get().input.compose_pointer_hover_x_pixels - 15,
                   hover.get().input.compose_pointer_hover_y_pixels - 5,
                   hover.get().input.compose_pointer_hover_x_pixels + 15,
                   hover.get().input.compose_pointer_hover_y_pixels + 5};
    note.note_id.value = 5;
    note.lane_id.value = 1;
    note.sound_label = "01";
    note.sound_detail = "covered.ogg";
    view.note_endpoints = {note};
    const std::array<std::uint64_t, 1> ids{80};
    const std::array<wormedit::ui::compose_bga_row_view_t, 1> rows{{
        {.resource_id = wormedit::resource_id_t{80}, .slot = "0A", .name = "cover.bmp"}}};
    view.bga_catalog->rows.assign(std::begin(rows), std::end(rows));
    view.bga_catalog->rows.resize(1);
    view.bga_catalog->total_matching = 1;
    view.bga_catalog->matching_ids.assign(std::begin(ids), std::end(ids));
    view.bga_catalog->search = "";
    view.bga_catalog->ids_available = true;
    (void)harness.frame();
    auto& state = worm_ui_nuklear_compose_state();
    state.dock_layout.layout.show(wormedit::dock_panel_t::images, true);
    (void)harness.frame();
    state.bga_catalog->bga_renumber_confirmation_open = true;
    state.bga_catalog->bga_renumber_project = view.project_id.value;
    state.bga_catalog->bga_renumber_chart = view.chart_id.value;
    state.bga_catalog->bga_renumber_revision = view.document_revision;
    state.bga_catalog->bga_renumber_resources.clear();
    (void)harness.frame();

    const auto outside_click = click_at(harness, 300, 400);
    check_modal_blocks_chart_inputs(outside_click);
}

TEST_CASE("Note paint carries the Sounds dock sound whichever was picked first",
          "[unit][frontend-state][event-harness][paint][sound]") {
    nuklear_event_harness_t harness{1280, 900};
    REQUIRE(harness.ready());
    auto& view = harness.view().compose;
    const std::array<wormedit::ui::compose_keysound_row_view_t, 2> rows{{
        {.resource_id = wormedit::resource_id_t{40}, .slot = "0A", .name = "kick.wav"},
        {.resource_id = wormedit::resource_id_t{50}, .slot = "0B", .name = "gone.wav", .missing = true}}};
    view.sounds->keysounds.assign(std::begin(rows), std::end(rows));
    view.sounds->keysounds.resize(view.sounds->keysound_total_count = rows.size());
    view.sounds->keysounds_available = true;
    (void)harness.frame();
    check_sound_slot_hidden(harness.drawn_text());
    auto& state = worm_ui_nuklear_compose_state();

    // Tool first, then sound: the sound pick leaves note paint and the place mode alone.
    view.note_paint_mode_active = true;
    state.resource_picker.armed_resource_id = 40;
    state.pointer_capture.draw_source = {wormedit::ui::draw_source_kind_t::sound, {40}};
    state.sounds->catalog.armed_from_sounds_dock = true;
    state.resource_picker.resource_pointer_mode = worm_ui_nuklear_compose_resource_pointer_mode_t::off;
    (void)harness.frame();
    auto frames = click_at(harness, 300, 400);
    const auto* begin = find_compose_input(frames, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN);
    REQUIRE(begin != nullptr);
    CHECK(begin->resource_id.value == 40);
    CHECK(find_compose_input(frames, WORM_UI_COMPOSE_INPUT_RESOURCE_POINTER_PLACE) == nullptr);
    CHECK(state.resource_picker.resource_pointer_mode == worm_ui_nuklear_compose_resource_pointer_mode_t::off);

    // Sound first, then tool: the same armed sound rides the same stroke.
    view.note_paint_mode_active = false;
    (void)harness.frame();
    view.note_paint_mode_active = true;
    (void)harness.frame();
    frames = click_at(harness, 300, 400);
    begin = find_compose_input(frames, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN);
    REQUIRE(begin != nullptr);
    CHECK(begin->resource_id.value == 40);

    // Hold armed: the press is a click for the click-click hold gesture, never a paint stroke,
    // and the click carries the armed sound.
    view.armed_note_kind = static_cast<wormedit::note_kind_t>(1);
    (void)harness.frame();
    frames = click_at(harness, 300, 400);
    CHECK(find_compose_input(frames, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN) == nullptr);
    const auto* hold_click = find_compose_input(frames, WORM_UI_COMPOSE_INPUT_POINTER_CLICK);
    REQUIRE(hold_click != nullptr);
    CHECK(hold_click->resource_id.value == 40);
    view.armed_note_kind = static_cast<wormedit::note_kind_t>(0);
    (void)harness.frame();

    // Legacy arming does not change the explicit Draw source.
    state.resource_picker.armed_resource_id = 50;
    frames = click_at(harness, 300, 400);
    begin = find_compose_input(frames, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN);
    REQUIRE(begin != nullptr);
    CHECK(begin->resource_id.value == 40);
    state.resource_picker.armed_resource_id = 40;
    state.sounds->catalog.armed_from_sounds_dock = false;
    frames = click_at(harness, 300, 400);
    begin = find_compose_input(frames, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN);
    REQUIRE(begin != nullptr);
    CHECK(begin->resource_id.value == 40);
    state = {};
}

namespace {
struct sound_slots_fixture_t {
    std::array<wormedit::ui::compose_keysound_row_view_t, 2> sounds{{
        {.resource_id = wormedit::resource_id_t{501}, .slot = "02", .name = "kick.wav"},
        {.resource_id = wormedit::resource_id_t{502}, .slot = "03", .name = "missing.wav", .missing = true}}};
    std::array<wormedit::ui::compose_sound_slot_row_view_t, 3> slots{{
        {.number = 1, .slot = "01", .resource_id = wormedit::resource_id_t{0}, .name = "(empty)"},
        {.number = 2, .slot = "02", .resource_id = wormedit::resource_id_t{501}, .name = "kick.wav",
         .use_count = 3, .placeable = true},
        {.number = 3, .slot = "03", .resource_id = wormedit::resource_id_t{502}, .name = "missing.wav",
         .use_count = 1, .missing = true, .placeable = true}}};
};
void require_sound_slots(bool value) { REQUIRE(value); }
void check_sound_slots(bool value) { CHECK(value); }
void configure_sound_slots(nuklear_event_harness_t& harness, const sound_slots_fixture_t& fixture,
                            bool enabled = true) {
    auto& view = harness.view().compose;
    view.sounds->keysounds.assign(fixture.sounds.begin(), fixture.sounds.end());
    view.sounds->keysound_total_count = fixture.sounds.size();
    view.sounds->keysounds_available = view.sounds->keysound_ids_available = true;
    view.sounds->keysound_ids_total = view.sounds->sound_slot_total_matching = 1295;
    view.sounds->sound_slots.assign(fixture.slots.begin(), fixture.slots.end());
    (void)harness.frame();
    auto& state = worm_ui_nuklear_compose_state();
    state.dock_layout.layout.show(wormedit::dock_panel_t::sounds, true);
    state.sounds->filters.keysound_slots_mode = enabled;
    view.sounds->sound_slots_projected = enabled;
    (void)harness.frame();
}
void stage_sound_slot(nuklear_event_harness_t& harness, std::uint16_t slot = 2) {
    auto& state = worm_ui_nuklear_compose_state();
    auto& view = harness.view().compose;
    state.sounds->catalog.keysound_selected_slot = slot;
    (void)harness.frame();
    require_sound_slots(worm_ui_frontend_stage_sound_slot_file(
        view.project_id.value, view.chart_id.value, view.document_revision, "/tmp/slot-picked.wav", 1));
}
auto find_sound_slot_action(const std::vector<workspace_action_snapshot_t>& frames)
    -> const wormedit::ui::compose_resource_request_t* {
    const auto found = std::ranges::find_if(frames, [](const auto& frame) {
        return frame.get().compose.kind == WORM_UI_COMPOSE_ACTION_ASSIGN_SOUND_SLOT;
    });
    return found == frames.end() ? nullptr : &found->get().compose.resource;
}
} // namespace

TEST_CASE("BMS dock defaults to automatic and switches to its bounded slots view",
          "[frontend-state][event-harness][sound-slots]") {
    nuklear_event_harness_t harness{1280, 900};
    require_sound_slots(harness.ready());
    const sound_slots_fixture_t fixture;
    configure_sound_slots(harness, fixture, false);
    auto& state = worm_ui_nuklear_compose_state();
    wormedit::ui::keysound_dock_request_t request{};
    worm_ui_frontend_keysound_dock_request(&request);
    check_sound_slots(!request.slots_mode);
    (void)click_at(harness, state.sounds->dock.sound_list_x + 210, state.sounds->dock.sound_list_y + 36);
    worm_ui_frontend_keysound_dock_request(&request);
    check_sound_slots(request.slots_mode);
    harness.view().compose.sounds->sound_slots_projected = true;
    (void)harness.frame();
    check_sound_slots(harness.drawn_text().find("(empty)") != std::string::npos);
    check_sound_slots(request.row_limit <= 128);
    (void)click_at(harness, state.sounds->dock.sound_list_x + 60, state.sounds->dock.sound_list_y + 36);
    worm_ui_frontend_keysound_dock_request(&request);
    check_sound_slots(!request.slots_mode);
}

TEST_CASE("Empty slot file assignment sends its exact ID once without automatic allocation",
          "[frontend-state][event-harness][sound-slots]") {
    nuklear_event_harness_t harness{1280, 900};
    const sound_slots_fixture_t fixture;
    configure_sound_slots(harness, fixture);
    stage_sound_slot(harness, 1);
    const auto snapshot = harness.frame();
    const auto& action = snapshot.get();
    check_sound_slots(action.compose.kind == WORM_UI_COMPOSE_ACTION_ASSIGN_SOUND_SLOT);
    check_sound_slots(action.compose.resource.sound_slot == 1);
    check_sound_slots(!action.compose.resource.sound_slot_confirmed);
    require_sound_slots(action.compose.resource.import_paths.size() == 1 && !action.compose.resource.import_paths.empty());

    check_sound_slots(std::string_view{action.compose.resource.import_paths[0]} == "/tmp/slot-picked.wav");
    check_sound_slots(harness.frame().get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    check_sound_slots(std::string_view{snapshot.get().compose.resource.import_paths[0]} == "/tmp/slot-picked.wav");
    const auto& view = harness.view().compose;
    check_sound_slots(worm_ui_frontend_stage_sound_slot_file(
        view.project_id.value, view.chart_id.value, view.document_revision, "/tmp/one.wav", 2));
    check_sound_slots(harness.frame().get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    check_sound_slots(!worm_ui_nuklear_compose_state().sounds->slots.keysound_slot_feedback.empty());
}

TEST_CASE("Occupied slot selection arms its sound and replacement requires explicit confirmation",
          "[frontend-state][event-harness][sound-slots]") {
    nuklear_event_harness_t harness{1280, 900};
    const sound_slots_fixture_t fixture;
    configure_sound_slots(harness, fixture);
    auto& state = worm_ui_nuklear_compose_state();
    const auto occupied_row = harness.drawn_text_center("02  kick.wav");
    REQUIRE(occupied_row);
    (void)click_at(harness, occupied_row->first, occupied_row->second);
    check_sound_slots(state.sounds->catalog.keysound_selected_slot == 2);
    check_sound_slots(state.resource_picker.armed_resource_id == 501);
    check_sound_slots(state.sounds->catalog.keysound_selection.primary == 501);
    stage_sound_slot(harness);
    check_sound_slots(harness.frame().get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    check_sound_slots(state.sounds->slots.keysound_slot_confirmation_open);
    check_sound_slots(harness.drawn_text().find("Replace occupied WAV slot 02") != std::string::npos);
    const auto choice = harness.drawn_text_center("Replace");
    REQUIRE(choice.has_value());
    const auto frames = click_at(harness, choice->first, choice->second);
    const auto* action = find_sound_slot_action(frames);
    require_sound_slots(action != nullptr);
    check_sound_slots(action->sound_slot == 2);
    check_sound_slots(action->sound_slot_confirmed);
    check_sound_slots(action->import_paths.size() == 1);

    check_sound_slots(!state.sounds->slots.keysound_slot_confirmation_open);
    check_sound_slots(!has_sound_audition_action(frames));
}

TEST_CASE("Slot replacement Escape cancels and does not play or assign audio",
          "[frontend-state][event-harness][sound-slots]") {
    nuklear_event_harness_t harness{1280, 900};
    const sound_slots_fixture_t fixture;
    configure_sound_slots(harness, fixture);
    stage_sound_slot(harness);
    (void)harness.frame();
    const auto space = key_event(SDL_EVENT_KEY_DOWN, SDLK_SPACE, SDL_SCANCODE_SPACE);
    const auto blocked = harness.frame(std::span{&space, 1});
    check_sound_slots(blocked.get().kind != WORM_UI_WORKSPACE_ACTION_TRANSPORT_PLAY_PAUSE);
    check_sound_slots(blocked.get().input.compose_inputs.size() == 0);
    check_sound_slots(blocked.get().input.shortcuts.events.size() == 0);
    const auto release = key_event(SDL_EVENT_KEY_UP, SDLK_SPACE, SDL_SCANCODE_SPACE);
    (void)harness.frame(std::span{&release, 1});
    const auto escape = key_event(SDL_EVENT_KEY_DOWN, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE);
    const auto action = harness.frame(std::span{&escape, 1});
    check_sound_slots(!worm_ui_nuklear_compose_state().sounds->slots.keysound_slot_confirmation_open);
    check_sound_slots(action.get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    check_sound_slots(action.get().kind != WORM_UI_WORKSPACE_ACTION_TRANSPORT_PLAY_PAUSE);
    check_sound_slots(harness.frame().get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
}

TEST_CASE("Slot replacement rejects stale revisions and a mode change without fallback",
          "[frontend-state][event-harness][sound-slots]") {
    nuklear_event_harness_t harness{1280, 900};
    const sound_slots_fixture_t fixture;
    configure_sound_slots(harness, fixture);
    stage_sound_slot(harness);
    (void)harness.frame();
    ++harness.view().compose.document_revision;
    check_sound_slots(harness.frame().get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    check_sound_slots(!worm_ui_nuklear_compose_state().sounds->slots.keysound_slot_confirmation_open);
    stage_sound_slot(harness, 1);
    worm_ui_nuklear_compose_state().sounds->filters.keysound_slots_mode = false;
    check_sound_slots(harness.frame().get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    check_sound_slots(!worm_ui_nuklear_compose_state().sounds->slots.pending_file);
}

TEST_CASE("Missing and empty slots disarm painting and non-BMS charts retain automatic mode",
          "[frontend-state][event-harness][sound-slots]") {
    nuklear_event_harness_t harness{1280, 900};
    const sound_slots_fixture_t fixture;
    configure_sound_slots(harness, fixture);
    auto& state = worm_ui_nuklear_compose_state();
    state.resource_picker.armed_resource_id = 501;
    const auto missing_row = harness.drawn_text_center("03  missing.wav · missing");
    REQUIRE(missing_row);
    (void)click_at(harness, missing_row->first, missing_row->second);
    check_sound_slots(state.sounds->catalog.keysound_selected_slot == 3);
    check_sound_slots(state.resource_picker.armed_resource_id == 0);
    state.resource_picker.armed_resource_id = 501;
    const auto empty_row = harness.drawn_text_center("01  (empty)");
    REQUIRE(empty_row);
    (void)click_at(harness, empty_row->first, empty_row->second);
    check_sound_slots(state.sounds->catalog.keysound_selected_slot == 1);
    check_sound_slots(state.resource_picker.armed_resource_id == 0);
    harness.view().compose.sounds->keysound_ids_available = false;
    harness.view().compose.sounds->sound_slots_projected = false;
    (void)harness.frame();
    wormedit::ui::keysound_dock_request_t request{};
    worm_ui_frontend_keysound_dock_request(&request);
    check_sound_slots(!request.slots_mode);
    check_sound_slots(harness.drawn_text().find("BMS slots") == std::string::npos);
    const auto& view = harness.view().compose;
    check_sound_slots(!worm_ui_frontend_stage_sound_slot_file(
        view.project_id.value, view.chart_id.value, view.document_revision, "/tmp/auto.wav", 1));
}

namespace {
void expect_filtered_sound_rows(const nuklear_event_harness_t& harness) {
    CHECK(harness.drawn_text_center("Kick  ·  Keysound").has_value());
    CHECK_FALSE(harness.drawn_text_center("Snare  ·  Keysound").has_value());
    CHECK(harness.drawn_text().find("Snare") != std::string::npos);
}

void expect_sound_sections(const nuklear_event_harness_t& harness) {
    CHECK(harness.drawn_text().find("Sounds") != std::string::npos);
    CHECK(harness.drawn_text().find("Where to cut") != std::string::npos);
    CHECK(harness.drawn_text().find("Properties") != std::string::npos);
    CHECK(harness.drawn_text().find("Kick") != std::string::npos);
    CHECK(harness.drawn_text().find("Snare") != std::string::npos);
}

void select_and_filter_sound(nuklear_event_harness_t& harness) {
    const auto snare = harness.drawn_text_center("Snare  ·  Keysound");
    REQUIRE(snare);
    const auto selected = click_at(harness, snare->first, snare->second);
    const auto action = std::ranges::find_if(selected, [](const auto& frame) {
        return frame.get().kind == WORM_UI_WORKSPACE_ACTION_SELECT_AUDIO_ASSET;
    });
    REQUIRE(action != selected.end());
    CHECK(action->get().asset_selection.audio_asset_id.value == 22);
    CHECK(action->get().asset_selection.audio_resource_id.value == 102);
    auto& audio_view = *harness.view().audio_slices;
    audio_view.selected_resource_id = wormedit::resource_id_t{action->get().asset_selection.audio_resource_id.value};
    audio_view.has_selected_asset = true;
    audio_view.selected_asset_id = wormedit::asset_id_t{action->get().asset_selection.audio_asset_id.value};
    std::snprintf(worm_ui_nuklear_audio_state().search_text, 128, "kick");
    CHECK(harness.frame().get().kind == WORM_UI_WORKSPACE_ACTION_NONE);
    expect_filtered_sound_rows(harness);
    CHECK(worm_ui_nuklear_audio_state().selected_resource_id == 102);
}

void check_separated_sound_columns(int width) {
    nuklear_event_harness_t harness{width, 720};
    auto& workspace = harness.view();
    workspace.active_tab = wormedit::workspace_tab_t::audio_slices;
    workspace.compose.visible = false;
    auto& view = *workspace.audio_slices;
    view.visible = true;
    const std::array<wormedit::ui::sound_row_view_t, 2> rows{{
        {.resource_id = wormedit::resource_id_t{101}, .asset_id = wormedit::asset_id_t{11}, .name = "Kick", .kind = static_cast<wormedit::sound_kind_t>(2)},
        {.resource_id = wormedit::resource_id_t{102}, .asset_id = wormedit::asset_id_t{22}, .name = "Snare", .kind = static_cast<wormedit::sound_kind_t>(2)}}};
    view.sound_rows.assign(rows.data(), rows.data() + rows.size());
    CHECK(harness.frame().get().kind == WORM_UI_WORKSPACE_ACTION_NONE);
    expect_sound_sections(harness);
    select_and_filter_sound(harness);
}
} // namespace

TEST_CASE("Sounds section separators preserve row selection and search at normal width",
          "[frontend-state][event-harness][sounds-separators]") {
    check_separated_sound_columns(1280);
}

TEST_CASE("Sounds section separators preserve row selection and search at narrow width",
          "[frontend-state][event-harness][sounds-separators]") {
    check_separated_sound_columns(800);
}

namespace {
void check_retained_import_after_failure() {
    const auto& state = worm_ui_nuklear_pending_sound_import();
    CHECK(state.items.size() == 3);
    CHECK(state.groups.size() == 1);
    CHECK(state.message == "No contiguous WAV run is available.");
    CHECK(state.phase == worm_ui_sound_import_phase_t::review_groups);
}
} // namespace

TEST_CASE("Sound group import review captures shortcuts and Escape cancels without an action",
          "[frontend-state][event-harness][sound-import]") {
    nuklear_event_harness_t harness;
    (void)harness.frame();
    stage_grouped_import(harness);
    (void)harness.frame();
    CHECK(harness.drawn_text().find("Groups") != std::string::npos);
    CHECK(harness.drawn_text().find("kick") != std::string::npos);
    const auto save = key_event(SDL_EVENT_KEY_DOWN, SDLK_S, SDL_SCANCODE_S);
    CHECK(harness.frame(std::span{&save, 1}, SDL_KMOD_CTRL).get().input.shortcuts.events.size() == 0);
    const auto escape = key_event(SDL_EVENT_KEY_DOWN, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE);
    CHECK(harness.frame(std::span{&escape, 1}).get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    CHECK_FALSE(worm_ui_nuklear_sound_import_active());
}

TEST_CASE("Sound group name field replaces selected text from captured keyboard and text input",
          "[frontend-state][event-harness][sound-import]") {
    nuklear_event_harness_t harness{1280, 900};
    REQUIRE(harness.ready());
    (void)harness.frame();
    stage_grouped_import(harness);
    (void)harness.frame();
    REQUIRE(worm_ui_nuklear_pending_sound_import().groups.size() == 1);
    CHECK(worm_ui_nuklear_pending_sound_import().groups.front().name == "kick");

    // The group-name field shows the group name; click into it.
    const auto name_field = harness.drawn_text_center("kick");
    REQUIRE(name_field);
    (void)click_at(harness, name_field->first, name_field->second);
    const auto select_all = key_event(SDL_EVENT_KEY_DOWN, SDLK_A, SDL_SCANCODE_A);
    (void)harness.frame(std::span{&select_all, 1}, SDL_KMOD_CTRL);
    const auto release_a = key_event(SDL_EVENT_KEY_UP, SDLK_A, SDL_SCANCODE_A);
    (void)harness.frame(std::span{&release_a, 1}, SDL_KMOD_CTRL);
    SDL_Event replacement{};
    replacement.type = SDL_EVENT_TEXT_INPUT;
    replacement.text.type = SDL_EVENT_TEXT_INPUT;
    for (const char character : std::string_view{"Drums"}) {
        const char codepoint[]{character, '\0'};
        replacement.text.text = codepoint;
        (void)harness.frame(std::span{&replacement, 1});
    }

    CHECK(worm_ui_nuklear_pending_sound_import().groups.front().name == "Drums");
}

TEST_CASE("Sound import failure retains group edits and changing projects discards the review",
          "[frontend-state][event-harness][sound-import]") {
    nuklear_event_harness_t harness;
    (void)harness.frame();
    stage_grouped_import(harness);
    worm_ui_frontend_sound_import_result(false, "No contiguous WAV run is available.");
    check_retained_import_after_failure();
    ++harness.view().project_id.value;
    CHECK(harness.frame().get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    CHECK_FALSE(worm_ui_nuklear_sound_import_active());
}

namespace {
void check_tooltip_rectangle(const wormedit::ui::testing_drawn_text_view_t& text, int width, int height) {
    CHECK(text.x >= 0);
    CHECK(text.y >= 0);
    CHECK(text.x + text.width <= width);
    CHECK(text.y + text.height <= height);
}
}

TEST_CASE("Sounds clear selection hover remains readable near the application right edge",
          "[frontend-state][event-harness][tooltip][tooltip-bounds]") {
    nuklear_event_harness_t harness{960, 720};
    REQUIRE(harness.ready());
    harness.view().compose.sounds->keysounds_available = true;
    static_cast<void>(harness.frame());
    auto& state = worm_ui_nuklear_compose_state();
    state.dock_layout.layout.show(wormedit::dock_panel_t::sounds, true);
    state.dock_layout.layout.show(wormedit::dock_panel_t::inspector, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::layers, false);
    static_cast<void>(harness.frame());
    REQUIRE(state.sounds->dock.sound_list_valid);
    const auto title = harness.drawn_text_center("Sounds  0  ·  0 selected");
    REQUIRE(title);
    // Clear selection is the eighth 27-pixel toolbar button, separated by two pixels.
    const auto mouse_x = static_cast<float>(state.sounds->dock.sound_list_x) + 7.0f * 29.0f + 13.0f;
    const auto mouse_y = title->second + 27.0f;
    hover_at(harness, mouse_x, mouse_y);
    check_tooltip_text(harness, "Clear the selection");
    const auto text = std::ranges::find_if(harness.drawn_text_bounds(), [](const auto& item) {
        return std::string_view{item.text} == "Clear the selection";
    });
    REQUIRE(text != harness.drawn_text_bounds().end());
    check_tooltip_rectangle(*text, 960, 720);
}

namespace {
template <typename T>
void require_lane_key_sound(const T& value, std::source_location source = std::source_location::current()) {
    expect_lane_key(static_cast<bool>(value), source);
}
}

TEST_CASE("Lane keys carry the clicked Sounds dock source and leave selected notes alone",
          "[frontend-state][event-harness][lane-key-sound]") {
    nuklear_event_harness_t harness{1600, 900};
    require_lane_key_sound(harness.ready());
    auto& view = harness.view().compose;
    view.note_paint_mode_active = true;
    const std::array<wormedit::ui::compose_keysound_row_view_t, 2> rows{{
        {.resource_id = wormedit::resource_id_t{1400}, .slot = "01", .name = "kick.wav"},
        {.resource_id = wormedit::resource_id_t{1500}, .slot = "02", .name = "kick2.wav"}}};
    const wormedit::ui::compose_lane_key_binding_t binding{.scancode = SDL_SCANCODE_1, .lane_id = {1}};
    view.sounds->keysounds.assign(std::begin(rows), std::end(rows));
    view.sounds->keysounds.resize(view.sounds->keysound_total_count = rows.size());
    view.sounds->keysounds_available = true;
    view.lane_key_bindings = {binding};
    view.lane_key_bindings.resize(1);
    (void)harness.frame();
    auto& state = worm_ui_nuklear_compose_state();
    state.dock_layout.layout.show(wormedit::dock_panel_t::sounds, true);
    (void)harness.frame();
    const auto row = harness.drawn_text_center("kick.wav");
    require_lane_key_sound(row);
    (void)click_at(harness, row->first, row->second, true);
    require_lane_key_sound(state.resource_picker.armed_resource_id == 1400);
    require_lane_key_sound(state.sounds->catalog.armed_from_sounds_dock);
    (void)harness.frame();
    require_lane_key_sound(harness.drawn_text().find("armed") != std::string::npos);
    // Return the pointer to the field so the dock does not own keyboard input.
    const auto motion = mouse_motion(300, 400);
    (void)harness.frame(std::span{&motion, 1});
    const auto press = key_event(SDL_EVENT_KEY_DOWN, SDLK_1, SDL_SCANCODE_1);
    const auto release = key_event(SDL_EVENT_KEY_UP, SDLK_1, SDL_SCANCODE_1);
    const auto inserted = harness.frame(std::span{&press, 1});
    require_lane_key_sound(inserted.get().input.compose_inputs.size() == 1);
    expect_lane_key(inserted.get().input.compose_inputs[0].kind == WORM_UI_COMPOSE_INPUT_LANE_KEY_PRESS);
    expect_lane_key(inserted.get().input.compose_inputs[0].resource_id.value == 1400);
    expect_lane_key(harness.frame(std::span{&release, 1}).get().input.compose_inputs[0].kind ==
          WORM_UI_COMPOSE_INPUT_LANE_KEY_RELEASE);
    view.selected_note_count = 1;
    const auto moved = harness.frame(std::span{&press, 1}, SDL_KMOD_SHIFT);
    require_lane_key_sound(moved.get().input.compose_inputs.size() == 1);
    expect_lane_key(moved.get().input.compose_inputs[0].successive);
    expect_lane_key(moved.get().input.compose_inputs[0].resource_id.value == 0);
    (void)harness.frame(std::span{&release, 1});
    view.selected_note_count = 0;
    state.resource_picker.armed_resource_id = 0;
    const auto silent = harness.frame(std::span{&press, 1});
    require_lane_key_sound(silent.get().input.compose_inputs.size() == 1);
    expect_lane_key(silent.get().input.compose_inputs[0].resource_id.value == 0);
    (void)harness.frame(std::span{&release, 1});
}

TEST_CASE("Selecting a converted BMSON stem arms lane-key entry without a double click",
          "[frontend-state][event-harness][lane-key-sound][converted-stem]") {
    nuklear_event_harness_t harness{1600, 900};
    require_lane_key_sound(harness.ready());
    auto& view = harness.view().compose;
    view.sounds->can_drag_stems = view.note_paint_mode_active = true;
    const auto missing = GENERATE(false, true);
    const auto modifiers = GENERATE(SDL_KMOD_NONE, SDL_KMOD_CTRL, SDL_KMOD_SHIFT);
    const wormedit::ui::compose_keysound_row_view_t row{.resource_id = wormedit::resource_id_t{1400}, .slot = "",
        .name = "converted.wav", .missing = missing, .stem_source_lane_id = wormedit::object_id_t{71}};
    const wormedit::ui::compose_lane_key_binding_t binding{.scancode = SDL_SCANCODE_2, .lane_id = {2}};
    view.sounds->keysounds = {row};
    view.sounds->keysounds.resize(view.sounds->keysound_total_count = 1);
    view.sounds->keysounds_available = true;
    view.lane_key_bindings = {binding};
    view.lane_key_bindings.resize(1);
    (void)harness.frame();
    auto& state = worm_ui_nuklear_compose_state();
    state.dock_layout.layout.show(wormedit::dock_panel_t::sounds, true);
    (void)harness.frame();
    const auto center = harness.drawn_text_center("converted.wav");
    require_lane_key_sound(center);
    const std::array down{mouse_motion(center->first, center->second),
                          mouse_button(true, center->first, center->second)};
    (void)harness.frame(down, modifiers);
    const auto up = mouse_button(false, center->first, center->second);
    (void)harness.frame(std::span{&up, 1}, modifiers);
    const bool armed = !missing && modifiers == SDL_KMOD_NONE;
    expect_lane_key(state.resource_picker.armed_resource_id == (armed ? 1400 : 0));
    expect_lane_key(state.sounds->catalog.armed_from_sounds_dock == armed);
    const auto motion = mouse_motion(300, 400);
    (void)harness.frame(std::span{&motion, 1});
    const auto press = key_event(SDL_EVENT_KEY_DOWN, SDLK_2, SDL_SCANCODE_2);
    const auto action = harness.frame(std::span{&press, 1});
    require_lane_key_sound(action.get().input.compose_inputs.size() == 1);
    expect_lane_key(action.get().input.compose_inputs[0].kind == WORM_UI_COMPOSE_INPUT_LANE_KEY_PRESS);
    expect_lane_key(action.get().input.compose_inputs[0].resource_id.value == (armed ? 1400 : 0));
}

TEST_CASE("WAV slot confirmation retains its first file and rejects another staged request",
          "[frontend-state][event-harness][resource-import-consolidation]") {
    nuklear_event_harness_t harness{1280, 900};
    const sound_slots_fixture_t fixture;
    configure_sound_slots(harness, fixture);
    stage_sound_slot(harness);
    (void)harness.frame();
    auto& state = worm_ui_nuklear_compose_state();
    expect_t422(state.sounds->slots.keysound_slot_confirmation_open);
    const auto& view = harness.view().compose;
    expect_t422(!worm_ui_frontend_stage_sound_slot_file_at(view.project_id.value, view.chart_id.value,
        view.document_revision, 2, 501, "/tmp/replacement-two.wav"));
    (void)harness.frame();
    expect_t422(state.sounds->slots.keysound_slot_confirmation_path == "/tmp/slot-picked.wav");
}

#if defined(WORMEDIT_HAS_AUDIO_DECODER)
TEST_CASE("WAV single and reviewed batch replacements share naming and case-insensitive occupancy",
          "[frontend-state][event-harness][resource-import-consolidation]") {
    const auto batch = GENERATE(false, true);
    const auto lowercase_namespace = GENERATE(false, true);
    const auto stale = GENERATE(false, true);
    auto song = t422_song();
    song.charts.front().source_family = format_family_t::bms;
    song.resources.front().name = "Old slot name";
    song.resources.front().target_identities = {{.family = format_family_t::bms, .identifier = "01", .namespace_name = lowercase_namespace ? "wav" : "WAV"}};
    t422_fixture_t f{std::move(song)};
    sound_slots_fixture_t slots;
    slots.sounds[0].resource_id.value = 1;
    slots.sounds[0].slot = "01";
    slots.slots[0] = {.number = 1, .slot = "01", .resource_id = wormedit::resource_id_t{1}, .name = "Old slot name", .placeable = true};
    configure_sound_slots(f.harness, slots);
    const auto path = (std::filesystem::path{WORMEDIT_SOURCE_ROOT} / "tests/fixtures/audio/keysound-g4.ogg").string();
    const auto& view = f.harness.view().compose;
    if (batch) {
        const std::array paths{path};
        const auto prepared = prepare_sound_slot_batch(f.history.document, chart_id_t{1}, 1, paths);
        expect_t422(prepared.reason.empty() && prepared.items.size() == 1);
        expect_t422(prepared.items.front().occupied_resource_id == 1);
        const auto& item = prepared.items.front();
        const std::array items{wormedit::ui::sound_slot_import_item_t{path.c_str(), item.name.c_str(),
            wormedit::resource_id_t{item.occupied_resource_id}, item.occupied_name.c_str(), item.ambiguous}};
        expect_t422(worm_ui_frontend_stage_sound_slot_batch(view.project_id.value, view.chart_id.value,
            view.document_revision, 1, items.data(), items.size(), ""));
    } else {
        expect_t422(worm_ui_frontend_stage_sound_slot_file_at(view.project_id.value, view.chart_id.value,
            view.document_revision, 1, 1, path.c_str()));
    }
    (void)f.harness.frame();
    (void)f.harness.frame();
    if (batch) {
        const auto replacement = f.harness.drawn_text_center("Replace");
        expect_t422(replacement.has_value());
        (void)click_at(f.harness, replacement->first, replacement->second);
    }
    const auto choice = f.harness.drawn_text_center(batch ? "Assign files" : "Replace");
    expect_t422(choice.has_value());
    const auto frames = click_at(f.harness, choice->first, choice->second);
    const auto emitted = std::ranges::find_if(frames, [](const auto& frame) {
        return frame.get().compose.kind == WORM_UI_COMPOSE_ACTION_ASSIGN_SOUND_SLOT ||
               frame.get().compose.kind == WORM_UI_COMPOSE_ACTION_CONFIRM_SOUND_SLOT_BATCH;
    });
    expect_t422(emitted != frames.end());
    if (stale) {
        expect_t422(static_cast<bool>(apply_resource_sound_metadata(f.history,
            {.resource = resource_id_t{1}, .kind = sound_kind_t::keysound, .name = "Concurrent change"})));
        const auto revision = f.history.document.revision;
        expect_t422(dispatch_compose_sound_action(emitted->get(), f.history, *f.binding.value,
            chart_id_t{1}, f.application, f.sink).has_value());
        expect_t422(f.history.document.revision == revision && f.history.undo.size() == 1);
        expect_t422(f.history.document.resources.front().name == "Concurrent change");
        expect_t422(f.history.document.resources.front().asset == asset_id_t{1});
        return;
    }
    expect_t422(dispatch_compose_sound_action(emitted->get(), f.history, *f.binding.value,
        chart_id_t{1}, f.application, f.sink).has_value());
    expect_t422(f.history.undo.size() == 1);
    expect_t422(f.history.document.resources.front().id == resource_id_t{1});
    CAPTURE(batch, lowercase_namespace, f.history.document.resources.front().name);
    expect_t422(f.history.document.resources.front().name == "keysound-g4.ogg");
    expect_t422(f.history.document.resources.size() == 1);
    expect_t422(static_cast<bool>(undo_document_command(f.history)));
    expect_t422(f.history.document.resources.front().name == "Old slot name");
    expect_t422(f.history.document.resources.front().asset == asset_id_t{1});
}

#endif

TEST_CASE("WAV and BMP renumber toolbar gestures share stamped confirmation",
          "[frontend-state][event-harness][resource-import-consolidation]") {
    const auto bga = GENERATE(false, true);
    const auto stale = GENERATE(false, true);
    nuklear_event_harness_t harness{1600, 1100};
    expect_t422(harness.ready());
    auto& view = harness.view().compose;
    view.sounds->keysounds_available = view.sounds->keysound_ids_available = view.bga_catalog->ids_available = true;
    (void)harness.frame();
    auto& state = worm_ui_nuklear_compose_state();
    state.dock_layout.layout.show(wormedit::dock_panel_t::sounds, !bga);
    state.dock_layout.layout.show(wormedit::dock_panel_t::images, bga);
    (void)harness.frame();
    const auto x = bga ? state.bga_catalog->bga_list_x + 6 * 38 + 17 : state.sounds->dock.sound_list_x + 9 * 29 + 13;
    const auto y = bga ? state.bga_catalog->bga_list_y + 24 + 13 : state.sounds->dock.sound_list_y + 52 + 13;
    (void)click_at(harness, x, y);
    expect_t422(bga ? state.bga_catalog->bga_renumber_confirmation_open : state.sounds->slots.keysound_renumber_confirmation_open);
    if (stale) {
        ++view.project_id.value;
        const auto retired = harness.frame();
        expect_t422(!(bga ? state.bga_catalog->bga_renumber_confirmation_open : state.sounds->slots.keysound_renumber_confirmation_open));
        expect_t422(retired.get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
        return;
    }
    const auto button = harness.drawn_text_center(bga ? "All BGA" : "All sounds");
    expect_t422(button.has_value());
    const auto frames = click_at(harness, button->first, button->second);
    const auto emitted = std::ranges::find_if(frames, [](const auto& frame) {
        return frame.get().compose.kind == WORM_UI_COMPOSE_ACTION_RENUMBER_BMS_IDS;
    });
    expect_t422(emitted != frames.end());
    expect_t422(emitted->get().compose.resource.renumber_bga == bga && emitted->get().compose.resource.renumber_all);
    expect_t422(emitted->get().stamp.project_id.value == view.project_id.value);
}

TEST_CASE("BGA renumber retains closing release until a quiet frame",
          "[frontend-state][event-harness][release-latch-consolidation]") {
    nuklear_event_harness_t harness{1600, 1100};
    expect_t422(harness.ready());
    auto& view = harness.view().compose;
    view.bga_catalog->ids_available = true;
    (void)harness.frame();
    auto& state = worm_ui_nuklear_compose_state();
    state.dock_layout.layout.show(wormedit::dock_panel_t::images, true);
    (void)harness.frame();
    (void)click_at(harness, state.bga_catalog->bga_list_x + 6 * 38 + 17, state.bga_catalog->bga_list_y + 24 + 13);
    expect_t422(state.bga_catalog->bga_renumber_confirmation_open);
    const auto button = harness.drawn_text_center("All BGA");
    expect_t422(button.has_value());
    const auto frames = click_at(harness, button->first, button->second);
    expect_t422(has_sound_renumber_action(frames));
    expect_t422(state.bga_catalog->bga_renumber_release_pending);
    (void)harness.frame();
    expect_t422(!state.bga_catalog->bga_renumber_release_pending);
}

TEST_CASE("Hidden BGA renumber release is serviced without rendering the panel",
          "[frontend-state][event-harness][release-latch-consolidation]") {
    nuklear_event_harness_t harness{1600, 1100};
    expect_t422(harness.ready());
    auto& view = harness.view().compose;
    view.bga_catalog->ids_available = true;
    (void)harness.frame();
    auto& state = worm_ui_nuklear_compose_state();
    state.dock_layout.layout.show(wormedit::dock_panel_t::images, true);
    (void)harness.frame();
    (void)click_at(harness, state.bga_catalog->bga_list_x + 6 * 38 + 17, state.bga_catalog->bga_list_y + 24 + 13);
    expect_t422(state.bga_catalog->bga_renumber_confirmation_open);
    const auto press = mouse_button(true, state.bga_catalog->bga_list_x + 12, state.bga_catalog->bga_list_y + 12);
    (void)harness.frame(std::span{&press, 1});
    ++view.chart_id.value;
    (void)harness.frame();
    expect_t422(!state.bga_catalog->bga_renumber_confirmation_open);
    expect_t422(state.bga_catalog->bga_renumber_release_pending);
    state.dock_layout.layout.show(wormedit::dock_panel_t::images, false);
    const auto release = mouse_button(false, press.button.x, press.button.y);
    (void)harness.frame(std::span{&release, 1});
    (void)harness.frame();
    expect_t422(!state.bga_catalog->bga_renumber_release_pending);
}
