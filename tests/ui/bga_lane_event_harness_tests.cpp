#include "bga_lane_event_harness_fixture.h"
#include "nuklear_event_harness.h"
#include "ui/frontend/compose_bga_catalog_view.h"
#include "ui/frontend/compose_sounds_view.h"
#include "ui/nuklear/app/frontend_compose_input.h"
#include "ui/nuklear/compose/compose_state.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <iterator>
#include <optional>
#include <ranges>
#include <span>
#include <string>

using namespace wormedit::test::bga_lane;
using wormedit::test::mouse_button;
using wormedit::test::mouse_motion;

namespace {
auto escape_key() -> SDL_Event {
    SDL_Event event{};
    event.type = SDL_EVENT_KEY_DOWN;
    event.key.type = SDL_EVENT_KEY_DOWN;
    event.key.key = SDLK_ESCAPE;
    event.key.scancode = SDL_SCANCODE_ESCAPE;
    event.key.down = true;
    return event;
}

auto has_resource_place(const std::array<workspace_action_snapshot_t, 2>& actions) -> bool {
    return std::ranges::any_of(actions, [](const auto& action) {
        const auto& value = action.get();
        return std::ranges::any_of(std::span(value.input.compose_inputs),
            [](const auto& input) {
                return input.kind == WORM_UI_COMPOSE_INPUT_RESOURCE_POINTER_PLACE;
            });
    });
}

void open_dense_stack_picker(nuklear_event_harness_t& harness,
                             const wormedit::ui::compose_bga_event_view_t& event) {
    const auto marker = rect_center(harness, event.bounds);
    (void)click(harness, marker.first, marker.second);
    (void)harness.frame();
    REQUIRE(harness.drawn_text_center("Choose the event to select or edit").has_value());
}

void record_visible_stacked_events(nuklear_event_harness_t& harness,
                                   const std::array<wormedit::ui::compose_bga_event_view_t, 50>& events,
                                   std::array<bool, 50>& reachable) {
    for (std::size_t index = 0; index < events.size(); ++index) {
        const auto prefix = std::string{"#"} + std::to_string(events[index].event_id.value) +
                            " · BACKGROUND";
        if (drawn_text_center_with_prefix(harness, prefix).has_value()) reachable[index] = true;
    }
}

auto all_stacked_events_reachable(const std::array<bool, 50>& reachable) -> bool {
    return std::ranges::all_of(reachable, [](bool value) { return value; });
}

auto scroll_picker_through_stacked_events(nuklear_event_harness_t& harness,
                                          float x, float y,
                                          const std::array<wormedit::ui::compose_bga_event_view_t, 50>& events)
    -> bool {
    std::array<bool, 50> reachable{};
    record_visible_stacked_events(harness, events, reachable);
    for (int step = 0; step < 15 && !all_stacked_events_reachable(reachable); ++step) {
        const std::array scroll{mouse_wheel(-5, x, y)};
        (void)harness.frame(scroll);
        record_visible_stacked_events(harness, events, reachable);
    }
    return all_stacked_events_reachable(reachable);
}

void choose_last_stacked_event(nuklear_event_harness_t& harness,
                               std::array<wormedit::ui::compose_bga_event_view_t, 50>& events) {
    const auto first_row = drawn_text_center_with_prefix(harness, "#100 · BACKGROUND");
    REQUIRE(first_row.has_value());
    const auto motion = mouse_motion(first_row->first, first_row->second);
    (void)harness.frame(std::span{&motion, 1});
    CHECK(scroll_picker_through_stacked_events(harness, first_row->first, first_row->second,
                                               events));
    const auto last = drawn_text_center_with_prefix(harness, "#149 · BACKGROUND");
    REQUIRE(last.has_value());
    const auto chosen = click(harness, last->first, last->second);
    CHECK(has_input(chosen, WORM_UI_COMPOSE_INPUT_BGA_EVENT_CLICK, 149));
    CHECK_FALSE(worm_ui_nuklear_compose_state().bga_stack.open);
    CHECK_FALSE(harness.drawn_text_center("Choose the event to select or edit").has_value());
    harness.view().compose.bga_events.back().selected = true;
}

void drag_last_stacked_event(nuklear_event_harness_t& harness,
                             const wormedit::ui::compose_bga_event_view_t& event) {
    (void)harness.frame();
    const auto center = rect_center(harness, event.bounds);
    const auto down = std::array{mouse_motion(center.first, center.second),
                                 mouse_button(true, center.first, center.second)};
    (void)harness.frame(down);
    const auto drag = mouse_motion(center.first, center.second + 30.0f);
    (void)harness.frame(std::span{&drag, 1});
    const auto up = std::array{mouse_motion(center.first, center.second + 30.0f),
                               mouse_button(false, center.first, center.second + 30.0f)};
    CHECK(has_input(harness.frame(up), WORM_UI_COMPOSE_INPUT_BGA_EVENT_MOVE, 149));
}

void cancel_bga_move_after_drag(nuklear_event_harness_t& harness, float x, float y,
                                std::uint64_t event_id) {
    const auto down = std::array{mouse_motion(x, y), mouse_button(true, x, y)};
    (void)harness.frame(down);
    const auto drag = mouse_motion(x, y + 24.0f);
    (void)harness.frame(std::span{&drag, 1});
    CHECK(worm_ui_nuklear_compose_state().bga_interaction.bga_event_move_active);
    const auto escape = escape_key();
    (void)harness.frame(std::span{&escape, 1});
    const auto release = std::array{mouse_motion(x, y + 24.0f),
                                    mouse_button(false, x, y + 24.0f)};
    CHECK_FALSE(has_input(harness.frame(release), WORM_UI_COMPOSE_INPUT_BGA_EVENT_MOVE,
                          event_id));
}

void prepare_bga_stack_dismissal_picker(
    nuklear_event_harness_t& harness,
    std::array<wormedit::ui::compose_bga_event_view_t, 3>& events) {
    hide_compose_docks();
    auto& view = harness.view().compose;
    view.scene_available = true;
    view.project_id.value = 3;
    view.chart_id.value = 7;
    view.document_revision = 11;
    view.viewport_width_pixels = 900;
    view.viewport_height_pixels = 600;
    view.playable_field_left_pixels = 90;
    view.playable_field_right_pixels = 620;
    view.bga_lane_visible = true;
    view.bga_lane_bounds = {42, 0, 90, 600};
    for (std::size_t index = 0; index < events.size(); ++index) {
        events[index] = {.event_id = wormedit::object_id_t{100 + index}, .resource_id = wormedit::resource_id_t{200 + index},
            .canvas_row = 480, .overlap_count = events.size(), .kind = wormedit::visual_event_kind_t::background,
            .name = "background", .bmp_id = "01", .bounds = {42, 0, 90, 600}};
    }
    view.bga_events.assign(std::begin(events), std::end(events));
    view.bga_events.resize(events.size());
    (void)harness.frame();
    open_dense_stack_picker(harness, events.front());
}

void verify_bga_stack_outside_dismissal(nuklear_event_harness_t& harness) {
    const auto outside = canvas_point(harness, 500, 580);
    const auto down = std::array{mouse_motion(outside.first, outside.second),
                                 mouse_button(true, outside.first, outside.second)};
    const auto pressed = harness.frame(down);
    check_bga(!worm_ui_nuklear_compose_state().bga_stack.open);
    check_bga(worm_ui_nuklear_compose_state().bga_stack.release_pending);
    check_bga(pressed.get().input.compose_inputs.size() == 0);
    check_bga(!harness.drawn_text_center("Choose the event to select or edit").has_value());

    const auto up = std::array{mouse_motion(outside.first, outside.second),
                               mouse_button(false, outside.first, outside.second)};
    const auto released = harness.frame(up);
    check_bga(released.get().input.compose_inputs.size() == 0);
    check_bga(worm_ui_nuklear_compose_state().bga_stack.release_pending);
    const auto quiet = harness.frame();
    check_bga(quiet.get().input.compose_inputs.size() == 0);
    check_bga(!worm_ui_nuklear_compose_state().bga_stack.release_pending);
}

void verify_bga_stack_escape_dismissal(nuklear_event_harness_t& harness) {
    const auto escape = escape_key();
    const auto dismissed = harness.frame(std::span{&escape, 1});
    check_bga(!worm_ui_nuklear_compose_state().bga_stack.open);
    check_bga(worm_ui_nuklear_compose_state().bga_stack.release_pending);
    check_bga(dismissed.get().input.compose_inputs.size() == 0);
    check_bga(!harness.drawn_text_center("Choose the event to select or edit").has_value());

    auto key_up = escape;
    key_up.type = SDL_EVENT_KEY_UP;
    key_up.key.type = SDL_EVENT_KEY_UP;
    key_up.key.down = false;
    const auto released = harness.frame(std::span{&key_up, 1});
    check_bga(released.get().input.compose_inputs.size() == 0);
    check_bga(worm_ui_nuklear_compose_state().bga_stack.release_pending);
    const auto quiet = harness.frame();
    check_bga(quiet.get().input.compose_inputs.size() == 0);
    check_bga(!worm_ui_nuklear_compose_state().bga_stack.release_pending);
}
} // namespace

