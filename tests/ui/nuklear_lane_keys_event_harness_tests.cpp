#include "compose_event_fixture.h"
#include "nuklear_event_harness.h"
#include "nuklear_event_steps.h"
#include "sys/compose/views/compose_view.h"
#include "sys/project/workspace_view.h"
#include "ui/nuklear/app/frontend_compose_input.h"
#include "ui/nuklear/chrome/ui_metrics.h"
#include "ui/nuklear/compose/compose_note_menu.h"
#include "ui/nuklear/compose/compose_state.h"
#include <wormedit/core/command.h>
#include <wormedit/core/lane_profiles.h>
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

namespace {
auto t422_shift_press(t422_fixture_t& fixture) -> std::string {
    return t422_lane_press(fixture, SDL_KMOD_SHIFT);
}

void t422_check_note_identity(const note_t& actual, const note_t& original) {
    CHECK(actual.id == original.id);
    CHECK(actual.position == original.position);
    CHECK(actual.end == original.end);
}

void t422_check_note_payload(const note_t& actual, const note_t& original,
                             lane_id_t expected_lane) {
    CHECK(actual.kind == original.kind);
    CHECK(actual.sound == original.sound);
    CHECK(actual.semantic_layers == original.semantic_layers);
    CHECK(actual.lane == expected_lane);
}

void t422_check_note_contents(const note_t& actual, const note_t& original,
                              lane_id_t expected_lane) {
    t422_check_note_identity(actual, original);
    t422_check_note_payload(actual, original, expected_lane);
}

void t422_check_selection(const t422_fixture_t& fixture,
                          const std::vector<object_id_t>& expected_notes,
                          const std::vector<editor_selection_object_t>& expected_objects) {
    CHECK(fixture.interaction->selected_note_ids() == expected_notes);
    CHECK(fixture.interaction->selected_object_ids() == expected_objects);
}

void t422_check_unmodified(const t422_fixture_t& fixture, std::string_view bytes,
                           std::uint64_t revision, std::size_t undo_depth,
                           const std::vector<object_id_t>& selected_notes,
                           const std::vector<editor_selection_object_t>& selected_objects) {
    CHECK(t422_native_bytes(fixture.history.document) == bytes);
    CHECK(fixture.history.document.revision == revision);
    CHECK(fixture.history.undo.size() == undo_depth);
    t422_check_selection(fixture, selected_notes, selected_objects);
    CHECK_FALSE((fixture.interaction->hold() != nullptr));
    CHECK(fixture.interaction->additional_keyboard_holds().empty());
}

void t422_check_native_binding(const t422_fixture_t& fixture) {
    const auto profile = make_osu_mania_profile(4);
    expect_t422(profile.has_value());
    const auto expected =
        std::ranges::find(profile->input.bindings, lane_id_t{2}, &lane_binding_t::lane);
    expect_t422(expected != profile->input.bindings.end());
    expect_t422(expected->key == physical_key_t::digit_2);
    const auto& chart = fixture.history.document.charts.front();
    expect_t422(chart.lane_layouts.front().layout.profile_id == "osu-mania-4k");
    expect_t422(chart.input_profile.profile_id == profile->input.profile_id);
    const auto& view = fixture.flattened.view.compose;
    const auto projected =
        std::ranges::find_if(std::span{view.lane_key_bindings},
                             [](const auto& binding) { return binding.lane_id == wormedit::lane_id_t{2}; });
    expect_t422(projected != std::span{view.lane_key_bindings}.end());
    expect_t422(projected->scancode == SDL_SCANCODE_2);
}

void t422_check_all_notes_in_lane(t422_fixture_t& fixture,
                                  const std::array<note_t, 3>& original,
                                  lane_id_t expected_lane) {
    for (const auto& source : original) {
        const auto* note = t422_note(fixture.history, source.id.value);
        REQUIRE(note);
        t422_check_note_contents(*note, source, expected_lane);
    }
}

void t422_set_expected_lane(song_document_t& expected, object_id_t id, lane_id_t lane) {
    for (auto& measure : expected.charts.front().measures)
        for (auto& note : measure.notes)
            if (note.id == id)
                note.lane = lane;
}

void t422_update_expected_prefix(song_document_t& expected,
                                 const std::array<object_id_t, 3>& ids, std::size_t step) {
    for (std::size_t index = 0; index <= step; ++index)
        t422_set_expected_lane(expected, ids[index], lane_id_t{2});
}

auto t422_expected_remaining_notes(std::size_t step) -> std::vector<object_id_t> {
    if (step == 0)
        return {object_id_t{103}, object_id_t{102}};
    if (step == 1)
        return {object_id_t{103}};
    return {};
}

auto t422_expected_remaining_objects(std::size_t step)
    -> std::vector<editor_selection_object_t> {
    if (step == 0)
        return {{editor_selection_object_kind_t::note, object_id_t{103}},
                {editor_selection_object_kind_t::note, object_id_t{102}}};
    if (step == 1)
        return {{editor_selection_object_kind_t::note, object_id_t{103}}};
    return {};
}

void t422_check_step_note_lanes(t422_fixture_t& fixture,
                                const std::array<note_t, 3>& originals,
                                std::size_t step) {
    const auto ids = std::array{object_id_t{101}, object_id_t{102}, object_id_t{103}};
    for (std::size_t index = 0; index < ids.size(); ++index) {
        const auto lane = index <= step ? lane_id_t{2} : lane_id_t{1};
        const auto* note = t422_note(fixture.history, ids[index].value);
        REQUIRE(note);
        t422_check_note_contents(*note, originals[index], lane);
    }
}

void t422_check_shift_step(t422_fixture_t& fixture, song_document_t& expected_document,
                           const std::array<note_t, 3>& originals, std::size_t step,
                           std::string_view original_bytes) {
    const auto ids = std::array{object_id_t{101}, object_id_t{102}, object_id_t{103}};
    const auto revision = fixture.history.document.revision;
    CHECK(t422_shift_press(fixture) == "Next selected object assigned to lane.");
    CHECK(fixture.history.document.revision == revision + 1);
    CHECK(fixture.history.undo.size() == step + 1);
    t422_check_selection(fixture, t422_expected_remaining_notes(step),
                         t422_expected_remaining_objects(step));
    t422_check_step_note_lanes(fixture, originals, step);
    t422_update_expected_prefix(expected_document, ids, step);
    expected_document.revision = fixture.history.document.revision;
    CHECK(t422_native_bytes(fixture.history.document) == t422_native_bytes(expected_document));
    CHECK(t422_native_bytes(fixture.history.document) != original_bytes);
    CHECK_FALSE((fixture.interaction->hold() != nullptr));
}

void t422_check_undo_result(t422_fixture_t& fixture,
                            const std::array<note_t, 3>& originals) {
    CHECK(fixture.history.undo.size() == 2);
    t422_check_note_contents(*t422_note(fixture.history, 101), originals[0], lane_id_t{2});
    t422_check_note_contents(*t422_note(fixture.history, 102), originals[1], lane_id_t{2});
    t422_check_note_contents(*t422_note(fixture.history, 103), originals[2], lane_id_t{1});
    CHECK(fixture.interaction->selected_note_ids().empty());
    CHECK(fixture.interaction->selected_object_ids().empty());
    CHECK_FALSE((fixture.interaction->hold() != nullptr));
}

void t422_apply_shift_sequence(t422_fixture_t& fixture, song_document_t& expected_document,
                               const std::array<note_t, 3>& originals,
                               std::string_view original_bytes) {
    for (std::size_t step = 0; step < originals.size(); ++step)
        t422_check_shift_step(fixture, expected_document, originals, step, original_bytes);
    CHECK(fixture.history.undo.size() == 3);
}

void t422_undo_last_shift(t422_fixture_t& fixture, song_document_t& expected_document,
                          const std::array<note_t, 3>& originals) {
    ui::frame_input_t input{};
    ui::compose_request_t compose{};
    ui::request_stamp_t stamp{};
    ui::audio_offset_drag_request_t drag{};
    ui::compose_input_window_t undo{input, compose, stamp, drag};
    undo.stamp.project_id.value = fixture.history.document.id.value;
    undo.stamp.chart_id.value = fixture.history.document.charts.front().id.value;
    undo.stamp.document_revision = fixture.history.document.revision;
    undo.input.compose_input_viewport_width_pixels = fixture.harness.view().compose.viewport_width_pixels;
    undo.input.compose_inputs.resize(1);
    undo.input.compose_inputs[0].kind = WORM_UI_COMPOSE_INPUT_UNDO;
    const auto revision = fixture.history.document.revision;
    CHECK(fixture.dispatch_action(undo) == "Undo applied.");
    fixture.project();
    CHECK(fixture.history.document.revision == revision - 1);
    t422_set_expected_lane(expected_document, object_id_t{103}, lane_id_t{1});
    expected_document.revision = fixture.history.document.revision;
    CHECK(t422_native_bytes(fixture.history.document) == t422_native_bytes(expected_document));
    t422_check_undo_result(fixture, originals);
}

void t422_open_note_actions(t422_fixture_t& fixture) {
    const auto center = t422_note_screen_center(fixture, 101);
    REQUIRE(center.has_value());
    const auto opened = right_click_at(fixture.harness, center->first, center->second);
    REQUIRE(opened.size() == 2);
    REQUIRE(opened.front().get().compose.kind == WORM_UI_COMPOSE_ACTION_OPEN_NOTE_LAYER_MENU);
    REQUIRE(compose_note_menu_open());
}
} // namespace

