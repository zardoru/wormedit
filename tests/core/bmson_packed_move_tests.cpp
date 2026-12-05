#include <wormedit/core/bmson_sound_channel_editor.h>
#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/formats/bmson.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <span>
#include <string>

namespace {

constexpr wormedit::object_id_t packed_a{900'001};
constexpr wormedit::object_id_t packed_b{900'004};

// The published fixture plus two packed columns and a keysound placed in the first.
auto packed_history() -> wormedit::document_history_t {
    std::ifstream input(std::filesystem::path(WORMEDIT_FIXTURE_DIR) / "bmson" /
                            "published-vox-slicing.bmson", std::ios::binary);
    const std::string bytes{std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
    auto parsed = wormedit::parse_bmson_bytes(std::as_bytes(std::span{bytes.data(), bytes.size()}));
    REQUIRE(parsed.value.has_value());
    auto song = std::move(*parsed.value);
    auto& chart = song.charts.front();
    chart.bgm_source_lanes.push_back({.id = packed_a, .name = "BGM 1"});
    chart.bgm_source_lanes.push_back({.id = packed_b, .name = "BGM 2"});
    auto asset = song.audio_assets.front();
    asset.id = wormedit::asset_id_t{900'002};
    asset.stream = {48'000, 2, 144'000, true};
    song.audio_assets.push_back(asset);
    auto resource = song.resources.front();
    resource.id = wormedit::resource_id_t{900'003};
    resource.name = "packed.wav";
    resource.asset = asset.id;
    resource.roles = {wormedit::resource_role_t::sample};
    resource.target_identities.clear();
    resource.sound_kind = wormedit::sound_kind_t::keysound;
    song.resources.push_back(std::move(resource));
    for (auto& entry : song.resources) entry.missing = false;
    return wormedit::document_history_t::from(std::move(song));
}

auto at_row(const wormedit::document_history_t& history, std::uint64_t row) -> wormedit::local_position_t {
    return {history.document.charts.front().measures.front().id, row};
}

auto insert_packed(wormedit::document_history_t& history, wormedit::object_id_t lane, std::uint64_t row)
    -> const wormedit::bgm_event_t& {
    const auto chart = history.document.charts.front().id;
    const auto inserted = wormedit::insert_bmson_packed_one_shot(
        history, chart, lane, wormedit::resource_id_t{900'003}, at_row(history, row));
    REQUIRE(inserted);
    const auto& measure = history.document.charts.front().measures.front();
    const auto found = std::ranges::find_if(measure.bgm_events, [&](const auto& event) {
        return event.source_lane == lane && event.position == at_row(history, row);
    });
    REQUIRE(found != measure.bgm_events.end());
    return *found;
}

auto lane_of(const wormedit::document_history_t& history, wormedit::object_id_t event) -> wormedit::object_id_t {
    return history.document.charts.front().find_bgm_event(event)->source_lane;
}

} // namespace

struct placed_t {
    wormedit::object_id_t lane;
    wormedit::local_position_t position;
    auto operator==(const placed_t&) const -> bool = default;
};

auto placed(const wormedit::document_history_t& history, wormedit::object_id_t event) -> placed_t {
    const auto* found = history.document.charts.front().find_bgm_event(event);
    return found ? placed_t{found->source_lane, found->position} : placed_t{};
}

auto move_to(wormedit::document_history_t& history, wormedit::object_id_t event, std::uint64_t row,
             wormedit::object_id_t lane) -> bool {
    return static_cast<bool>(wormedit::move_bmson_bgm_marker(
        history, history.document.charts.front().id, event, at_row(history, row), lane));
}

TEST_CASE("A packed BMSON event moves to another packed column with its channel event",
          "[unit][core][bmson][marker][packed]") {
    auto history = packed_history();
    const auto event = insert_packed(history, packed_a, 96);
    REQUIRE(event.sound_channel_event.has_value());
    // Same row, other column: only the column changes, and the channel link stays.
    REQUIRE(move_to(history, event.id, 96, packed_b));
    CHECK(placed(history, event.id) == placed_t{packed_b, at_row(history, 96)});
    CHECK(history.document.charts.front().find_bgm_event(event.id)->sound_channel_event == event.sound_channel_event);
    CHECK(wormedit::validate_document(history.document).empty());
}

TEST_CASE("A packed BMSON event changes column and row in one step that Undo restores",
          "[unit][core][bmson][marker][packed]") {
    auto history = packed_history();
    const auto event = insert_packed(history, packed_a, 96);
    REQUIRE(move_to(history, event.id, 192, packed_b));
    CHECK(placed(history, event.id) == placed_t{packed_b, at_row(history, 192)});
    REQUIRE(wormedit::undo_document_command(history));
    CHECK(placed(history, event.id) == placed_t{packed_a, at_row(history, 96)});
}

TEST_CASE("A packed BMSON event refuses an occupied packed row and never enters a stem lane",
          "[unit][core][bmson][marker][packed]") {
    auto history = packed_history();
    const auto moving = insert_packed(history, packed_a, 96).id;
    (void)insert_packed(history, packed_b, 288);
    const auto revision = history.document.revision;
    CHECK_FALSE(move_to(history, moving, 288, packed_b));
    CHECK(history.document.revision == revision);
    CHECK(placed(history, moving) == placed_t{packed_a, at_row(history, 96)});

    const auto& lanes = history.document.charts.front().bgm_source_lanes;
    const auto stem = std::ranges::find_if(lanes, [](const auto& lane) { return lane.stem_channel.has_value(); });
    REQUIRE(stem != lanes.end());
    REQUIRE(move_to(history, moving, 144, stem->id));
    CHECK(placed(history, moving) == placed_t{packed_a, at_row(history, 144)});
}

TEST_CASE("Dragging a packed BMSON event sideways lands it in the hovered packed column",
          "[unit][core][bmson][marker][packed][interaction]") {
    auto history = packed_history();
    const auto event = insert_packed(history, packed_a, 96).id;
    const auto& chart = history.document.charts.front();
    const std::array snaps{std::uint64_t{4}};
    const auto setup = wormedit::editor_interaction_state_t::from(
        history, chart.id, chart.lane_layouts.front().layout.lanes.front().id, at_row(history, 0), snaps, 4, 192);
    REQUIRE(setup);
    auto state = *setup.state;
    state.clear_object_selection();
    state.set_selected_objects({{wormedit::editor_selection_object_kind_t::bgm_event, event}});
    REQUIRE(wormedit::dispatch_editor_action(history, state, wormedit::begin_note_move_gesture_action_t{event}).accepted);
    const auto moved = wormedit::dispatch_editor_action(history, state,
        wormedit::update_note_move_gesture_action_t{.reference_position = at_row(history, 96),
                                                    .preferred_bgm_lane = packed_b,
                                                    .operation = wormedit::proposal_operation_t::apply});
    for (const auto& diagnostic : moved.diagnostics) UNSCOPED_INFO(diagnostic.message);
    CHECK(moved.accepted);
    CHECK(lane_of(history, event) == packed_b);
    CHECK(history.undo.size() == 2);
    CHECK(wormedit::validate_document(history.document).empty());
}

TEST_CASE("Several selected packed BMSON events slide sideways together into the next packed column",
          "[unit][core][bmson][marker][packed][interaction]") {
    auto history = packed_history();
    // Rows on the drag's quarter-measure snap grid.
    const auto half = history.document.charts.front().divisions_per_standard_measure / 2;
    const auto first = insert_packed(history, packed_a, 0).id;
    const auto second = insert_packed(history, packed_a, half).id;
    const auto& chart = history.document.charts.front();
    const std::array snaps{std::uint64_t{4}};
    const auto setup = wormedit::editor_interaction_state_t::from(
        history, chart.id, chart.lane_layouts.front().layout.lanes.front().id, at_row(history, 0), snaps, 4, 192);
    REQUIRE(setup);
    auto state = *setup.state;
    state.clear_object_selection();
    state.set_selected_objects({{wormedit::editor_selection_object_kind_t::bgm_event, first},
                              {wormedit::editor_selection_object_kind_t::bgm_event, second}});
    REQUIRE(wormedit::dispatch_editor_action(history, state, wormedit::begin_note_move_gesture_action_t{first}).accepted);
    const auto moved = wormedit::dispatch_editor_action(history, state,
        wormedit::update_note_move_gesture_action_t{.reference_position = at_row(history, 0),
                                                    .preferred_bgm_lane = packed_b,
                                                    .operation = wormedit::proposal_operation_t::apply});
    for (const auto& diagnostic : moved.diagnostics) UNSCOPED_INFO(diagnostic.message);
    CHECK(moved.accepted);
    CHECK(placed(history, first) == placed_t{packed_b, at_row(history, 0)});
    CHECK(placed(history, second) == placed_t{packed_b, at_row(history, half)});
}
