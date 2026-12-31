#include "../support/bms_program_fixture.h"
#include <wormedit/core/bms_program_edit.h>
#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/formats/bms_writer.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <optional>
#include <string>
#include <vector>

using namespace wormedit;
using namespace wormedit::test::bms_program;

namespace {
constexpr chart_id_t difficulty{9100};
// Two BGM columns: 01 at the start of measure 1 in the first, 02 halfway in the second.
constexpr auto two_columns = "#WAV01 a.wav\n#WAV02 b.wav\n#BPM 120\n#00101:01000000\n#00101:00000200\n#00211:01\n";

auto history_from(std::string_view text) -> document_history_t {
    auto input = prepared(text);
    bms_program_evaluation_t evaluation;
    for (const auto id : selectors(input.program)) evaluation.selections.push_back({id, 1});
    auto owner = bms_program_document_t::from(difficulty, std::move(input), std::move(evaluation));
    REQUIRE(owner.value);
    REQUIRE(owner.ok());
    return document_history_t::from(song_document_t{.id = song_id_t{9101}, .prepared_bms_programs = {std::move(*owner.value)}});
}

auto chart_of(const document_history_t& history) -> const chart_document_t& {
    return *history.document.read_chart(difficulty);
}

auto bgm_events(const document_history_t& history) -> std::vector<bgm_event_t> {
    std::vector<bgm_event_t> events;
    for (const auto& measure : chart_of(history).measures)
        events.insert(events.end(), measure.bgm_events.begin(), measure.bgm_events.end());
    return events;
}

auto find_event(const document_history_t& history, object_id_t id) -> bgm_event_t {
    const auto events = bgm_events(history);
    const auto found = std::ranges::find(events, id, &bgm_event_t::id);
    REQUIRE(found != events.end());
    return *found;
}

auto state_selecting(document_history_t& history, std::vector<object_id_t> events) -> editor_interaction_state_t {
    const auto& chart = chart_of(history);
    constexpr std::array snaps{std::uint64_t{4}};
    auto setup = editor_interaction_state_t::from(history, difficulty,
        history.document.prepared_bms_programs.front()->prepared().lane_profile->layout.lanes.front().id,
        {chart.measures.front().id, 0}, snaps, 4);
    for (const auto& diagnostic : setup.diagnostics) UNSCOPED_INFO(diagnostic.message);
    REQUIRE(setup);
    auto state = std::move(*setup.state);
    state.clear_object_selection();
    for (const auto id : events) state.add_selected_object({editor_selection_object_kind_t::bgm_event, id});
    return state;
}

auto drag(document_history_t& history, editor_interaction_state_t& state, object_id_t reference,
          local_position_t to, std::optional<object_id_t> column = {}) -> editor_interaction_result_t {
    REQUIRE(dispatch_editor_action(history, state, begin_note_move_gesture_action_t{reference}).accepted);
    auto result = dispatch_editor_action(history, state, update_note_move_gesture_action_t{
        .reference_position = to, .preferred_bgm_lane = column, .operation = proposal_operation_t::apply});
    for (const auto& diagnostic : result.diagnostics) UNSCOPED_INFO(diagnostic.message);
    return result;
}

auto first_event_in(const document_history_t& history, std::size_t column) -> bgm_event_t {
    const auto lane = chart_of(history).bgm_source_lanes.at(column).id;
    const auto events = bgm_events(history);
    const auto found = std::ranges::find(events, lane, &bgm_event_t::source_lane);
    REQUIRE(found != events.end());
    return *found;
}
} // namespace

struct bgm_place_t {
    local_position_t position;
    object_id_t lane;
    std::optional<resource_id_t> sound;
    auto operator==(const bgm_place_t&) const -> bool = default;
};

auto place_of(const bgm_event_t& event) -> bgm_place_t { return {event.position, event.source_lane, event.sound}; }