TEST_CASE(
    "Shift plus the profile lane key moves one note per real dispatch and undo restores the last",
    "[frontend-state][event-harness][lane-key-move-and-deselect]") {
    t422_fixture_t fixture{t422_song()};
    t422_check_native_binding(fixture);
    const std::array<note_t, 3> originals{*t422_note(fixture.history, 101),
                                          *t422_note(fixture.history, 102),
                                          *t422_note(fixture.history, 103)};
    auto expected_document = fixture.history.document;
    const auto original_bytes = t422_native_bytes(expected_document);
    t422_apply_shift_sequence(fixture, expected_document, originals, original_bytes);
    CHECK(fixture.interaction->selected_note_ids().empty());
    CHECK(fixture.interaction->selected_object_ids().empty());
    t422_undo_last_shift(fixture, expected_document, originals);
}

TEST_CASE("A plain profile lane key moves all selected notes and preserves their selection",
          "[frontend-state][event-harness][lane-key-move-and-deselect]") {
    t422_fixture_t fixture{t422_song()};
    const std::array<note_t, 3> originals{*t422_note(fixture.history, 101),
                                          *t422_note(fixture.history, 102),
                                          *t422_note(fixture.history, 103)};
    const std::vector<object_id_t> selection{object_id_t{103}, object_id_t{101}, object_id_t{102}};
    const std::vector<editor_selection_object_t> selected_objects{
        {editor_selection_object_kind_t::note, object_id_t{103}},
        {editor_selection_object_kind_t::note, object_id_t{101}},
        {editor_selection_object_kind_t::note, object_id_t{102}}};
    const auto revision = fixture.history.document.revision;
    CHECK(t422_lane_press(fixture, SDL_KMOD_NONE) == "Selected objects assigned to lane.");
    CHECK(fixture.history.document.revision == revision + 1);
    CHECK(fixture.history.undo.size() == 1);
    t422_check_selection(fixture, selection, selected_objects);
    t422_check_all_notes_in_lane(fixture, originals, lane_id_t{2});
    CHECK_FALSE((fixture.interaction->hold() != nullptr));
    CHECK(fixture.interaction->additional_keyboard_holds().empty());
}

