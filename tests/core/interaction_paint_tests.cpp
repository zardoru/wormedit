#include "../support/stale_action_assertions.h"
#include "interaction_test_fixture.h"
#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/formats/native_project.h>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>
#include <span>
#include <source_location>
#include <string>
#include <utility>

using namespace wormedit;
using namespace wormedit::interaction_test;

TEST_CASE("note paint interpolates snap rows, suppresses duplicates, and commits atomically",
          "[unit][core][interaction][paint]") {
    auto history = document_history_t::from(make_song());
    auto state = make_state(history);
    REQUIRE(dispatch_editor_action(
        history, state,
        begin_note_paint_gesture_action_t{.lane = lane_id_t{1}, .position = {measure_id_t{1}, 0}, .pointer_captured = true}));
    const auto preview = dispatch_editor_action(
        history, state,
        update_note_paint_gesture_action_t{.lane = lane_id_t{1}, .position = {measure_id_t{1}, 480}, .pointer_captured = true});
    REQUIRE(preview);
    REQUIRE(preview.view->gesture<note_paint_gesture_preview_t>() != nullptr);
    REQUIRE(preview.view->gesture<note_paint_gesture_preview_t>()->targets != nullptr);
    CHECK(preview.view->gesture<note_paint_gesture_preview_t>()->targets->size() == 3);
    REQUIRE(dispatch_editor_action(
        history, state,
        update_note_paint_gesture_action_t{.lane = lane_id_t{1}, .position = {measure_id_t{1}, 480}, .pointer_captured = true}));
    CHECK(state.gesture<wormedit::pending_note_paint_gesture_t>()->targets->size() == 3);
    CHECK(note_count(history) == 0);
    CHECK(history.document.revision == 1);

    const auto committed = dispatch_editor_action(
        history, state,
        end_note_paint_gesture_action_t{.lane = lane_id_t{1}, .position = {measure_id_t{1}, 480}, .pointer_captured = true});
    REQUIRE(committed);
    CHECK(committed.document_changed);
    CHECK_FALSE(state.gesture<wormedit::pending_note_paint_gesture_t>());
    CHECK(note_count(history) == 3);
    CHECK(history.undo.size() == 1);
    CHECK(history.document.charts.front().measures.front().notes[0].position.row == 0);
    CHECK(history.document.charts.front().measures.front().notes[1].position.row == 240);
    CHECK(history.document.charts.front().measures.front().notes[2].position.row == 480);
    REQUIRE(undo_document_command(history));
    CHECK(note_count(history) == 0);
}

namespace {

auto paint_stroke(document_history_t& history, editor_interaction_state_t& state,
                  std::optional<resource_id_t> sound) -> editor_interaction_result_t {
    const auto begun = dispatch_editor_action(
        history, state,
        begin_note_paint_gesture_action_t{.lane = lane_id_t{1}, .position = {measure_id_t{1}, 0}, .pointer_captured = true, .sound = sound});
    if (!begun) return begun;
    return dispatch_editor_action(
        history, state,
        end_note_paint_gesture_action_t{.lane = lane_id_t{1}, .position = {measure_id_t{1}, 480}, .pointer_captured = true});
}

}  // namespace

TEST_CASE("note paint writes the armed sound and its unlocked default layers into new notes",
          "[unit][core][interaction][paint][sound]") {
    for (const auto kind : {note_kind_t::tap, note_kind_t::mine}) {
        auto history = document_history_t::from(make_paint_sound_song());
        auto state = make_state(history);
        state.armed_note_kind = kind;
        const auto committed = paint_stroke(history, state, resource_id_t{7});
        REQUIRE(committed);
        CHECK(committed.document_changed);
        const auto& notes = history.document.charts.front().measures.front().notes;
        REQUIRE(notes.size() == 3);
        for (const auto& note : notes) {
            CHECK(note.kind == kind);
            CHECK(note.sound == resource_id_t{7});
            CHECK(note.semantic_layers == std::vector<layer_id_t>{layer_id_t{3}});
        }
        CHECK(history.undo.size() == 1);
        REQUIRE(undo_document_command(history));
        CHECK(note_count(history) == 0);
    }
}

TEST_CASE("note paint without a sound leaves notes silent and unlayered",
          "[unit][core][interaction][paint][sound]") {
    auto history = document_history_t::from(make_paint_sound_song());
    auto state = make_state(history);
    REQUIRE(paint_stroke(history, state, std::nullopt));
    for (const auto& note : history.document.charts.front().measures.front().notes) {
        CHECK_FALSE(note.sound.has_value());
        CHECK(note.semantic_layers.empty());
    }
}

