#include "../support/stale_action_assertions.h"
#include "interaction_test_fixture.h"
#include <wormedit/core/interaction_cursor_pose.h>
#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/core/editor_scene.h>
#include <wormedit/formats/native_project.h>
#include "sys/compose/compose_playhead_cursor.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <utility>

using namespace wormedit;
using namespace wormedit::interaction_test;

using parallel_hold_signature_t =
    std::tuple<lane_id_t, local_position_t, std::optional<local_position_t>>;

auto parallel_hold_result(bool release_newest_first)
    -> std::optional<std::array<parallel_hold_signature_t, 2>> {
    auto history = document_history_t::from(make_song());
    auto state = make_state(history);
    const auto apply = [&](const editor_interaction_action_t& action) {
        return static_cast<bool>(dispatch_editor_action(history, state, action));
    };
    if (!apply(begin_lane_key_hold_gesture_action_t{lane_id_t{1}}) ||
        !apply(move_edit_cursor_action_t{interaction_direction_t::forward}) ||
        !apply(begin_lane_key_hold_gesture_action_t{lane_id_t{2}}) ||
        !state.hold() || state.additional_keyboard_holds().size() != 1 ||
        !apply(move_edit_cursor_action_t{interaction_direction_t::forward}))
        return std::nullopt;
    const auto first_release = release_newest_first ? lane_id_t{2} : lane_id_t{1};
    const auto second_release = release_newest_first ? lane_id_t{1} : lane_id_t{2};
    if (!apply(release_lane_key_hold_gesture_action_t{first_release}) ||
        note_count(history) != 1 || !state.hold() ||
        state.hold()->lane != second_release ||
        !apply(move_edit_cursor_action_t{interaction_direction_t::forward}) ||
        !apply(release_lane_key_hold_gesture_action_t{second_release}) ||
        note_count(history) != 2 || state.hold() ||
        !state.additional_keyboard_holds().empty())
        return std::nullopt;
    const auto* first = find_note(history, object_id_t{101});
    const auto* second = find_note(history, object_id_t{102});
    if (!first || !second) return std::nullopt;
    return std::array<parallel_hold_signature_t, 2>{{
        {first->lane, first->position, first->end},
        {second->lane, second->position, second->end},
    }};
}

TEST_CASE("simultaneous lane keys retain independent hold anchors and release order",
          "[unit][core][interaction][gesture][hold]") {
    CHECK(parallel_hold_result(false) ==
          std::array<parallel_hold_signature_t, 2>{{
              {lane_id_t{1}, {measure_id_t{1}, 720}, local_position_t{measure_id_t{2}, 240}},
              {lane_id_t{2}, {measure_id_t{2}, 0}, local_position_t{measure_id_t{2}, 480}},
          }});
    CHECK(parallel_hold_result(true) ==
          std::array<parallel_hold_signature_t, 2>{{
              {lane_id_t{2}, {measure_id_t{2}, 0}, local_position_t{measure_id_t{2}, 240}},
              {lane_id_t{1}, {measure_id_t{1}, 720}, local_position_t{measure_id_t{2}, 480}},
          }});
}

TEST_CASE("two-step hold placement previews, commits across measures, and cancels atomically",
          "[unit][core][interaction][hold]") {
    auto history = document_history_t::from(make_song());
    auto state = make_state(history);

    const auto begun =
        dispatch_editor_action(history, state, begin_hold_action_t{{measure_id_t{1}, 721}});
    REQUIRE(begun);
    CHECK_FALSE(begun.document_changed);
    REQUIRE(begun.view.has_value());
    REQUIRE((begun.view->hold() != nullptr));
    CHECK(begun.view->hold()->position == local_position_t{measure_id_t{1}, 720});
    CHECK(begun.view->hold()->lane == lane_id_t{1});
    CHECK(history.document.revision == 1);
    CHECK(note_count(history) == 0);

    const auto previewed = dispatch_editor_action(
        history, state, update_hold_preview_action_t{{measure_id_t{2}, 241}});
    REQUIRE(previewed);
    CHECK_FALSE(previewed.document_changed);
    REQUIRE(previewed.view->hold()->preview_end.has_value());
    CHECK(*previewed.view->hold()->preview_end == local_position_t{measure_id_t{2}, 240});
    CHECK(note_count(history) == 0);

    const auto committed =
        dispatch_editor_action(history, state, commit_hold_action_t{{measure_id_t{2}, 241}});
    REQUIRE(committed);
    CHECK(committed.document_changed);
    REQUIRE(committed.view.has_value());
    CHECK_FALSE((committed.view->hold() != nullptr));
    CHECK(committed.view->cursor == local_position_t{measure_id_t{1}, 840}); // a pointer hold keeps the cursor
    REQUIRE(note_count(history) == 1);
    const auto& hold = history.document.charts.front().measures.front().notes.front();
    CHECK(hold.kind == note_kind_t::hold);
    CHECK(hold.position == local_position_t{measure_id_t{1}, 720});
    REQUIRE(hold.end.has_value());
    CHECK(*hold.end == local_position_t{measure_id_t{2}, 240});
    REQUIRE(undo_document_command(history));
    CHECK(note_count(history) == 0);
    REQUIRE(redo_document_command(history));
    CHECK(note_count(history) == 1);

    const auto second_begin =
        dispatch_editor_action(history, state, begin_hold_action_t{{measure_id_t{1}, 0}});
    REQUIRE(second_begin);
    const auto merged =
        dispatch_editor_action(history, state, commit_hold_action_t{{measure_id_t{2}, 0}});
    REQUIRE(merged);
    CHECK_FALSE((state.hold() != nullptr));
    CHECK(history.document.revision == 3);
    CHECK(note_count(history) == 1);
    const auto* merged_note = find_note(history, object_id_t{102});
    REQUIRE(merged_note != nullptr);
    CHECK(merged_note->position == local_position_t{measure_id_t{1}, 0});
    CHECK(merged_note->end == local_position_t{measure_id_t{2}, 240});

    const auto cancelled = dispatch_editor_action(history, state, cancel_editor_gesture_action_t{});
    REQUIRE(cancelled);
    CHECK_FALSE((state.hold() != nullptr));
    CHECK_FALSE(cancelled.document_changed);
    CHECK(history.document.revision == 3);

    const auto no_start =
        dispatch_editor_action(history, state, commit_hold_action_t{{measure_id_t{2}, 480}});
    CHECK_FALSE(no_start);
    CHECK(has_code(no_start.diagnostics, diagnostic_code_t::invalid_hold));
}