auto t422_copy_notes(const document_history_t& history) -> std::vector<note_t> {
    std::vector<note_t> result;
    for (const auto& measure : history.document.charts.front().measures)
        result.insert(result.end(), measure.notes.begin(), measure.notes.end());
    return result;
}

void t422_check_notes_unchanged(const t422_fixture_t& fixture,
                                const std::vector<note_t>& original) {
    const auto current = t422_copy_notes(fixture.history);
    REQUIRE(current.size() == original.size());
    for (std::size_t index = 0; index < original.size(); ++index)
        t422_check_note_contents(current[index], original[index], original[index].lane);
}

void t422_reject_without_mutation(t422_fixture_t& fixture, std::string_view reason,
                                  const std::vector<object_id_t>& selection,
                                  const std::vector<editor_selection_object_t>& objects) {
    const auto revision = fixture.history.document.revision;
    const auto undo_depth = fixture.history.undo.size();
    const auto original = t422_copy_notes(fixture.history);
    const auto original_bytes = t422_native_bytes(fixture.history.document);
    const auto status = t422_shift_press(fixture);
    CHECK(status.find(reason) != std::string::npos);
    CHECK(fixture.history.document.revision == revision);
    CHECK(fixture.history.undo.size() == undo_depth);
    t422_check_notes_unchanged(fixture, original);
    CHECK(t422_native_bytes(fixture.history.document) == original_bytes);
    t422_check_selection(fixture, selection, objects);
    CHECK_FALSE((fixture.interaction->hold() != nullptr));
    CHECK(fixture.interaction->additional_keyboard_holds().empty());
}

