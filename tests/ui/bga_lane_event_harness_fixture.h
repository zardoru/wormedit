#pragma once

#include "ui/frontend/compose.h"
#include "ui/frontend/frame_input.h"

#include <SDL3/SDL.h>

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <source_location>
#include <string_view>
#include <utility>

class nuklear_event_harness_t;
class workspace_action_snapshot_t;

// Shared by every bga_lane_event_harness_*_tests.cpp. Nested namespace: other harness files keep
// their own click and mouse_wheel with different results or argument order.
namespace wormedit::test::bga_lane {

void check_bga(bool condition, const std::source_location location =
                                    std::source_location::current());
auto mouse_wheel(float amount, float x, float y) -> SDL_Event;
void hide_compose_docks();
// This driver retains its fixed-array result for the BGA input queries.
auto click(nuklear_event_harness_t& harness, float x, float y)
    -> std::array<workspace_action_snapshot_t, 2>;
// Stem point inputs match on their lane; every other input matches on its object.
auto has_input(const workspace_action_snapshot_t& action, WormUiComposeInputKind kind,
               std::uint64_t object_id) -> bool;
auto has_input(const std::array<workspace_action_snapshot_t, 2>& actions,
               WormUiComposeInputKind kind, std::uint64_t object_id) -> bool;
auto any_input_of(const std::array<workspace_action_snapshot_t, 2>& actions, WormUiComposeInputKind kind) -> bool;
auto canvas_point(nuklear_event_harness_t& harness, double x, double y)
    -> std::pair<float, float>;
auto rect_center(nuklear_event_harness_t& harness, const wormedit::ui::compose_rect_t& bounds)
    -> std::pair<float, float>;
auto drawn_text_center_with_prefix(const nuklear_event_harness_t& harness,
                                   std::string_view prefix)
    -> std::optional<std::pair<float, float>>;

// A stem lane (44) holding one point (501) beside an ordinary BGM lane (45), in Draw mode.
struct stem_lane_fixture_t {
private:
    std::unique_ptr<nuklear_event_harness_t> harness_;
public:
    nuklear_event_harness_t& harness;
    wormedit::ui::compose_bgm_lane_view_t lanes[2]{{.bounds = {604, 0, 640, 600}, .source_lane_id = wormedit::object_id_t{44}, .stem = true},
                                      {.bounds = {644, 0, 680, 600}, .source_lane_id = wormedit::object_id_t{45}}};
    wormedit::ui::compose_bgm_event_view_t marker{.bounds = {604, 20, 640, 36}, .event_id = wormedit::object_id_t{501}, .source_lane_id = wormedit::object_id_t{44},
                                     .bmson_slice = true};
    stem_lane_fixture_t();
    ~stem_lane_fixture_t();
    auto at(double x, double y) -> std::pair<float, float>;
};

} // namespace wormedit::test::bga_lane