TEST_CASE("hold placement moves its head before the fixed anchor and normalizes collisions",
          "[unit][core][interaction][hold][union]") {
    auto history = document_history_t::from(make_song());
    auto state = make_state(history);

    REQUIRE(dispatch_editor_action(history, state, begin_hold_action_t{{measure_id_t{1}, 720}}));
    const auto reverse_preview = dispatch_editor_action(
        history, state, update_hold_preview_action_t{{measure_id_t{1}, 480}});
    REQUIRE(reverse_preview);
    REQUIRE(reverse_preview.view->hold()->preview_end.has_value());
    CHECK(*reverse_preview.view->hold()->preview_end ==
          local_position_t{measure_id_t{1}, 480});
    REQUIRE(reverse_preview.view->hold()->placement_preview.has_value());
    CHECK(reverse_preview.view->hold()->placement_preview->head ==
          local_position_t{measure_id_t{1}, 480});
    CHECK(reverse_preview.view->hold()->placement_preview->tail ==
          local_position_t{measure_id_t{1}, 720});
    const auto reverse_commit =
        dispatch_editor_action(history, state, commit_hold_action_t{{measure_id_t{1}, 480}});
    REQUIRE(reverse_commit);
    const auto* reverse_hold = find_note(history, object_id_t{101});
    REQUIRE(reverse_hold != nullptr);
    CHECK(reverse_hold->position == local_position_t{measure_id_t{1}, 480});
    CHECK(reverse_hold->end == local_position_t{measure_id_t{1}, 720});

    auto union_song = make_song();
    union_song.charts.front().measures.front().notes = {
        {.id = object_id_t{101},
         .position = {measure_id_t{1}, 0},
         .lane = lane_id_t{1},
         .kind = note_kind_t::hold,
         .end = local_position_t{measure_id_t{1}, 240}},
        {.id = object_id_t{102}, .position = {measure_id_t{1}, 480}, .lane = lane_id_t{1}},
        {.id = object_id_t{103},
         .position = {measure_id_t{1}, 720},
         .lane = lane_id_t{1},
         .kind = note_kind_t::hold,
         .end = local_position_t{measure_id_t{2}, 0}},
    };
    auto union_history = document_history_t::from(std::move(union_song));
    auto union_state = make_state(union_history);
    REQUIRE(dispatch_editor_action(union_history, union_state,
                                   begin_hold_action_t{{measure_id_t{1}, 240}}));
    const auto union_preview = dispatch_editor_action(
        union_history, union_state, update_hold_preview_action_t{{measure_id_t{1}, 720}});
    REQUIRE(union_preview);
    REQUIRE(union_preview.view->hold()->placement_preview.has_value());
    const auto& placement = *union_preview.view->hold()->placement_preview;
    CHECK(placement.adds_note);
    CHECK(placement.head == local_position_t{measure_id_t{1}, 0});
    CHECK(placement.tail == local_position_t{measure_id_t{2}, 0});
    REQUIRE(placement.removals);
    CHECK(*placement.removals ==
          std::vector<object_id_t>{object_id_t{101}, object_id_t{102}, object_id_t{103}});
    const auto union_commit = dispatch_editor_action(union_history, union_state,
                                                     commit_hold_action_t{{measure_id_t{1}, 720}});
    REQUIRE(union_commit);
    REQUIRE(note_count(union_history) == 1);
    const auto* union_hold = find_note(union_history, object_id_t{104});
    REQUIRE(union_hold != nullptr);
    CHECK(union_hold->position == local_position_t{measure_id_t{1}, 0});
    CHECK(union_hold->end == local_position_t{measure_id_t{2}, 0});
    REQUIRE(undo_document_command(union_history));
    CHECK(note_count(union_history) == 3);
    CHECK(find_note(union_history, object_id_t{101}) != nullptr);
    CHECK(find_note(union_history, object_id_t{102}) != nullptr);
    CHECK(find_note(union_history, object_id_t{103}) != nullptr);

    auto conflicting_song = make_song();
    conflicting_song.charts.front().measures.front().notes = {
        {.id = object_id_t{101},
         .position = {measure_id_t{1}, 480},
         .lane = lane_id_t{1},
         .kind = note_kind_t::mine},
    };
    auto conflicting_history = document_history_t::from(std::move(conflicting_song));
    auto conflicting_state = make_state(conflicting_history);
    REQUIRE(dispatch_editor_action(conflicting_history, conflicting_state,
                                   begin_hold_action_t{{measure_id_t{1}, 0}}));
    const auto conflict = dispatch_editor_action(conflicting_history, conflicting_state,
                                                 commit_hold_action_t{{measure_id_t{1}, 480}});
    CHECK_FALSE(conflict);
    CHECK(has_code(conflict.diagnostics, diagnostic_code_t::collision));
    CHECK_FALSE((conflicting_state.hold() != nullptr));
    CHECK(conflicting_history.document.revision == 1);
    CHECK(note_count(conflicting_history) == 1);

    auto metadata_song = make_song();
    metadata_song.charts.front().measures.front().notes = {
        {.id = object_id_t{101},
         .position = {measure_id_t{1}, 480},
         .lane = lane_id_t{1},
         .label = std::string{"keep this label"}},
    };
    auto metadata_history = document_history_t::from(std::move(metadata_song));
    auto metadata_state = make_state(metadata_history);
    const auto metadata_conflict = dispatch_editor_action(
        metadata_history, metadata_state, begin_hold_action_t{{measure_id_t{1}, 480}});
    CHECK_FALSE(metadata_conflict);
    CHECK(has_code(metadata_conflict.diagnostics, diagnostic_code_t::collision));
    CHECK_FALSE((metadata_state.hold() != nullptr));
    CHECK(metadata_history.document.revision == 1);
}

TEST_CASE("releasing a pending hold at its head places a tap", "[unit][core][interaction][hold]") {
    auto history = document_history_t::from(make_song());
    auto state = make_state(history);

    REQUIRE(dispatch_editor_action(history, state, begin_hold_action_t{{measure_id_t{1}, 241}}));
    const auto committed =
        dispatch_editor_action(history, state, commit_hold_action_t{{measure_id_t{1}, 239}});

    REQUIRE(committed);
    CHECK(committed.document_changed);
    CHECK_FALSE((state.hold() != nullptr));
    REQUIRE(note_count(history) == 1);
    const auto& note = history.document.charts.front().measures.front().notes.front();
    CHECK(note.kind == note_kind_t::tap);
    CHECK_FALSE(note.end.has_value());
    CHECK(note.position == local_position_t{measure_id_t{1}, 240});
}

namespace {
auto make_hold_consumption_song(int sound_mode, bool resizing) -> song_document_t {
    auto song = make_paint_sound_song();
    song.charts.front().sound_layer_defaults.clear();
    auto& notes = song.charts.front().measures.front().notes;
    notes = {{.id = object_id_t{101}, .position = {measure_id_t{1}, 0}, .lane = lane_id_t{1}},
             {.id = object_id_t{102}, .position = {measure_id_t{1}, 480}, .lane = lane_id_t{1}}};
    if (resizing) notes.front().sound = resource_id_t{7};
    if (sound_mode == 1 || sound_mode == 3) notes.back().sound = resource_id_t{7};
    if (sound_mode >= 2) notes.back().osu_hitsample = osu_hitsample_t{.clap = true};
    notes.back().provenance = {.family = format_family_t::bms, .profile = "test"};
    REQUIRE(validate_document(song).empty());
    return song;
}

void preview_hold_consumption(document_history_t& history, editor_interaction_state_t& state, bool resizing) {
    constexpr local_position_t tail{measure_id_t{1}, 720};
    REQUIRE(dispatch_editor_action(history, state, resizing
        ? editor_interaction_action_t{begin_note_duration_gesture_action_t{object_id_t{101}}}
        : editor_interaction_action_t{begin_hold_action_t{{measure_id_t{1}, 0}}}));
    const auto preview = dispatch_editor_action(history, state, resizing
        ? editor_interaction_action_t{update_note_duration_gesture_action_t{tail}}
        : editor_interaction_action_t{update_hold_preview_action_t{tail}});
    REQUIRE(preview);
    CHECK_FALSE(preview.document_changed);
    CHECK(note_count(history) == 2);
}

void check_hold_consumption_preview_removals(const editor_interaction_state_t& state, bool resizing) {
    const auto& removals = resizing ? state.gesture<pending_note_duration_gesture_t>()->removals
                                   : *state.hold()->placement_preview->removals;
    const auto expected = resizing ? std::vector{object_id_t{102}}
                                  : std::vector{object_id_t{101}, object_id_t{102}};
    CHECK(removals == expected);
}

void commit_hold_consumption(document_history_t& history, editor_interaction_state_t& state, bool resizing) {
    constexpr local_position_t tail{measure_id_t{1}, 720};
    const auto result = dispatch_editor_action(history, state, resizing
        ? editor_interaction_action_t{update_note_duration_gesture_action_t{
            .reference_end = tail, .operation = proposal_operation_t::apply}}
        : editor_interaction_action_t{commit_hold_action_t{tail}});
    for (const auto& diagnostic : result.diagnostics) UNSCOPED_INFO(diagnostic.message);
    REQUIRE(result);
    CHECK(result.diagnostics.empty());
    CHECK(note_count(history) == 1);
}

void check_consumed_hold(const document_history_t& history, bool resizing) {
    const auto& chart = history.document.charts.front();
    const auto& hold = chart.measures.front().notes.front();
    CHECK(hold.kind == note_kind_t::hold);
    CHECK(hold.end == local_position_t{measure_id_t{1}, 720});
    if (resizing) CHECK(hold.sound == resource_id_t{7});
}

void check_consumed_keysound(const document_history_t& history, const note_t& original, int sound_mode) {
    const auto& chart = history.document.charts.front();
    const auto& bgm = chart.measures.front().bgm_events;
    REQUIRE(bgm.size() == (sound_mode == 1 ? 1 : 0));
    if (sound_mode != 1) return;
    CHECK(bgm.front() == bgm_event_t{.id = original.id, .position = original.position,
        .source_lane = bgm.front().source_lane, .sound = original.sound,
        .provenance = original.provenance, .semantic_layers = original.semantic_layers,
        .end = original.end});
}

void check_hold_consumption_history(document_history_t& history, const measure_notes_t& original) {
    CHECK(history.undo.size() == 1);
    REQUIRE(undo_document_command(history));
    CHECK(history.document.charts.front().measures.front().notes == original);
    CHECK(history.document.charts.front().measures.front().bgm_events.empty());
    REQUIRE(redo_document_command(history));
    CHECK(note_count(history) == 1);
}
} // namespace