TEST_CASE("A lane overlap rejects Shift assignment without changing document or selection",
          "[frontend-state][event-harness][lane-key-move-and-deselect]") {
    t422_fixture_t fixture{t422_song(true)};
    CHECK(t422_shift_press(fixture) == "Next selected object assigned to lane.");
    const std::vector<object_id_t> selection{object_id_t{103}, object_id_t{102}};
    const std::vector<editor_selection_object_t> objects{
        {editor_selection_object_kind_t::note, object_id_t{103}},
        {editor_selection_object_kind_t::note, object_id_t{102}}};
    t422_reject_without_mutation(fixture, "lane assignment overlaps another target-lane note",
                                 selection, objects);
}

TEST_CASE("A lane missing from the effective layout rejects the final successive assignment",
          "[frontend-state][event-harness][lane-key-move-and-deselect]") {
    t422_fixture_t fixture{t422_song(false, true)};
    CHECK(t422_shift_press(fixture) == "Next selected object assigned to lane.");
    CHECK(t422_shift_press(fixture) == "Next selected object assigned to lane.");
    const std::vector<object_id_t> selection{object_id_t{103}};
    const std::vector<editor_selection_object_t> objects{
        {editor_selection_object_kind_t::note, object_id_t{103}}};
    t422_reject_without_mutation(fixture,
                                 "target lane is unavailable at a selected note endpoint",
                                 selection, objects);
}

auto t422_initial_notes() -> std::vector<object_id_t> {
    return {object_id_t{103}, object_id_t{101}, object_id_t{102}};
}

auto t422_initial_objects() -> std::vector<editor_selection_object_t> {
    return {{editor_selection_object_kind_t::note, object_id_t{103}},
            {editor_selection_object_kind_t::note, object_id_t{101}},
            {editor_selection_object_kind_t::note, object_id_t{102}}};
}

void t422_check_suppressed_event(t422_fixture_t& fixture,
                                 const workspace_action_snapshot_t& snapshot,
                                 std::string_view original_bytes) {
    CHECK(snapshot.get().input.compose_inputs.size() == 0);
    (void)fixture.dispatch(snapshot);
    fixture.project();
    t422_check_unmodified(fixture, original_bytes, 1, 0, t422_initial_notes(),
                          t422_initial_objects());
}