TEST_CASE("BGA lane click selects an event and drag emits one move on release",
          "[frontend-state][event-harness][bga-lane]") {
    nuklear_event_harness_t harness{1280, 800};
    REQUIRE(harness.ready());
    hide_compose_docks();
    auto& view = harness.view().compose;
    view.scene_available = true;
    view.chart_id.value = 7;
    view.document_revision = 11;
    view.viewport_width_pixels = 900;
    view.viewport_height_pixels = 600;
    view.playable_field_left_pixels = 90;
    view.playable_field_right_pixels = 620;
    view.bga_lane_visible = true;
    view.bga_lane_bounds = {42, 0, 90, 600};
    wormedit::ui::compose_bga_event_view_t event{.event_id = wormedit::object_id_t{81},
                                    .resource_id = wormedit::resource_id_t{91},
                                    .kind = wormedit::visual_event_kind_t::background,
                                    .name = "background",
                                    .bmp_id = "01",
                                    .bounds = {42, 0, 90, 600}};
    view.bga_events = {event};
    view.bga_events.resize(1);
    (void)harness.frame();
    const auto center = rect_center(harness, event.bounds);
    const auto selected = click(harness, center.first, center.second);
    CHECK(has_input(selected.back(), WORM_UI_COMPOSE_INPUT_BGA_EVENT_CLICK, 81));

    view.bga_events.front().selected = true;
    (void)harness.frame();
    const auto updated_center = rect_center(harness, event.bounds);
    const auto down = std::array{mouse_motion(updated_center.first, updated_center.second),
                                 mouse_button(true, updated_center.first, updated_center.second)};
    (void)harness.frame(down);
    const auto moved_y = updated_center.second + 24.0f;
    const auto drag = mouse_motion(updated_center.first, moved_y);
    (void)harness.frame(std::span{&drag, 1});
    const auto up = std::array{mouse_motion(updated_center.first, moved_y),
                               mouse_button(false, updated_center.first, moved_y)};
    const auto released = harness.frame(up);
    CHECK(has_input(released, WORM_UI_COMPOSE_INPUT_BGA_EVENT_MOVE, 81));
    cancel_bga_move_after_drag(harness, updated_center.first, updated_center.second, 81);
}

