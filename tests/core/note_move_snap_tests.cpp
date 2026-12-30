#include "interaction_test_fixture.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cstdint>
#include <utility>

using namespace wormedit;
using namespace wormedit::interaction_test;

namespace {
// Drags one note at `from` with the pointer on `pointer_row`; returns where the note ends up.
// The quarter grid puts points on rows 0, 240, 480 and 720 of each measure.
auto dragged_position(local_position_t from, local_position_t pointer) -> local_position_t {
    constexpr object_id_t id{201};
    auto song = make_song();
    song.charts.front().measures[from.measure.value - 1].notes = {
        {.id = id, .position = from, .lane = lane_id_t{1}}};
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    REQUIRE(dispatch_editor_action(history, state, select_editor_notes_action_t{{id}}));
    REQUIRE(dispatch_editor_action(history, state, begin_note_move_gesture_action_t{id}));
    REQUIRE(dispatch_editor_action(history, state, update_note_move_gesture_action_t{
        .reference_position = pointer, .reference_lane = lane_id_t{1},
        .operation = proposal_operation_t::apply}));
    const auto* note = history.document.charts.front().find_note(id);
    REQUIRE(note);
    return note->position;
}
} // namespace

TEST_CASE("an off-grid note dragged in its lane reaches its nearest grid row",
          "[unit][core][interaction][note-move][snap]") {
    constexpr measure_id_t first{1};
    constexpr measure_id_t second{2};
    struct drag_t {
        const char* name;
        local_position_t from;
        local_position_t pointer;
        local_position_t expected;
    };
    const auto drag = GENERATE_COPY(values<drag_t>({
        {"a note after its beat goes back to it", {first, 280}, {first, 245}, {first, 240}},
        {"a note before its beat goes forward to it", {first, 200}, {first, 235}, {first, 240}},
        {"a note after a bar line goes back to it", {second, 40}, {second, 5}, {second, 0}},
        {"a note before a bar line goes forward to it", {first, 920}, {first, 955}, {second, 0}},
        {"a pointer nearer the note than the beat leaves it alone", {first, 280}, {first, 275}, {first, 280}},
        {"the next grid row stays reachable", {first, 280}, {first, 470}, {first, 480}},
        {"the previous grid row stays reachable", {first, 280}, {first, 10}, {first, 0}},
    }));
    INFO(drag.name);
    CHECK(dragged_position(drag.from, drag.pointer) == drag.expected);
}
