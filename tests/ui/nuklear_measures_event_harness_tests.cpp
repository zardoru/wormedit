#include "nuklear_event_harness.h"
#include "nuklear_event_steps.h"
#include "ui/nuklear/app/frontend_compose_input.h"
#include "ui/nuklear/compose/compose_state.h"
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <source_location>
#include <string>
#include <string_view>
#include <utility>

using namespace wormedit::test;
using namespace wormedit;
using namespace wormedit::sys;

TEST_CASE("Measures dock selects rows, jumps the cursor and applies one meter to the selection",
          "[frontend-state][event-harness][measures]") {
    nuklear_event_harness_t harness{1600, 900};
    REQUIRE(harness.ready());
    auto& view = harness.view().compose;
    const std::array<std::uint64_t, 3> ids{11, 12, 13};
    const std::array<wormedit::ui::compose_measure_row_view_t, 3> rows{{
        {.measure_index = 11, .number = 1, .length_numerator = 1, .length_denominator = 1,
         .has_meter = true, .meter_numerator = 4, .meter_denominator = 4},
        {.measure_index = 12, .number = 2, .length_numerator = 3, .length_denominator = 4,
         .has_meter = true, .meter_numerator = 3, .meter_denominator = 4},
        {.measure_index = 13, .number = 3, .length_numerator = 1, .length_denominator = 1,
         .has_meter = true, .meter_numerator = 4, .meter_denominator = 4}}};
    view.measure_rows.assign(rows.begin(), rows.end());
    view.measure_row_ids.assign(ids.begin(), ids.end());
    view.measure_rows.resize(rows.size());
    auto& state = worm_ui_nuklear_compose_state();
    state.dock_layout.layout.show(wormedit::dock_panel_t::measures, true);
    state.measures_dock.measure_selection = {};
    (void)harness.frame();
    // Each cell is drawn on its own now; row 2 is the only one with a 3/4 meter.
    const auto second = harness.drawn_text_center("3/4");
    REQUIRE(second);
    const auto jump = click_at(harness, second->first, second->second);
    CHECK(state.measures_dock.measure_selection.primary == 12);
    CHECK(std::ranges::any_of(jump, [](const auto& frame) {
        return frame.get().compose.kind == WORM_UI_COMPOSE_ACTION_GO_TO_MEASURE &&
               frame.get().compose.measure.number == 2;
    }));
    (void)harness.frame();
    const auto all = harness.drawn_text_center("Select all");
    REQUIRE(all);
    (void)click_at(harness, all->first, all->second);
    CHECK(state.measures_dock.measure_selection.selected.size() == 3);
    std::snprintf(state.measures_dock.measures_meter_numerator.data(), state.measures_dock.measures_meter_numerator.size(), "6");
    std::snprintf(state.measures_dock.measures_meter_denominator.data(), state.measures_dock.measures_meter_denominator.size(), "8");
    (void)harness.frame();
    const auto apply = harness.drawn_text_center("Apply");
    REQUIRE(apply);
    const auto applied = click_at(harness, apply->first, apply->second);
    const auto found = std::ranges::find_if(applied, [](const auto& frame) {
        return frame.get().compose.kind == WORM_UI_COMPOSE_ACTION_SET_MEASURES_METER;
    });
    REQUIRE(found != applied.end());
    CHECK(found->get().compose.measure.ids.size() == 3);
    CHECK(std::string(found->get().compose.measure.meter_numerator_text) == "6");
    CHECK(std::string(found->get().compose.measure.meter_denominator_text) == "8");
}

TEST_CASE("Measure insert buttons emit the registered guarded verb",
          "[frontend-state][event-harness][gesture-verbs]") {
    nuklear_event_harness_t harness{1600, 2600};
    worm_ui_nuklear_compose_state().dock_layout.layout.show(wormedit::dock_panel_t::inspector, true);
    (void)harness.frame();
    const auto tree = harness.drawn_text_center("Measure at cursor");
    REQUIRE(tree);
    (void)click_at(harness, tree->first, tree->second);
    const auto point = harness.drawn_text_center("Insert measure before");
    REQUIRE(point);
    bool emitted{};
    for (const auto& frame : click_at(harness, point->first, point->second))
        emitted |= std::string_view{frame.get().menu_command_id} == "measures.insert_before";
    check_layer_menu(emitted);
}

namespace {
void check_measure_lane(bool condition, const std::source_location location = std::source_location::current()) {
    INFO("assertion caller line " << location.line());
    CHECK(condition);
}

// Three measure lines in the rail; the first starts the chart and has no selectable bar line.
struct measure_lane_fixture_t {
    nuklear_event_harness_t harness{1280, 900};
    std::array<wormedit::ui::compose_grid_line_view_t, 3> lines{{
        {.y_pixels = 100, .kind = wormedit::editor_grid_line_kind_t::measure, .measure_number = 1, .chart_row = 0, .measure_id = {10}},
        {.y_pixels = 300, .kind = wormedit::editor_grid_line_kind_t::measure, .measure_number = 2, .chart_row = 960, .measure_id = {11}},
        {.y_pixels = 500, .kind = wormedit::editor_grid_line_kind_t::measure, .measure_number = 3, .chart_row = 1920, .measure_id = {12}}}};
    wormedit::ui::testing_rect_view_t viewport{};