TEST_CASE("Horizontal BGA drag emits one typed destination or an explicit miss", "[event-harness][bga-lane][bga]") {
    nuklear_event_harness_t harness{1280, 800};
    REQUIRE(harness.ready());
    hide_compose_docks();
    auto& view = harness.view().compose;
    view.scene_available = true;
    view.chart_id.value = 7;
    view.document_revision = 11;
    view.viewport_width_pixels = 900;
    view.viewport_height_pixels = 600;
    view.playable_field_left_pixels = 186;
    view.playable_field_right_pixels = 620;
    view.bga_lane_visible = true;
    view.bga_lane_bounds = {42, 0, 186, 600};
    const auto missed = GENERATE(false, true);
    view.bga_lanes.push_back({{42, 0, 90, 600}, wormedit::visual_event_kind_t::background});
    view.bga_lanes.push_back({{90, 0, 138, 600}, wormedit::visual_event_kind_t::layer});
    view.bga_lanes.push_back({{138, 0, missed ? 158.0 : 186.0, 600}, wormedit::visual_event_kind_t::layer2});
    wormedit::ui::compose_bga_event_view_t event{.event_id = wormedit::object_id_t{81}, .resource_id = wormedit::resource_id_t{91}, .kind = wormedit::visual_event_kind_t::layer,
        .name = "Layer", .selected = true, .bounds = {90, 100, 138, 120}};
    view.bga_events = {event};
    view.bga_events.resize(1);
    (void)harness.frame();
    const auto start = rect_center(harness, event.bounds);
    const auto finish = canvas_point(harness, 162, 110);
    const auto press = std::array{mouse_motion(start.first, start.second), mouse_button(true, start.first, start.second)};
    (void)harness.frame(press);
    const auto motion = mouse_motion(finish.first, finish.second);
    (void)harness.frame(std::span{&motion, 1});
    const auto release = std::array{mouse_motion(finish.first, finish.second), mouse_button(false, finish.first, finish.second)};
    const auto output = harness.frame(release);
    const auto& action = output.get();
    check_bga(action.input.compose_inputs.size() == 1);
    check_bga(action.input.compose_inputs[0].kind == WORM_UI_COMPOSE_INPUT_BGA_EVENT_MOVE);
    const auto& target = action.input.compose_inputs[0];
    check_bga(target.has_missed_bga_lane() == missed);
    check_bga(target.bga_lane_kind() == (missed ? std::nullopt :
        std::optional{wormedit::visual_event_kind_t::layer2}));
    check_bga(action.input.compose_inputs[0].object_id.value == 81);
}