TEST_CASE("Hold drawing and duration dragging consume taps according to their sound semantics",
          "[unit][core][interaction][hold][consumption]") {
    const auto sound_mode = GENERATE(0, 1, 2, 3);
    const auto resizing = GENERATE(false, true);
    auto history = document_history_t::from(make_hold_consumption_song(sound_mode, resizing));
    const auto original = history.document.charts.front().measures.front().notes;
    auto state = make_state(history);
    preview_hold_consumption(history, state, resizing);
    check_hold_consumption_preview_removals(state, resizing);
    commit_hold_consumption(history, state, resizing);
    check_consumed_hold(history, resizing);
    check_consumed_keysound(history, original.back(), sound_mode);
    check_hold_consumption_history(history, original);
    check_consumed_keysound(history, original.back(), sound_mode);
}

TEST_CASE("Hold union preserves a consumed keysounded hold and its end in BGM",
          "[unit][core][interaction][hold][consumption]") {
    auto song = make_hold_consumption_song(1, false);
    auto& covered = song.charts.front().measures.front().notes.back();
    covered.kind = note_kind_t::hold;
    covered.end = local_position_t{measure_id_t{2}, 0};
    const auto original = song.charts.front().measures.front().notes;
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    preview_hold_consumption(history, state, false);
    check_hold_consumption_preview_removals(state, false);
    commit_hold_consumption(history, state, false);
    CHECK(history.document.charts.front().measures.front().notes.front().end ==
          local_position_t{measure_id_t{2}, 0});
    check_consumed_keysound(history, original.back(), 1);
    check_hold_consumption_history(history, original);
}

namespace {
auto enter_hold_body(document_history_t& history, editor_interaction_state_t& state,
                     local_position_t position, int entry) -> editor_interaction_result_t {
    if (entry == 0)
        return dispatch_editor_action(history, state, place_tap_action_t{position});
    if (entry == 1) {
        REQUIRE(dispatch_editor_action(history, state, begin_note_paint_gesture_action_t{
            .lane = lane_id_t{1}, .position = position, .pointer_captured = true,
            .intent = note_paint_intent_t::draw}));
        return dispatch_editor_action(history, state, end_note_paint_gesture_action_t{
            .lane = lane_id_t{1}, .position = {measure_id_t{2}, 0}, .pointer_captured = true});
    }
    place_cursor_at(state, position);
    REQUIRE(dispatch_editor_action(history, state,
        begin_lane_key_hold_gesture_action_t{lane_id_t{1}, resource_id_t{7}}));
    return dispatch_editor_action(history, state,
        release_lane_key_hold_gesture_action_t{lane_id_t{1}});
}

void check_hold_body_result(const document_history_t& history,
                           const editor_interaction_result_t& result,
                           const note_t& original, int sound_mode) {
    for (const auto& diagnostic : result.diagnostics) UNSCOPED_INFO(diagnostic.message);
    REQUIRE(result);
    CHECK(result.document_changed);
    CHECK_FALSE(result.created_note);
    CHECK(note_count(history) == 0);
    check_consumed_keysound(history, original, sound_mode);
}

void check_hold_body_history(document_history_t& history, const note_t& original, int sound_mode) {
    REQUIRE(history.undo.size() == 1);
    REQUIRE(undo_document_command(history));
    CHECK(history.document.charts.front().measures.front().notes == measure_notes_t{original});
    CHECK(history.document.charts.front().measures.front().bgm_events.empty());
    REQUIRE(redo_document_command(history));
    CHECK(note_count(history) == 0);
    check_consumed_keysound(history, original, sound_mode);
}
} // namespace

TEST_CASE("Entering a hold body clears the hold and preserves only keysounds in BGM",
          "[unit][core][interaction][hold][consumption][hold-body-entry]") {
    const auto entry = GENERATE(0, 1, 2);
    const auto sound_mode = GENERATE(0, 1, 2, 3);
    const auto next_measure = GENERATE(false, true);
    const auto layered = GENERATE(false, true);
    auto song = make_hold_consumption_song(sound_mode, false);
    auto& notes = song.charts.front().measures.front().notes;
    notes.erase(notes.begin());
    notes.front().kind = note_kind_t::hold;
    notes.front().end = local_position_t{measure_id_t{2}, 240};
    if (layered) notes.front().semantic_layers = {layer_id_t{3}};
    const auto original = notes.front();
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    const local_position_t position = next_measure ? local_position_t{measure_id_t{2}, 0}
                                                   : local_position_t{measure_id_t{1}, 720};
    const auto result = enter_hold_body(history, state, position, entry);
    check_hold_body_result(history, result, original, sound_mode);
    check_hold_body_history(history, original, sound_mode);
}

namespace {
auto make_layered_hold_song(int sound_mode) -> song_document_t {
    auto song = make_hold_consumption_song(sound_mode, false);
    auto& chart = song.charts.front();
    chart.source_family = format_family_t::stepmania;
    chart.measures.front().notes.erase(chart.measures.front().notes.begin());
    auto& hold = chart.measures.front().notes.front();
    hold.kind = note_kind_t::hold;
    hold.end = local_position_t{measure_id_t{2}, 240};
    hold.semantic_layers = {layer_id_t{3}};
    return song;
}

void require_hold_merge_action(const editor_interaction_result_t& result) {
    for (const auto& diagnostic : result.diagnostics) UNSCOPED_INFO(diagnostic.message);
    REQUIRE(result);
}

void preview_layered_hold_merge(document_history_t& history, editor_interaction_state_t& state,
                               bool backward) {
    state.armed_note_layers = std::vector{layer_id_t{3}};
    place_cursor_at(state, backward ? local_position_t{measure_id_t{2}, 720}
                                   : local_position_t{measure_id_t{1}, 0});
    require_hold_merge_action(dispatch_editor_action(history, state,
        begin_lane_key_hold_gesture_action_t{lane_id_t{1}}));
    const auto direction = backward ? interaction_direction_t::backward : interaction_direction_t::forward;
    for (int step = 0; step < 6; ++step)
        require_hold_merge_action(dispatch_editor_action(history, state, move_edit_cursor_action_t{direction}));
    CHECK(history.undo.empty());
}

void check_layered_hold_merge(const document_history_t& history,
                             const editor_interaction_result_t& result, bool backward) {
    require_hold_merge_action(result);
    REQUIRE(result.created_note);
    REQUIRE(note_count(history) == 1);
    const auto& hold = *find_note(history, *result.created_note);
    const local_position_t head{measure_id_t{1}, backward ? 240u : 0u};
    const local_position_t tail{measure_id_t{2}, backward ? 720u : 480u};
    CHECK(hold.position == head);
    CHECK(hold.end == tail);
    CHECK(hold.semantic_layers == std::vector{layer_id_t{3}});
}
} // namespace

