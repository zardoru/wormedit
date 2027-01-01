#include "../sys/compose_scene_cache_fixture.h"
#include "compose_event_fixture.h"
#include "nuklear_event_harness.h"
#include "nuklear_event_steps.h"
#include "sys/app/application_command_state.h"
#include "sys/app/semantic_layer_state.h"
#include "sys/compose/views/compose_view.h"
#include "sys/project/workspace_view.h"
#include "ui/nuklear/app/frontend_compose_input.h"
#include "ui/nuklear/compose/compose_sounds_state.h"
#include "ui/nuklear/compose/compose_state.h"
#include <wormedit/core/command.h>
#include <wormedit/formats/native_project.h>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <algorithm>
#include <array>
#include <cstdio>
#include <string>
#include <utility>

using namespace wormedit::test;
using namespace wormedit;
using namespace wormedit::sys;

TEST_CASE("Rejected Alt duration release retires the production gesture and preserves the document",
          "[frontend-state][event-harness][gesture-registry][duration]") {
    auto song = t422_song();
    song.charts.front().measures.front().notes.push_back({.id = object_id_t{104},
        .position = {measure_id_t{1}, 720}, .lane = lane_id_t{1}, .kind = note_kind_t::mine});
    t422_fixture_t f{std::move(song)};
    f.interaction->set_selected_notes({object_id_t{102}});
    f.interaction->set_selected_objects({{editor_selection_object_kind_t::note, object_id_t{102}}});
    f.project();
    (void)f.harness.frame();
    const auto head = t422_note_screen_center(f, 102);
    const auto target = t422_note_screen_center(f, 104);
    section_import_require(head.has_value());
    section_import_require(target.has_value());
    const auto original = t422_native_bytes(f.history.document);
    const auto alt = key_event(SDL_EVENT_KEY_DOWN, SDLK_LALT, SDL_SCANCODE_LALT);
    (void)f.dispatch(f.harness.frame(std::span{&alt, 1}, SDL_KMOD_ALT));
    const std::array press{mouse_motion(head->first, head->second),
        mouse_button(true, head->first, head->second)};
    (void)f.dispatch(f.harness.frame(press, SDL_KMOD_ALT));
    section_import_require(f.interaction->gesture<wormedit::pending_note_duration_gesture_t>() != nullptr);
    f.project();
    const auto move = mouse_motion(target->first, target->second);
    (void)f.dispatch(f.harness.frame(std::span{&move, 1}, SDL_KMOD_ALT));
    const auto release = mouse_button(false, target->first, target->second);
    (void)f.dispatch(f.harness.frame(std::span{&release, 1}, SDL_KMOD_ALT));
    expect_draw(!(*f.interaction).is_pending());
    expect_draw(f.history.undo.empty());
    expect_draw(t422_native_bytes(f.history.document) == original);
}

