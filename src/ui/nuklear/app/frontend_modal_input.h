#pragma once

#include "ui/frontend/targeted_action.h"
#include "ui/frontend/workspace_types.h"
#include "ui/frontend/project.h"
#include "ui/nuklear/app/frontend_frame.h"

struct SDL_KeyboardEvent;
struct nk_rect;

namespace wormedit::ui::nuklear::frontend {

auto context_tab() -> wormedit::workspace_tab_t;
bool project_export_available();
auto frame_target() -> worm_ui_compose_target_t;
void reset_context_invocation();
bool compose_popup_owns_input(bool include_menu = true);
bool capture_sound_slot_key(const SDL_KeyboardEvent& event);
bool capture_inline_offset_key(const SDL_KeyboardEvent& event);
bool capture_sound_slot_batch_key(const SDL_KeyboardEvent& event);
bool capture_compose_modal_key(const SDL_KeyboardEvent& event);
bool command_menu_dialog_blocked();
bool context_invocation_blocked();
bool capture_context_menu_key(const SDL_KeyboardEvent& event);
bool modeless_window_owns_pointer(const char* name, struct nk_rect fallback);
bool options_owns_content_input(const wormedit::ui::workspace_view_t& view);
bool is_compose_input_occluded_this_frame(const wormedit::ui::workspace_view_t& view);
bool audio_content_interactive(const wormedit::ui::workspace_view_t& view);
bool external_project_modal_active(const wormedit::ui::workspace_view_t& view);
bool project_modal_active(const wormedit::ui::workspace_view_t& view);
void remember_context_menu_scope(const wormedit::ui::workspace_view_t* view);

} // namespace wormedit::ui::nuklear::frontend
