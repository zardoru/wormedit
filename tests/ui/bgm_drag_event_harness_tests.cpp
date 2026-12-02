#include "nuklear_event_harness.h"
#include "ui/nuklear/compose/compose_state.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <span>
#include <vector>

using wormedit::test::mouse_button;
using wormedit::test::mouse_motion;

namespace {
// Two BGM columns, one unselected event in the first.
struct bgm_drag_fixture_t {
    nuklear_event_harness_t harness{1280, 800};
    wormedit::ui::compose_bgm_lane_view_t lanes[2]{{.bounds = {604, 0, 640, 600}, .source_lane_id = wormedit::object_id_t{44}},
                                                   {.bounds = {644, 0, 680, 600}, .source_lane_id = wormedit::object_id_t{45}}};
    wormedit::ui::compose_bgm_event_view_t event{.bounds = {604, 20, 640, 36}, .event_id = wormedit::object_id_t{501},
                                                 .source_lane_id = wormedit::object_id_t{44}};
    bgm_drag_fixture_t() {
        REQUIRE(harness.ready());
        auto& state = worm_ui_nuklear_compose_state();
        for (const auto panel : {wormedit::dock_panel_t::inspector, wormedit::dock_panel_t::sounds,
                                 wormedit::dock_panel_t::layers, wormedit::dock_panel_t::images})
            state.dock_layout.layout.show(panel, false);
        auto& view = harness.view().compose;
        view.scene_available = true;
        view.chart_id.value = 7;
        view.document_revision = 11;
        view.viewport_width_pixels = 900;
        view.viewport_height_pixels = 600;
        view.playable_field_left_pixels = 90;
        view.playable_field_right_pixels = 600;
        view.bgm_lanes.assign(std::begin(lanes), std::end(lanes));
        view.bgm_events = {event};
        (void)harness.frame();
    }
    auto at(double x, double y) -> std::pair<float, float> {
        wormedit::ui::testing_rect_view_t viewport{};
        REQUIRE(worm_ui_frontend_compose_viewport_for_testing(&viewport));
        const auto& compose = harness.view().compose;
        return {viewport.x + static_cast<float>(x / compose.viewport_width_pixels) * viewport.width,
                viewport.y + static_cast<float>(y / compose.viewport_height_pixels) * viewport.height};
    }
};

auto inputs_of(std::span<const workspace_action_snapshot_t> frames, WormUiComposeInputKind kind)
    -> std::vector<wormedit::ui::compose_input_action_t> {
    std::vector<wormedit::ui::compose_input_action_t> found;
    for (const auto& frame : frames)
        for (const auto& input : std::span(frame.get().input.compose_inputs))
            if (input.kind == kind) found.push_back(input);
    return found;
}
} // namespace

TEST_CASE("Dragging an unselected BGM event moves it without selecting it first",
          "[frontend-state][event-harness][bgm-drag]") {
    bgm_drag_fixture_t f;
    const auto from = f.at(622, 28);
    const auto to = f.at(662, 120);
    std::vector<workspace_action_snapshot_t> frames;
    const std::array down{mouse_motion(from.first, from.second), mouse_button(true, from.first, from.second)};
    frames.push_back(f.harness.frame(down));
    const std::array drag{mouse_motion(to.first, to.second)};
    frames.push_back(f.harness.frame(drag));
    const auto begun = inputs_of(frames, WORM_UI_COMPOSE_INPUT_BMSON_BGM_MOVE_BEGIN);
    REQUIRE(begun.size() == 1);
    CHECK(begun.front().object_id.value == 501);
    const auto updated = inputs_of(frames, WORM_UI_COMPOSE_INPUT_BMSON_BGM_MOVE_UPDATE);
    REQUIRE_FALSE(updated.empty());
    CHECK(updated.back().lane_id.value == 45);
}