TEST_CASE("A production lane chord survives its own revision refresh but cancels an external edit",
          "[frontend-state][event-harness][gesture-registry][lane-key]") {
    auto song = t422_song();
    for (auto& measure : song.charts.front().measures) measure.notes.clear();
    t422_fixture_t f{std::move(song)};
    f.interaction->clear_object_selection();
    f.application.project.compose_gesture.set_paint_tool(wormedit::sys::paint_tool_t::note);
    f.interaction->armed_note_kind = note_kind_t::hold;
    f.project();
    (void)f.harness.frame();
    const auto first = key_event(SDL_EVENT_KEY_DOWN, SDLK_1, SDL_SCANCODE_1);
    const auto second = key_event(SDL_EVENT_KEY_DOWN, SDLK_2, SDL_SCANCODE_2);
    (void)f.dispatch(f.harness.frame(std::span{&first, 1}));
    (void)f.dispatch(f.harness.frame(std::span{&second, 1}));
    section_import_require(f.interaction->additional_keyboard_holds().size() == 1);
    const auto forward = key_event(SDL_EVENT_KEY_DOWN, SDLK_UP, SDL_SCANCODE_UP);
    (void)f.dispatch(f.harness.frame(std::span{&forward, 1}));
    const auto first_up = key_event(SDL_EVENT_KEY_UP, SDLK_1, SDL_SCANCODE_1);
    (void)f.dispatch(f.harness.frame(std::span{&first_up, 1}));
    section_import_require((f.interaction->hold() != nullptr));
    f.project();
    (void)f.dispatch(f.harness.frame());
    expect_draw((f.interaction->hold() != nullptr));
    auto changed = f.history.document;
    changed.metadata.title = "External edit";
    section_import_require(static_cast<bool>(commit_document_command(f.history, std::move(changed), "External edit")));
    // Stale captures can temporarily make scene projection unavailable; pass that real view
    // through the frontend rather than requiring a healthy scene before cancellation.
    f.flattened = {};
    populate_compose_view(f.flattened, f.history, *f.binding.value, f.cache, 1800, 1400,
                          f.interaction, f.application, nullptr);
    f.harness.view().compose = f.flattened.view.compose;
    f.harness.view().document_revision = f.history.document.revision;
    (void)f.dispatch(f.harness.frame());
    expect_draw(!(*f.interaction).is_pending());
    f.project();
    const auto second_up = key_event(SDL_EVENT_KEY_UP, SDLK_2, SDL_SCANCODE_2);
    (void)f.dispatch(f.harness.frame(std::span{&second_up, 1}));
    expect_draw(f.history.undo.size() == 2);
}

TEST_CASE("Actual same-sound clicks reject a note without a sound without clearing selection",
          "[frontend-state][event-harness][gesture-verbs]") {
    auto song = t422_song();
    for (auto& note : song.charts.front().measures.front().notes)
        if (note.id == wormedit::object_id_t{101}) note.sound.reset();
    t422_fixture_t f{std::move(song)};
    const auto selected = f.interaction->selected_note_ids();
    const auto point = t422_note_screen_center(f, 101);
    REQUIRE(point);
    const auto primary = wormedit::test::primary_modifier;
    const auto mods = static_cast<SDL_Keymod>(primary | SDL_KMOD_SHIFT);
    const std::array down{mouse_motion(point->first, point->second), mouse_button(true, point->first, point->second)};
    const auto pressed = f.harness.frame(down, mods);
    const std::array up{mouse_button(false, point->first, point->second)};
    const auto released = f.harness.frame(up, mods);
    const auto& action = pressed.get().input.compose_inputs.size() ? pressed : released;
    expect_t422(action.get().input.compose_inputs.size() == 1);
    expect_t422(action.get().input.compose_inputs[0].kind == WORM_UI_COMPOSE_INPUT_SELECT_SAME_SOUND_VISIBLE);
    expect_t422(f.dispatch(action) == "Hover a note or select a sound first");
    expect_t422(f.interaction->selected_note_ids() == selected);
    expect_t422(f.history.undo.empty());
}

namespace {
void prepare_placement(t422_fixture_t& f) {
    f.interaction->clear_object_selection();
    f.application.project.compose_gesture.set_paint_tool(wormedit::sys::paint_tool_t::note);
    f.project();
    (void)f.harness.frame();
}
}

TEST_CASE("Production paint release outside the field commits its visited cells",
          "[frontend-state][event-harness][row-placement]") {
    t422_fixture_t f{t422_song()};
    prepare_placement(f);
    placement_press(f, placement_point(f, 120, 2));
    expect_t422(f.interaction->gesture<wormedit::pending_note_paint_gesture_t>() != nullptr);
    placement_release(f, {1790, 1390});
    expect_t422(f.history.undo.size() == 1);
    expect_t422(!((*f.interaction).is_pending()));
}