TEST_CASE("armed BGA resource cannot place from playable or BGM lane clicks",
          "[frontend-state][event-harness][bga-lane]") {
    nuklear_event_harness_t harness{1280, 800};
    REQUIRE(harness.ready());
    hide_compose_docks();
    auto& view = harness.view().compose;
    view.scene_available = true;
    view.chart_id.value = 7;
    view.document_revision = 11;
    view.viewport_width_pixels = 900;
    view.viewport_height_pixels = 600;
    view.playable_field_left_pixels = 90;
    view.playable_field_right_pixels = 600;
    view.bga_lane_visible = true;
    view.bga_lane_bounds = {42, 0, 90, 600};
    wormedit::ui::compose_bgm_lane_view_t bgm_lane{.bounds = {604, 0, 640, 600},
                                     .source_lane_id = wormedit::object_id_t{44}};
    view.playable_field_left_pixels = 138;
    view.bga_lane_bounds.right = 138;
    view.bga_lanes.push_back({{42, 0, 90, 600}, wormedit::visual_event_kind_t::background});
    view.bga_lanes.push_back({{90, 0, 138, 600}, wormedit::visual_event_kind_t::layer2});
    view.bgm_lanes = {bgm_lane};

    (void)harness.frame();
    auto& state = worm_ui_nuklear_compose_state();
    state.resource_picker.resource_filter = worm_ui_nuklear_compose_resource_filter_t::bga;
    state.resource_picker.armed_resource_id = 91;
    state.resource_picker.resource_pointer_mode = worm_ui_nuklear_compose_resource_pointer_mode_t::place;
    const auto field = canvas_point(harness,
        (view.playable_field_left_pixels + view.playable_field_right_pixels) * 0.5,
        view.viewport_height_pixels * 0.5);
    const auto field_click = click(harness, field.first, field.second);
    const auto bgm_center = rect_center(harness, bgm_lane.bounds);
    const auto bgm_click = click(harness, bgm_center.first, bgm_center.second);
    const auto bga_center = rect_center(harness, view.bga_lanes.entries()[1].bounds);
    const auto bga_click = click(harness, bga_center.first, bga_center.second);
    CHECK_FALSE(has_resource_place(field_click));
    CHECK_FALSE(has_resource_place(bgm_click));
    CHECK(has_resource_place(bga_click));
    for (const auto& output : bga_click)
        for (const auto& input : std::span(output.get().input.compose_inputs))
            if (input.kind == WORM_UI_COMPOSE_INPUT_RESOURCE_POINTER_PLACE) {
                check_bga(input.bga_lane_kind() == wormedit::visual_event_kind_t::layer2);
            }
}