TEST_CASE("note paint rejects a sound that is not an existing sample and changes nothing",
          "[unit][core][interaction][paint][sound]") {
    for (const auto bad : {resource_id_t{8}, resource_id_t{99}}) {
        auto history = document_history_t::from(make_paint_sound_song());
        auto state = make_state(history);
        const auto revision = history.document.revision;
        const auto rejected = paint_stroke(history, state, bad);
        CHECK_FALSE(rejected);
        CHECK(has_code(rejected.diagnostics, diagnostic_code_t::invalid_id));
        CHECK_FALSE(state.gesture<wormedit::pending_note_paint_gesture_t>());
        CHECK(history.document.revision == revision);
        CHECK(note_count(history) == 0);
        CHECK(history.undo.empty());
    }
}

TEST_CASE("note painting rejects active area and Space range selection gestures",
          "[unit][core][interaction][paint][selection]") {
    for (const auto selection_kind : {0, 1}) {
        auto history = document_history_t::from(make_song());
        auto state = make_state(history);
        state.viewport_height_pixels = 200.0;
        if (selection_kind == 0) {
            REQUIRE(dispatch_editor_action(
                history, state,
                begin_editor_area_selection_action_t{110.0, 95.0, 100.0, 200.0,
                                                     editor_area_selection_mode_t::replace, true}));
            REQUIRE(static_cast<bool>(state.gesture<wormedit::pending_editor_area_selection_t>()));
        } else {
            REQUIRE(dispatch_editor_action(
                history, state,
                space_range_selection_action_t{editor_area_selection_mode_t::replace}));
            REQUIRE(static_cast<bool>(state.gesture<wormedit::pending_space_range_selection_t>()));
        }

        const auto rejected = dispatch_editor_action(
            history, state,
            begin_note_paint_gesture_action_t{.lane = lane_id_t{1}, .position = {measure_id_t{1}, 240}, .pointer_captured = true});
        CHECK_FALSE(rejected);
        CHECK(has_code(rejected.diagnostics, diagnostic_code_t::invalid_hold));
        CHECK_FALSE(state.gesture<wormedit::pending_note_paint_gesture_t>());
        CHECK(static_cast<bool>(state.gesture<wormedit::pending_editor_area_selection_t>()) == (selection_kind == 0));
        CHECK(static_cast<bool>(state.gesture<wormedit::pending_space_range_selection_t>()) == (selection_kind == 1));
        CHECK(note_count(history) == 0);
    }
}

namespace {
// Keep Catch assertion macro control flow out of the gesture scenario itself.
template <typename T> void require_layer_brush(const T& value) { REQUIRE(static_cast<bool>(value)); }
template <typename T> void check_layer_brush(const T& value) { CHECK(static_cast<bool>(value)); }
template <typename T> void check_no_layer_brush(const T& value) { CHECK_FALSE(static_cast<bool>(value)); }
} // namespace

TEST_CASE("semantic-layer paint visits mixed notes once and commits one undoable add",
          "[unit][core][interaction][semantic-layer][paint]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.semantic_layers = {{.id = layer_id_t{7}, .name = "Phrase", .color = {255, 96, 48, 255}}};
    chart.measures.front().notes = {
        {.id = object_id_t{101},
         .position = {measure_id_t{1}, 0},
         .lane = lane_id_t{1},
         .kind = note_kind_t::tap,
         .semantic_layers = {layer_id_t{7}}},
        {.id = object_id_t{102},
         .position = {measure_id_t{1}, 240},
         .lane = lane_id_t{1},
         .kind = note_kind_t::tap},
    };
    require_layer_brush(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);

    require_layer_brush(dispatch_editor_action(
        history, state,
        begin_semantic_layer_paint_gesture_action_t{layer_id_t{7}, object_id_t{101}, true}));
    require_layer_brush(state.gesture<wormedit::pending_semantic_layer_paint_gesture_t>() != nullptr);
    require_layer_brush(dispatch_editor_action(
        history, state, update_semantic_layer_paint_gesture_action_t{object_id_t{102}, true}));
    require_layer_brush(dispatch_editor_action(
        history, state, update_semantic_layer_paint_gesture_action_t{object_id_t{102}, true}));
    check_layer_brush(state.gesture<wormedit::pending_semantic_layer_paint_gesture_t>()->notes->size() == 2);
    check_layer_brush(history.document.revision == 1);

    const auto committed =
        dispatch_editor_action(history, state,
                               update_semantic_layer_paint_gesture_action_t{
                                   .note = object_id_t{},
                                   .pointer_captured = true,
                                   .operation = wormedit::proposal_operation_t::apply});
    require_layer_brush(committed);
    check_layer_brush(committed.document_changed);
    check_no_layer_brush(state.gesture<wormedit::pending_semantic_layer_paint_gesture_t>() != nullptr);
    check_layer_brush(history.undo.size() == 1);
    check_layer_brush(find_note(history, object_id_t{101})->semantic_layers == std::vector{layer_id_t{7}});
    check_layer_brush(find_note(history, object_id_t{102})->semantic_layers == std::vector{layer_id_t{7}});

    require_layer_brush(dispatch_editor_action(history, state,
        begin_semantic_layer_paint_gesture_action_t{layer_id_t{7}, object_id_t{101}, true}));
    const auto unchanged =
        dispatch_editor_action(history, state,
                               update_semantic_layer_paint_gesture_action_t{
                                   .note = object_id_t{102},
                                   .pointer_captured = true,
                                   .operation = wormedit::proposal_operation_t::apply});
    require_layer_brush(unchanged);
    check_no_layer_brush(unchanged.document_changed);
    check_layer_brush(history.undo.size() == 1);

    require_layer_brush(undo_document_command(history));
    check_layer_brush(find_note(history, object_id_t{101})->semantic_layers == std::vector{layer_id_t{7}});
    check_layer_brush(find_note(history, object_id_t{102})->semantic_layers.empty());
}