TEST_CASE("Production paint captures kind and layers at its beginning",
          "[frontend-state][event-harness][row-placement]") {
    t422_fixture_t f{t422_song()};
    f.application.project.semantic_layer->semantic_layer_target_none = true;
    prepare_placement(f);
    const auto point = placement_point(f, 120, 2);
    placement_press(f, point);
    expect_t422(f.interaction->gesture<wormedit::pending_note_paint_gesture_t>() != nullptr);
    f.interaction->armed_note_kind = note_kind_t::mine;
    f.application.project.semantic_layer->semantic_layer_target_none = false;
    f.application.project.semantic_layer->semantic_layer_target = layer_id_t{7};
    placement_release(f, point);
    const auto& notes = f.history.document.charts.front().measures.front().notes;
    const auto placed = std::ranges::find(notes, lane_id_t{2}, &note_t::lane);
    expect_t422(placed != notes.end());
    expect_t422(placed->kind == note_kind_t::tap);
    expect_t422(placed->semantic_layers.empty());
}

TEST_CASE("Pause event rows permit production pointer and lane-key placement at every zoom",
          "[frontend-state][event-harness][row-placement]") {
    const auto kind = GENERATE(pause_kind_t::stop, pause_kind_t::delay);
    const auto pixels = GENERATE(192.0, 768.0);
    const auto keyboard = GENERATE(false, true);
    auto song = t422_song();
    song.charts.front().pauses.push_back({.id = object_id_t{200},
        .position = {measure_id_t{1}, 240}, .kind = kind, .duration = {1, 2}});
    t422_fixture_t f{std::move(song)};
    f.interaction->pixels_per_standard_measure = pixels;
    f.interaction->cursor = {measure_id_t{1}, 240};
    prepare_placement(f);
    if (keyboard) {
        (void)t422_lane_press(f, SDL_KMOD_NONE);
    } else {
        const auto point = placement_point(f, 240, 2);
        placement_press(f, point);
        placement_release(f, point);
    }
    const auto& notes = f.history.document.charts.front().measures.front().notes;
    const auto placed = std::ranges::find(notes, lane_id_t{2}, &note_t::lane);
    expect_t422(placed != notes.end());
    expect_t422(placed->position == local_position_t{measure_id_t{1}, 240});
    expect_t422(f.history.undo.size() == 1);
}

TEST_CASE("Virtual Hold and Roll clicks share the authored gesture owner and commit once",
          "[frontend-state][event-harness][row-placement]") {
    const auto kind = GENERATE(note_kind_t::hold, note_kind_t::roll);
    const auto same_row = GENERATE(false, true);
    auto song = t424_song();
    if (kind == note_kind_t::roll) {
        song.charts.front().source_family = format_family_t::native_project;
        song.charts.front().virtual_tail_measures = 1000;
    }
    t422_fixture_t f{std::move(song)};
    f.interaction->armed_note_kind = kind;
    prepare_placement(f);
    const auto point = placement_point(f, 2400, 2);
    for (const auto& frame : click_at(f.harness, point.first, point.second))
        (void)f.dispatch(frame);
    expect_t422((f.interaction->hold() != nullptr));
    expect_t422(f.history.undo.empty());
    expect_t422(f.history.document.charts.front().measures.size() == 2);
    f.project();
    const auto end = placement_point(f, same_row ? 2400 : 2640, 2);
    for (const auto& frame : click_at(f.harness, end.first, end.second))
        (void)f.dispatch(frame);
    expect_t422(!((*f.interaction).is_pending()));
    expect_t422(f.history.undo.size() == (same_row ? 0 : 1));
    if (!same_row) {
        const auto& notes = f.history.document.charts.front().measures.back().notes;
        expect_t422(notes.size() == 1);
        expect_t422(notes.front().kind == kind);
        expect_t422(notes.front().end == local_position_t{measure_id_t{3}, 720});
        expect_t422(static_cast<bool>(undo_document_command(f.history)));
        expect_t422(f.history.document.charts.front().measures.size() == 2);
    }
}

TEST_CASE("Virtual lane keys reject same-row Hold and Roll without publishing or retaining a gesture",
          "[frontend-state][event-harness][row-placement]") {
    const auto kind = GENERATE(note_kind_t::hold, note_kind_t::roll);
    auto song = t424_song();
    if (kind == note_kind_t::roll) {
        song.charts.front().source_family = format_family_t::native_project;
        song.charts.front().virtual_tail_measures = 1000;
    }
    t422_fixture_t f{std::move(song)};
    f.interaction->armed_note_kind = kind;
    f.interaction->virtual_bms_cursor_row = 2400;
    prepare_placement(f);
    (void)t422_lane_press(f, SDL_KMOD_NONE);
    expect_t422(f.history.undo.empty());
    expect_t422(f.history.document.charts.front().measures.size() == 2);
    expect_t422(!((*f.interaction).is_pending()));
}