auto place_in(const document_history_t& history, object_id_t id) -> bgm_place_t { return place_of(find_event(history, id)); }

TEST_CASE("A BMS BGM event drags up and down without Y-lock", "[bms-program-edit][bgm-move]") {
    auto history = history_from(two_columns);
    REQUIRE(chart_of(history).bgm_source_lanes.size() >= 2);
    const auto event = first_event_in(history, 0);
    auto state = state_selecting(history, {event.id});
    const local_position_t target{event.position.measure, chart_of(history).divisions_per_standard_measure / 4};
    REQUIRE(drag(history, state, event.id, target).accepted);
    // Only the row changes: same column, same sound, one Undo step.
    CHECK(place_in(history, event.id) == bgm_place_t{target, event.source_lane, event.sound});
    CHECK(history.undo.size() == 1);
    REQUIRE(undo_document_command(history));
    CHECK(place_in(history, event.id) == place_of(event));
}

TEST_CASE("A BMS BGM event drags into another BGM column", "[bms-program-edit][bgm-move]") {
    auto history = history_from(two_columns);
    const auto event = first_event_in(history, 0);
    const auto other = chart_of(history).bgm_source_lanes.at(1).id;
    auto state = state_selecting(history, {event.id});
    REQUIRE(drag(history, state, event.id, event.position, other).accepted);
    CHECK(find_event(history, event.id).source_lane == other);
    CHECK(find_event(history, event.id).position == event.position);
}

TEST_CASE("Several selected BMS BGM events move together and refuse to stack in one column",
          "[bms-program-edit][bgm-move]") {
    auto history = history_from(two_columns);
    const auto first = first_event_in(history, 0);
    const auto second = first_event_in(history, 1);
    const auto quarter = chart_of(history).divisions_per_standard_measure / 4;
    auto state = state_selecting(history, {first.id, second.id});
    REQUIRE(drag(history, state, first.id, {first.position.measure, first.position.row + quarter}).accepted);
    CHECK(find_event(history, first.id).position.row == first.position.row + quarter);
    CHECK(find_event(history, second.id).position.row == second.position.row + quarter);
    CHECK(find_event(history, first.id).source_lane == first.source_lane);
    CHECK(history.undo.size() == 1);
}

TEST_CASE("A group move refuses to land a BMS BGM event on a row its column already holds",
          "[bms-program-edit][bgm-move]") {
    // Column one holds 01 at the start and at a quarter; column two holds 02 halfway.
    auto history = history_from("#WAV01 a.wav\n#WAV02 b.wav\n#BPM 120\n#00101:01010000\n#00101:00000200\n#00211:01\n");
    const auto& chart = chart_of(history);
    const auto first_lane = chart.bgm_source_lanes.at(0).id;
    const auto events = bgm_events(history);
    const auto start = std::ranges::find_if(events, [&](const auto& event) {
        return event.source_lane == first_lane && event.position.row == 0;
    });
    REQUIRE(start != events.end());
    const auto second = first_event_in(history, 1);
    const auto quarter = chart.divisions_per_standard_measure / 4;
    const auto revision = history.document.revision;
    auto state = state_selecting(history, {start->id, second.id});
    const auto result = drag(history, state, start->id, {start->position.measure, quarter});
    CHECK_FALSE(result.accepted);
    CHECK(history.document.revision == revision);
    CHECK(find_event(history, start->id).position.row == 0);
}

auto branch_history() -> document_history_t {
    return history_from("#WAV01 a.wav\n#WAV02 b.wav\n#BPM 120\n#00101:01\n"
                        "#RANDOM 2\n#IF 1\n#00201:02\n#ENDIF\n#ENDRANDOM\n#00311:01\n");
}

// Measure 002 holds the event written inside #IF 1.
auto branch_event(const document_history_t& history) -> bgm_event_t {
    const auto& chart = chart_of(history);
    REQUIRE(chart.measures.size() >= 3);
    const auto events = bgm_events(history);
    const auto inside = std::ranges::find_if(events, [&](const auto& event) {
        return event.position.measure == chart.measures[2].id;
    });
    REQUIRE(inside != events.end());
    return *inside;
}