    measure_lane_fixture_t() {
        REQUIRE(harness.ready());
        (void)harness.frame();
        REQUIRE(worm_ui_frontend_compose_viewport_for_testing(&viewport));
        auto& view = harness.view().compose;
        view.scene_available = true;
        view.viewport_width_pixels = viewport.width;
        view.viewport_height_pixels = viewport.height;
        view.grid_lines.assign(lines.data(), lines.data() + lines.size());
        (void)harness.frame();
    }

    auto click_rail(double y) -> std::vector<workspace_action_snapshot_t> {
        return click_at(harness, viewport.x + 20.0f, viewport.y + static_cast<float>(y));
    }
};
} // namespace

TEST_CASE("The measure lane selects bar lines and places them in Draw mode",
          "[frontend-state][event-harness][measure-lane]") {
    measure_lane_fixture_t fixture;
    auto& view = fixture.harness.view().compose;
    // Hidden, the rail takes no bar-line input.
    check_measure_lane(find_compose_input(fixture.click_rail(300), WORM_UI_COMPOSE_INPUT_BAR_LINE_SELECT) == nullptr);
    view.measure_lane.visible = true;
    const auto selected = fixture.click_rail(301);
    const auto* select = find_compose_input(selected, WORM_UI_COMPOSE_INPUT_BAR_LINE_SELECT);
    REQUIRE(select != nullptr);
    check_measure_lane(select->object_id.value == 11);
    check_measure_lane(select->selection_mode == wormedit::editor_area_selection_mode_t::replace);
    check_measure_lane(find_compose_input(selected, WORM_UI_COMPOSE_INPUT_AREA_SELECTION_BEGIN) == nullptr);
    // The chart's first bar line is fixed, and Select mode ignores the empty lane.
    const auto first = fixture.click_rail(100);
    check_measure_lane(find_compose_input(first, WORM_UI_COMPOSE_INPUT_BAR_LINE_SELECT) == nullptr);
    check_measure_lane(find_compose_input(fixture.click_rail(400), WORM_UI_COMPOSE_INPUT_BAR_LINE_PLACE) == nullptr);
    view.note_paint_mode_active = true;
    const auto placed = fixture.click_rail(400);
    const auto* place = find_compose_input(placed, WORM_UI_COMPOSE_INPUT_BAR_LINE_PLACE);
    REQUIRE(place != nullptr);
    check_measure_lane(std::abs(place->y_pixels - 400.0) < 1.0);
    // Drawing on an existing bar line selects it instead of placing another.
    const auto on_line = fixture.click_rail(500);
    check_measure_lane(find_compose_input(on_line, WORM_UI_COMPOSE_INPUT_BAR_LINE_PLACE) == nullptr);
    check_measure_lane(find_compose_input(on_line, WORM_UI_COMPOSE_INPUT_BAR_LINE_SELECT) != nullptr);
}

TEST_CASE("Dragging a measure-lane handle starts and releases a bar-line move",
          "[unit][frontend-state][event-harness][measure-lane]") {
    measure_lane_fixture_t fixture;
    auto& view = fixture.harness.view().compose;
    view.measure_lane.visible = true;
    const auto x = fixture.viewport.x + 20.0f;
    const auto start_y = fixture.viewport.y + 300.0f;
    const auto target_y = fixture.viewport.y + 360.0f;

    const std::array press{mouse_motion(x, start_y), mouse_button(true, x, start_y)};
    const auto pressed = fixture.harness.frame(press);
    const std::vector pressed_frames{pressed};
    const auto* selected = find_compose_input(
        pressed_frames, WORM_UI_COMPOSE_INPUT_BAR_LINE_SELECT);
    REQUIRE(selected != nullptr);
    check_measure_lane(selected->object_id.value == 11);

    const std::array move{mouse_motion(x, target_y)};
    const auto moved = fixture.harness.frame(move);
    const std::vector moved_frames{moved};
    const auto* begun = find_compose_input(
        moved_frames, WORM_UI_COMPOSE_INPUT_BAR_LINE_MOVE_BEGIN);
    const auto* updated = find_compose_input(
        moved_frames, WORM_UI_COMPOSE_INPUT_BAR_LINE_MOVE_UPDATE);
    REQUIRE(begun != nullptr);
    REQUIRE(updated != nullptr);
    check_measure_lane(begun->object_id.value == 11);
    check_measure_lane(std::abs(updated->y_pixels - 360.0) < 1.0);

    const std::array release{mouse_motion(x, target_y), mouse_button(false, x, target_y)};
    const auto released = fixture.harness.frame(release);
    const std::vector released_frames{released};
    const auto* committed = find_compose_input(
        released_frames, WORM_UI_COMPOSE_INPUT_BAR_LINE_MOVE_RELEASE);
    REQUIRE(committed != nullptr);
    check_measure_lane(committed->object_id.value == 11);
}

TEST_CASE("The toolbar toggles the measure lane and, while shown, its time propagation",
          "[frontend-state][event-harness][measure-lane]") {
    nuklear_event_harness_t harness{1280, 900};
    REQUIRE(harness.ready());
    (void)harness.frame();
    const auto lane = harness.click_widget("Show measure lane: select, place and move bar lines");
    check_measure_lane(lane.front().get().compose.kind == WORM_UI_COMPOSE_ACTION_TOGGLE_MEASURE_LANE);
    harness.view().compose.measure_lane.visible = true;
    (void)harness.frame();
    const auto time = harness.click_widget(
        "Moved bar lines keep other objects in place (click to carry later content)");
    check_measure_lane(time.front().get().compose.kind == WORM_UI_COMPOSE_ACTION_TOGGLE_BAR_LINE_TIME);
}