namespace {
auto placement_stem_song() -> song_document_t {
    auto song = t422_song();
    auto& chart = song.charts.front();
    chart.source_family = format_family_t::bmson;
    for (auto& measure : chart.measures) measure.notes.clear();
    song.resources.front().sound_kind = sound_kind_t::stem;
    song.resources.front().roles.push_back(resource_role_t::bgm);
    chart.sound_channels = {{.id = object_id_t{300},
        .source_clip = {clip_id_t{300}, asset_id_t{1}, 0, std::nullopt},
        .events = {{.id = object_id_t{400}, .position = {measure_id_t{1}, 0}, .playable = false}}}};
    chart.bgm_source_lanes = {{.id = object_id_t{600}, .stem_channel = object_id_t{300}}};
    chart.measures.front().bgm_events = {{.id = object_id_t{500},
        .position = {measure_id_t{1}, 0}, .source_lane = object_id_t{600},
        .sound = resource_id_t{1}, .sound_channel_event = object_id_t{400}}};
    return song;
}
}

TEST_CASE("Production click-click stem holds retain decoded geometry through release",
          "[frontend-state][event-harness][row-placement]") {
    const auto short_source = GENERATE(false, true);
    t422_fixture_t f{placement_stem_song()};
    f.interaction->armed_note_kind = note_kind_t::hold;
    f.application.project.compose_gesture.draw_source = {wormedit::ui::draw_source_kind_t::sound, {1}};
    prepare_placement(f);
    auto& ui = worm_ui_nuklear_compose_state();
    ui.resource_picker.armed_resource_id = 1;
    ui.sounds->catalog.armed_from_sounds_dock = true;
    seed_stem_geometry_fixture(f.cache.stems.stem_index, chart_stamp_t::from(f.history.document, chart_id_t{1}),
        {{.asset = asset_id_t{1}, .source_sample_rate = 48000,
        .source_frame_count = short_source ? 1000U : 480000U}});
    const auto start = placement_point(f, 240, 2);
    for (const auto& frame : click_at(f.harness, start.first, start.second))
        (void)f.dispatch(frame);
    expect_t422((f.interaction->hold() != nullptr));
    expect_t422(f.interaction->hold()->source_geometry != nullptr);
    f.project();
    seed_stem_geometry_fixture(f.cache.stems.stem_index, f.cache.stems.stem_index.key()->stamp, {});
    const auto end = placement_point(f, 480, 2);
    for (const auto& frame : click_at(f.harness, end.first, end.second))
        (void)f.dispatch(frame);
    const auto& chart = f.history.document.charts.front();
    expect_t422(chart.measures.front().notes.size() == 1);
    expect_t422(chart.measures.front().notes.front().sound_channel_event.has_value());
    expect_t422(chart.measures.front().notes.front().end == local_position_t{measure_id_t{1}, 480});
    expect_t422(chart.sound_channels.front().events.back().continuation == !short_source);
    expect_t422(f.history.undo.size() == 1);
    expect_t422(!((*f.interaction).is_pending()));
    expect_t422(f.history.document.audio_assets.front().stream.sample_rate == 0);
}