auto owning_chart(const document_history_t& history, object_id_t id) -> std::optional<branch_id_t> {
    const auto owner = bms_program_edit_target_t::from(history.document, difficulty, id);
    return owner ? std::optional{owner->chart} : std::nullopt;
}

auto root_chart(const document_history_t& history) -> std::optional<branch_id_t> {
    const auto root = bms_program_edit_target_t::from(history.document, difficulty, std::optional<branch_id_t>{});
    return root ? std::optional{root->chart} : std::nullopt;
}

TEST_CASE("A BMS BGM event inside an #IF block stays in that block when dragged",
          "[bms-program-edit][bgm-move]") {
    auto history = branch_history();
    const auto inside = branch_event(history);
    const auto owner = owning_chart(history, inside.id);
    REQUIRE((owner && owner != root_chart(history)));
    // Branch content is edited with its branch picked in the BMS branches panel.
    history.bms_edit_target = {.difficulty = difficulty, .chart = *owner};
    auto state = state_selecting(history, {inside.id});
    const local_position_t target{inside.position.measure, chart_of(history).divisions_per_standard_measure / 4};
    REQUIRE(drag(history, state, inside.id, target).accepted);
    CHECK(place_in(history, inside.id).position == target);
    CHECK(owning_chart(history, inside.id) == owner);
}

TEST_CASE("A BMS BGM event in a branch explains how to edit it while the root is picked",
          "[bms-program-edit][bgm-move]") {
    auto history = branch_history();
    const auto inside = branch_event(history);
    auto state = state_selecting(history, {inside.id});
    const auto result = drag(history, state, inside.id,
                             {inside.position.measure, chart_of(history).divisions_per_standard_measure / 4});
    CHECK_FALSE(result.accepted);
    CHECK(std::ranges::any_of(result.diagnostics, [](const auto& diagnostic) {
        return diagnostic.message.find("BMS branches panel") != std::string::npos;
    }));
}

TEST_CASE("A BMS BGM group drag previews and then commits like the pointer does",
          "[bms-program-edit][bgm-move]") {
    // Three events stacked in one column, all selected, dragged down by a quarter.
    auto history = history_from("#WAV01 a.wav\n#WAV02 b.wav\n#WAV03 c.wav\n#BPM 120\n#00101:010203\n#00211:01\n");
    const auto events = bgm_events(history);
    REQUIRE(events.size() == 3);
    std::vector<object_id_t> ids;
    for (const auto& event : events) ids.push_back(event.id);
    auto state = state_selecting(history, ids);
    const auto quarter = chart_of(history).divisions_per_standard_measure / 4;
    const auto& reference = events.front();
    REQUIRE(dispatch_editor_action(history, state, begin_note_move_gesture_action_t{reference.id}).accepted);
    const local_position_t target{reference.position.measure, reference.position.row + quarter};
    const auto preview = dispatch_editor_action(history, state, update_note_move_gesture_action_t{
        .reference_position = target, .preferred_bgm_lane = reference.source_lane});
    for (const auto& diagnostic : preview.diagnostics) UNSCOPED_INFO("preview: " << diagnostic.message);
    CHECK(preview.accepted);
    const auto released = dispatch_editor_action(history, state, update_note_move_gesture_action_t{
        .reference_position = target, .preferred_bgm_lane = reference.source_lane,
        .operation = proposal_operation_t::apply});
    for (const auto& diagnostic : released.diagnostics) UNSCOPED_INFO("release: " << diagnostic.message);
    CHECK(released.accepted);
    CHECK(std::ranges::all_of(events, [&](const auto& event) {
        return find_event(history, event.id).position.row == event.position.row + quarter;
    }));
}