TEST_CASE("semantic-layer remove preserves nonmembers and repeated strokes create no undo",
          "[unit][core][interaction][semantic-layer][paint]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.semantic_layers = {{.id = layer_id_t{7}, .name = "Phrase"}};
    chart.measures.front().notes = {
        {.id = object_id_t{101}, .position = {measure_id_t{1}, 0}, .lane = lane_id_t{1},
         .kind = note_kind_t::tap, .semantic_layers = {layer_id_t{7}}},
        {.id = object_id_t{102}, .position = {measure_id_t{1}, 240}, .lane = lane_id_t{1},
         .kind = note_kind_t::tap}};
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    for (int stroke = 0; stroke != 2; ++stroke) {
        require_layer_brush(dispatch_editor_action(history, state,
            begin_semantic_layer_paint_gesture_action_t{
                .layer = layer_id_t{7}, .note = object_id_t{101},
                .mode = semantic_layer_paint_mode_t::remove}));
        require_layer_brush(dispatch_editor_action(history, state,
            update_semantic_layer_paint_gesture_action_t{object_id_t{102}, true}));
        require_layer_brush(
            dispatch_editor_action(history, state,
                                   update_semantic_layer_paint_gesture_action_t{
                                       .operation = wormedit::proposal_operation_t::apply}));
        check_layer_brush(history.undo.size() == 1);
        check_layer_brush(find_note(history, object_id_t{101})->semantic_layers.empty());
        check_layer_brush(find_note(history, object_id_t{102})->semantic_layers.empty());
    }
    require_layer_brush(undo_document_command(history));
    check_layer_brush(find_note(history, object_id_t{101})->semantic_layers == std::vector{layer_id_t{7}});
}

TEST_CASE("semantic-layer paint requires an editable visible layer and cancels on capture loss",
          "[unit][core][interaction][semantic-layer][paint][cancel]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.semantic_layers = {
        {.id = layer_id_t{7}, .name = "Hidden", .color = {255, 96, 48, 255}, .visible = false},
        {.id = layer_id_t{8}, .name = "Locked", .color = {48, 96, 255, 255}, .locked = true},
        {.id = layer_id_t{9}, .name = "Paint", .color = {96, 255, 48, 255}},
    };
    chart.measures.front().notes = {{.id = object_id_t{101},
                                     .position = {measure_id_t{1}, 0},
                                     .lane = lane_id_t{1},
                                     .kind = note_kind_t::tap}};
    require_layer_brush(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);

    const auto hidden = dispatch_editor_action(
        history, state,
        begin_semantic_layer_paint_gesture_action_t{layer_id_t{7}, object_id_t{101}, true});
    check_no_layer_brush(hidden);
    check_layer_brush(has_code(hidden.diagnostics, diagnostic_code_t::invalid_id));
    const auto locked = dispatch_editor_action(
        history, state,
        begin_semantic_layer_paint_gesture_action_t{layer_id_t{8}, object_id_t{101}, true});
    check_no_layer_brush(locked);
    check_layer_brush(has_code(locked.diagnostics, diagnostic_code_t::invalid_id));
    check_layer_brush(history.document.revision == 1);
    check_layer_brush(history.undo.empty());
    check_no_layer_brush(state.gesture<wormedit::pending_semantic_layer_paint_gesture_t>());

    require_layer_brush(dispatch_editor_action(
        history, state,
        begin_semantic_layer_paint_gesture_action_t{layer_id_t{9}, object_id_t{101}, true}));
    const auto capture_lost = dispatch_editor_action(
        history, state, update_semantic_layer_paint_gesture_action_t{object_id_t{101}, false});
    require_layer_brush(capture_lost);
    check_no_layer_brush(state.gesture<wormedit::pending_semantic_layer_paint_gesture_t>() != nullptr);
    check_layer_brush(history.undo.empty());
    check_layer_brush(find_note(history, object_id_t{101})->semantic_layers.empty());
}

