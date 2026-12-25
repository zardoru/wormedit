#pragma once

#include <cstdint>
#include <span>
#include "ui/nuklear/app/frontend_frame.h"

struct SDL_KeyboardEvent;
struct worm_ui_nuklear_pointer_click_t;

namespace wormedit::ui::nuklear::frontend {

void set_compose_area_shortcuts_active(bool active);
bool compose_area_shortcuts_active();
bool compose_escape_has_selection();
bool ime_composition_active();
void set_tap_timing_visible(bool active);
bool window_focused();
auto double_clicks() -> std::span<const worm_ui_nuklear_pointer_click_t>;
auto shortcut_event_count() -> std::size_t;
void discard_compose_text_hotkeys();
void queue_shortcut_key_event(const SDL_KeyboardEvent* event, bool tap_capture = false, std::uint64_t sequence = 0);
bool nuklear_text_entry_active();
// `view` is null while no project view exists yet.
void expose_shortcut_input(wormedit::ui::workspace_action_t* action, const workspace_view_t* view,
                           bool compose_lane_focused = false, uint64_t focused_lane_id = 0);
void consume_compose_text_hotkeys(wormedit::ui::workspace_action_t& action);
void render_tap_timing_tool(const WorkspaceRenderContext& frame);
void remember_keyboard_frame(const workspace_view_t* view);
void reset_frontend_events(bool initializing);

} // namespace wormedit::ui::nuklear::frontend