namespace {
// Three events stacked in the first of two BGM columns, all selected.
auto stacked_history() -> document_history_t {
    return history_from("#WAV01 a.wav\n#WAV02 b.wav\n#WAV03 c.wav\n#BPM 120\n#00101:010203\n#00101:00000000\n#00211:01\n");
}

auto group_drag_sideways(document_history_t& history, std::ptrdiff_t columns) -> editor_interaction_result_t {
    const auto events = bgm_events(history);
    std::vector<object_id_t> ids;
    for (const auto& event : events) ids.push_back(event.id);
    auto state = state_selecting(history, ids);
    const auto& lanes = chart_of(history).bgm_source_lanes;
    const auto from = std::ranges::find(lanes, events.front().source_lane, &bgm_source_lane_t::id) - lanes.begin();
    const auto hovered = lanes.at(static_cast<std::size_t>(from + columns)).id;
    return drag(history, state, events.front().id, events.front().position, hovered);
}
} // namespace

TEST_CASE("Several selected BMS BGM events slide sideways together into the hovered column",
          "[bms-program-edit][bgm-move]") {
    auto history = stacked_history();
    REQUIRE(chart_of(history).bgm_source_lanes.size() >= 2);
    const auto before = bgm_events(history);
    REQUIRE(before.size() == 3);
    const auto second_column = chart_of(history).bgm_source_lanes.at(1).id;
    REQUIRE(group_drag_sideways(history, 1).accepted);
    for (const auto& event : before)
        CHECK(place_in(history, event.id) == bgm_place_t{event.position, second_column, event.sound});
    CHECK(history.undo.size() == 1);
}

TEST_CASE("A sideways BMS BGM group move refuses to push an event past the last column",
          "[bms-program-edit][bgm-move]") {
    auto history = history_from(two_columns);
    REQUIRE(chart_of(history).bgm_source_lanes.size() == 2);
    const auto left = first_event_in(history, 0);
    const auto right = first_event_in(history, 1);
    auto state = state_selecting(history, {left.id, right.id});
    const auto revision = history.document.revision;
    const auto result = drag(history, state, left.id, left.position, chart_of(history).bgm_source_lanes.at(1).id);
    CHECK_FALSE(result.accepted);
    CHECK(history.document.revision == revision);
    CHECK(place_in(history, right.id) == place_of(right));
}

namespace {
// Measure 001 holds A (01) in the first BGM column and X (02) in the second; measure 002 has five
// lines, so the chart has five BGM columns.
constexpr auto five_columns = "#WAV01 a.wav\n#WAV02 x.wav\n#WAV03 c.wav\n#BPM 120\n#00101:01\n#00101:02\n"
                              "#00201:03\n#00201:03\n#00201:03\n#00201:03\n#00201:03\n#00311:01\n";

auto measure_one_bgm_lines(std::string_view text) -> std::vector<std::string> {
    std::vector<std::string> lines;
    std::size_t start = 0;
    while (start < text.size()) {
        const auto end = std::min(text.find('\n', start), text.size());
        auto line = std::string{text.substr(start, end - start)};
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.starts_with("#00101:")) lines.push_back(line.substr(7));
        start = end + 1;
    }
    return lines;
}

auto column_of(const document_history_t& history, object_id_t id) -> std::ptrdiff_t {
    const auto& lanes = chart_of(history).bgm_source_lanes;
    return std::ranges::find(lanes, find_event(history, id).source_lane, &bgm_source_lane_t::id) - lanes.begin();
}

auto exported(const document_history_t& history) -> std::string {
    const auto written = write_bms_program(history.document.prepared_bms_programs.front()->prepared());
    for (const auto& diagnostic : written.diagnostics) UNSCOPED_INFO(diagnostic.message);
    REQUIRE(written.value);
    return *written.value;
}

