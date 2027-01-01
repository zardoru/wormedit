#include "interaction_move_fixture.h"
#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/core/editor_scene.h>
#include <wormedit/formats/bmson.h>
#include <wormedit/formats/native_project.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <utility>

using namespace wormedit;
using namespace wormedit::interaction_test;

namespace {
auto bgm_move_song(bool busy = false) -> song_document_t {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.source_family = format_family_t::bms;
    chart.bgm_source_lanes = {{.id = object_id_t{300}, .name = "BGM", .source_order = 0}};
    chart.measures.front().notes = {
        {.id = object_id_t{101}, .position = {measure_id_t{1}, 0}, .lane = lane_id_t{1}},
        {.id = object_id_t{102}, .position = {measure_id_t{1}, 480}, .lane = lane_id_t{1},
         .kind = note_kind_t::hold, .end = local_position_t{measure_id_t{1}, 720}},
    };
    if (busy) chart.measures.front().bgm_events.push_back(
        {.id = object_id_t{301}, .position = {measure_id_t{1}, 480}, .source_lane = object_id_t{300}});
    return song;
}
auto bgm_move_event(const document_history_t& history, object_id_t id) -> const bgm_event_t* {
    for (const auto& measure : history.document.charts.front().measures) {
        const auto found = std::ranges::find(measure.bgm_events, id, &bgm_event_t::id);
        if (found != measure.bgm_events.end()) return &*found;
    }
    return nullptr;
}
}

TEST_CASE("Dragging into BGM previews shifted destinations and returning leaves the document untouched",
          "[unit][core][interaction][move][bgm-move]") {
    auto history = document_history_t::from(bgm_move_song());
    auto state = make_state(history);
    const auto original = feedback_document_bytes(history.document);
    feedback_require(dispatch_editor_action(history, state, begin_note_move_gesture_action_t{object_id_t{102}}));
    feedback_require(dispatch_editor_action(history, state,
        update_note_move_gesture_action_t{{measure_id_t{2}, 0}, {}, true}));
    const auto& pending = *state.gesture<pending_note_move_gesture_t>();
    feedback_check(pending.to_bgm && pending.bgm_preview.size() == 1);
    feedback_check(pending.bgm_preview.front().position == local_position_t{measure_id_t{2}, 0});
    feedback_check(pending.bgm_preview.front().end == local_position_t{measure_id_t{2}, 240});
    feedback_check(pending.bgm_preview.front().lane == object_id_t{300});
    feedback_require(dispatch_editor_action(history, state,
        update_note_move_gesture_action_t{{measure_id_t{1}, 240}, lane_id_t{2}}));
    feedback_check(!state.gesture<pending_note_move_gesture_t>()->to_bgm);
    feedback_check(state.gesture<pending_note_move_gesture_t>()->bgm_preview.empty());
    feedback_check(feedback_document_bytes(history.document) == original && history.undo.empty());
    feedback_require(dispatch_editor_action(history, state, cancel_editor_gesture_action_t{}));
}

TEST_CASE("BGM drag commits row delta and tail in exactly one undo step",
          "[unit][core][interaction][move][bgm-move]") {
    auto history = document_history_t::from(bgm_move_song());
    auto state = make_state(history);
    const auto original = history.document;
    feedback_require(dispatch_editor_action(history, state, begin_note_move_gesture_action_t{object_id_t{102}}));
    feedback_require(dispatch_editor_action(
        history, state,
        update_note_move_gesture_action_t{.reference_position = {measure_id_t{2}, 0},
                                          .reference_lane = {},
                                          .to_bgm = true,
                                          .operation = wormedit::proposal_operation_t::apply}));
    const auto* event = bgm_move_event(history, object_id_t{102});
    feedback_require(event);
    feedback_check(event->position == local_position_t{measure_id_t{2}, 0});
    feedback_check(event->end == local_position_t{measure_id_t{2}, 240});
    feedback_check(!find_note(history, object_id_t{102}) && history.undo.size() == 1);
    feedback_require(undo_document_command(history));
    auto restored = history.document;
    restored.revision = original.revision;
    feedback_check(feedback_document_bytes(restored) == feedback_document_bytes(original));
    feedback_require(redo_document_command(history));
    feedback_check(bgm_move_event(history, object_id_t{102}));
}

TEST_CASE("Move displacement allocates occupants to BGM and preserves hold tails atomically",
          "[unit][core][interaction][move][bgm-move]") {
    const auto busy = GENERATE(false, true);
    auto song = bgm_move_song(busy);
    song.audio_assets = {{.id = asset_id_t{10}, .stream = {48000, 2, 480000, true}}};
    song.resources = {{.id = resource_id_t{20}, .asset = asset_id_t{10}, .roles = {resource_role_t::sample}}};
    song.charts.front().semantic_layers = {{.id = layer_id_t{1}, .name = "Drums"}};
    auto& occupant = song.charts.front().measures.front().notes[1];
    occupant.sound = resource_id_t{20};
    occupant.semantic_layers = {layer_id_t{1}};
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    const auto original = history.document;
    feedback_require(dispatch_editor_action(history, state, begin_note_move_gesture_action_t{object_id_t{101}, true}));
    feedback_require(dispatch_editor_action(history, state,
        update_note_move_gesture_action_t{{measure_id_t{1}, 480}, lane_id_t{1}}));
    const auto& pending = *state.gesture<pending_note_move_gesture_t>();
    feedback_check(pending.conflicting_notes == 0 && pending.bgm_preview.size() == 1);
    feedback_check(pending.new_bgm_lanes.size() == static_cast<std::size_t>(busy));
    const auto destination = pending.bgm_preview.front().lane;
    feedback_require(dispatch_editor_action(
        history, state,
        update_note_move_gesture_action_t{.reference_position = {measure_id_t{1}, 480},
                                          .reference_lane = lane_id_t{1},
                                          .operation = wormedit::proposal_operation_t::apply}));
    feedback_check(find_note(history, object_id_t{101})->position == local_position_t{measure_id_t{1}, 480});
    const auto* event = bgm_move_event(history, object_id_t{102});
    feedback_require(event);
    feedback_check(event->source_lane == destination && event->end == local_position_t{measure_id_t{1}, 720});
    feedback_check(event->sound == resource_id_t{20} && event->semantic_layers == std::vector<layer_id_t>{layer_id_t{1}});
    feedback_check(history.undo.size() == 1 && !find_note(history, object_id_t{102}));
    feedback_require(undo_document_command(history));
    auto restored = history.document;
    restored.revision = original.revision;
    feedback_check(feedback_document_bytes(restored) == feedback_document_bytes(original));
}

