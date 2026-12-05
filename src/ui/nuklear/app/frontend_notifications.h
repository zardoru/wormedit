#pragma once

#include "ui/nuklear/app/frontend_frame.h"

struct nk_context;
struct nk_color;
union SDL_Event;

namespace wormedit::ui {
struct notification_action_t;

namespace nuklear::frontend {

bool notification_project_modal();
bool notification_modal();
auto notification_overlay_context() -> nk_context*;
void begin_notification_input();
void remember_workspace_error_notifications(const notification_view_t* view, bool modal);
void render_workspace_error_notifications(notification_action_t& action, int width, int height, bool modal);
bool notifications_occlude_content(bool text_active);
void initialize_notification_context();
void shutdown_notification_context();
bool notification_document_gesture_active();
bool notification_editor_gesture_active();
bool notification_editor_text_owned();
bool notification_history_focused();
bool capture_notification_event(const SDL_Event& event);
bool capture_notification_history_event(const SDL_Event& event);
bool notification_badge_visible(const wormedit::ui::notification_view_t& view);
nk_color notification_status_color(const wormedit::ui::notification_view_t& view);
void render_notification_badge(const wormedit::ui::notification_view_t& view,
                                     wormedit::ui::notification_action_t& action);
void render_notification_landing_status(const wormedit::ui::workspace_view_t& view,
                                               wormedit::ui::notification_action_t& action);
bool history_owns_content_input(const wormedit::ui::workspace_view_t& view);
void remember_notification_frame(const wormedit::ui::workspace_view_t* view);
void render_notification_frame(const wormedit::ui::notification_view_t& view,
    wormedit::ui::notification_action_t& action, int width, int height, bool project_modal);

} // namespace nuklear::frontend
} // namespace wormedit::ui
