#pragma once

#include "ui/nuklear/app/frontend_frame.h"

struct SDL_MouseWheelEvent;
struct nk_mouse;

namespace wormedit::ui::nuklear::frontend {

void clear_player_preview_bounds();
void render_player_preview(const WorkspaceRenderContext& frame);
bool take_player_preview_wheel(const SDL_MouseWheelEvent* event);
bool update_player_preview_press_ownership(const struct nk_mouse& mouse);
void render_status_bar(const wormedit::ui::workspace_view_t* view,
                              wormedit::ui::workspace_action_t* action);
void render_transport_seek_control(const wormedit::ui::workspace_view_t& view,
                                         wormedit::ui::workspace_action_t& action);

} // namespace wormedit::ui::nuklear::frontend