TEST_CASE("single-cell paint toggles taps and rejects hold collisions atomically",
          "[unit][core][interaction][paint]") {
    auto history = document_history_t::from(make_song());
    auto state = make_state(history);
    const auto click = [&] {
        REQUIRE(dispatch_editor_action(
            history, state,
            begin_note_paint_gesture_action_t{.lane = lane_id_t{1}, .position = {measure_id_t{1}, 240}, .pointer_captured = true}));
        return dispatch_editor_action(
            history, state,
            end_note_paint_gesture_action_t{.lane = lane_id_t{1}, .position = {measure_id_t{1}, 240}, .pointer_captured = true});
    };
    const auto created = click();
    REQUIRE(created);
    CHECK(note_count(history) == 1);
    const auto removed = click();
    REQUIRE(removed);
    CHECK(removed.document_changed);
    CHECK(note_count(history) == 0);
    CHECK(history.undo.size() == 2);
    REQUIRE(undo_document_command(history));
    CHECK(note_count(history) == 1);

    auto colliding_song = make_song();
    colliding_song.charts.front().measures.front().notes.push_back({
        .id = object_id_t{101},
        .position = {measure_id_t{1}, 240},
        .lane = lane_id_t{1},
        .kind = note_kind_t::hold,
        .end = local_position_t{measure_id_t{1}, 720},
        .label = "protected",
    });
    REQUIRE(validate_document(colliding_song).empty());
    auto colliding_history = document_history_t::from(std::move(colliding_song));
    auto colliding_state = make_state(colliding_history);
    REQUIRE(dispatch_editor_action(
        colliding_history, colliding_state,
        begin_note_paint_gesture_action_t{.lane = lane_id_t{1}, .position = {measure_id_t{1}, 0}, .pointer_captured = true}));
    REQUIRE(dispatch_editor_action(
        colliding_history, colliding_state,
        update_note_paint_gesture_action_t{.lane = lane_id_t{1}, .position = {measure_id_t{1}, 480}, .pointer_captured = true}));
    const auto collision = dispatch_editor_action(
        colliding_history, colliding_state,
        end_note_paint_gesture_action_t{.lane = lane_id_t{1}, .position = {measure_id_t{1}, 480}, .pointer_captured = true});
    CHECK_FALSE(collision);
    CHECK(has_code(collision.diagnostics, diagnostic_code_t::collision));
    CHECK(colliding_history.document.revision == 1);
    CHECK(colliding_history.undo.empty());
    CHECK(note_count(colliding_history) == 1);
    CHECK_FALSE(colliding_state.gesture<wormedit::pending_note_paint_gesture_t>());
}