TEST_CASE("Keyboard hold spans merge layered holds in either direction",
          "[unit][core][interaction][hold][consumption][hold-merge-entry]") {
    const auto backward = GENERATE(false, true);
    const auto sound_mode = GENERATE(0, 1);
    auto history = document_history_t::from(make_layered_hold_song(sound_mode));
    const auto original = history.document.charts.front().measures.front().notes;
    auto state = make_state(history);
    preview_layered_hold_merge(history, state, backward);
    CHECK(history.document.charts.front().measures.front().notes == original);
    const auto result = dispatch_editor_action(history, state,
        release_lane_key_hold_gesture_action_t{lane_id_t{1}});
    check_layered_hold_merge(history, result, backward);
    check_consumed_keysound(history, original.front(), sound_mode);
    check_hold_consumption_history(history, original);
    check_layered_hold_merge(history, result, backward);
}

TEST_CASE("Keyboard hold merging protects hidden and locked unsounded holds",
          "[unit][core][interaction][hold][hold-merge-entry]") {
    const auto locked = GENERATE(false, true);
    auto song = make_layered_hold_song(0);
    auto& layer = song.charts.front().semantic_layers.front();
    layer.locked = locked;
    layer.visible = locked;
    auto history = document_history_t::from(std::move(song));
    const auto original = history.document.charts.front().measures.front().notes;
    auto state = make_state(history);
    place_cursor_at(state, {measure_id_t{1}, 240});
    require_hold_merge_action(dispatch_editor_action(history, state,
        begin_lane_key_hold_gesture_action_t{lane_id_t{1}}));
    const auto rejected = dispatch_editor_action(history, state, move_edit_cursor_action_t{});
    CHECK_FALSE(rejected);
    CHECK(has_code(rejected.diagnostics, diagnostic_code_t::collision));
    CHECK(history.document.charts.front().measures.front().notes == original);
    CHECK(history.undo.empty());
}

namespace {
void check_fractional_lane_toggle(document_history_t& history, editor_interaction_state_t& state,
                                  local_position_t position, bool present) {
    require_hold_merge_action(dispatch_editor_action(history, state,
        begin_lane_key_hold_gesture_action_t{lane_id_t{1}}));
    require_hold_merge_action(dispatch_editor_action(history, state,
        release_lane_key_hold_gesture_action_t{lane_id_t{1}}));
    const auto expected_count = present ? 1u : 0u;
    REQUIRE(note_count(history) == expected_count);
    const auto* note = history.document.charts.front().find_measure(position.measure);
    REQUIRE(note);
    if (present) {
        REQUIRE(note->notes.size() == 1);
        CHECK(note->notes.front().position == position);
    }
}
} // namespace

TEST_CASE("Repeated lane-key entry toggles the same nearest snap after playback",
          "[unit][core][interaction][transport][fractional-lane-toggle]") {
    const auto [row, expected] = GENERATE(std::pair{599.5, 480u}, std::pair{600.0, 480u},
        std::pair{600.5, 720u}, std::pair{719.5, 720u}, std::pair{959.5, 960u});
    const auto downscroll = GENERATE(false, true);
    auto history = document_history_t::from(make_song());
    auto state = make_state(history);
    configure_cursor_viewport(state, 400, downscroll ? editor_field_scroll_direction_t::down
                                                    : editor_field_scroll_direction_t::up);
    expect_cursor_gesture(sys::follow_compose_playhead(history, state, row, true));
    const auto index = measure_index_t::from(history.document.charts.front()).value();
    const auto position = index.position_at(expected).value();
    const auto scroll = state.viewport_scroll_pixels;
    CHECK(state.cursor == position);
    check_fractional_lane_toggle(history, state, position, true);
    // A viewport refresh must preserve the row used by the first insertion.
    expect_cursor_gesture(synchronize_editor_cursor_to_viewport(
        history.document.charts.front(), index, state));
    check_fractional_lane_toggle(history, state, position, false);
    CHECK(state.viewport_scroll_pixels == scroll);
    CHECK(state.cursor_subrow == Catch::Approx(row - expected));
}

TEST_CASE("lane-key hold gestures snap, extend, contract to a tap, and undo atomically",
          "[unit][core][interaction][gesture][hold]") {
    auto history = document_history_t::from(make_song());
    auto state = make_state(history);

    const auto pressed =
        dispatch_editor_action(history, state, begin_lane_key_hold_gesture_action_t{lane_id_t{1}});
    REQUIRE(pressed);
    REQUIRE((pressed.view->hold() != nullptr));
    CHECK(pressed.view->hold()->gesture_source == hold_gesture_source_t::keyboard_lane);
    CHECK(pressed.view->hold()->position == local_position_t{measure_id_t{1}, 720});
    CHECK(history.document.revision == 1);
    CHECK(note_count(history) == 0);

    const auto extended = dispatch_editor_action(
        history, state, move_edit_cursor_action_t{interaction_direction_t::forward});
    REQUIRE(extended);
    const auto extended_again = dispatch_editor_action(
        history, state, move_edit_cursor_action_t{interaction_direction_t::forward});
    REQUIRE(extended_again);
    REQUIRE(extended_again.view->hold()->preview_end.has_value());
    CHECK(*extended_again.view->hold()->preview_end ==
          local_position_t{measure_id_t{2}, 240});

    const auto reversed = dispatch_editor_action(
        history, state, move_edit_cursor_action_t{interaction_direction_t::backward});
    REQUIRE(reversed);
    const auto reversed_again = dispatch_editor_action(
        history, state, move_edit_cursor_action_t{interaction_direction_t::backward});
    REQUIRE(reversed_again);
    CHECK_FALSE(reversed_again.view->hold()->preview_end.has_value());
    const auto tap =
        dispatch_editor_action(history, state, release_lane_key_hold_gesture_action_t{});
    REQUIRE(tap);
    CHECK(tap.document_changed);
    REQUIRE(note_count(history) == 1);
    CHECK(find_note(history, object_id_t{101})->kind == note_kind_t::tap);
    CHECK_FALSE((state.hold() != nullptr));
    REQUIRE(undo_document_command(history));
    CHECK(note_count(history) == 0);

    REQUIRE(
        dispatch_editor_action(history, state, begin_lane_key_hold_gesture_action_t{lane_id_t{1}}));
    REQUIRE(dispatch_editor_action(history, state,
                                   move_edit_cursor_action_t{interaction_direction_t::forward}));
    REQUIRE(dispatch_editor_action(history, state,
                                   move_edit_cursor_action_t{interaction_direction_t::forward}));
    const auto hold =
        dispatch_editor_action(history, state, release_lane_key_hold_gesture_action_t{});
    REQUIRE(hold);
    CHECK(find_note(history, object_id_t{101})->kind == note_kind_t::hold);
    CHECK(find_note(history, object_id_t{101})->end == local_position_t{measure_id_t{2}, 240});
    REQUIRE(undo_document_command(history));
    CHECK(note_count(history) == 0);

    REQUIRE(
        dispatch_editor_action(history, state, begin_lane_key_hold_gesture_action_t{lane_id_t{1}}));
    REQUIRE(dispatch_editor_action(history, state,
                                   move_edit_cursor_action_t{interaction_direction_t::backward}));
    REQUIRE(dispatch_editor_action(history, state,
                                   move_edit_cursor_action_t{interaction_direction_t::backward}));
    REQUIRE(dispatch_editor_action(history, state,
                                   move_edit_cursor_action_t{interaction_direction_t::backward}));
    const auto backward_hold =
        dispatch_editor_action(history, state, release_lane_key_hold_gesture_action_t{});
    REQUIRE(backward_hold);
    const auto* moved_head = find_note(history, object_id_t{101});
    REQUIRE(moved_head != nullptr);
    CHECK(moved_head->position == local_position_t{measure_id_t{1}, 480});
    CHECK(moved_head->end == local_position_t{measure_id_t{2}, 240});
}