void t422_suppress_repeat_and_unbound_keys() {
    t422_fixture_t fixture{t422_song()};
    const auto bytes = t422_native_bytes(fixture.history.document);
    const auto repeat = key_event(SDL_EVENT_KEY_DOWN, SDLK_2, SDL_SCANCODE_2, true);
    t422_check_suppressed_event(
        fixture, fixture.harness.frame(std::span{&repeat, 1}, SDL_KMOD_SHIFT), bytes);
    const auto unbound = key_event(SDL_EVENT_KEY_DOWN, SDLK_5, SDL_SCANCODE_5);
    t422_check_suppressed_event(
        fixture, fixture.harness.frame(std::span{&unbound, 1}, SDL_KMOD_SHIFT), bytes);
}

void t422_suppress_go_to_measure() {
    t422_fixture_t fixture{t422_song()};
    const auto bytes = t422_native_bytes(fixture.history.document);
    const auto go = key_event(SDL_EVENT_KEY_DOWN, SDLK_G, SDL_SCANCODE_G);
    const auto opened = fixture.harness.frame(std::span{&go, 1}, SDL_KMOD_CTRL);
    (void)fixture.dispatch(opened);
    CHECK(worm_ui_nuklear_compose_state().dialogs.go_to_measure_open);
    const auto shifted = key_event(SDL_EVENT_KEY_DOWN, SDLK_2, SDL_SCANCODE_2);
    t422_check_suppressed_event(
        fixture, fixture.harness.frame(std::span{&shifted, 1}, SDL_KMOD_SHIFT), bytes);
}

void t422_suppress_ime() {
    t422_fixture_t fixture{t422_song()};
    const auto bytes = t422_native_bytes(fixture.history.document);
    constexpr char preedit_text[]{"typing"};
    SDL_Event editing{};
    editing.type = SDL_EVENT_TEXT_EDITING;
    editing.edit.type = SDL_EVENT_TEXT_EDITING;
    editing.edit.text = preedit_text;
    const auto shifted = key_event(SDL_EVENT_KEY_DOWN, SDLK_2, SDL_SCANCODE_2);
    const std::array events{editing, shifted};
    t422_check_suppressed_event(fixture, fixture.harness.frame(events, SDL_KMOD_SHIFT), bytes);
}

void t422_suppress_focus_loss() {
    t422_fixture_t fixture{t422_song()};
    const auto bytes = t422_native_bytes(fixture.history.document);
    SDL_Event lost{};
    lost.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    lost.window.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    (void)fixture.dispatch(fixture.harness.frame(std::span{&lost, 1}));
    const auto shifted = key_event(SDL_EVENT_KEY_DOWN, SDLK_2, SDL_SCANCODE_2);
    t422_check_suppressed_event(
        fixture, fixture.harness.frame(std::span{&shifted, 1}, SDL_KMOD_SHIFT), bytes);
}

void t422_suppress_note_actions() {
    t422_fixture_t fixture{t422_song()};
    const auto bytes = t422_native_bytes(fixture.history.document);
    t422_open_note_actions(fixture);
    const auto shifted = key_event(SDL_EVENT_KEY_DOWN, SDLK_2, SDL_SCANCODE_2);
    t422_check_suppressed_event(
        fixture, fixture.harness.frame(std::span{&shifted, 1}, SDL_KMOD_SHIFT), bytes);
}

// Scrolls the Inspector to Find note label, opens it and clicks its text field.
void t422_focus_label_search_field(nuklear_event_harness_t& harness) {
    // The section sits below the Inspector's Quantize and Timing sections.
    const auto quantize = harness.drawn_text_center("1/16");
    REQUIRE(quantize.has_value());
    const auto scroll_to = [&](std::string_view text) {
        REQUIRE(wormedit::test::scroll_to_text(harness, text, quantize->first, quantize->second, -1.0f, 120));
    };
    scroll_to("Find note label");
    const auto header = harness.drawn_text_center("Find note label");
    (void)click_at(harness, header->first, header->second);
    (void)harness.frame();
    // The section's text field is the full-width row directly above its Previous/Next buttons.
    scroll_to("Previous");
    for (int tick = 0; tick < 2; ++tick)
        wormedit::test::scroll_at(harness, quantize->first, quantize->second, -1.0f);
    const auto previous = harness.drawn_text_center("Previous");
    REQUIRE(previous.has_value());
    (void)click_at(harness, previous->first, previous->second - wormedit::ui::metrics::control_default);
}