TEST_CASE("Production virtual lane chords survive independent materialization and releases",
          "[frontend-state][event-harness][row-placement]") {
    t422_fixture_t f{t424_song()};
    f.interaction->armed_note_kind = note_kind_t::hold;
    f.interaction->virtual_bms_cursor_row = 2400;
    prepare_placement(f);
    const auto first = key_event(SDL_EVENT_KEY_DOWN, SDLK_1, SDL_SCANCODE_1);
    const auto second = key_event(SDL_EVENT_KEY_DOWN, SDLK_2, SDL_SCANCODE_2);
    (void)f.dispatch(f.harness.frame(std::span{&first, 1}));
    (void)f.dispatch(f.harness.frame(std::span{&second, 1}));
    expect_t422(f.interaction->additional_keyboard_holds().size() == 1);
    const auto forward = key_event(SDL_EVENT_KEY_DOWN, SDLK_UP, SDL_SCANCODE_UP);
    (void)f.dispatch(f.harness.frame(std::span{&forward, 1}));
    const auto first_up = key_event(SDL_EVENT_KEY_UP, SDLK_1, SDL_SCANCODE_1);
    (void)f.dispatch(f.harness.frame(std::span{&first_up, 1}));
    expect_t422((f.interaction->hold() != nullptr));
    expect_t422(f.history.undo.size() == 1);
    f.project();
    const auto second_up = key_event(SDL_EVENT_KEY_UP, SDLK_2, SDL_SCANCODE_2);
    (void)f.dispatch(f.harness.frame(std::span{&second_up, 1}));
    expect_t422(f.history.undo.size() == 2);
    expect_t422(!((*f.interaction).is_pending()));
    expect_t422(f.history.document.charts.front().measures.back().notes.size() == 2);
}

TEST_CASE("Production unsnapped paint walks adjacent rows with the shared grid path",
          "[frontend-state][event-harness][row-placement]") {
    t422_fixture_t f{t422_song()};
    f.application.project.compose_view.edit_snap_enabled = false;
    f.interaction->pixels_per_standard_measure = 960;
    prepare_placement(f);
    placement_press(f, placement_point(f, 240, 2));
    const auto end = placement_point(f, 248, 2);
    const auto motion = mouse_motion(end.first, end.second);
    (void)f.dispatch(f.harness.frame(std::span{&motion, 1}));
    placement_release(f, end);
    std::vector<std::uint64_t> rows;
    for (const auto& note : f.history.document.charts.front().measures.front().notes)
        if (note.lane == lane_id_t{2}) rows.push_back(note.position.row);
    std::ranges::sort(rows);
    expect_t422(rows.size() >= 2);
    for (std::size_t i = 1; i < rows.size(); ++i) expect_t422(rows[i] == rows[i - 1] + 1);
    expect_t422(f.history.undo.size() == 1);
}

TEST_CASE("Production pointer paste and note drag use the valid Stop event row",
          "[frontend-state][event-harness][row-placement]") {
    const auto paste = GENERATE(false, true);
    auto song = t422_song();
    song.charts.front().pauses.push_back({.id = object_id_t{200},
        .position = {measure_id_t{1}, 240}, .duration = {1, 2}});
    t422_fixture_t f{std::move(song)};
    f.interaction->set_selected_notes({object_id_t{101}});
    f.interaction->set_selected_objects({{editor_selection_object_kind_t::note, object_id_t{101}}});
    if (paste) {
        auto copied = chart_clipboard_t::from(f.history.document, *f.interaction, f.history.document.revision);
        expect_t422(static_cast<bool>(copied));
        f.application.project.clipboard.chart_clipboard = std::move(*copied);
        std::string status;
        expect_t422(begin_compose_paste(f.application, f.history, *f.interaction, status));
        f.project();
        const auto target = placement_point(f, 240, 1);
        for (const auto& frame : click_at(f.harness, target.first, target.second))
            (void)f.dispatch(frame);
    } else {
        f.project();
        const auto source = t422_note_screen_center(f, 101);
        expect_t422(source.has_value());
        placement_press(f, *source);
        const auto target = placement_point(f, 240, 1);
        const auto motion = mouse_motion(target.first, target.second);
        (void)f.dispatch(f.harness.frame(std::span{&motion, 1}));
        placement_release(f, target);
    }
    expect_t422(f.history.undo.size() == 1);
    const auto& notes = f.history.document.charts.front().measures.front().notes;
    expect_t422(std::ranges::any_of(notes, [](const auto& note) {
        return note.position == local_position_t{measure_id_t{1}, 240} && note.lane == lane_id_t{1};
    }));
    expect_t422(static_cast<bool>(undo_document_command(f.history)));
    expect_t422(t422_note(f.history, 101)->position == local_position_t{measure_id_t{1}, 120});
}