TEST_CASE("BGA event hit testing maps through the visible inspector and Sounds docks",
          "[frontend-state][event-harness][bga-lane]") {
    nuklear_event_harness_t harness{1280, 800};
    REQUIRE(harness.ready());
    auto& compose_state = worm_ui_nuklear_compose_state();
    compose_state.dock_layout.layout.show(wormedit::dock_panel_t::inspector, true);
    compose_state.dock_layout.layout.show(wormedit::dock_panel_t::sounds, true);
    compose_state.dock_layout.layout.show(wormedit::dock_panel_t::layers, false);
    compose_state.dock_layout.layout.show(wormedit::dock_panel_t::images, false);
    auto& view = harness.view().compose;
    view.scene_available = true;
    view.project_id.value = 3;
    view.chart_id.value = 7;
    view.document_revision = 11;
    view.viewport_width_pixels = 900;
    view.viewport_height_pixels = 600;
    view.playable_field_left_pixels = 90;
    view.playable_field_right_pixels = 900;
    view.sounds->keysounds_available = true;
    view.bga_lane_visible = true;
    view.bga_lane_bounds = {42, 0, 90, 600};
    wormedit::ui::compose_bga_event_view_t event{.event_id = wormedit::object_id_t{81}, .resource_id = wormedit::resource_id_t{91}, .kind = wormedit::visual_event_kind_t::background,
        .name = "background", .bmp_id = "01", .bounds = {42, 0, 90, 600}};
    view.bga_events = {event};
    view.bga_events.resize(1);
    (void)harness.frame();
    wormedit::ui::testing_rect_view_t viewport{};
    REQUIRE(worm_ui_frontend_compose_viewport_for_testing(&viewport));
    view.viewport_width_pixels = viewport.width;
    (void)harness.frame();
    const auto center = rect_center(harness, event.bounds);
    CHECK(event.bounds.right == view.playable_field_left_pixels);
    CHECK(center.first < viewport.x + viewport.width * 0.55f);
    const auto selected = click(harness, center.first, center.second);
    CHECK(has_input(selected.back(), WORM_UI_COMPOSE_INPUT_BGA_EVENT_CLICK, 81));
}

TEST_CASE("dense BGA overlap marker opens a scrollable picker for every event",
          "[frontend-state][event-harness][bga-lane]") {
    nuklear_event_harness_t harness{1280, 800};
    REQUIRE(harness.ready());
    hide_compose_docks();
    auto& view = harness.view().compose;
    view.scene_available = true;
    view.project_id.value = 3;
    view.chart_id.value = 7;
    view.document_revision = 11;
    view.viewport_width_pixels = 900;
    view.viewport_height_pixels = 600;
    view.playable_field_left_pixels = 90;
    view.playable_field_right_pixels = 620;
    view.bga_lane_visible = true;
    view.bga_lane_bounds = {42, 0, 90, 600};
    std::array<wormedit::ui::compose_bga_event_view_t, 50> events{};
    for (std::size_t index = 0; index < events.size(); ++index) {
        events[index] = {.event_id = wormedit::object_id_t{100 + index}, .resource_id = wormedit::resource_id_t{200 + index},
            .canvas_row = 480, .overlap_count = events.size(), .kind = wormedit::visual_event_kind_t::background,
            .name = "background", .bmp_id = "01", .bounds = {42, 0, 90, 600}};
    }
    view.bga_events.assign(std::begin(events), std::end(events));
    view.bga_events.resize(events.size());
    (void)harness.frame();
    open_dense_stack_picker(harness, events.front());
    choose_last_stacked_event(harness, events);
    drag_last_stacked_event(harness, events.back());
    (void)harness.frame();
    const auto stack_center = rect_center(harness, events.front().bounds);
    (void)click(harness, stack_center.first, stack_center.second);
    (void)harness.frame();
    INFO("BGA stack open=" << worm_ui_nuklear_compose_state().bga_stack.open
         << " release pending=" << worm_ui_nuklear_compose_state().bga_stack.release_pending
         << " text=" << harness.drawn_text());
    REQUIRE(harness.drawn_text_center("Choose the event to select or edit").has_value());
    const auto first_row = drawn_text_center_with_prefix(harness, "#100 · BACKGROUND");
    REQUIRE(first_row.has_value());
    const auto motion = mouse_motion(first_row->first, first_row->second);
    (void)harness.frame(std::span{&motion, 1});
    CHECK(scroll_picker_through_stacked_events(harness, first_row->first, first_row->second,
                                               events));
    const auto previous = drawn_text_center_with_prefix(harness, "#148 · BACKGROUND");
    REQUIRE(previous.has_value());
    const auto another = click(harness, previous->first, previous->second);
    CHECK(has_input(another, WORM_UI_COMPOSE_INPUT_BGA_EVENT_CLICK, 148));
}