void t422_suppress_actual_text_editor() {
    t422_fixture_t fixture{t422_song()};
    const auto bytes = t422_native_bytes(fixture.history.document);
    worm_ui_nuklear_compose_state().dock_layout.layout.show(wormedit::dock_panel_t::inspector, true);
    (void)fixture.harness.frame();
    t422_focus_label_search_field(fixture.harness);
    CHECK(fixture.harness.frame().get().input.shortcuts.text_entry_active);
    CHECK_FALSE(worm_ui_nuklear_compose_state().dialogs.go_to_measure_open);
    const auto shifted = key_event(SDL_EVENT_KEY_DOWN, SDLK_2, SDL_SCANCODE_2);
    t422_check_suppressed_event(
        fixture, fixture.harness.frame(std::span{&shifted, 1}, SDL_KMOD_SHIFT), bytes);
}

TEST_CASE("Repeat, text input, IME, focus loss and Note actions suppress Shift lane mutation",
          "[frontend-state][event-harness][lane-key-move-and-deselect]") {
    t422_suppress_repeat_and_unbound_keys();
    t422_suppress_go_to_measure();
    t422_suppress_ime();
    t422_suppress_focus_loss();
    t422_suppress_note_actions();
    t422_suppress_actual_text_editor();
}

TEST_CASE("Tab measure chord routes one immediate step suppresses OS repeat and retires on focus loss",
          "[frontend-state][event-harness][tab-repeat]") {
    const auto reverse_order = GENERATE(false, true);
    const auto release_first = GENERATE(false, true);
    nuklear_event_harness_t h{1280, 900};
    expect_lane_key(h.ready());
    (void)h.frame();
    const auto tab = key_event(SDL_EVENT_KEY_DOWN, SDLK_TAB, SDL_SCANCODE_TAB);
    const auto arrow = key_event(SDL_EVENT_KEY_DOWN, SDLK_RIGHT, SDL_SCANCODE_RIGHT);
    const auto first = reverse_order ? arrow : tab;
    const auto second = reverse_order ? tab : arrow;
    (void)h.frame(std::span{&first, 1});
    const auto step = h.frame(std::span{&second, 1});
    std::size_t pages{};
    for (std::size_t i = 0; i < step.get().input.compose_inputs.size(); ++i) {
        const auto& input = step.get().input.compose_inputs[i];
        if (input.kind == WORM_UI_COMPOSE_INPUT_NAVIGATION_STEP) {
            expect_lane_key(input.navigation_action == wormedit::editor_navigation_action_t::page_forward);
            ++pages;
        }
    }
    expect_lane_key(pages == 1);
    const auto repeat = key_event(SDL_EVENT_KEY_DOWN, SDLK_RIGHT, SDL_SCANCODE_RIGHT, true);
    const auto repeated = h.frame(std::span{&repeat, 1});
    for (std::size_t i = 0; i < repeated.get().input.compose_inputs.size(); ++i)
        expect_lane_key(repeated.get().input.compose_inputs[i].kind != WORM_UI_COMPOSE_INPUT_NAVIGATION_STEP);
    if (release_first) {
        const auto release = key_event(SDL_EVENT_KEY_UP, SDLK_TAB, SDL_SCANCODE_TAB);
        (void)h.frame(std::span{&release, 1});
    }
    SDL_Event focus{}; focus.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    const auto lost = h.frame(std::span{&focus, 1});
    bool canceled{};
    for (std::size_t i = 0; i < lost.get().input.compose_inputs.size(); ++i)
        canceled = canceled || lost.get().input.compose_inputs[i].kind == WORM_UI_COMPOSE_INPUT_NAVIGATION_CANCEL;
    expect_lane_key(canceled);
    expect_lane_key(!worm_ui_nuklear_compose_state().keyboard_navigation.tab_navigation.direction);
    expect_lane_key(!worm_ui_nuklear_compose_state().keyboard_navigation.tab_navigation.tab_down);
}