TEST_CASE("Production Ctrl Alt wheel routing has one owner", "[frontend-state][event-harness][pointer-chords]") {
    nuklear_event_harness_t h;
    (void)h.frame();
    SDL_Event wheel{};
    wheel.type = SDL_EVENT_MOUSE_WHEEL; wheel.wheel.y = 1;
    wheel.wheel.mouse_x = 480; wheel.wheel.mouse_y = 400;
    const auto frame = h.frame(std::span{&wheel, 1}, static_cast<SDL_Keymod>(SDL_KMOD_CTRL | SDL_KMOD_ALT));
    expect_t422(frame.get().input.compose_viewport_inputs.size() == 1);
    expect_t422(frame.get().input.compose_inputs.size() == 0);
    expect_t422(frame.get().input.compose_viewport_inputs[0].zoom_modifier);
}

TEST_CASE("Production Alt mine begin does not retain a rejected hold", "[frontend-state][event-harness][pointer-chords]") {
    auto song = t422_song();
    song.charts.front().measures.front().notes.front().kind = note_kind_t::mine;
    t422_fixture_t f{std::move(song)};
    f.project(); (void)f.harness.frame();
    const auto p = t422_note_screen_center(f, 101);
    expect_t422(p.has_value());
    const auto alt = key_event(SDL_EVENT_KEY_DOWN, SDLK_LALT, SDL_SCANCODE_LALT);
    (void)f.harness.frame(std::span{&alt, 1}, SDL_KMOD_ALT);
    const std::array press{mouse_motion(p->first, p->second), mouse_button(true, p->first, p->second)};
    const auto begin = f.harness.frame(press, SDL_KMOD_ALT);
    (void)f.dispatch(begin);
    expect_t422(!f.interaction->hold() && !f.interaction->gesture<wormedit::pending_note_duration_gesture_t>());
    expect_t422(!worm_ui_nuklear_compose_state().pointer_capture.pointer_hold_active);
    expect_t422(worm_ui_nuklear_compose_state().pointer_capture.pointer_hold_begin_pending);
    f.project();
    const auto move = mouse_motion(p->first, p->second + 40);
    const auto next = f.harness.frame(std::span{&move, 1}, SDL_KMOD_ALT);
    expect_t422(next.get().input.compose_inputs.size() == 0);
    expect_t422(!worm_ui_nuklear_compose_state().pointer_capture.pointer_hold_begin_pending);
    expect_t422(!worm_ui_nuklear_compose_state().pointer_capture.pointer_hold_active);
    expect_t422(f.history.undo.empty());
}

TEST_CASE("Production note move candidate retains release across chord changes", "[frontend-state][event-harness][pointer-chords]") {
    t422_fixture_t f{t422_song()};
    f.interaction->set_selected_notes({object_id_t{101}});
    f.interaction->set_selected_objects({{editor_selection_object_kind_t::note, object_id_t{101}}});
    f.project(); (void)f.harness.frame();
    const auto p = t422_note_screen_center(f, 101);
    expect_t422(p.has_value());
    const std::array press{mouse_motion(p->first, p->second), mouse_button(true, p->first, p->second)};
    (void)f.dispatch(f.harness.frame(press));
    expect_t422(worm_ui_nuklear_compose_state().note_move.note_move_candidate_active);
    const auto release = mouse_button(false, p->first, p->second);
    const auto frame = f.harness.frame(std::span{&release, 1}, static_cast<SDL_Keymod>(SDL_KMOD_CTRL | SDL_KMOD_ALT));
    expect_t422(frame.get().input.compose_inputs.size() == 1);
    expect_t422(frame.get().input.compose_inputs[0].kind == WORM_UI_COMPOSE_INPUT_POINTER_CLICK);
    expect_t422(!worm_ui_nuklear_compose_state().note_move.note_move_candidate_active);
}