TEST_CASE("A displacement with no permitted BGM capacity rejects the whole move",
          "[unit][core][interaction][move][bgm-move]") {
    auto song = bgm_move_song(true);
    song.charts.front().source_family = format_family_t::stepmania;
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    const auto original = feedback_document_bytes(history.document);
    feedback_require(dispatch_editor_action(history, state, begin_note_move_gesture_action_t{object_id_t{101}, true}));
    feedback_require(dispatch_editor_action(history, state,
        update_note_move_gesture_action_t{{measure_id_t{1}, 480}, lane_id_t{1}}));
    feedback_check(state.gesture<pending_note_move_gesture_t>()->conflicting_notes == 1);
    feedback_check(!state.gesture<pending_note_move_gesture_t>()->bgm_diagnostics.empty());
    feedback_check(!dispatch_editor_action(
        history, state,
        update_note_move_gesture_action_t{.reference_position = {measure_id_t{1}, 480},
                                          .reference_lane = lane_id_t{1},
                                          .operation = wormedit::proposal_operation_t::apply}));
    feedback_check(!state.gesture<pending_note_move_gesture_t>());
    feedback_check(history.undo.empty() && feedback_document_bytes(history.document) == original);
}

TEST_CASE("Dragging a retained BMSON hold into BGM shifts its source head and tail together",
          "[unit][core][interaction][move][bgm-move][bmson]") {
    auto song = bgm_move_song();
    song.audio_assets = {{.id = asset_id_t{10}, .stream = {48000, 2, 480000, true}}};
    song.resources = {{.id = resource_id_t{20}, .asset = asset_id_t{10}, .roles = {resource_role_t::sample}}};
    auto& chart = song.charts.front();
    chart.source_family = format_family_t::bmson;
    chart.bpms = {{.id = object_id_t{500}, .position = {measure_id_t{1}, 0}, .beats_per_minute = {120, 1}}};
    chart.measures.front().notes.resize(1);
    auto& note = chart.measures.front().notes.front();
    note.kind = note_kind_t::hold;
    note.end = local_position_t{measure_id_t{1}, 240};
    note.sound = resource_id_t{20};
    note.sound_channel_event = object_id_t{402};
    chart.sound_channels = {{.id = object_id_t{400}, .name = "Stem",
        .source_clip = {.id = clip_id_t{401}, .source = asset_id_t{10}, .end_frame = 480000},
        .events = {{.id = object_id_t{402}, .position = note.position, .end = note.end, .lane = note.lane}}}};
    chart.bgm_source_lanes.front().stem_channel = object_id_t{400};
    for (const auto& diagnostic : validate_document(song)) UNSCOPED_INFO(diagnostic.message);
    feedback_require(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    feedback_require(dispatch_editor_action(history, state, begin_note_move_gesture_action_t{object_id_t{101}}));
    const auto released = dispatch_editor_action(
        history, state,
        update_note_move_gesture_action_t{.reference_position = {measure_id_t{1}, 480},
                                          .reference_lane = {},
                                          .to_bgm = true,
                                          .operation = wormedit::proposal_operation_t::apply});
    for (const auto& diagnostic : released.diagnostics) UNSCOPED_INFO(diagnostic.message);
    feedback_require(released);
    const auto* event = bgm_move_event(history, object_id_t{101});
    feedback_require(event);
    feedback_check(event->position == local_position_t{measure_id_t{1}, 480});
    feedback_check(event->end == local_position_t{measure_id_t{1}, 720});
    const auto& source = history.document.charts.front().sound_channels.front().events.front();
    feedback_check(!source.playable && source.position == event->position && source.end == event->end);
    feedback_check(state.selected_object_ids() == std::vector<editor_selection_object_t>{
        {editor_selection_object_kind_t::bgm_event, object_id_t{101}}});
    feedback_check(history.undo.size() == 1);
}

TEST_CASE("Selected-note BGM drop shifts the whole cohort and ignores playable occupants",
          "[unit][core][interaction][move][bgm-move]") {
    auto song = bgm_move_song();
    auto& chart = song.charts.front();
    chart.measures.front().notes = {
        {.id = object_id_t{101}, .position = {measure_id_t{1}, 0}, .lane = lane_id_t{1}},
        {.id = object_id_t{102}, .position = {measure_id_t{1}, 0}, .lane = lane_id_t{2}},
        {.id = object_id_t{201}, .position = {measure_id_t{1}, 240}, .lane = lane_id_t{1}}};
    chart.measures.front().bgm_events = {{.id = object_id_t{301},
        .position = {measure_id_t{1}, 240}, .source_lane = object_id_t{300}}};
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    feedback_require(dispatch_editor_action(history, state, select_editor_notes_action_t{{object_id_t{101}, object_id_t{102}}}));
    feedback_require(dispatch_editor_action(history, state, begin_note_move_gesture_action_t{object_id_t{101}}));
    feedback_require(dispatch_editor_action(history, state,
        update_note_move_gesture_action_t{{measure_id_t{1}, 240}, {}, true}));
    const auto pending = *state.gesture<pending_note_move_gesture_t>();
    feedback_check(pending.bgm_preview.size() == 2 && pending.new_bgm_lanes.size() == 2);
    feedback_check(pending.conflicting_notes == 0);
    feedback_require(dispatch_editor_action(
        history, state,
        update_note_move_gesture_action_t{.reference_position = {measure_id_t{1}, 240},
                                          .reference_lane = {},
                                          .to_bgm = true,
                                          .operation = wormedit::proposal_operation_t::apply}));
    for (const auto& preview : pending.bgm_preview) {
        const auto* event = bgm_move_event(history, preview.note);
        feedback_require(event);
        feedback_check(event->position == local_position_t{measure_id_t{1}, 240});
        feedback_check(event->source_lane == preview.lane);
    }
    feedback_check(find_note(history, object_id_t{201}) && history.undo.size() == 1);
}

TEST_CASE("shared lane action assigns mixed selections and audits successive BGM conversion",
          "[unit][core][interaction][selection][lane]") {
    auto song = make_song();
    auto& measure = song.charts.front().measures.front();
    measure.notes = {{.id = object_id_t{101}, .position = {measure_id_t{1}, 480},
                      .lane = lane_id_t{1}}};
    song.charts.front().bgm_source_lanes = {{.id = object_id_t{201}, .name = "BGM"}};
    measure.bgm_events = {{.id = object_id_t{202}, .position = {measure_id_t{1}, 0},
                           .source_lane = object_id_t{201}}};
    auto history = document_history_t::from(song);
    auto state = make_state(history);
    state.set_selected_notes({object_id_t{101}});
    state.set_selected_objects({{editor_selection_object_kind_t::note, object_id_t{101}},
                              {editor_selection_object_kind_t::bgm_event, object_id_t{202}}});
    const auto successive = GENERATE(false, true);
    const auto result = dispatch_editor_action(
        history, state, assign_selected_objects_to_lane_action_t{lane_id_t{2}, successive});
    feedback_require(result.accepted);
    feedback_check(history.undo.size() == 1);
    feedback_check(find_note(history, object_id_t{202})->lane == lane_id_t{2});
    feedback_check(find_note(history, object_id_t{101})->lane == lane_id_t{successive ? 1U : 2U});
    feedback_check(state.active_lane == lane_id_t{2});
    feedback_check(result.audition.has_value() == successive);
    feedback_check(state.selected_note_ids().size() == (successive ? 1 : 2));
    feedback_require(undo_document_command(history));
    feedback_check(history.document.charts.front().measures.front().bgm_events.front().id == object_id_t{202});
}

TEST_CASE("shared lane action rejects mixed collisions without consuming selection",
          "[unit][core][interaction][selection][lane]") {
    auto song = make_song();
    auto& measure = song.charts.front().measures.front();
    measure.notes = {{.id = object_id_t{101}, .position = {measure_id_t{1}, 0},
                      .lane = lane_id_t{1}}};
    song.charts.front().bgm_source_lanes = {{.id = object_id_t{201}, .name = "BGM"}};
    measure.bgm_events = {{.id = object_id_t{202}, .position = {measure_id_t{1}, 0},
                           .source_lane = object_id_t{201}}};
    auto history = document_history_t::from(song);
    auto state = make_state(history);
    state.set_selected_notes({object_id_t{101}});
    state.set_selected_objects({{editor_selection_object_kind_t::note, object_id_t{101}},
                              {editor_selection_object_kind_t::bgm_event, object_id_t{202}}});
    const auto result = dispatch_editor_action(
        history, state, assign_selected_objects_to_lane_action_t{lane_id_t{2}, false});
    feedback_check(!result.accepted);
    feedback_check(history.undo.empty());
    feedback_check(find_note(history, object_id_t{101})->lane == lane_id_t{1});
    feedback_check(state.selected_object_ids().size() == 2);
    feedback_check(state.selected_note_ids().size() == 1);
}

namespace {
auto mixed_move_state(document_history_t& history) -> editor_interaction_state_t {
    auto state = make_state(history);
    state.set_selected_notes({object_id_t{101}});
    state.set_selected_objects({{editor_selection_object_kind_t::note, object_id_t{101}},
                              {editor_selection_object_kind_t::bgm_event, object_id_t{301}}});
    return state;
}
}

TEST_CASE("Mixed dragging from either kind translates heads and tails with one Undo",
          "[unit][core][interaction][move][mixed-move]") {
    const auto from_bgm = GENERATE(false, true);
    auto song = bgm_move_song(true);
    song.charts.front().measures.front().bgm_events.front().end = local_position_t{measure_id_t{1}, 720};
    auto history = document_history_t::from(song);
    auto state = mixed_move_state(history);
    const auto reference = object_id_t{from_bgm ? 301U : 101U};
    const auto target = local_position_t{measure_id_t{1}, from_bgm ? 720U : 240U};
    feedback_require(dispatch_editor_action(history, state, begin_note_move_gesture_action_t{reference}));
    feedback_require(dispatch_editor_action(history, state, update_note_move_gesture_action_t{target}));
    feedback_check(history.undo.empty());
    feedback_check(state.gesture<pending_note_move_gesture_t>()->bgm_preview.front().position == local_position_t{measure_id_t{1}, 720});
    feedback_require(dispatch_editor_action(
        history, state,
        update_note_move_gesture_action_t{.reference_position = target,
                                          .operation = wormedit::proposal_operation_t::apply}));
    feedback_check(find_note(history, object_id_t{101})->position == local_position_t{measure_id_t{1}, 240});
    const auto* bgm = bgm_move_event(history, object_id_t{301});
    feedback_require(bgm);
    feedback_check(bgm->position == local_position_t{measure_id_t{1}, 720});
    feedback_check(bgm->end == local_position_t{measure_id_t{2}, 0});
    feedback_check(bgm->source_lane == object_id_t{300});
    feedback_check(state.selected_note_ids().size() == 1 && state.selected_object_ids().size() == 2);
    feedback_check(history.undo.size() == 1 && !state.gesture<pending_note_move_gesture_t>());
    feedback_require(undo_document_command(history));
    auto restored = history.document;
    restored.revision = song.revision;
    feedback_check(feedback_document_bytes(restored) == feedback_document_bytes(song));
}

TEST_CASE("Mixed dragging rejects either part's collision atomically and clears release ghosts",
          "[unit][core][interaction][move][mixed-move]") {
    const auto bgm_collision = GENERATE(false, true);
    auto song = bgm_move_song(true);
    if (bgm_collision)
        song.charts.front().measures.front().bgm_events.push_back(
            {.id = object_id_t{302}, .position = {measure_id_t{1}, 720}, .source_lane = object_id_t{300}});
    else
        song.charts.front().measures.front().notes.push_back(
            {.id = object_id_t{103}, .position = {measure_id_t{1}, 240}, .lane = lane_id_t{1}});
    auto history = document_history_t::from(song);
    song.revision = history.document.revision;
    auto state = mixed_move_state(history);
    const auto selected = state.selected_object_ids();
    feedback_require(dispatch_editor_action(history, state, begin_note_move_gesture_action_t{object_id_t{101}}));
    feedback_require(dispatch_editor_action(history, state,
        update_note_move_gesture_action_t{{measure_id_t{1}, 240}}));
    feedback_check(state.gesture<pending_note_move_gesture_t>()->conflicting_notes != 0);
    feedback_check(!dispatch_editor_action(
        history, state,
        update_note_move_gesture_action_t{.reference_position = {measure_id_t{1}, 240},
                                          .operation = wormedit::proposal_operation_t::apply}));
    feedback_check(feedback_document_bytes(history.document) == feedback_document_bytes(song));
    feedback_check(state.selected_object_ids() == selected);
    feedback_check(history.undo.empty() && !state.gesture<pending_note_move_gesture_t>());
}

TEST_CASE("Mixed Y-lock preserves both rows while note lane changes remain available",
          "[unit][core][interaction][move][mixed-move]") {
    const auto from_bgm = GENERATE(false, true);
    auto history = document_history_t::from(bgm_move_song(true));
    auto state = mixed_move_state(history);
    state.y_lock = true;
    history.document.charts.front().lane_layouts.front().layout.lanes[1].display_order = 1;
    feedback_require(dispatch_editor_action(history, state,
        begin_note_move_gesture_action_t{object_id_t{from_bgm ? 301U : 101U}}));
    const auto result = dispatch_editor_action(
        history, state,
        update_note_move_gesture_action_t{.reference_position = {measure_id_t{2}, 0},
                                          .reference_lane = lane_id_t{2},
                                          .operation = wormedit::proposal_operation_t::apply});
    feedback_require(result);
    feedback_check(find_note(history, object_id_t{101})->position == local_position_t{measure_id_t{1}, 0});
    feedback_check(find_note(history, object_id_t{101})->lane == lane_id_t{from_bgm ? 1U : 2U});
    feedback_check(bgm_move_event(history, object_id_t{301})->position == local_position_t{measure_id_t{1}, 480});
    feedback_check(bgm_move_event(history, object_id_t{301})->source_lane == object_id_t{300});
    feedback_check(history.undo.size() == (from_bgm ? 0 : 1));
}

TEST_CASE("Mixed drag vacates selected BGM rows together and rejects translated tail overflow",
          "[unit][core][interaction][move][mixed-move]") {
    const auto overflow = GENERATE(false, true);
    auto song = bgm_move_song(true);
    song.charts.front().measures.front().bgm_events.push_back(
        {.id = object_id_t{302}, .position = {measure_id_t{1}, 720}, .source_lane = object_id_t{300}});
    if (overflow)
        song.charts.front().measures.front().bgm_events.back().end = local_position_t{song.charts.front().measures.back().id, 900};
    auto history = document_history_t::from(song);
    auto state = mixed_move_state(history);
    state.add_selected_object({editor_selection_object_kind_t::bgm_event, object_id_t{302}});
    feedback_require(dispatch_editor_action(history, state, begin_note_move_gesture_action_t{object_id_t{101}}));
    const auto result = dispatch_editor_action(
        history, state,
        update_note_move_gesture_action_t{.reference_position = {measure_id_t{1}, 240},
                                          .operation = wormedit::proposal_operation_t::apply});
    feedback_check(result.accepted != overflow);
    feedback_check(history.undo.size() == (overflow ? 0 : 1));
    feedback_check(!state.gesture<pending_note_move_gesture_t>());
}

TEST_CASE("Mixed BMSON drag preserves the retained stem point or rejects both parts",
          "[unit][core][interaction][move][mixed-move][bmson]") {
    const auto collision = GENERATE(false, true);
    auto song = bgm_move_song(true);
    song.audio_assets = {{.id = asset_id_t{10}, .stream = {48000, 2, 480000, true}}};
    song.resources = {{.id = resource_id_t{20}, .asset = asset_id_t{10}, .roles = {resource_role_t::sample}}};
    auto& chart = song.charts.front();
    chart.source_family = format_family_t::bmson;
    chart.bpms = {{.id = object_id_t{500}, .position = {measure_id_t{1}, 0}, .beats_per_minute = {120, 1}}};
    chart.bgm_source_lanes.front().stem_channel = object_id_t{400};
    auto& bgm = chart.measures.front().bgm_events.front();
    bgm.sound = resource_id_t{20};
    bgm.sound_channel_event = object_id_t{402};
    chart.sound_channels = {{.id = object_id_t{400}, .name = "Stem",
        .source_clip = {.id = clip_id_t{401}, .source = asset_id_t{10}, .end_frame = 480000},
        .events = {{.id = object_id_t{402}, .position = bgm.position, .playable = false}}}};
    if (collision) {
        chart.sound_channels.front().events.push_back(
            {.id = object_id_t{403}, .position = {measure_id_t{1}, 720}, .continuation = true, .playable = false});
        chart.measures.front().bgm_events.push_back({.id = object_id_t{302},
            .position = {measure_id_t{1}, 720}, .source_lane = object_id_t{300},
            .sound = resource_id_t{20}, .sound_channel_event = object_id_t{403}});
    }
    feedback_require(validate_document(song).empty());
    auto history = document_history_t::from(song);
    auto state = mixed_move_state(history);
    feedback_require(dispatch_editor_action(history, state, begin_note_move_gesture_action_t{object_id_t{101}}));
    const auto result = dispatch_editor_action(
        history, state,
        update_note_move_gesture_action_t{.reference_position = {measure_id_t{1}, 240},
                                          .operation = wormedit::proposal_operation_t::apply});
    feedback_check(result.accepted != collision);
    feedback_check(history.undo.size() == (collision ? 0 : 1));
    const auto* moved = bgm_move_event(history, object_id_t{301});
    feedback_check(moved->sound_channel_event == object_id_t{402});
    feedback_check(moved->source_lane == object_id_t{300});
    feedback_check(moved->position == local_position_t{measure_id_t{1}, collision ? 480U : 720U});
    feedback_check(history.document.charts.front().sound_channels.front().events.front().position == moved->position);
    feedback_check(validate_document(history.document).empty());
}

namespace {
auto single_bgm_state(document_history_t& history) -> editor_interaction_state_t {
    auto state = make_state(history);
    state.clear_object_selection();
    state.set_selected_objects({{editor_selection_object_kind_t::bgm_event, object_id_t{301}}});
    return state;
}
void check_virtual_bgm_scene(const document_history_t& history, editor_interaction_view_model_t view) {
    const auto& chart = history.document.charts.front();
    view.pixels_per_standard_measure = 240;
    view.viewport_scroll_pixels = 480;
    view.viewport_height_pixels = 480;
    const auto built = build_editor_field_scene_index(chart, history.document.revision);
    feedback_require(std::holds_alternative<editor_field_scene_index_t>(built));
    const auto scene = editor_field_scene_view_t::from(chart, std::get<editor_field_scene_index_t>(built), view,
        {.field_left_pixels = 0, .field_width_pixels = 400,
         .bgm_pane_left_pixels = 400, .bgm_pane_width_pixels = 100, .bgm_lane_width_pixels = 40,
         .include_virtual_bms_tail = true});
    INFO((scene.diagnostics.empty() ? "No scene diagnostics" : scene.diagnostics.front().message));
    feedback_require(scene);
    const auto ghost = std::ranges::find_if(scene.scene->bgm_events, [](const auto& event) { return event.proposal_ghost; });
    feedback_require(ghost != scene.scene->bgm_events.end());
    feedback_check(ghost->event == object_id_t{301} && ghost->has_tail && !ghost->move_conflict);
}

}

TEST_CASE("Single BGM horizontal moves share the gesture and preserve tails under Y-lock",
          "[unit][core][interaction][move][single-bgm-move]") {
    auto song = bgm_move_song(true);
    auto& chart = song.charts.front();
    chart.bgm_source_lanes.push_back({.id = object_id_t{310}, .name = "BGM 2", .source_order = 1});
    chart.measures.front().bgm_events.front().end = local_position_t{measure_id_t{1}, 720};
    auto history = document_history_t::from(song);
    auto state = single_bgm_state(history);
    state.y_lock = true;
    feedback_require(dispatch_editor_action(history, state, begin_note_move_gesture_action_t{object_id_t{301}}));
    const update_note_move_gesture_action_t target{{measure_id_t{2}, 240}, {}, false, object_id_t{310}};
    feedback_require(dispatch_editor_action(history, state, target));
    feedback_check(state.gesture<pending_note_move_gesture_t>()->bgm_preview.front().lane == object_id_t{310});
    feedback_check(history.undo.empty());
    feedback_require(dispatch_editor_action(
        history, state,
        update_note_move_gesture_action_t{.reference_position = target.reference_position,
                                          .reference_lane = {},
                                          .to_bgm = false,
                                          .preferred_bgm_lane = target.preferred_bgm_lane,
                                          .operation = wormedit::proposal_operation_t::apply}));
    const auto* moved = bgm_move_event(history, object_id_t{301});
    feedback_check(moved->position == local_position_t{measure_id_t{1}, 480});
    feedback_check(moved->end == local_position_t{measure_id_t{1}, 720});
    feedback_check(moved->source_lane == object_id_t{310});
    feedback_check(history.undo.size() == 1 && !state.gesture<pending_note_move_gesture_t>());
    feedback_require(undo_document_command(history));
    feedback_check(bgm_move_event(history, object_id_t{301})->source_lane == object_id_t{300});
}

TEST_CASE("Single BGM collision previews the actual newly allocated lane before one Undo",
          "[unit][core][interaction][move][single-bgm-move]") {
    auto song = bgm_move_song(true);
    song.charts.front().measures.front().bgm_events.push_back(
        {.id = object_id_t{302}, .position = {measure_id_t{1}, 720}, .source_lane = object_id_t{300}});
    auto history = document_history_t::from(song);
    auto state = single_bgm_state(history);
    feedback_require(dispatch_editor_action(history, state, begin_note_move_gesture_action_t{object_id_t{301}}));
    feedback_require(dispatch_editor_action(history, state,
        update_note_move_gesture_action_t{{measure_id_t{1}, 720}, {}, false, object_id_t{300}}));
    feedback_require(state.gesture<pending_note_move_gesture_t>()->new_bgm_lanes.size() == 1);
    const auto lane = state.gesture<pending_note_move_gesture_t>()->bgm_preview.front().lane;
    feedback_check(lane == state.gesture<pending_note_move_gesture_t>()->new_bgm_lanes.front().id);
    feedback_check(history.document.charts.front().bgm_source_lanes.size() == 1 && history.undo.empty());
    feedback_require(dispatch_editor_action(
        history, state,
        update_note_move_gesture_action_t{.reference_position = {measure_id_t{1}, 720},
                                          .reference_lane = {},
                                          .to_bgm = false,
                                          .preferred_bgm_lane = object_id_t{300},
                                          .operation = wormedit::proposal_operation_t::apply}));
    feedback_check(bgm_move_event(history, object_id_t{301})->source_lane == lane);
    feedback_check(history.undo.size() == 1);
    feedback_require(undo_document_command(history));
    feedback_check(history.document.charts.front().bgm_source_lanes.size() == 1);
}

TEST_CASE("Single BGM virtual move previews without materializing and restores exact chart on Undo",
          "[unit][core][interaction][move][single-bgm-move][virtual]") {
    const auto requested_row = GENERATE(std::uint64_t{2400}, std::uint64_t{2500});
    auto song = bgm_move_song(true);
    song.charts.front().measures.front().bgm_events.front().end = local_position_t{measure_id_t{1}, 720};
    auto history = document_history_t::from(song);
    song.revision = history.document.revision;
    auto state = single_bgm_state(history);
    feedback_require(dispatch_editor_action(history, state, begin_note_move_gesture_action_t{object_id_t{301}}));
    const auto updated = dispatch_editor_action(history, state,
        update_note_move_gesture_action_t{{}, {}, false, object_id_t{300}, requested_row});
    feedback_require(updated);
    check_virtual_bgm_scene(history, *updated.view);
    const auto& preview = state.gesture<pending_note_move_gesture_t>()->bgm_preview.front();
    feedback_check(preview.canvas_begin_row == 2400 && preview.canvas_end_row == 2640);
    feedback_check(history.document.charts.front().measures.size() == 2 && history.undo.empty());
    feedback_require(dispatch_editor_action(
        history, state,
        update_note_move_gesture_action_t{.reference_position = {},
                                          .reference_lane = {},
                                          .to_bgm = false,
                                          .preferred_bgm_lane = object_id_t{300},
                                          .virtual_bgm_row = requested_row,
                                          .operation = wormedit::proposal_operation_t::apply}));
    const auto index = measure_index_t::from(history.document.charts.front()).value();
    const auto* moved = bgm_move_event(history, object_id_t{301});
    feedback_check(index.row_of(moved->position) == 2400);
    feedback_check(index.row_of(*moved->end) == 2640);
    feedback_check(history.document.charts.front().measures.size() == 3 && history.undo.size() == 1);
    feedback_require(undo_document_command(history));
    auto restored = history.document;
    restored.revision = song.revision;
    feedback_check(feedback_document_bytes(restored) == feedback_document_bytes(song));
}

TEST_CASE("Single BGM invalid lane and virtual overflow reject atomically and recover the preview",
          "[unit][core][interaction][move][single-bgm-move]") {
    const auto virtual_overflow = GENERATE(false, true);
    auto history = document_history_t::from(bgm_move_song(true));
    auto state = single_bgm_state(history);
    const auto original = feedback_document_bytes(history.document);
    feedback_require(dispatch_editor_action(history, state, begin_note_move_gesture_action_t{object_id_t{301}}));
    const update_note_move_gesture_action_t invalid{{measure_id_t{1}, 720}, {}, false,
        virtual_overflow ? object_id_t{300} : object_id_t{999},
        virtual_overflow ? std::optional<std::uint64_t>{960000} : std::nullopt};
    feedback_check(!dispatch_editor_action(history, state, invalid));
    feedback_check(state.gesture<pending_note_move_gesture_t>()->bgm_preview.empty());
    feedback_check(!state.gesture<pending_note_move_gesture_t>()->bgm_diagnostics.empty());
    feedback_require(dispatch_editor_action(history, state, update_note_move_gesture_action_t{{measure_id_t{1}, 720}}));
    feedback_check(state.gesture<pending_note_move_gesture_t>()->bgm_diagnostics.empty());
    feedback_check(!dispatch_editor_action(
        history, state,
        update_note_move_gesture_action_t{.reference_position = invalid.reference_position,
                                          .reference_lane = {},
                                          .to_bgm = false,
                                          .preferred_bgm_lane = invalid.preferred_bgm_lane,
                                          .virtual_bgm_row = invalid.virtual_bgm_row,
                                          .operation = wormedit::proposal_operation_t::apply}));
    feedback_check(!state.gesture<pending_note_move_gesture_t>() && history.undo.empty());
    feedback_check(feedback_document_bytes(history.document) == original);
}

TEST_CASE("Single stem BGM uses shared move policy and rejects virtual targets without breaking links",
          "[unit][core][interaction][move][single-bgm-move][bmson]") {
    const auto virtual_target = GENERATE(false, true);
    auto song = bgm_move_song(true);
    song.audio_assets = {{.id = asset_id_t{10}, .stream = {48000, 2, 480000, true}}};
    song.resources = {{.id = resource_id_t{20}, .asset = asset_id_t{10}, .roles = {resource_role_t::sample}}};
    auto& chart = song.charts.front();
    chart.source_family = format_family_t::bmson;
    chart.bpms = {{.id = object_id_t{500}, .position = {measure_id_t{1}, 0}, .beats_per_minute = {120, 1}}};
    chart.bgm_source_lanes.front().stem_channel = object_id_t{400};
    chart.bgm_source_lanes.push_back({.id = object_id_t{310}, .source_order = 1});
    auto& bgm = chart.measures.front().bgm_events.front();
    bgm.sound = resource_id_t{20};
    bgm.sound_channel_event = object_id_t{402};
    chart.sound_channels = {{.id = object_id_t{400}, .name = "Stem",
        .source_clip = {.id = clip_id_t{401}, .source = asset_id_t{10}, .end_frame = 480000},
        .events = {{.id = object_id_t{402}, .position = bgm.position, .playable = false}}}};
    auto history = document_history_t::from(song);
    auto state = single_bgm_state(history);
    feedback_require(dispatch_editor_action(history, state, begin_note_move_gesture_action_t{object_id_t{301}}));
    const auto moved = dispatch_editor_action(
        history, state,
        update_note_move_gesture_action_t{
            .reference_position = {measure_id_t{1}, 720},
            .reference_lane = {},
            .to_bgm = false,
            .preferred_bgm_lane = object_id_t{310},
            .virtual_bgm_row = virtual_target ? std::optional<std::uint64_t>{2400} : std::nullopt,
            .operation = wormedit::proposal_operation_t::apply});
    feedback_check(moved.accepted != virtual_target);
    const auto* event = bgm_move_event(history, object_id_t{301});
    feedback_check(event->source_lane == object_id_t{300} && event->sound_channel_event == object_id_t{402});
    feedback_check(event->position == local_position_t{measure_id_t{1}, virtual_target ? 480U : 720U});
    feedback_check(history.document.charts.front().sound_channels.front().events.front().position == event->position);
    feedback_check(history.undo.size() == (virtual_target ? 0 : 1));
    feedback_check(validate_document(history.document).empty() && !state.gesture<pending_note_move_gesture_t>());
}

TEST_CASE("Single BGM cancel and stale release discard shared previews without materializing measures",
          "[unit][core][interaction][move][single-bgm-move][virtual]") {
    const auto stale = GENERATE(false, true);
    auto history = document_history_t::from(bgm_move_song(true));
    auto state = single_bgm_state(history);
    feedback_require(dispatch_editor_action(history, state, begin_note_move_gesture_action_t{object_id_t{301}}));
    feedback_require(dispatch_editor_action(history, state,
        update_note_move_gesture_action_t{{}, {}, false, object_id_t{300}, 2400}));
    if (stale) {
        ++history.document.revision;
        feedback_check(!dispatch_editor_action(
            history, state,
            update_note_move_gesture_action_t{.reference_position = {},
                                              .reference_lane = {},
                                              .to_bgm = false,
                                              .preferred_bgm_lane = object_id_t{300},
                                              .virtual_bgm_row = 2400,
                                              .operation = wormedit::proposal_operation_t::apply}));
    } else feedback_require(dispatch_editor_action(history, state, cancel_editor_gesture_action_t{}));
    feedback_check(!state.gesture<pending_note_move_gesture_t>() && history.undo.empty());
    feedback_check(history.document.charts.front().measures.size() == 2);
    feedback_check(bgm_move_event(history, object_id_t{301})->position == local_position_t{measure_id_t{1}, 480});
}

namespace {
struct stem_delete_fixture_t {
    document_history_t history;
    editor_interaction_state_t state;
    object_id_t stem;
    object_id_t source_event;
    stem_delete_fixture_t() {
        std::ifstream input(std::filesystem::path(WORMEDIT_FIXTURE_DIR) / "bmson" / "published-vox-slicing.bmson", std::ios::binary);
        const std::string bytes{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
        auto parsed = parse_bmson_bytes(std::as_bytes(std::span{bytes.data(), bytes.size()}));
        feedback_require(parsed.value);
        parsed.value->audio_assets.front().stream = {48000, 2, 200000, true};
        auto& chart = parsed.value->charts.front();
        const auto note = chart.measures.front().notes.front();
        stem = note.id;
        source_event = *note.sound_channel_event;
        chart.bgm_source_lanes.push_back({.id = object_id_t{90002}, .name = "Ordinary", .source_order = 99});
        chart.measures.back().notes.push_back({.id = object_id_t{90000}, .position = {chart.measures.back().id, 0}, .lane = note.lane});
        chart.measures.back().bgm_events.push_back({.id = object_id_t{90001}, .position = {chart.measures.back().id, 0}, .source_lane = object_id_t{90002}});
        history = document_history_t::from(std::move(*parsed.value));
        const std::array snaps{std::uint64_t{4}};
        auto setup = editor_interaction_state_t::from(history, history.document.charts.front().id, note.lane, note.position, snaps, 4);
        feedback_require(setup);
        state = *setup.state;
    }
};
}

TEST_CASE("Core Delete converts stem taps and deletes ordinary mixed objects in one atomic command",
          "[unit][core][interaction][delete][mixed-delete][bmson]") {
    const auto invalid_member = GENERATE(false, true);
    stem_delete_fixture_t f;
    const auto original = feedback_document_bytes(f.history.document);
    f.state.set_selected_notes({f.stem, object_id_t{90000}});
    f.state.set_selected_objects({{editor_selection_object_kind_t::note, f.stem},
        {editor_selection_object_kind_t::note, object_id_t{90000}},
        {editor_selection_object_kind_t::bgm_event, object_id_t{90001}}});
    if (invalid_member) f.state.add_selected_object({editor_selection_object_kind_t::bookmark, object_id_t{999999}});
    const auto selection = f.state.selected_object_ids();
    const auto result = dispatch_editor_action(f.history, f.state, delete_editor_selection_action_t{});
    feedback_check(result.accepted != invalid_member);
    feedback_check(f.history.undo.size() == (invalid_member ? 0 : 1));
    if (invalid_member) {
        feedback_check(feedback_document_bytes(f.history.document) == original);
        feedback_check(f.state.selected_object_ids() == selection);
        return;
    }
    feedback_check(!find_note(f.history, f.stem) && !find_note(f.history, object_id_t{90000}));
    const auto* moved = bgm_move_event(f.history, f.stem);
    feedback_require(moved);
    feedback_check(moved->sound_channel_event == f.source_event);
    feedback_check(!bgm_move_event(f.history, object_id_t{90001}));
    feedback_check(f.state.selected_object_ids().empty() && f.state.selected_note_ids().empty());
    feedback_require(undo_document_command(f.history));
    feedback_check(feedback_document_bytes(f.history.document) == original);
}

TEST_CASE("Cursor Delete on a stem point keeps its source and linked mixed rejection is atomic",
          "[unit][core][interaction][delete][mixed-delete][bmson]") {
    const auto mixed_linked = GENERATE(false, true);
    stem_delete_fixture_t f;
    const auto original = feedback_document_bytes(f.history.document);
    if (mixed_linked) {
        const auto& linked = f.history.document.charts.front().measures[1].bgm_events.front();
        f.state.set_selected_objects({{editor_selection_object_kind_t::note, f.stem},
            {editor_selection_object_kind_t::bgm_event, linked.id}});
    }
    const auto result = dispatch_editor_action(f.history, f.state, delete_editor_selection_action_t{});
    feedback_check(result.accepted != mixed_linked);
    feedback_check(f.history.undo.size() == (mixed_linked ? 0 : 1));
    if (mixed_linked) feedback_check(feedback_document_bytes(f.history.document) == original);
    else {
        feedback_check(!find_note(f.history, f.stem));
        feedback_require(bgm_move_event(f.history, f.stem));
        feedback_check(bgm_move_event(f.history, f.stem)->sound_channel_event == f.source_event);
    }
}

TEST_CASE("Mixed quantize retains playable and BGM stem source points with one Undo",
          "[unit][core][interaction][quantize][mixed-quantize][bmson]") {
    stem_delete_fixture_t f;
    auto& chart = f.history.document.charts.front();
    auto& note = chart.measures.front().notes.front();
    note.position.row += 10;
    const auto bgm_measure = std::ranges::find_if(chart.measures, [](const auto& measure) {
        return std::ranges::any_of(measure.bgm_events, [](const auto& event) { return event.sound_channel_event.has_value(); });
    });
    feedback_require(bgm_measure != chart.measures.end());
    auto& bgm = *std::ranges::find_if(bgm_measure->bgm_events, [](const auto& event) { return event.sound_channel_event.has_value(); });
    bgm.position.row += 10;
    const auto bgm_id = bgm.id;
    const auto bgm_source = *bgm.sound_channel_event;
    for (auto& channel : chart.sound_channels)
        for (auto& event : channel.events) {
            if (event.id == f.source_event) event.position = note.position;
            if (event.id == bgm_source) event.position = bgm.position;
        }
    const auto before = feedback_document_bytes(f.history.document);
    f.state.set_selected_notes({note.id});
    f.state.set_selected_objects({{editor_selection_object_kind_t::note, note.id},
                               {editor_selection_object_kind_t::bgm_event, bgm_id}});
    const auto result = apply_quantize_command(f.history, chart.id,
        {.divisions = 4, .selection = editor_quantize_selection(f.state)});
    feedback_require(result.command.applied);
    feedback_check(f.history.undo.size() == 1);
    const auto& quantized = f.history.document.charts.front();
    feedback_check(validate_document(f.history.document).empty());
    feedback_check(quantized.measures.front().notes.front().position.row == 240);
    for (const auto& channel : quantized.sound_channels)
        for (const auto& event : channel.events) {
            if (event.id == f.source_event) feedback_check(event.position.row == 240 && event.playable);
            if (event.id == bgm_source) feedback_check(event.position.row == 720 && !event.playable && event.continuation);
        }
    feedback_require(undo_document_command(f.history));
    feedback_check(feedback_document_bytes(f.history.document) == before);
}