TEST_CASE("held lane key follows the cursor through multiple measures",
          "[unit][core][interaction][gesture][hold][navigation]") {
    auto song = make_song();
    song.charts.front().measures.push_back({.id = measure_id_t{3}});
    song.charts.front().measures.push_back({.id = measure_id_t{4}});
    auto history = document_history_t::from(std::move(song));
    constexpr std::array snaps{std::uint64_t{4}};
    auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1},
                                         {measure_id_t{1}, 0}, snaps, 4, 192.0);
    REQUIRE(setup);
    auto state = std::move(*setup.state);

    const auto pressed = dispatch_editor_action(
        history, state, begin_lane_key_hold_gesture_action_t{lane_id_t{1}});
    const auto first_page = dispatch_editor_action(
        history, state, page_edit_cursor_action_t{interaction_direction_t::forward, 1});
    const auto second_page = dispatch_editor_action(
        history, state, page_edit_cursor_action_t{interaction_direction_t::forward, 1});
    const auto committed = dispatch_editor_action(
        history, state, release_lane_key_hold_gesture_action_t{lane_id_t{1}});
    const auto* note = find_note(history, object_id_t{101});
    const std::array checks{
        bool(pressed), bool(first_page), bool(second_page), bool(committed),
        first_page.view && first_page.view->viewport_scroll_pixels > 0.0,
        second_page.view && second_page.view->cursor == local_position_t{measure_id_t{3}, 0},
        first_page.view && second_page.view &&
            second_page.view->viewport_scroll_pixels > first_page.view->viewport_scroll_pixels,
        second_page.view && second_page.view->hold() &&
            second_page.view->hold()->preview_end ==
                local_position_t{measure_id_t{3}, 0},
        committed.document_changed,
        note && note->end == local_position_t{measure_id_t{3}, 0},
    };
    CHECK(std::ranges::all_of(checks, [](bool value) { return value; }));
}

TEST_CASE("wheel anchored scrolling extends a removed BMS note into a hold in virtual measures",
          "[unit][core][interaction][gesture][hold][virtual-canvas][scroll]") {
    auto song = make_song();
    song.charts.front().source_family = format_family_t::bms;
    song.charts.front().measures.front().notes = {
        {.id = object_id_t{101}, .position = {measure_id_t{1}, 0}, .lane = lane_id_t{1}}};
    auto history = document_history_t::from(std::move(song));
    constexpr std::array snaps{std::uint64_t{4}};
    auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1},
                                         {measure_id_t{1}, 0}, snaps, 4, 192.0);
    REQUIRE(setup);
    auto state = std::move(*setup.state);
    const auto pressed = dispatch_editor_action(
        history, state, begin_lane_key_hold_gesture_action_t{lane_id_t{1}});
    require_hold_merge_action(pressed);
    CHECK(pressed.document_changed);
    CHECK(note_count(history) == 0);
    expect_cursor_gesture(state.hold() != nullptr);
    const auto first_scroll = dispatch_editor_action(
        history, state,
        scroll_editor_view_action_t{192.0, 38.4, editor_field_scroll_direction_t::up});
    const auto second = dispatch_editor_action(
        history, state,
        scroll_editor_view_action_t{192.0, 38.4, editor_field_scroll_direction_t::up});
    const auto preview_valid = state.virtual_bms_cursor_row && second.view &&
                               second.view->pending_canvas_keyboard_holds.size() == 1;
    const auto committed = dispatch_editor_action(
        history, state, release_lane_key_hold_gesture_action_t{lane_id_t{1}});
    const auto* note = committed.created_note ? find_note(history, *committed.created_note) : nullptr;
    const std::array checks{bool(pressed), bool(first_scroll), bool(second), preview_valid,
                            bool(committed), committed.document_changed,
                            history.document.charts.front().measures.size() >= 3,
                            note && note->position == local_position_t{measure_id_t{1}, 0},
                            note && note->end.has_value()};
    CHECK(std::ranges::all_of(checks, [](bool value) { return value; }));
}

namespace {
void check_lane_hold_scene(const document_history_t& history, editor_interaction_view_model_t view,
                           bool has_preview) {
    const auto& chart = history.document.charts.front();
    view.viewport_height_pixels = 384;
    view.viewport_scroll_pixels = 0;
    const auto built = build_editor_field_scene_index(chart, history.document.revision);
    REQUIRE(std::holds_alternative<editor_field_scene_index_t>(built));
    const auto scene = editor_field_scene_view_t::from(chart, std::get<editor_field_scene_index_t>(built), view,
        {.field_left_pixels = 0, .field_width_pixels = 400});
    REQUIRE(scene);
    CHECK(std::ranges::any_of(scene.scene->note_endpoints,
        [](const auto& endpoint) { return endpoint.proposal_ghost; }) == has_preview);
}
} // namespace

TEST_CASE("lane-key press removes an occupied ordinary tap or hold",
          "[unit][core][interaction][hold]") {
    const auto is_hold = GENERATE(false, true);
    auto song = make_song();
    song.charts.front().measures.front().notes = {
        {.id = object_id_t{101},
         .position = {measure_id_t{1}, 480},
         .lane = lane_id_t{1},
         .kind = is_hold ? note_kind_t::hold : note_kind_t::tap,
         .end = is_hold ? std::optional{local_position_t{measure_id_t{1}, 720}} : std::nullopt},
    };
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    state.cursor = {measure_id_t{1}, 480};

    const auto pressed =
        dispatch_editor_action(history, state, begin_lane_key_hold_gesture_action_t{lane_id_t{1}});
    require_hold_merge_action(pressed);
    CHECK(pressed.document_changed);
    expect_cursor_gesture(state.hold() != nullptr);
    CHECK(note_count(history) == 0);
    check_lane_hold_scene(history, *pressed.view, false);
    const auto released =
        dispatch_editor_action(history, state, release_lane_key_hold_gesture_action_t{});
    require_hold_merge_action(released);
    CHECK_FALSE(released.document_changed);
    CHECK_FALSE(state.hold());
    CHECK(note_count(history) == 0);
    REQUIRE(undo_document_command(history));
    CHECK(find_note(history, object_id_t{101}) != nullptr);
}

TEST_CASE("A removed lane-key note anchors a hold while the key remains pressed",
          "[unit][core][interaction][hold][removed-note-hold]") {
    const auto backward = GENERATE(false, true);
    const auto sounded = GENERATE(false, true);
    auto song = make_paint_sound_song();
    const auto sound = sounded ? std::optional{resource_id_t{7}} : std::nullopt;
    song.charts.front().measures.front().notes = {
        {.id = object_id_t{101}, .position = {measure_id_t{1}, 480}, .lane = lane_id_t{1}, .sound = sound}};
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    place_cursor_at(state, {measure_id_t{1}, 480});
    require_hold_merge_action(dispatch_editor_action(history, state,
        begin_lane_key_hold_gesture_action_t{.lane = lane_id_t{1}, .sound = sound}));
    expect_cursor_gesture(note_count(history) == 0);
    require_hold_merge_action(dispatch_editor_action(history, state,
        move_edit_cursor_action_t{backward ? interaction_direction_t::backward : interaction_direction_t::forward}));
    expect_cursor_gesture(state.hold() != nullptr);
    expect_cursor_gesture(state.hold()->position == local_position_t{measure_id_t{1}, 480});
    expect_cursor_gesture(state.hold()->placement_preview->tail.has_value());
    check_lane_hold_scene(history, *editor_interaction_result_t::from(history, state).view, true);
    const auto committed = dispatch_editor_action(history, state,
        release_lane_key_hold_gesture_action_t{lane_id_t{1}});
    require_hold_merge_action(committed);
    expect_cursor_gesture(committed.created_note.has_value());
    const auto* note = find_note(history, *committed.created_note);
    expect_cursor_gesture(note != nullptr);
    expect_cursor_gesture(note->position == local_position_t{measure_id_t{1}, backward ? 240u : 480u});
    expect_cursor_gesture(note->end == local_position_t{measure_id_t{1}, backward ? 480u : 720u});
    expect_cursor_gesture(note->sound == sound);
    expect_cursor_gesture(bool(undo_document_command(history)));
    expect_cursor_gesture(note_count(history) == 0);
    expect_cursor_gesture(bool(undo_document_command(history)));
    expect_cursor_gesture(find_note(history, object_id_t{101}) != nullptr);
}