TEST_CASE("Pressing Ctrl mid-drag re-sends the BGM drag with the row held, without moving the mouse",
          "[frontend-state][event-harness][bgm-drag][y-lock]") {
    bgm_drag_fixture_t f;
    const auto from = f.at(622, 28);
    const auto to = f.at(622, 120);
    const std::array down{mouse_motion(from.first, from.second), mouse_button(true, from.first, from.second)};
    (void)f.harness.frame(down);
    const std::array drag{mouse_motion(to.first, to.second)};
    (void)f.harness.frame(drag);
    std::vector<workspace_action_snapshot_t> held;
    held.push_back(f.harness.frame({}, SDL_KMOD_LCTRL));
    const auto updates = inputs_of(held, WORM_UI_COMPOSE_INPUT_BMSON_BGM_MOVE_UPDATE);
    REQUIRE(updates.size() == 1);
    CHECK(updates.front().move_y_lock_held);
    CHECK(inputs_of(held, WORM_UI_COMPOSE_INPUT_BMSON_BGM_MOVE_CANCEL).empty());
    std::vector<workspace_action_snapshot_t> released;
    released.push_back(f.harness.frame());
    const auto after = inputs_of(released, WORM_UI_COMPOSE_INPUT_BMSON_BGM_MOVE_UPDATE);
    REQUIRE(after.size() == 1);
    CHECK_FALSE(after.front().move_y_lock_held);
}

TEST_CASE("A BGM drag over a playfield lane previews the note it becomes there",
          "[frontend-state][event-harness][bgm-drag][bgm-to-lane]") {
    bgm_drag_fixture_t f;
    auto& view = f.harness.view().compose;
    const wormedit::ui::compose_lane_view_t lane{.bounds = {100, 0, 150, 600}, .lane_id = {3}};
    view.lanes = {lane};
    (void)f.harness.frame();
    const auto from = f.at(622, 28);
    const auto to = f.at(125, 300);
    const std::array down{mouse_motion(from.first, from.second), mouse_button(true, from.first, from.second)};
    (void)f.harness.frame(down);
    const std::array drag{mouse_motion(to.first, to.second)};
    (void)f.harness.frame(drag);
    (void)f.harness.frame(drag);
    CHECK(worm_ui_nuklear_compose_state().bmson_input.bmson_marker_drop_lane == 3);
    const std::array up{mouse_motion(to.first, to.second), mouse_button(false, to.first, to.second)};
    std::vector<workspace_action_snapshot_t> released{f.harness.frame(up)};
    CHECK(inputs_of(released, WORM_UI_COMPOSE_INPUT_BGM_MOVE_TO_LANE).size() == 1);
    CHECK(worm_ui_nuklear_compose_state().bmson_input.bmson_marker_drop_lane == 0);
}

TEST_CASE("A BGM drag survives crossing a spot with no lane, such as the gap between player sides",
          "[frontend-state][event-harness][bgm-drag][bgm-to-lane]") {
    bgm_drag_fixture_t f;
    auto& view = f.harness.view().compose;
    // Two playfield lanes with a gap between them, as between 14K player sides.
    const std::array lanes{wormedit::ui::compose_lane_view_t{.bounds = {100, 0, 150, 600}, .lane_id = {3}},
                           wormedit::ui::compose_lane_view_t{.bounds = {300, 0, 350, 600}, .lane_id = {9}}};
    view.lanes.assign(lanes.begin(), lanes.end());
    view.lanes.resize(lanes.size());
    (void)f.harness.frame();
    const auto from = f.at(622, 28);
    const auto gap = f.at(225, 300);
    const auto to = f.at(125, 300);
    std::vector<workspace_action_snapshot_t> frames;
    const std::array down{mouse_motion(from.first, from.second), mouse_button(true, from.first, from.second)};
    frames.push_back(f.harness.frame(down));
    for (const auto& point : {f.at(325, 300), gap, to}) {
        const std::array move{mouse_motion(point.first, point.second)};
        frames.push_back(f.harness.frame(move));
    }
    CHECK(inputs_of(frames, WORM_UI_COMPOSE_INPUT_BMSON_BGM_MOVE_CANCEL).empty());
    CHECK(worm_ui_nuklear_compose_state().bmson_input.bmson_marker_drop_lane == 3);
    const std::array up{mouse_motion(to.first, to.second), mouse_button(false, to.first, to.second)};
    std::vector<workspace_action_snapshot_t> released{f.harness.frame(up)};
    const auto drops = inputs_of(released, WORM_UI_COMPOSE_INPUT_BGM_MOVE_TO_LANE);
    REQUIRE(drops.size() == 1);
    CHECK(drops.front().lane_id.value == 3);
}