// The columns holding BGM events in `measure`, left to right.
auto columns_in(const document_history_t& history, measure_id_t measure) -> std::vector<std::ptrdiff_t> {
    std::vector<std::ptrdiff_t> columns;
    for (const auto& event : bgm_events(history))
        if (event.position.measure == measure) columns.push_back(column_of(history, event.id));
    std::ranges::sort(columns);
    return columns;
}
} // namespace

TEST_CASE("BMS export pads empty BGM columns so every event reads back into its editor column",
          "[bms-program-edit][bgm-move][bgm-export]") {
    auto history = history_from(five_columns);
    REQUIRE(chart_of(history).bgm_source_lanes.size() == 5);
    const auto measure = chart_of(history).measures.at(1).id;
    const auto a = first_event_in(history, 0);
    REQUIRE(a.position.measure == measure);
    auto state = state_selecting(history, {a.id});
    // e X e e A: A leaves the first column for the fifth; X stays in the second.
    REQUIRE(drag(history, state, a.id, a.position, chart_of(history).bgm_source_lanes.at(4).id).accepted);
    CHECK(columns_in(history, measure) == std::vector<std::ptrdiff_t>{1, 4});

    const auto text = exported(history);
    CHECK(measure_one_bgm_lines(text) == std::vector<std::string>{"00", "02", "00", "00", "01"});
    auto reloaded = history_from(text);
    CHECK(columns_in(reloaded, chart_of(reloaded).measures.at(1).id) == std::vector<std::ptrdiff_t>{1, 4});
}

TEST_CASE("BMS export drops a BGM line left without sounds unless a higher column needs it",
          "[bms-program-edit][bgm-move][bgm-export]") {
    auto history = history_from(five_columns);
    const auto measure = chart_of(history).measures.at(1).id;
    const auto a = first_event_in(history, 0);
    auto state = state_selecting(history, {a.id});
    // A moves to the third column, X stays in the second: the first column needs only a short 00.
    REQUIRE(drag(history, state, a.id, a.position, chart_of(history).bgm_source_lanes.at(2).id).accepted);
    CHECK(columns_in(history, measure) == std::vector<std::ptrdiff_t>{1, 2});
    CHECK(measure_one_bgm_lines(exported(history)) == std::vector<std::string>{"00", "02", "01"});
}

namespace {
auto history_with_profile(std::string_view text, std::string profile) -> document_history_t {
    auto input = prepared(text, std::move(profile));
    auto owner = bms_program_document_t::from(difficulty, std::move(input), bms_program_evaluation_t{});
    REQUIRE(owner.value);
    return document_history_t::from(song_document_t{.id = song_id_t{9102}, .prepared_bms_programs = {std::move(*owner.value)}});
}

auto playable_lane_on(const document_history_t& history, stage_group_t stage) -> const lane_definition_t& {
    const auto& lanes = chart_of(history).lane_layouts.front().layout.lanes;
    const auto found = std::ranges::find_if(lanes, [stage](const auto& lane) {
        return lane.stage == stage && lane.role == lane_role_t::playable;
    });
    REQUIRE(found != lanes.end());
    return *found;
}

auto note_drag(document_history_t& history, const note_t& note, update_note_move_gesture_action_t update,
               bool displace_to_bgm = false) -> editor_interaction_result_t {
    constexpr std::array snaps{std::uint64_t{4}};
    auto setup = editor_interaction_state_t::from(history, difficulty, note.lane, note.position, snaps, 4);
    REQUIRE(setup);
    auto state = std::move(*setup.state);
    REQUIRE(dispatch_editor_action(history, state, begin_note_move_gesture_action_t{note.id, displace_to_bgm}).accepted);
    update.operation = proposal_operation_t::apply;
    auto result = dispatch_editor_action(history, state, update);
    for (const auto& diagnostic : result.diagnostics) UNSCOPED_INFO(diagnostic.message);
    return result;
}
} // namespace

