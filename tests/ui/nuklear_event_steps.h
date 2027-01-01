#pragma once

#include "ui/frontend/frame_input.h"
#include <wormedit/core/command_registry.h>
#include <SDL3/SDL.h>
#include <source_location>
#include <utility>
#include <vector>

class nuklear_event_harness_t;
class workspace_action_snapshot_t;

namespace wormedit::test {

auto key_event(SDL_EventType type, SDL_Keycode key, SDL_Scancode scancode, bool repeat = false)
    -> SDL_Event;
void expect_lane_key(bool value, std::source_location source = std::source_location::current());
auto ctrl_space_frame(nuklear_event_harness_t& harness, bool down = true, bool repeat = false)
    -> workspace_action_snapshot_t;
auto right_click_at(nuklear_event_harness_t& harness, float x, float y)
    -> std::vector<workspace_action_snapshot_t>;
void check_layer_menu(bool condition);
void hover_at(nuklear_event_harness_t& harness, float x, float y);
void check_tooltip_text(const nuklear_event_harness_t& harness, const char* text);
void check_no_tooltip_text(const nuklear_event_harness_t& harness, const char* text);
auto find_compose_input(const std::vector<workspace_action_snapshot_t>& frames,
                        WormUiComposeInputKind kind) -> const wormedit::ui::compose_input_action_t*;
void stage_grouped_import(nuklear_event_harness_t& harness);
void click_label(nuklear_event_harness_t& harness, const char* label);
auto click_button(nuklear_event_harness_t& harness, const char* label)
    -> std::vector<workspace_action_snapshot_t>;
void section_import_require(bool value);
auto has_draw_input(const std::vector<workspace_action_snapshot_t>& frames,
                    WormUiComposeInputKind kind, std::uint8_t intent) -> bool;
auto draw_right_event(bool down, float x, float y) -> SDL_Event;
auto right_draw_script(nuklear_event_harness_t& harness, float x, float y,
                       float end_x, float end_y) -> std::vector<workspace_action_snapshot_t>;
void expect_draw(bool condition, std::source_location source = std::source_location::current());
auto route_harness_shortcut(const wormedit::ui::shortcut_input_t& shortcuts,
                            const wormedit::command_registry_t& registry)
    -> wormedit::command_dispatch_outcome_t;
// Moves the pointer onto the label twice so Nuklear registers hover before the tooltip pass.
void hover_overview_label(nuklear_event_harness_t& harness, std::pair<float, float> point);
void cover_with_tap_tool(nuklear_event_harness_t& harness, std::pair<float, float> point,
                         float width, float height);
void require_project_access(bool condition, std::source_location source = std::source_location::current());

} // namespace wormedit::test