TEST_CASE("BGA overlap picker outside dismissal retains canvas input ownership through release",
          "[frontend-state][event-harness][bga-lane]") {
    nuklear_event_harness_t harness{1280, 800};
    REQUIRE(harness.ready());
    std::array<wormedit::ui::compose_bga_event_view_t, 3> events{};
    prepare_bga_stack_dismissal_picker(harness, events);
    verify_bga_stack_outside_dismissal(harness);
}

TEST_CASE("BGA overlap picker Escape dismisses without reaching canvas input",
          "[frontend-state][event-harness][bga-lane]") {
    nuklear_event_harness_t harness{1280, 800};
    REQUIRE(harness.ready());
    std::array<wormedit::ui::compose_bga_event_view_t, 3> events{};
    prepare_bga_stack_dismissal_picker(harness, events);
    verify_bga_stack_escape_dismissal(harness);
}

TEST_CASE("Y-lock stops a selected BGA event from being dragged to another row",
          "[frontend-state][event-harness][bga-lane][y-lock]") {
    nuklear_event_harness_t harness{1280, 800};
    REQUIRE(harness.ready());
    hide_compose_docks();
    auto& view = harness.view().compose;
    view.scene_available = true;
    view.chart_id.value = 7;
    view.document_revision = 11;
    view.viewport_width_pixels = 900;
    view.viewport_height_pixels = 600;
    view.playable_field_left_pixels = 90;
    view.playable_field_right_pixels = 620;
    view.bga_lane_visible = true;
    view.bga_lane_bounds = {42, 0, 90, 600};
    wormedit::ui::compose_bga_event_view_t event{.event_id = wormedit::object_id_t{81}, .resource_id = wormedit::resource_id_t{91}, .kind = wormedit::visual_event_kind_t::background, .name = "background",
                                    .bmp_id = "01", .bounds = {42, 0, 90, 600}};
    event.selected = true;
    view.bga_events = {event};
    view.bga_events.resize(1);
    view.y_lock = true;
    (void)harness.frame();
    const auto center = rect_center(harness, event.bounds);
    const auto down = std::array{mouse_motion(center.first, center.second),
                                 mouse_button(true, center.first, center.second)};
    (void)harness.frame(down);
    const auto moved_y = center.second + 24.0f;
    const auto drag = mouse_motion(center.first, moved_y);
    (void)harness.frame(std::span{&drag, 1});
    const auto up = std::array{mouse_motion(center.first, moved_y), mouse_button(false, center.first, moved_y)};
    const auto released = harness.frame(up);
    CHECK_FALSE(has_input(released, WORM_UI_COMPOSE_INPUT_BGA_EVENT_MOVE, 81));
}