TEST_CASE("Production Shift Speed marker has one chord owner", "[frontend-state][event-harness][pointer-chords]") {
    auto song = t422_song();
    song.charts.front().speeds.push_back({.id = object_id_t{220},
        .position = {measure_id_t{1}, 240}, .multiplier = {2, 1}, .transition_beats = {1, 1}});
    t422_fixture_t f{std::move(song)};
    f.interaction->pixels_per_standard_measure = 768;
    f.project();
    const auto p = timing_pointer(f, wormedit::timing_lane_kind_t::speed, 240);
    const std::array press{mouse_motion(p.first, p.second), mouse_button(true, p.first, p.second)};
    const auto frame = f.harness.frame(press, SDL_KMOD_SHIFT);
    expect_t422(worm_ui_nuklear_compose_state().timing_drag.kiai_drag_active);
    expect_t422(frame.get().input.compose_inputs.size() == 0);
}

TEST_CASE("Production Alt Anchor press inserts only in timing focus", "[frontend-state][event-harness][pointer-chords]") {
    t422_fixture_t f{t422_song()};
    f.harness.view().compose.timing_focus = true;
    auto& t = f.harness.view().timing;
    t.chart_id = wormedit::chart_id_t{1}; t.initial_bpm_editable = true;
    const auto p = timing_pointer(f, wormedit::timing_lane_kind_t::anchor, 480);
    const auto alt = key_event(SDL_EVENT_KEY_DOWN, SDLK_LALT, SDL_SCANCODE_LALT);
    (void)f.harness.frame(std::span{&alt, 1}, SDL_KMOD_ALT);
    const std::array press{mouse_motion(p.first, p.second), mouse_button(true, p.first, p.second)};
    const auto frame = f.harness.frame(press, SDL_KMOD_ALT);
    expect_t422(frame.get().timing.stage_action == wormedit::ui::timing_stage_action_t::quick_insert);
    expect_t422(frame.get().timing.lane == wormedit::timing_lane_kind_t::anchor);
    expect_t422(!worm_ui_nuklear_compose_state().pointer_capture.pointer_hold_active);
}

TEST_CASE("Production accepted Alt hold owns its release after modifier changes",
          "[frontend-state][event-harness][pointer-chords]") {
    t422_fixture_t f{t422_song()};
    f.interaction->pixels_per_standard_measure = 768;
    f.project();
    const auto start = placement_point(f, 240, 2);
    const auto end = placement_point(f, 480, 2);
    const std::array press{mouse_motion(start.first, start.second),
        mouse_button(true, start.first, start.second)};
    // SDL's frame snapshot is authoritative even without a separate Alt key event.
    (void)f.dispatch(f.harness.frame(press, SDL_KMOD_ALT));
    expect_t422((f.interaction->hold() != nullptr));
    expect_t422(!worm_ui_nuklear_compose_state().pointer_capture.pointer_hold_active);
    expect_t422(worm_ui_nuklear_compose_state().pointer_capture.pointer_hold_begin_pending);
    f.project();
    expect_t422(f.harness.view().compose.editor_pointer_hold_active);
    const auto move = mouse_motion(end.first, end.second);
    (void)f.dispatch(f.harness.frame(std::span{&move, 1}, SDL_KMOD_SHIFT));
    expect_t422(worm_ui_nuklear_compose_state().pointer_capture.pointer_hold_active);
    expect_t422((f.interaction->hold() != nullptr));
    f.project();
    const auto up = mouse_button(false, end.first, end.second);
    (void)f.dispatch(f.harness.frame(std::span{&up, 1}, SDL_KMOD_NONE));
    expect_t422(!f.interaction->hold());
    expect_t422(!worm_ui_nuklear_compose_state().pointer_capture.pointer_hold_active);
    expect_t422(f.history.undo.size() == 1);
    const auto& notes = f.history.document.charts.front().measures.front().notes;
    const auto hold = std::ranges::find(notes, lane_id_t{2}, &note_t::lane);
    expect_t422(hold != notes.end());
    expect_t422(hold->kind == note_kind_t::hold);
    expect_t422(hold->position == local_position_t{measure_id_t{1}, 240});
    expect_t422(hold->end == local_position_t{measure_id_t{1}, 480});
}