TEST_CASE("A tap drag distinguishes unordered BGM events from duplicate cells",
          "[bms-program-edit][note-move]") {
    auto input = prepared("#BPM 120\n#WAV01 a.wav\n#00101:0101\n#00211:01\n");
    auto nodes = std::vector(input.program.nodes().begin(), input.program.nodes().end());
    auto& items = std::get<bms_chart_content_t>(nodes.back().value).items;
    const auto first = std::ranges::find_if(items, [](const auto& item) {
        return std::holds_alternative<bms_bgm_content_t>(item.value);
    });
    REQUIRE(first != items.end());
    const auto duplicate = GENERATE(false, true);
    const auto fraction = duplicate ? rational_t{1, 2} : rational_t{3, 4};
    items.update(first, [&](auto& item) { std::get<bms_bgm_content_t>(item.value).position.fraction = fraction; });
    input.program = *bms_program_t::from(std::move(nodes));
    auto owner = bms_program_document_t::from(difficulty, std::move(input));
    REQUIRE(owner.value);
    auto history = document_history_t::from(song_document_t{.id = song_id_t{9101}, .prepared_bms_programs = {*owner.value}});
    const auto& chart = chart_of(history);
    const auto note = chart.measures.at(2).notes.at(0);
    const local_position_t target{note.position.measure, chart.divisions_per_standard_measure / 2};
    const auto result = note_drag(history, note, {.reference_position = target, .reference_lane = note.lane});
    CHECK(result.accepted == !duplicate);
    CHECK(history.undo.empty() == duplicate);
}

TEST_CASE("A note drags across to the other player's side on a 14K chart", "[bms-program-edit][note-move][dp]") {
    auto history = history_with_profile("#WAV01 a.wav\n#BPM 120\n#00111:01\n#00211:01\n", "bme-14k-left-outside-right-outside");
    const auto right = playable_lane_on(history, stage_group_t::right).id;
    const auto note = chart_of(history).measures.at(1).notes.at(0);
    REQUIRE(note.lane != right);
    CHECK(note_drag(history, note, {.reference_position = note.position, .reference_lane = right}).accepted);
    CHECK(chart_of(history).find_note(note.id)->lane == right);
}

TEST_CASE("A BMS note dragged onto the BGM area becomes a BGM event at the dragged row",
          "[bms-program-edit][note-move][note-to-bgm]") {
    auto history = history_from(two_columns);
    const auto note = chart_of(history).measures.at(2).notes.at(0);
    const local_position_t target{note.position.measure, chart_of(history).divisions_per_standard_measure / 2};
    const auto column = chart_of(history).bgm_source_lanes.at(1).id;
    CHECK(note_drag(history, note, {.reference_position = target, .to_bgm = true, .preferred_bgm_lane = column}).accepted);
    CHECK(chart_of(history).find_note(note.id) == nullptr);
    CHECK(place_in(history, note.id).position == target);
    CHECK(history.undo.size() == 1);
}

TEST_CASE("A BMS note drag that displaces another note pushes it into BGM",
          "[bms-program-edit][note-move][note-to-bgm]") {
    // Two taps in one lane; dragging the second onto the first displaces it.
    auto history = history_from("#WAV01 a.wav\n#WAV02 b.wav\n#BPM 120\n#00111:0102\n");
    const auto& notes = chart_of(history).measures.at(1).notes;
    REQUIRE(notes.size() == 2);
    const auto first = notes.at(0).position.row == 0 ? notes.at(0) : notes.at(1);
    const auto second = notes.at(0).position.row == 0 ? notes.at(1) : notes.at(0);
    CHECK(note_drag(history, second, {.reference_position = first.position, .reference_lane = first.lane}, true).accepted);
    CHECK(chart_of(history).find_note(second.id)->position == first.position);
    CHECK(chart_of(history).find_note(first.id) == nullptr);
    CHECK(chart_of(history).find_bgm_event(first.id) != nullptr);
}