TEST_CASE("paint gestures cancel on capture loss and leave previews intact on cap rejection",
          "[unit][core][interaction][paint][cancel]") {
    auto song = make_song();
    song.charts.front().divisions_per_standard_measure = 100'001;
    auto history = document_history_t::from(std::move(song));
    constexpr std::array snaps{std::uint64_t{100001}};
    auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1}, {measure_id_t{1}, 0},
                                         snaps, 100'001);
    REQUIRE(setup);
    auto state = std::move(*setup.state);
    REQUIRE(dispatch_editor_action(
        history, state,
        begin_note_paint_gesture_action_t{.lane = lane_id_t{1}, .position = {measure_id_t{1}, 0}, .pointer_captured = true}));
    const auto capped = dispatch_editor_action(
        history, state,
        update_note_paint_gesture_action_t{.lane = lane_id_t{1}, .position = {measure_id_t{1}, 50'000}, .pointer_captured = true});
    CHECK_FALSE(capped);
    CHECK(has_code(capped.diagnostics, diagnostic_code_t::invalid_resolution));
    REQUIRE(state.gesture<wormedit::pending_note_paint_gesture_t>() != nullptr);
    CHECK(state.gesture<wormedit::pending_note_paint_gesture_t>()->targets->size() == 1);
    CHECK(note_count(history) == 0);
    CHECK(history.document.revision == 1);

    const auto capture_lost = dispatch_editor_action(
        history, state,
        update_note_paint_gesture_action_t{.lane = lane_id_t{1}, .position = {measure_id_t{1}, 0}, .pointer_captured = false});
    REQUIRE(capture_lost);
    CHECK_FALSE(state.gesture<wormedit::pending_note_paint_gesture_t>());
    REQUIRE(dispatch_editor_action(
        history, state,
        begin_note_paint_gesture_action_t{.lane = lane_id_t{1}, .position = {measure_id_t{1}, 0}, .pointer_captured = true}));
    REQUIRE(dispatch_editor_action(
        history, state,
        cancel_editor_gesture_action_t{editor_gesture_cancel_reason_t::focus_lost}));
    CHECK_FALSE(state.gesture<wormedit::pending_note_paint_gesture_t>());

    REQUIRE(dispatch_editor_action(
        history, state,
        begin_note_paint_gesture_action_t{.lane = lane_id_t{1}, .position = {measure_id_t{1}, 0}, .pointer_captured = true}));
    auto external_edit = history.document;
    external_edit.metadata.title = "external change";
    REQUIRE(commit_document_command(history, std::move(external_edit), "External edit"));
    const auto stale = dispatch_editor_action(
        history, state,
        end_note_paint_gesture_action_t{.lane = lane_id_t{1}, .position = {measure_id_t{1}, 240}, .pointer_captured = true});
    CHECK_FALSE(stale);
    CHECK(has_code(stale.diagnostics, diagnostic_code_t::invalid_hold));
    test::check_stale_action_message(stale.diagnostics, "Editor gesture");
    CHECK(history.document.revision == 2);
    CHECK(note_count(history) == 0);
    CHECK(history.undo.size() == 1);
    CHECK_FALSE(state.gesture<wormedit::pending_note_paint_gesture_t>());
    REQUIRE(dispatch_editor_action(
        history, state, cancel_editor_gesture_action_t{editor_gesture_cancel_reason_t::escape}));
    CHECK_FALSE(state.gesture<wormedit::pending_note_paint_gesture_t>());
}

namespace {
// Keep Catch assertion macro expansion outside loop-heavy scenario functions.
void require_note_kind_condition(const auto& condition) {
    REQUIRE(static_cast<bool>(condition));
}
void check_note_kind_condition(const auto& condition) {
    CHECK(static_cast<bool>(condition));
}
} // namespace

TEST_CASE("Compose note kind availability follows the chart family", "[interaction][note-kind]") {
    auto chart = make_song().charts.front();
    const std::array all{note_kind_t::tap, note_kind_t::hold, note_kind_t::mine,
        note_kind_t::invisible, note_kind_t::lift, note_kind_t::fake, note_kind_t::roll};
    for (auto family : {format_family_t::bms, format_family_t::stepmania,
                        format_family_t::osu_mania, format_family_t::quaver}) {
        chart.source_family = family;
        for (const auto kind : all) {
            const bool common = kind == note_kind_t::tap || kind == note_kind_t::hold || kind == note_kind_t::mine;
            const bool expected = common || (family == format_family_t::bms && kind == note_kind_t::invisible) ||
                (family == format_family_t::stepmania && (kind == note_kind_t::roll || kind == note_kind_t::lift || kind == note_kind_t::fake));
            check_note_kind_condition(is_note_kind_allowed(chart, kind) == expected);
        }
        check_note_kind_condition(!(is_note_kind_allowed(chart, static_cast<note_kind_t>(100))));
    }
}

TEST_CASE("Armed tap-like kinds place and toggle without converting existing notes", "[interaction][note-kind]") {
    for (const auto kind : {note_kind_t::mine, note_kind_t::invisible, note_kind_t::lift, note_kind_t::fake}) {
        auto history = document_history_t::from(make_song());
        auto state = make_state(history);
        check_note_kind_condition(state.armed_note_kind == note_kind_t::tap);
        const auto revision = history.document.revision;
        require_note_kind_condition(arm_note_kind(history, state, kind));
        check_note_kind_condition(history.document.revision == revision);
        require_note_kind_condition(dispatch_editor_action(history, state, place_tap_action_t{{measure_id_t{1}, 0}}));
        require_note_kind_condition(note_count(history) == 1);
        check_note_kind_condition(history.document.charts.front().measures.front().notes.front().kind == kind);
        require_note_kind_condition(arm_note_kind(history, state, note_kind_t::tap));
        check_note_kind_condition(!(dispatch_editor_action(history, state, place_tap_action_t{{measure_id_t{1}, 0}})));
        check_note_kind_condition(note_count(history) == 1);
        require_note_kind_condition(arm_note_kind(history, state, kind));
        require_note_kind_condition(dispatch_editor_action(history, state, place_tap_action_t{{measure_id_t{1}, 0}}));
        check_note_kind_condition(note_count(history) == 0);
    }
}

namespace {
void check_note_paint_intent(bool condition) { CHECK(condition); }

template <typename T>
void require_note_paint_intent(const T& condition,
    std::source_location source = std::source_location::current()) {
    INFO("Assertion caller line " << source.line());
    REQUIRE(static_cast<bool>(condition));
}

auto note_paint_intent_stroke(document_history_t& history,
                              editor_interaction_state_t& state,
                              std::uint64_t begin_row,
                              std::uint64_t end_row,
                              note_paint_intent_t intent,
                              std::optional<resource_id_t> sound = std::nullopt)
    -> editor_interaction_result_t {
    const auto index = measure_index_t::from(history.document.charts.front()).value();
    const auto begin = index.position_at(begin_row);
    const auto end = index.position_at(end_row);
    require_note_paint_intent(begin && end);
    const auto begun = dispatch_editor_action(history, state,
        begin_note_paint_gesture_action_t{.lane = lane_id_t{1}, .position = *begin,
                                          .pointer_captured = true, .sound = sound, .intent = intent});
    if (!begun) return begun;
    return dispatch_editor_action(history, state,
        end_note_paint_gesture_action_t{.lane = lane_id_t{1}, .position = *end, .pointer_captured = true});
}
} // namespace

TEST_CASE("explicit note draw preserves occupied taps and commits only empty cells",
          "[unit][core][interaction][paint][intent]") {
    auto song = make_song();
    song.charts.front().measures.front().notes.push_back({
        .id = object_id_t{101}, .position = {measure_id_t{1}, 240}, .lane = lane_id_t{1}});
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    const auto result = note_paint_intent_stroke(history, state, 0, 480,
                                                  note_paint_intent_t::draw);
    require_note_paint_intent(result);
    check_note_paint_intent(result.document_changed);
    check_note_paint_intent(note_count(history) == 3);
    const auto* retained = find_note(history, object_id_t{101});
    check_note_paint_intent(retained && retained->position == local_position_t{measure_id_t{1}, 240});
    check_note_paint_intent(history.undo.size() == 1);
    require_note_paint_intent(undo_document_command(history));
    check_note_paint_intent(note_count(history) == 1);
    retained = find_note(history, object_id_t{101});
    check_note_paint_intent(retained && retained->position == local_position_t{measure_id_t{1}, 240});
}

TEST_CASE("explicit note erase removes encountered taps and holds once without adding",
          "[unit][core][interaction][paint][intent]") {
    auto song = make_song();
    auto& notes = song.charts.front().measures.front().notes;
    notes.push_back({.id = object_id_t{101}, .position = {measure_id_t{1}, 240},
                     .lane = lane_id_t{1}});
    notes.push_back({.id = object_id_t{102}, .position = {measure_id_t{1}, 480},
                     .lane = lane_id_t{1}, .kind = note_kind_t::hold,
                     .end = local_position_t{measure_id_t{1}, 720}});
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    state.armed_note_kind = note_kind_t::hold;
    const auto result = note_paint_intent_stroke(history, state, 0, 960,
                                                  note_paint_intent_t::erase);
    require_note_paint_intent(result);
    check_note_paint_intent(note_count(history) == 0);
    check_note_paint_intent(history.undo.size() == 1);
    require_note_paint_intent(undo_document_command(history));
    check_note_paint_intent(note_count(history) == 2);
}

TEST_CASE("explicit draw and erase no-ops finish without a document edit",
          "[unit][core][interaction][paint][intent]") {
    auto song = make_song();
    song.charts.front().measures.front().notes.push_back({
        .id = object_id_t{101}, .position = {measure_id_t{1}, 240}, .lane = lane_id_t{1}});
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    const auto draw = note_paint_intent_stroke(history, state, 240, 240,
                                                note_paint_intent_t::draw);
    require_note_paint_intent(draw);
    check_note_paint_intent(!draw.document_changed);
    check_note_paint_intent(!state.gesture<wormedit::pending_note_paint_gesture_t>());
    check_note_paint_intent(history.document.revision == 1 && history.undo.empty());
    const auto erase = note_paint_intent_stroke(history, state, 0, 0,
                                                 note_paint_intent_t::erase);
    require_note_paint_intent(erase);
    check_note_paint_intent(!erase.document_changed);
    check_note_paint_intent(!state.gesture<wormedit::pending_note_paint_gesture_t>());
    check_note_paint_intent(note_count(history) == 1);
    check_note_paint_intent(history.document.revision == 1 && history.undo.empty());
}

TEST_CASE("explicit draw still rejects an incompatible hold overlap atomically",
          "[unit][core][interaction][paint][intent]") {
    auto song = make_song();
    song.charts.front().measures.front().notes.push_back({
        .id = object_id_t{101}, .position = {measure_id_t{1}, 240}, .lane = lane_id_t{1},
        .kind = note_kind_t::hold, .end = local_position_t{measure_id_t{1}, 480},
        .label = "protected"});
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    const auto result = note_paint_intent_stroke(history, state, 240, 240,
                                                  note_paint_intent_t::draw);
    check_note_paint_intent(!result);
    check_note_paint_intent(has_code(result.diagnostics, diagnostic_code_t::collision));
    check_note_paint_intent(note_count(history) == 1 && history.undo.empty());
    check_note_paint_intent(history.document.revision == 1);
}

TEST_CASE("explicit note strokes cancel on capture loss or stale deleted sources",
          "[unit][core][interaction][paint][intent]") {
    auto history = document_history_t::from(make_paint_sound_song());
    auto state = make_state(history);
    require_note_paint_intent(dispatch_editor_action(history, state,
        begin_note_paint_gesture_action_t{.lane = lane_id_t{1}, .position = {measure_id_t{1}, 0}, .pointer_captured = true,
                                          .sound = resource_id_t{7}, .intent = note_paint_intent_t::draw}));
    require_note_paint_intent(dispatch_editor_action(history, state,
        update_note_paint_gesture_action_t{.lane = lane_id_t{1}, .position = {measure_id_t{1}, 240}, .pointer_captured = false}));
    check_note_paint_intent(!state.gesture<wormedit::pending_note_paint_gesture_t>());
    check_note_paint_intent(note_count(history) == 0 && history.undo.empty());

    require_note_paint_intent(dispatch_editor_action(history, state,
        begin_note_paint_gesture_action_t{.lane = lane_id_t{1}, .position = {measure_id_t{1}, 0}, .pointer_captured = true,
                                          .sound = resource_id_t{7}, .intent = note_paint_intent_t::draw}));
    auto externally_edited = history.document;
    std::erase_if(externally_edited.resources,
        [](const auto& resource) { return resource.id == resource_id_t{7}; });
    externally_edited.charts.front().sound_layer_defaults.clear();
    externally_edited.metadata.title = "resource removed during stroke";
    require_note_paint_intent(commit_document_command(history, std::move(externally_edited),
                                                       "Remove sample"));
    const auto stale = dispatch_editor_action(history, state,
        end_note_paint_gesture_action_t{.lane = lane_id_t{1}, .position = {measure_id_t{1}, 240}, .pointer_captured = true});
    check_note_paint_intent(!stale);
    check_note_paint_intent(has_code(stale.diagnostics, diagnostic_code_t::invalid_hold));
    check_note_paint_intent(!state.gesture<wormedit::pending_note_paint_gesture_t>());
    check_note_paint_intent(note_count(history) == 0 && history.undo.size() == 1);
}

TEST_CASE("Note kind arming rejects unsupported kinds and active gestures", "[interaction][note-kind]") {
    auto song = make_song();
    song.charts.front().source_family = format_family_t::bms;
    auto history = document_history_t::from(song);
    auto state = make_state(history);
    check_note_kind_condition(!(arm_note_kind(history, state, note_kind_t::roll)));
    check_note_kind_condition(state.armed_note_kind == note_kind_t::tap);
    require_note_kind_condition(dispatch_editor_action(history, state, begin_hold_action_t{{measure_id_t{1}, 0}}));
    check_note_kind_condition(!(arm_note_kind(history, state, note_kind_t::mine)));
    require_note_kind_condition(dispatch_editor_action(history, state, cancel_editor_gesture_action_t{}));
    require_note_kind_condition(arm_note_kind(history, state, note_kind_t::mine));
    require_note_kind_condition(dispatch_editor_action(history, state, begin_note_paint_gesture_action_t{.lane = lane_id_t{1}, .position = {measure_id_t{1}, 0}}));
    check_note_kind_condition(!(arm_note_kind(history, state, note_kind_t::tap)));
    require_note_kind_condition(dispatch_editor_action(history, state, end_note_paint_gesture_action_t{.lane = lane_id_t{1}, .position = {measure_id_t{1}, 240}}));
    require_note_kind_condition(note_count(history) == 2);
    for (const auto& note : history.document.charts.front().measures.front().notes)
        check_note_kind_condition(note.kind == note_kind_t::mine);
}

TEST_CASE("Hold and Roll palette use explicit duration gestures", "[interaction][note-kind]") {
    for (const auto kind : {note_kind_t::hold, note_kind_t::roll}) {
        auto history = document_history_t::from(make_song());
        auto state = make_state(history);
        require_note_kind_condition(arm_note_kind(history, state, kind));
        check_note_kind_condition(!(dispatch_editor_action(history, state, begin_note_paint_gesture_action_t{.lane = lane_id_t{1}, .position = {measure_id_t{1}, 0}})));
        check_note_kind_condition(!(state.gesture<wormedit::pending_note_paint_gesture_t>()));
        require_note_kind_condition(dispatch_editor_action(history, state, place_tap_action_t{{measure_id_t{1}, 0}}));
        check_note_kind_condition(note_count(history) == 0);
        require_note_kind_condition(state.hold());
        check_note_kind_condition(!(dispatch_editor_action(history, state, commit_hold_action_t{{measure_id_t{1}, 0}})));
        check_note_kind_condition(!state.hold());
        require_note_kind_condition(dispatch_editor_action(history, state, place_tap_action_t{{measure_id_t{1}, 0}}));
        require_note_kind_condition(dispatch_editor_action(history, state, commit_hold_action_t{{measure_id_t{1}, 240}}));
        require_note_kind_condition(note_count(history) == 1);
        check_note_kind_condition(history.document.charts.front().measures.front().notes.front().kind == kind);
        check_note_kind_condition(history.document.charts.front().measures.front().notes.front().end == local_position_t{measure_id_t{1}, 240});
    }
}

TEST_CASE("Virtual BMS armed kinds stay atomic with explicit hold durations", "[interaction][note-kind]") {
    auto song = make_song();
    song.charts.front().source_family = format_family_t::bms;
    auto history = document_history_t::from(song);
    auto state = make_state(history);
    require_note_kind_condition(arm_note_kind(history, state, note_kind_t::mine));
    require_note_kind_condition(dispatch_editor_action(history, state, place_virtual_bms_tap_action_t{2400, lane_id_t{1}}));
    require_note_kind_condition(note_count(history) == 1);
    check_note_kind_condition(history.document.charts.front().measures.back().notes.front().kind == note_kind_t::mine);
    require_note_kind_condition(arm_note_kind(history, state, note_kind_t::hold));
    const auto revision = history.document.revision;
    const auto measures = history.document.charts.front().measures.size();
    check_note_kind_condition(!(dispatch_editor_action(history, state, place_virtual_bms_hold_action_t{4800, 4800, lane_id_t{1}})));
    check_note_kind_condition(history.document.revision == revision);
    check_note_kind_condition(history.document.charts.front().measures.size() == measures);
    require_note_kind_condition(dispatch_editor_action(history, state, place_virtual_bms_hold_action_t{4800, 5040, lane_id_t{1}}));
    require_note_kind_condition(note_count(history) == 2);
    check_note_kind_condition(history.document.charts.front().measures.back().notes.front().kind == note_kind_t::hold);
}

namespace {
auto tiny_measure_paint_song() -> song_document_t {
    auto song = make_song();
    song.charts.front().measures = {
        {.id = measure_id_t{1}, .definition = {{1, 16}, std::nullopt}},
        {.id = measure_id_t{2}, .definition = {{1, 16}, std::nullopt}},
        {.id = measure_id_t{3}}};
    return song;
}
auto tiny_measure_paint_state(document_history_t& history) -> editor_interaction_state_t {
    constexpr std::array snaps{std::uint64_t{4}};
    const auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1},
        {measure_id_t{1}, 0}, snaps, 4, 192.0);
    require_note_kind_condition(setup);
    return *setup.state;
}
void check_virtual_measure_fill(bool hold) {
    auto song = tiny_measure_paint_song();
    song.charts.front().source_family = format_family_t::bms;
    auto history = document_history_t::from(std::move(song));
    auto state = tiny_measure_paint_state(history);
    if (hold) require_note_kind_condition(dispatch_editor_action(history, state,
        place_virtual_bms_hold_action_t{1210, 1690, lane_id_t{1}}));
    else require_note_kind_condition(dispatch_editor_action(history, state,
        place_virtual_bms_tap_action_t{1210, lane_id_t{1}}));
    const auto& measure = history.document.charts.front().measures.back();
    require_note_kind_condition(measure.notes.size() == 1);
    check_note_kind_condition(measure.notes.front().position.row == 240);
    if (hold) check_note_kind_condition(measure.notes.front().end->row == 720);
    check_note_kind_condition(history.undo.size() == 1);
    require_note_kind_condition(undo_document_command(history));
    check_note_kind_condition(history.document.charts.front().measures.size() == 3);
}
}