TEST_CASE("BGA lane controls reveal every kind without a hidden dropdown", "[event-harness][bga][bga-discovery]") {
    nuklear_event_harness_t harness{1280, 600};
    REQUIRE(harness.ready());
    hide_compose_docks();
    auto& view = harness.view().compose;
    view.bga_lanes.clear();
    view.bga_catalog->ids_available = true;
    (void)harness.frame();
    worm_ui_nuklear_compose_state().dock_layout.layout.show(wormedit::dock_panel_t::images, true);
    (void)harness.frame();
    REQUIRE(harness.drawn_text_center("Show BGA lanes"));
    constexpr std::array labels{"BGA", "Layer", "Layer 2", "Poor (miss)"};
    using enum wormedit::visual_event_kind_t;
    constexpr std::array kinds{background, layer, layer2, poor};
    for (std::size_t index = 0; index < labels.size(); ++index) {
        const auto control = harness.drawn_text_center(labels[index]);
        REQUIRE(control);
        const auto actions = click(harness, control->first, control->second);
        const auto revealed = std::ranges::any_of(actions, [&](const auto& snapshot) {
            const auto& action = snapshot.get();
            return std::ranges::any_of(std::span(action.input.compose_inputs),
                [&](const auto& input) {
                    return input.kind == WORM_UI_COMPOSE_INPUT_BGA_LANE_REVEAL &&
                        input.bga_lane_kind() == kinds[index];
                });
        });
        check_bga(revealed);
    }
}

TEST_CASE("Draw BGA source emits one stroke with the destination kind and no resource pointer placement",
          "[frontend-state][event-harness][bga][draw]") {
    nuklear_event_harness_t harness;
    REQUIRE(harness.ready());
    hide_compose_docks();
    auto& view = harness.view().compose;
    view.viewport_width_pixels = 900;
    view.viewport_height_pixels = 600;
    view.playable_field_left_pixels = 138;
    view.playable_field_right_pixels = 600;
    view.bga_lane_visible = true;
    view.bga_lane_bounds = {42, 0, 138, 600};
    view.bga_lanes.push_back({{42, 0, 90, 600}, wormedit::visual_event_kind_t::background});
    view.bga_lanes.push_back({{90, 0, 138, 600}, wormedit::visual_event_kind_t::layer2});
    view.note_paint_mode_active = true;
    auto& state = worm_ui_nuklear_compose_state();
    (void)harness.frame();
    state.pointer_capture.draw_source = {wormedit::ui::draw_source_kind_t::bga, {91}};
    (void)harness.frame();
    const auto center = rect_center(harness, view.bga_lanes.entries()[1].bounds);
    const auto frames = click(harness, center.first, center.second);
    size_t begins{}, releases{};
    for (const auto& frame : frames) {
        for (size_t i = 0; i < frame.get().input.compose_inputs.size(); ++i) {
            const auto& input = frame.get().input.compose_inputs[i];
            if (input.kind == WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN) {
                ++begins;
                check_bga(input.resource_id.value == 91 && input.paint_intent == 1);
                check_bga(input.resource_role == wormedit::resource_role_t::bga);
                check_bga(input.bga_lane_kind() == wormedit::visual_event_kind_t::layer2);
            }
            releases += input.kind == WORM_UI_COMPOSE_INPUT_NOTE_PAINT_RELEASE;
            check_bga(input.kind != WORM_UI_COMPOSE_INPUT_RESOURCE_POINTER_PLACE);
        }
    }
    check_bga(begins == 1 && releases == 1);
}

TEST_CASE("Toolbar BGA visibility is actionable while no lane is projected",
          "[frontend-state][event-harness][bga][bga-visibility]") {
    nuklear_event_harness_t harness{1280, 900};
    REQUIRE(harness.ready());
    harness.view().compose.bga_lane_visible = false;
    harness.view().compose.bga_lanes.clear();
    (void)harness.frame();
    const auto actions = harness.click_widget("Show BGA event lane");
    check_bga(actions.front().get().compose.kind == WORM_UI_COMPOSE_ACTION_TOGGLE_BGA_LANE_VISIBILITY);
    check_bga(actions.front().get().input.compose_inputs.size() == 0);
    check_bga(actions.back().get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
}