TEST_CASE("Page keys route one measure and Tab doubles their distance in either scroll direction",
          "[frontend-state][event-harness][tab-repeat]") {
    const auto tab = GENERATE(false, true);
    const auto downscroll = GENERATE(false, true);
    const auto visual_up = GENERATE(false, true);
    nuklear_event_harness_t h{1280, 900};
    h.view().compose.downscroll = downscroll;
    (void)h.frame();
    if (tab) {
        const auto event = key_event(SDL_EVENT_KEY_DOWN, SDLK_TAB, SDL_SCANCODE_TAB);
        (void)h.frame(std::span{&event, 1});
    }
    const auto key = visual_up ? SDLK_PAGEUP : SDLK_PAGEDOWN;
    const auto scancode = visual_up ? SDL_SCANCODE_PAGEUP : SDL_SCANCODE_PAGEDOWN;
    const auto event = key_event(SDL_EVENT_KEY_DOWN, key, scancode);
    const auto output = h.frame(std::span{&event, 1});
    const auto forward = downscroll == visual_up;
    const auto expected = tab
        ? (forward ? wormedit::editor_navigation_action_t::double_page_forward
                   : wormedit::editor_navigation_action_t::double_page_backward)
        : (forward ? wormedit::editor_navigation_action_t::page_forward
                   : wormedit::editor_navigation_action_t::page_backward);
    std::size_t count{};
    for (std::size_t i = 0; i < output.get().input.compose_inputs.size(); ++i) {
        const auto& input = output.get().input.compose_inputs[i];
        if (input.kind != WORM_UI_COMPOSE_INPUT_NAVIGATION_STEP) continue;
        expect_lane_key(input.navigation_action == expected);
        ++count;
    }
    expect_lane_key(count == 1);
}

TEST_CASE("Held Page repeats through the measure step path and releases without queued steps",
          "[frontend-state][event-harness][tab-repeat]") {
    const auto tab = GENERATE(false, true);
    const auto release_tab = GENERATE(false, true);
    nuklear_event_harness_t h{1280, 900};
    (void)h.frame();
    if (tab) {
        const auto event = key_event(SDL_EVENT_KEY_DOWN, SDLK_TAB, SDL_SCANCODE_TAB);
        (void)h.frame(std::span{&event, 1});
    }
    const auto page = key_event(SDL_EVENT_KEY_DOWN, SDLK_PAGEUP, SDL_SCANCODE_PAGEUP);
    (void)h.frame(std::span{&page, 1});
    for (int repeat = 0; repeat < 4; ++repeat) {
        worm_ui_nuklear_compose_state().keyboard_navigation.tab_navigation.next_repeat_ms = SDL_GetTicks();
        const auto output = h.frame();
        std::size_t count{};
        for (std::size_t i = 0; i < output.get().input.compose_inputs.size(); ++i) {
            const auto& input = output.get().input.compose_inputs[i];
            expect_lane_key(input.kind != WORM_UI_COMPOSE_INPUT_NAVIGATION_PRESS);
            if (input.kind == WORM_UI_COMPOSE_INPUT_NAVIGATION_STEP) ++count;
        }
        expect_lane_key(count == 1);
    }
    const auto os_repeat = key_event(SDL_EVENT_KEY_DOWN, SDLK_PAGEUP, SDL_SCANCODE_PAGEUP, true);
    const auto ignored = h.frame(std::span{&os_repeat, 1});
    for (std::size_t i = 0; i < ignored.get().input.compose_inputs.size(); ++i)
        expect_lane_key(ignored.get().input.compose_inputs[i].kind != WORM_UI_COMPOSE_INPUT_NAVIGATION_STEP);
    const bool release_modifier = tab && release_tab;
    const auto release = key_event(SDL_EVENT_KEY_UP,
        release_modifier ? SDLK_TAB : SDLK_PAGEUP,
        release_modifier ? SDL_SCANCODE_TAB : SDL_SCANCODE_PAGEUP);
    const auto output = h.frame(std::span{&release, 1});
    bool released{};
    for (std::size_t i = 0; i < output.get().input.compose_inputs.size(); ++i) {
        const auto& input = output.get().input.compose_inputs[i];
        if (input.kind == WORM_UI_COMPOSE_INPUT_NAVIGATION_RELEASE) released = true;
        expect_lane_key(input.kind != WORM_UI_COMPOSE_INPUT_NAVIGATION_STEP);
    }
    expect_lane_key(released);
    if (!release_modifier)
        expect_lane_key(!worm_ui_nuklear_compose_state().keyboard_navigation.tab_navigation.direction);
}