TEST_CASE("Returning a removed lane-key note to its anchor or cancelling keeps it deleted",
          "[unit][core][interaction][hold][removed-note-hold]") {
    const auto cancel = GENERATE(false, true);
    auto song = make_song();
    song.charts.front().measures.front().notes = {
        {.id = object_id_t{101}, .position = {measure_id_t{1}, 480}, .lane = lane_id_t{1}}};
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    place_cursor_at(state, {measure_id_t{1}, 480});
    require_hold_merge_action(dispatch_editor_action(history, state,
        begin_lane_key_hold_gesture_action_t{lane_id_t{1}}));
    require_hold_merge_action(dispatch_editor_action(history, state,
        move_edit_cursor_action_t{interaction_direction_t::forward}));
    require_hold_merge_action(dispatch_editor_action(history, state,
        move_edit_cursor_action_t{interaction_direction_t::backward}));
    check_lane_hold_scene(history, *editor_interaction_result_t::from(history, state).view, false);
    require_hold_merge_action(dispatch_editor_action(history, state, cancel
        ? editor_interaction_action_t{cancel_editor_gesture_action_t{}}
        : editor_interaction_action_t{release_lane_key_hold_gesture_action_t{lane_id_t{1}}}));
    expect_cursor_gesture(note_count(history) == 0);
    expect_cursor_gesture(history.undo.size() == 1);
    expect_cursor_gesture(state.hold() == nullptr);
}

TEST_CASE("Removed notes in a held chord extend and release independently",
          "[unit][core][interaction][hold][removed-note-hold]") {
    const auto first_lane = GENERATE(lane_id_t{1}, lane_id_t{2});
    auto song = make_song();
    song.charts.front().measures.front().notes = {
        {.id = object_id_t{101}, .position = {measure_id_t{1}, 480}, .lane = lane_id_t{1}},
        {.id = object_id_t{102}, .position = {measure_id_t{1}, 480}, .lane = lane_id_t{2}}};
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    place_cursor_at(state, {measure_id_t{1}, 480});
    require_hold_merge_action(dispatch_editor_action(history, state,
        begin_lane_key_hold_gesture_action_t{lane_id_t{1}}));
    require_hold_merge_action(dispatch_editor_action(history, state,
        begin_lane_key_hold_gesture_action_t{lane_id_t{2}}));
    expect_cursor_gesture(note_count(history) == 0);
    require_hold_merge_action(dispatch_editor_action(history, state,
        move_edit_cursor_action_t{interaction_direction_t::forward}));
    require_hold_merge_action(dispatch_editor_action(history, state,
        release_lane_key_hold_gesture_action_t{first_lane}));
    expect_cursor_gesture(note_count(history) == 1);
    expect_cursor_gesture(state.hold() != nullptr);
    require_hold_merge_action(dispatch_editor_action(history, state,
        release_lane_key_hold_gesture_action_t{lane_id_t{3 - first_lane.value}}));
    expect_cursor_gesture(note_count(history) == 2);
    for (const auto& note : history.document.charts.front().measures.front().notes) {
        expect_cursor_gesture(note.position == local_position_t{measure_id_t{1}, 480});
        expect_cursor_gesture(note.end == local_position_t{measure_id_t{1}, 720});
    }
    expect_cursor_gesture(state.hold() == nullptr);
}

TEST_CASE("Alt pointer hold gestures cancel on modifier release or capture loss",
          "[unit][core][interaction][gesture][hold]") {
    auto history = document_history_t::from(make_song());
    auto state = make_state(history);

    const auto no_modifier = dispatch_editor_action(
        history, state,
        begin_alt_pointer_hold_gesture_action_t{lane_id_t{1}, {measure_id_t{1}, 0}, false});
    CHECK_FALSE(no_modifier);
    CHECK_FALSE((state.hold() != nullptr));

    REQUIRE(dispatch_editor_action(
        history, state,
        begin_alt_pointer_hold_gesture_action_t{lane_id_t{1}, {measure_id_t{1}, 0}, true}));
    REQUIRE(dispatch_editor_action(
        history, state,
        update_alt_pointer_hold_gesture_action_t{{measure_id_t{1}, 240}, true, true}));
    const auto modifier_lost = dispatch_editor_action(
        history, state,
        update_alt_pointer_hold_gesture_action_t{{measure_id_t{1}, 480}, false, true});
    REQUIRE(modifier_lost);
    CHECK_FALSE((state.hold() != nullptr));
    CHECK(note_count(history) == 0);

    REQUIRE(dispatch_editor_action(
        history, state,
        begin_alt_pointer_hold_gesture_action_t{lane_id_t{1}, {measure_id_t{1}, 0}, true}));
    const auto capture_lost = dispatch_editor_action(
        history, state,
        release_alt_pointer_hold_gesture_action_t{{measure_id_t{1}, 480}, true, false});
    REQUIRE(capture_lost);
    CHECK_FALSE((state.hold() != nullptr));
    CHECK(note_count(history) == 0);

    REQUIRE(dispatch_editor_action(
        history, state,
        begin_alt_pointer_hold_gesture_action_t{lane_id_t{1}, {measure_id_t{1}, 0}, true}));
    const auto committed = dispatch_editor_action(
        history, state,
        release_alt_pointer_hold_gesture_action_t{{measure_id_t{2}, 240}, true, true});
    REQUIRE(committed);
    CHECK(committed.document_changed);
    CHECK(find_note(history, object_id_t{101})->kind == note_kind_t::hold);
    CHECK(find_note(history, object_id_t{101})->end == local_position_t{measure_id_t{2}, 240});
    REQUIRE(undo_document_command(history));
    CHECK(note_count(history) == 0);
}

TEST_CASE("hold input gestures retire stale previews and can cancel after focus loss",
          "[unit][core][interaction][gesture][hold][revision]") {
    auto history = document_history_t::from(make_song());
    auto state = make_state(history);
    REQUIRE(
        dispatch_editor_action(history, state, begin_lane_key_hold_gesture_action_t{lane_id_t{1}}));

    auto proposed = history.document;
    proposed.metadata.title = "external edit";
    REQUIRE(commit_document_command(history, std::move(proposed), "Rename song"));
    const auto stale = dispatch_editor_action(
        history, state, move_edit_cursor_action_t{interaction_direction_t::forward});
    CHECK_FALSE(stale);
    CHECK(has_code(stale.diagnostics, diagnostic_code_t::invalid_hold));
    test::check_stale_action_message(stale.diagnostics, "Editor gesture");
    CHECK_FALSE((state.hold() != nullptr));
    CHECK(note_count(history) == 0);

    const auto cancelled = dispatch_editor_action(
        history, state, cancel_editor_gesture_action_t{editor_gesture_cancel_reason_t::focus_lost});
    REQUIRE(cancelled);
    CHECK_FALSE((state.hold() != nullptr));
    CHECK(note_count(history) == 0);
}

