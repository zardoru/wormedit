#pragma once

namespace wormedit::ui {
struct setup_view_t;
struct shortcut_event_t;
struct workspace_action_t;
}

struct nk_context;

void worm_ui_nuklear_render_setup_panel(struct nk_context* context,
                                        const wormedit::ui::setup_view_t* view,
                                        wormedit::ui::workspace_action_t* action);

// Modal chart actions share frontend shortcut ownership and expire with the view.
bool worm_ui_nuklear_setup_popup_owns_input();
void worm_ui_nuklear_sync_setup_popups(nk_context* context, const wormedit::ui::setup_view_t* view);
void worm_ui_nuklear_retire_setup_popups(nk_context* context);
void worm_ui_nuklear_render_setup_dialogs(nk_context* context, const wormedit::ui::setup_view_t& view,
                                         wormedit::ui::workspace_action_t& action);

// Forget the selection, drafts and popups when the frontend starts or shuts down.
void worm_ui_nuklear_reset_setup_state();

// Abandon an in-progress row drag on native focus loss.
void worm_ui_nuklear_cancel_setup_drag();
void worm_ui_nuklear_set_project_directory(const char* path);

// Consume a focused chart row's Alt+arrow, using the current table identity/stamp.
bool worm_ui_nuklear_project_chart_shortcut(const wormedit::ui::setup_view_t& view,
    const wormedit::ui::shortcut_event_t& key, wormedit::ui::workspace_action_t& action);