TEST_CASE("Paint crosses tiny measure heads on the same local grid as navigation",
          "[core][interaction][paint][measure-local-snap]") {
    auto history = document_history_t::from(tiny_measure_paint_song());
    auto state = tiny_measure_paint_state(history);
    require_note_kind_condition(dispatch_editor_action(history, state,
        begin_note_paint_gesture_action_t{.lane = lane_id_t{1}, .position = {measure_id_t{1}, 0}, .pointer_captured = true}));
    require_note_kind_condition(dispatch_editor_action(history, state,
        end_note_paint_gesture_action_t{.lane = lane_id_t{1}, .position = {measure_id_t{3}, 480}, .pointer_captured = true}));
    const auto& measures = history.document.charts.front().measures;
    require_note_kind_condition(measures[0].notes.size() == 1 && measures[1].notes.size() == 1);
    require_note_kind_condition(measures[2].notes.size() == 3);
    check_note_kind_condition(measures[2].notes[0].position.row == 0);
    check_note_kind_condition(measures[2].notes[1].position.row == 240);
    check_note_kind_condition(measures[2].notes[2].position.row == 480);
    check_note_kind_condition(history.undo.size() == 1);
    require_note_kind_condition(undo_document_command(history));
    check_note_kind_condition(note_count(history) == 0);
}

TEST_CASE("Virtual taps and holds reset snap phase after shortened authored measures",
          "[core][interaction][virtual-canvas][measure-local-snap]") {
    check_virtual_measure_fill(false);
    check_virtual_measure_fill(true);
}