TEST_CASE("tail drag previews and commits the same exact duration delta for a selection",
          "[unit][core][interaction][gesture][selection][hold]") {
    auto song = make_song();
    song.charts.front().measures.front().notes = {
        {.id = object_id_t{101},
         .position = {measure_id_t{1}, 0},
         .lane = lane_id_t{1},
         .kind = note_kind_t::hold,
         .end = local_position_t{measure_id_t{1}, 240}},
        {.id = object_id_t{102},
         .position = {measure_id_t{1}, 0},
         .lane = lane_id_t{2},
         .kind = note_kind_t::hold,
         .end = local_position_t{measure_id_t{1}, 480}},
    };
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    REQUIRE(dispatch_editor_action(
        history, state, select_editor_notes_action_t{{object_id_t{101}, object_id_t{102}}}));

    REQUIRE(dispatch_editor_action(history, state,
                                   begin_note_duration_gesture_action_t{object_id_t{101}}));
    const auto expanded = dispatch_editor_action(
        history, state, update_note_duration_gesture_action_t{{measure_id_t{1}, 480}});
    REQUIRE(expanded);
    REQUIRE(expanded.view->gesture<pending_note_duration_gesture_t>() != nullptr);
    REQUIRE(expanded.view->gesture<pending_note_duration_gesture_t>()->preview.size() == 2);
    CHECK(expanded.view->gesture<pending_note_duration_gesture_t>()->preview[0].end ==
          local_position_t{measure_id_t{1}, 480});
    CHECK(expanded.view->gesture<pending_note_duration_gesture_t>()->preview[1].end ==
          local_position_t{measure_id_t{1}, 720});
    CHECK(history.document.revision == 1);

    const auto committed = dispatch_editor_action(
        history, state,
        update_note_duration_gesture_action_t{.reference_end = {measure_id_t{1}, 480},
                                              .operation = wormedit::proposal_operation_t::apply});
    REQUIRE(committed);
    CHECK(committed.document_changed);
    CHECK_FALSE(state.gesture<pending_note_duration_gesture_t>() != nullptr);
    CHECK(find_note(history, object_id_t{101})->end == local_position_t{measure_id_t{1}, 480});
    CHECK(find_note(history, object_id_t{102})->end == local_position_t{measure_id_t{1}, 720});
    REQUIRE(undo_document_command(history));
    CHECK(find_note(history, object_id_t{101})->end == local_position_t{measure_id_t{1}, 240});
    CHECK(find_note(history, object_id_t{102})->end == local_position_t{measure_id_t{1}, 480});

    REQUIRE(dispatch_editor_action(history, state,
                                   begin_note_duration_gesture_action_t{object_id_t{101}}));
    const auto contracted = dispatch_editor_action(
        history, state, update_note_duration_gesture_action_t{{measure_id_t{1}, 0}});
    REQUIRE(contracted);
    REQUIRE(contracted.view->gesture<pending_note_duration_gesture_t>() != nullptr);
    CHECK(contracted.view->gesture<pending_note_duration_gesture_t>()->preview[0].kind == note_kind_t::tap);
    CHECK_FALSE(contracted.view->gesture<pending_note_duration_gesture_t>()->preview[0].end.has_value());
    CHECK(contracted.view->gesture<pending_note_duration_gesture_t>()->preview[1].end ==
          local_position_t{measure_id_t{1}, 240});
    const auto collapsed = dispatch_editor_action(
        history, state,
        update_note_duration_gesture_action_t{.reference_end = {measure_id_t{1}, 0},
                                              .operation = wormedit::proposal_operation_t::apply});
    REQUIRE(collapsed);
    CHECK(find_note(history, object_id_t{101})->kind == note_kind_t::tap);
    CHECK(find_note(history, object_id_t{102})->end == local_position_t{measure_id_t{1}, 240});
}

TEST_CASE("duration gestures reject collisions and stale revisions without partial edits",
          "[unit][core][interaction][gesture][selection][collision]") {
    auto song = make_song();
    song.charts.front().measures.front().notes = {
        {.id = object_id_t{101},
         .position = {measure_id_t{1}, 0},
         .lane = lane_id_t{1},
         .kind = note_kind_t::hold,
         .end = local_position_t{measure_id_t{1}, 240}},
        {.id = object_id_t{102}, .position = {measure_id_t{1}, 720}, .lane = lane_id_t{1},
         .kind = note_kind_t::mine},
    };
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    REQUIRE(dispatch_editor_action(history, state,
                                   begin_note_duration_gesture_action_t{object_id_t{101}}));
    const auto collision = dispatch_editor_action(
        history, state, update_note_duration_gesture_action_t{{measure_id_t{1}, 720}});
    CHECK_FALSE(collision);
    CHECK(has_code(collision.diagnostics, diagnostic_code_t::collision));
    CHECK(history.document.revision == 1);
    CHECK(find_note(history, object_id_t{101})->end == local_position_t{measure_id_t{1}, 240});
    CHECK(state.gesture<pending_note_duration_gesture_t>() != nullptr);

    const auto cancel = dispatch_editor_action(
        history, state, cancel_editor_gesture_action_t{editor_gesture_cancel_reason_t::escape});
    REQUIRE(cancel);
    CHECK_FALSE(state.gesture<pending_note_duration_gesture_t>() != nullptr);

    REQUIRE(dispatch_editor_action(history, state,
                                   begin_note_duration_gesture_action_t{object_id_t{101}}));
    auto proposed = history.document;
    proposed.metadata.title = "revision changed during drag";
    REQUIRE(commit_document_command(history, std::move(proposed), "Rename song"));
    const auto stale = dispatch_editor_action(
        history, state, update_note_duration_gesture_action_t{{measure_id_t{1}, 480}});
    CHECK_FALSE(stale);
    CHECK(has_code(stale.diagnostics, diagnostic_code_t::invalid_hold));
    test::check_stale_action_message(stale.diagnostics, "Editor gesture");
    CHECK(find_note(history, object_id_t{101})->end == local_position_t{measure_id_t{1}, 240});
    CHECK_FALSE(state.gesture<pending_note_duration_gesture_t>() != nullptr);
    REQUIRE(dispatch_editor_action(
        history, state,
        cancel_editor_gesture_action_t{editor_gesture_cancel_reason_t::focus_lost}));
    CHECK_FALSE(state.gesture<pending_note_duration_gesture_t>() != nullptr);
}