namespace {
auto measure_navigation_song() -> song_document_t {
    auto song = t422_song();
    auto& chart = song.charts.front();
    for (auto& measure : chart.measures) {
        measure.notes.clear();
        measure.definition.length = {1, 16};
        measure.definition.meter.reset();
    }
    chart.measures.push_back({.id = measure_id_t{3},
                             .definition = {{1, 1}, meter_t{4, 4}}});
    return song;
}

void measure_navigation_key(t422_fixture_t& fixture, bool forward) {
    const bool visual_up = forward == fixture.harness.view().compose.downscroll;
    const auto key = visual_up ? SDLK_UP : SDLK_DOWN;
    const auto scan = visual_up ? SDL_SCANCODE_UP : SDL_SCANCODE_DOWN;
    const auto press = key_event(SDL_EVENT_KEY_DOWN, key, scan);
    const auto action = fixture.harness.frame(std::span{&press, 1});
    expect_t422(action.get().input.compose_inputs.size() == 1);
    expect_t422(action.get().input.compose_inputs[0].kind == WORM_UI_COMPOSE_INPUT_NAVIGATION_PRESS);
    INFO(fixture.dispatch(action));
    const auto release = key_event(SDL_EVENT_KEY_UP, key, scan);
    (void)fixture.dispatch(fixture.harness.frame(std::span{&release, 1}));
    fixture.project();
}

void measure_navigation_wheel(t422_fixture_t& fixture, bool forward) {
    SDL_Event wheel{};
    wheel.type = SDL_EVENT_MOUSE_WHEEL;
    wheel.wheel.y = forward == fixture.harness.view().compose.downscroll ? 1.0f : -1.0f;
    wheel.wheel.mouse_x = 480;
    wheel.wheel.mouse_y = 400;
    const auto action = fixture.harness.frame(std::span{&wheel, 1}, SDL_KMOD_ALT);
    expect_t422(action.get().input.compose_inputs.size() == 1);
    INFO(fixture.dispatch(action));
    const auto release = key_event(SDL_EVENT_KEY_UP, SDLK_LALT, SDL_SCANCODE_LALT);
    (void)fixture.harness.frame(std::span{&release, 1});
    fixture.project();
}
}

TEST_CASE("Production keyboard and Alt wheel stay on each shortened measure grid",
          "[measure-local-snap][event-harness]") {
    t422_fixture_t fixture{measure_navigation_song()};
    fixture.interaction->clear_object_selection();
    fixture.interaction->active_snap_denominator = 4;
    fixture.project();
    const auto revision = fixture.history.document.revision;
    measure_navigation_key(fixture, true);
    expect_t422(fixture.interaction->cursor == local_position_t{measure_id_t{2}, 0});
    measure_navigation_key(fixture, true);
    expect_t422(fixture.interaction->cursor == local_position_t{measure_id_t{3}, 0});
    measure_navigation_wheel(fixture, true);
    expect_t422(fixture.interaction->cursor == local_position_t{measure_id_t{3}, 240});
    measure_navigation_wheel(fixture, false);
    expect_t422(fixture.interaction->cursor == local_position_t{measure_id_t{3}, 0});
    measure_navigation_key(fixture, false);
    expect_t422(fixture.interaction->cursor == local_position_t{measure_id_t{2}, 0});
    expect_t422(fixture.history.document.revision == revision);
    expect_t422(fixture.history.undo.empty());
}