TEST_CASE("Production same-sound press retains scope when modifiers are released",
          "[frontend-state][event-harness][pointer-chords]") {
    t422_fixture_t f{t422_song()};
    f.interaction->clear_object_selection();
    f.project(); (void)f.harness.frame();
    const auto p = t422_note_screen_center(f, 101);
    expect_t422(p.has_value());
    const auto mods = static_cast<SDL_Keymod>(wormedit::test::primary_modifier | SDL_KMOD_SHIFT);
    const std::array press{mouse_motion(p->first, p->second), mouse_button(true, p->first, p->second)};
    (void)f.dispatch(f.harness.frame(press, mods));
    const auto up = mouse_button(false, p->first, p->second);
    const auto released = f.harness.frame(std::span{&up, 1});
    expect_t422(released.get().input.compose_inputs.size() == 1);
    expect_t422(released.get().input.compose_inputs[0].kind == WORM_UI_COMPOSE_INPUT_SELECT_SAME_SOUND_VISIBLE);
    (void)f.dispatch(released);
    expect_t422(!f.interaction->selected_note_ids().empty());
    expect_t422(f.history.undo.empty());
}

TEST_CASE("Production Alt drag from playable field cannot turn into Anchor insertion",
          "[frontend-state][event-harness][pointer-chords]") {
    t422_fixture_t f{t422_song()};
    f.harness.view().compose.timing_focus = true;
    f.harness.view().timing.initial_bpm_editable = true;
    const auto anchor = timing_pointer(f, wormedit::timing_lane_kind_t::anchor, 480);
    const auto note = t422_note_screen_center(f, 101);
    expect_t422(note.has_value());
    const std::array press{mouse_motion(note->first, note->second),
        mouse_button(true, note->first, note->second)};
    const auto begin = f.harness.frame(press, SDL_KMOD_ALT);
    expect_t422(begin.get().timing.stage_action == wormedit::ui::timing_stage_action_t::none);
    const auto move = mouse_motion(anchor.first, anchor.second);
    const auto dragged = f.harness.frame(std::span{&move, 1}, SDL_KMOD_ALT);
    expect_t422(dragged.get().timing.stage_action == wormedit::ui::timing_stage_action_t::none);
    expect_t422(!worm_ui_nuklear_compose_state().pointer_capture.pointer_hold_begin_pending);
    const auto up = mouse_button(false, anchor.first, anchor.second);
    expect_t422(f.harness.frame(std::span{&up, 1}, SDL_KMOD_ALT).get().timing.stage_action ==
                 wormedit::ui::timing_stage_action_t::none);
    expect_t422(f.history.undo.empty());
}

TEST_CASE("Lane key assignment synchronizes the linked BMSON source through the drag resolver",
          "[frontend-state][event-harness][resource-import-consolidation]") {
    auto song = placement_stem_song();
    auto& chart = song.charts.front();
    chart.sound_channels.front().events.front().playable = true;
    chart.sound_channels.front().events.front().lane = lane_id_t{1};
    chart.measures.front().bgm_events.clear();
    chart.measures.front().notes = {{.id = object_id_t{500}, .position = {measure_id_t{1}, 0},
        .lane = lane_id_t{1}, .sound = resource_id_t{1}, .sound_channel_event = object_id_t{400}}};
    t422_fixture_t f{std::move(song)};
    f.interaction->set_selected_notes({object_id_t{500}});
    f.interaction->set_selected_objects({{editor_selection_object_kind_t::note, object_id_t{500}}});
    f.project();
    const auto status = t422_lane_press(f, SDL_KMOD_NONE);
    INFO(status);
    expect_t422(f.history.undo.size() == 1);
    const auto& changed = f.history.document.charts.front();
    expect_t422(changed.measures.front().notes.front().lane == lane_id_t{2});
    expect_t422(changed.sound_channels.front().events.front().lane == lane_id_t{2});
}