TEST_CASE("duration gesture previews scale to fifty thousand selected notes",
          "[unit][core][interaction][gesture][stress]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.divisions_per_standard_measure = 100'000;
    chart.measures.front().notes.reserve(50'000);
    std::vector<object_id_t> selected;
    selected.reserve(50'000);
    for (std::uint64_t index = 0; index < 50'000; ++index) {
        const auto id = object_id_t{1'000 + index};
        chart.measures.front().notes.push_back({
            .id = id,
            .position = {measure_id_t{1}, index * 2},
            .lane = lane_id_t{1},
            .kind = note_kind_t::tap,
        });
        selected.push_back(id);
    }
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    constexpr std::array snaps{std::uint64_t{100000}};
    auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1}, {measure_id_t{1}, 0},
                                         snaps, 100'000);
    REQUIRE(setup);
    auto state = std::move(*setup.state);
    REQUIRE(dispatch_editor_action(history, state, select_editor_notes_action_t{selected}));
    REQUIRE(dispatch_editor_action(history, state,
                                   begin_note_duration_gesture_action_t{object_id_t{1'000}}));

    const auto preview = dispatch_editor_action(
        history, state, update_note_duration_gesture_action_t{{measure_id_t{1}, 1}});
    REQUIRE(preview);
    REQUIRE(preview.view->gesture<pending_note_duration_gesture_t>() != nullptr);
    REQUIRE(preview.view->gesture<pending_note_duration_gesture_t>()->preview.size() == 50'000);
    CHECK(preview.view->gesture<pending_note_duration_gesture_t>()->preview.front().end ==
          local_position_t{measure_id_t{1}, 1});
    CHECK(preview.view->gesture<pending_note_duration_gesture_t>()->preview.back().end ==
          local_position_t{measure_id_t{1}, 99'999});
    CHECK(history.document.revision == 1);
}

TEST_CASE("hold completion restores its lane across layout transitions",
          "[unit][core][interaction][hold][layout]") {
    auto song = make_song();
    song.charts.front().lane_layouts.push_back({
        .id = object_id_t{101},
        .position = {measure_id_t{2}, 0},
        .layout =
            {
                .profile_id = "hold-end-layout",
                .lanes = {{.id = lane_id_t{1}, .name = "Key 1"}},
            },
    });
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);

    REQUIRE(dispatch_editor_action(history, state, begin_hold_action_t{{measure_id_t{1}, 0}}));
    REQUIRE(dispatch_editor_action(history, state, select_editor_lane_action_t{lane_id_t{2}}));
    const auto committed =
        dispatch_editor_action(history, state, commit_hold_action_t{{measure_id_t{2}, 240}});
    REQUIRE(committed);
    REQUIRE(committed.view.has_value());
    CHECK(committed.view->active_lane == lane_id_t{1});
    CHECK(committed.view->cursor == local_position_t{measure_id_t{1}, 840}); // a pointer hold keeps the cursor
    CHECK(note_count(history) == 1);
}

TEST_CASE("hold previews reject stale document revisions and retire captures",
          "[unit][core][interaction][hold][revision]") {
    auto history = document_history_t::from(make_song());
    auto state = make_state(history);
    REQUIRE(dispatch_editor_action(history, state, begin_hold_action_t{{measure_id_t{1}, 240}}));

    auto proposed = history.document;
    proposed.metadata.title = "external edit";
    REQUIRE(commit_document_command(history, std::move(proposed), "Rename song"));
    const auto stale =
        dispatch_editor_action(history, state, commit_hold_action_t{{measure_id_t{1}, 720}});
    CHECK_FALSE(stale);
    CHECK(has_code(stale.diagnostics, diagnostic_code_t::invalid_hold));
    test::check_stale_action_message(stale.diagnostics, "Editor gesture");
    CHECK_FALSE((state.hold() != nullptr));
    CHECK(note_count(history) == 0);

    history.document.charts.front().lane_layouts.front().layout.lanes.clear();
    const auto cancelled = dispatch_editor_action(history, state, cancel_editor_gesture_action_t{});
    REQUIRE(cancelled);
    CHECK_FALSE((state.hold() != nullptr));
    CHECK_FALSE(cancelled.view.has_value());
    CHECK(has_code(cancelled.diagnostics, diagnostic_code_t::unknown_lane));
}

namespace {
auto resize_through_duration_gesture(document_history_t& history,
    editor_interaction_state_t& state, local_position_t end) -> editor_interaction_result_t {
    auto begun = dispatch_editor_action(history, state,
        begin_note_duration_gesture_action_t{object_id_t{101}});
    if (!begun) return begun;
    return dispatch_editor_action(
        history, state,
        update_note_duration_gesture_action_t{.reference_end = end,
                                              .operation = wormedit::proposal_operation_t::apply});
}
}

TEST_CASE("duration resizing applies the reference delta to every selected note",
          "[unit][core][interaction][selection][hold]") {
    auto song = make_song();
    song.charts.front().measures.front().notes = {
        {.id = object_id_t{101},
         .position = {measure_id_t{1}, 0},
         .lane = lane_id_t{1},
         .kind = note_kind_t::hold,
         .end = local_position_t{measure_id_t{1}, 240}},
        {.id = object_id_t{102},
         .position = {measure_id_t{1}, 0},
         .lane = lane_id_t{2},
         .kind = note_kind_t::hold,
         .end = local_position_t{measure_id_t{1}, 480}},
    };
    song.charts.front().measures.back().notes = {
        {.id = object_id_t{103}, .position = {measure_id_t{2}, 0}, .lane = lane_id_t{2},
         .kind = note_kind_t::mine},
    };
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    REQUIRE(dispatch_editor_action(
        history, state, select_editor_notes_action_t{{object_id_t{101}, object_id_t{102}}}));

    const auto expanded = resize_through_duration_gesture(history, state, {measure_id_t{1}, 480});
    REQUIRE(expanded);
    CHECK(expanded.document_changed);
    REQUIRE(find_note(history, object_id_t{101})->end.has_value());
    CHECK(*find_note(history, object_id_t{101})->end == local_position_t{measure_id_t{1}, 480});
    REQUIRE(find_note(history, object_id_t{102})->end.has_value());
    CHECK(*find_note(history, object_id_t{102})->end == local_position_t{measure_id_t{1}, 720});

    const auto collision = resize_through_duration_gesture(history, state, {measure_id_t{1}, 720});
    CHECK_FALSE(collision);
    CHECK(has_code(collision.diagnostics, diagnostic_code_t::collision));
    CHECK(history.document.revision == 2);
    CHECK(*find_note(history, object_id_t{102})->end == local_position_t{measure_id_t{1}, 720});

    const auto collapsed = resize_through_duration_gesture(history, state, {measure_id_t{1}, 0});
    REQUIRE(collapsed);
    CHECK(collapsed.document_changed);
    CHECK(find_note(history, object_id_t{101})->kind == note_kind_t::tap);
    CHECK_FALSE(find_note(history, object_id_t{101})->end.has_value());
    CHECK(find_note(history, object_id_t{102})->kind == note_kind_t::hold);
    REQUIRE(find_note(history, object_id_t{102})->end.has_value());
    CHECK(*find_note(history, object_id_t{102})->end == local_position_t{measure_id_t{1}, 240});
    REQUIRE(undo_document_command(history));
    CHECK(*find_note(history, object_id_t{101})->end == local_position_t{measure_id_t{1}, 480});
    CHECK(*find_note(history, object_id_t{102})->end == local_position_t{measure_id_t{1}, 720});
}

TEST_CASE("duration resizing rejects an atomic selection that would cross a note head",
          "[unit][core][interaction][selection][hold][negative]") {
    auto song = make_song();
    song.charts.front().measures.front().notes = {
        {.id = object_id_t{101},
         .position = {measure_id_t{1}, 0},
         .lane = lane_id_t{1},
         .kind = note_kind_t::hold,
         .end = local_position_t{measure_id_t{1}, 240}},
        {.id = object_id_t{102}, .position = {measure_id_t{1}, 480}, .lane = lane_id_t{2}},
    };
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    REQUIRE(dispatch_editor_action(
        history, state, select_editor_notes_action_t{{object_id_t{101}, object_id_t{102}}}));

    const auto rejected = resize_through_duration_gesture(history, state, {measure_id_t{1}, 0});
    CHECK_FALSE(rejected);
    CHECK(has_code(rejected.diagnostics, diagnostic_code_t::invalid_hold));
    CHECK(history.document.revision == 1);
    CHECK(find_note(history, object_id_t{101})->kind == note_kind_t::hold);
    CHECK(find_note(history, object_id_t{102})->kind == note_kind_t::tap);
}

TEST_CASE("A rejected keyboard hold scroll shows the restored cursor and viewport",
          "[core][interaction][failure-view]") {
    auto song = make_song();
    song.charts.front().measures.front().notes.push_back(
        {.id = object_id_t{101}, .position = {measure_id_t{1}, 480},
         .lane = lane_id_t{1}, .kind = note_kind_t::mine});
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    state.viewport_height_pixels = 192.0;
    place_cursor_at(state, {measure_id_t{1}, 240});
    state.armed_note_kind = note_kind_t::hold;
    feedback_require(dispatch_editor_action(history, state,
        begin_lane_key_hold_gesture_action_t{.lane = lane_id_t{1}}));
    const auto before = capture_cursor_pose(state);
    const auto rejected = dispatch_editor_action(history, state,
        scroll_editor_view_action_t{.vertical_pixels = 48.0,
                                   .fixed_cursor_screen_y_pixels = 48.0});
    feedback_require(!(rejected));
    feedback_require(rejected.view);
    feedback_check(has_code(rejected.diagnostics, diagnostic_code_t::collision));
    feedback_check(capture_cursor_pose(state) == before);
    feedback_check(rejected.view->cursor == before.cursor);
    feedback_check(rejected.view->viewport_scroll_pixels == before.viewport_scroll_pixels);
    feedback_check(rejected.view->active_gesture.has_value());
    feedback_check(history.undo.empty());
}
