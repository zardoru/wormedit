#include "bga_lane_event_harness_fixture.h"
#include "nuklear_event_harness.h"
#include "ui/nuklear/app/frontend_compose_input.h"
#include "ui/nuklear/compose/compose_state.h"

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <iterator>
#include <ranges>
#include <span>
#include <string>

namespace wormedit::test::bga_lane {

void check_bga(bool condition, const std::source_location location) {
    INFO("assertion caller line " << location.line());
    CHECK(condition);
}

auto mouse_wheel(float amount, float x, float y) -> SDL_Event {
    SDL_Event event{};
    event.type = SDL_EVENT_MOUSE_WHEEL;
    event.wheel.y = static_cast<float>(amount);
    event.wheel.mouse_x = x;
    event.wheel.mouse_y = y;
    return event;
}

void hide_compose_docks() {
    auto& state = worm_ui_nuklear_compose_state();
    state.dock_layout.layout.show(wormedit::dock_panel_t::inspector, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::sounds, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::layers, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::images, false);
}

auto click(nuklear_event_harness_t& harness, float x, float y)
    -> std::array<workspace_action_snapshot_t, 2> {
    const auto down = std::array{mouse_motion(x, y), mouse_button(true, x, y)};
    const auto up = std::array{mouse_motion(x, y), mouse_button(false, x, y)};
    return {harness.frame(down), harness.frame(up)};
}

auto has_input(const workspace_action_snapshot_t& action, WormUiComposeInputKind kind,
               std::uint64_t object_id) -> bool {
    const auto& value = action.get();
    return std::ranges::any_of(std::span(value.input.compose_inputs),
        [&](const auto& input) { return input.kind == kind && ((kind == WORM_UI_COMPOSE_INPUT_BMSON_STEM_POINT_CONTINUE ||
            kind == WORM_UI_COMPOSE_INPUT_BMSON_STEM_POINT_RESTART) ? input.lane_id.value : input.object_id.value) == object_id; });
}

auto has_input(const std::array<workspace_action_snapshot_t, 2>& actions,
               WormUiComposeInputKind kind, std::uint64_t object_id) -> bool {
    return std::ranges::any_of(actions, [&](const auto& action) {
        return has_input(action, kind, object_id);
    });
}

auto any_input_of(const std::array<workspace_action_snapshot_t, 2>& actions, WormUiComposeInputKind kind) -> bool {
    return std::ranges::any_of(actions, [&](const auto& action) {
        const auto& value = action.get();
        return std::ranges::any_of(std::span(value.input.compose_inputs),
            [&](const auto& input) { return input.kind == kind; });
    });
}

auto canvas_point(nuklear_event_harness_t& harness, double x, double y)
    -> std::pair<float, float> {
    wormedit::ui::testing_rect_view_t viewport{};
    REQUIRE(worm_ui_frontend_compose_viewport_for_testing(&viewport));
    const auto& compose = harness.view().compose;
    return {viewport.x + static_cast<float>(x / compose.viewport_width_pixels) * viewport.width,
            viewport.y + static_cast<float>(y / compose.viewport_height_pixels) * viewport.height};
}

auto rect_center(nuklear_event_harness_t& harness, const wormedit::ui::compose_rect_t& bounds)
    -> std::pair<float, float> {
    return canvas_point(harness, (bounds.left + bounds.right) * 0.5,
                        (bounds.top + bounds.bottom) * 0.5);
}

auto drawn_text_center_with_prefix(const nuklear_event_harness_t& harness,
                                   std::string_view prefix)
    -> std::optional<std::pair<float, float>> {
    const auto& text = harness.drawn_text();
    std::size_t begin{};
    while (begin < text.size()) {
        const auto newline = text.find('\n', begin);
        const auto end = newline == std::string::npos ? text.size() : newline;
        const auto line = std::string_view{text}.substr(begin, end - begin);
        if (line.starts_with(prefix)) return harness.drawn_text_center(line);
        begin = end + 1;
    }
    return std::nullopt;
}

stem_lane_fixture_t::stem_lane_fixture_t()
    : harness_{std::make_unique<nuklear_event_harness_t>(1280, 800)}, harness{*harness_} {
    REQUIRE(harness.ready());
    hide_compose_docks();
    auto& view = harness.view().compose;
    view.scene_available = true;
    view.bmson_tools_available = true;
    view.note_paint_mode_active = true;
    view.chart_id.value = 7;
    view.document_revision = 11;
    view.viewport_width_pixels = 900;
    view.viewport_height_pixels = 600;
    view.playable_field_left_pixels = 90;
    view.playable_field_right_pixels = 600;
    view.bgm_lanes.assign(std::begin(lanes), std::end(lanes));

    view.bgm_events = {marker};
    (void)harness.frame();
}

stem_lane_fixture_t::~stem_lane_fixture_t() = default;

auto stem_lane_fixture_t::at(double x, double y) -> std::pair<float, float> { return canvas_point(harness, x, y); }

} // namespace wormedit::test::bga_lane
