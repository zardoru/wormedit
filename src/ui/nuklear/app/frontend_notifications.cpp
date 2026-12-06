#include "ui/nuklear/app/frontend_notifications.h"
#include "ui/nuklear/app/frontend_events.h"
#include "ui/nuklear/app/frontend_modal_input.h"
#include "ui/nuklear/app/frontend_platform.h"
#include "ui/nuklear/app/frontend_project_dialogs.h"
#include "ui/frontend/options_notification_actions.h"
#include "ui/frontend/runtime.h"
#include "ui/frontend/workspace.h"
#include "ui/frontend/options_view.h"
#include "ui/field/rect.h"
#include "ui/nuklear/app/command_menu.h"
#include "ui/nuklear/app/sdl_backend.h"
#include "ui/nuklear/audio/audio_state.h"
#include "ui/nuklear/chrome/chrome.h"
#include "ui/nuklear/chrome/modal_input.h"
#include "ui/nuklear/chrome/notification_panel.h"
#include "ui/nuklear/chrome/notification_toasts.h"
#include "ui/nuklear/chrome/tooltip.h"
#include "ui/nuklear/compose/compose_area_menu.h"
#include "ui/nuklear/compose/compose_state.h"
#include "ui/nuklear/project/setup_panel.h"

#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include "ui/nuklear/compose/compose_layers_state.h"

namespace frontend = wormedit::ui::nuklear::frontend;
using namespace frontend;
using wormedit::ui::notification_view_t;
using wormedit::ui::nuklear::notification_panel_state_t;
using wormedit::ui::nuklear::notification_toast_state_t;

namespace {
struct frontend_notifications_state_t {
    notification_toast_state_t notification_state{};
    notification_panel_state_t notification_history_state{};
    bool notification_history_close_pending{};
    notification_view_t notification_view{};
    nk_context notification_context{};
    bool notification_context_initialized{};
    bool notification_modal{};
    bool notification_project_modal{};
    bool notification_escape_captured{};
    void* notification_sink_context{};
    WormUiNotificationPostCallback notification_post{};
};
frontend_notifications_state_t notifications_state;
} // namespace

bool frontend::notification_modal() { return notifications_state.notification_modal; }
bool frontend::notification_project_modal() { return notifications_state.notification_project_modal; }

auto frontend::notification_overlay_context() -> nk_context* {
    return notifications_state.notification_context_initialized ? &notifications_state.notification_context : nullptr;
}

void frontend::begin_notification_input() {
    notifications_state.notification_history_state.pointer_owned_this_frame = false;
}

bool frontend::notifications_occlude_content(bool text_active) {
    auto* context = ui_context();
    return context && !notifications_state.notification_project_modal &&
        notification_content_occluded(notifications_state.notification_state,
            context->input.mouse.pos.x, context->input.mouse.pos.y,
            notification_editor_gesture_active(), text_active);
}

void worm_ui_frontend_set_notification_sink(void* context, WormUiNotificationPostCallback callback) {
    notifications_state.notification_sink_context = context;
    notifications_state.notification_post = callback;
}

void worm_ui_frontend_notify(WormUiNotificationSeverity severity,
    WormUiNotificationProducerSource source, const char* message) {
    if (notifications_state.notification_post && message && message[0])
        notifications_state.notification_post(notifications_state.notification_sink_context, severity, source, message);
}

void frontend::initialize_notification_context() {
    notifications_state.notification_state = {};
    notifications_state.notification_history_state = {};
    notifications_state.notification_history_close_pending = false;
    notifications_state.notification_view = {};
    notifications_state.notification_modal = false;
    notifications_state.notification_project_modal = false;
    notifications_state.notification_escape_captured = false;
    const auto allocator = nk_sdl_allocator();
    notifications_state.notification_context_initialized = nk_init(&notifications_state.notification_context, &allocator, ui_context()->style.font);
    if (notifications_state.notification_context_initialized) notifications_state.notification_context.userdata = ui_context()->userdata;
}

void frontend::shutdown_notification_context() {
    if (!notifications_state.notification_context_initialized) return;
    nk_free(&notifications_state.notification_context);
    notifications_state.notification_context_initialized = false;
}

bool frontend::notification_document_gesture_active() {
    const auto& compose = worm_ui_nuklear_compose_state();
    return notifications_state.notification_view.edit_gesture_active || worm_ui_nuklear_audio_state().offset_drag_active ||
        compose.pointer_capture.pointer_hold_active || compose.pointer_capture.note_paint_pointer_active ||
        compose.bmson_input.bmson_razor_pointer_active || compose.pointer_capture.semantic_layer_paint_pointer_active ||
        compose.range_selection.lane_hold_active || compose.range_selection.space_range_hold_active ||
        compose.note_move.note_move_candidate_active || compose.note_move.note_move_active ||
        compose.timing_drag.timing_stage_drag_active || compose.timing_marker.timing_marker_candidate_active ||
        compose.timing_marker.timing_marker_drag_active || compose_area_capture_active();
}

bool frontend::notification_editor_gesture_active() {
    return notification_document_gesture_active() ||
        std::ranges::any_of(ui_context()->input.mouse.buttons,
                            [](const auto& button) { return button.down; });
}

static bool notification_history_contains(struct nk_rect bounds, float x, float y) {
    return std::isfinite(x) && std::isfinite(y) &&
           wormedit::ui::is_point_in_rect({bounds.x, bounds.y, bounds.w, bounds.h}, x, y);
}

static bool notification_history_window_visible(bool overlay) {
    auto* context = overlay ? &notifications_state.notification_context : ui_context();
    return context && nk_window_find(context, "Notifications") &&
           !nk_window_is_closed(context, "Notifications") &&
           !nk_window_is_hidden(context, "Notifications");
}

static struct nk_rect notification_history_bounds(bool overlay) {
    auto* context = overlay ? &notifications_state.notification_context : ui_context();
    const auto* window = context ? nk_window_find(context, "Notifications") : nullptr;
    if (!window || nk_window_is_closed(context, "Notifications") ||
        nk_window_is_hidden(context, "Notifications"))
        return nk_rect(0, 0, 0, 0);
    return window->bounds;
}

bool frontend::notification_editor_text_owned() {
    const auto& compose = worm_ui_nuklear_compose_state();
    return (nuklear_text_entry_active() && !nk_window_is_active(ui_context(), "Notifications")) ||
        ime_composition_active() || compose.inline_timing.inline_timing_open || compose.inline_offset.inline_offset_open ||
        compose.dialogs.go_to_measure_open || compose.bookmark_ui.bookmark_rename.active ||
        (worm_ui_nuklear_bookmark_chooser_owns_input(compose.bookmark_ui.bookmark_chooser) || compose_sound_picker_owns_input(compose.sound_picker_ui.sound_picker));
}

static bool notification_external_pointer_active() {
    const auto bounds = notification_history_bounds(false);
    return std::ranges::any_of(ui_context()->input.mouse.buttons, [&](const auto& button) {
        return button.down && !notification_history_contains(bounds, button.clicked_pos.x,
                                                               button.clicked_pos.y);
    });
}

static bool notification_history_locked() {
    return notification_editor_text_owned() || notification_document_gesture_active() ||
           notification_external_pointer_active();
}

bool frontend::notification_history_focused() {
    return ui_context() && notifications_state.notification_view.history.visible && !notifications_state.notification_project_modal &&
        !notifications_state.notification_history_close_pending && notification_history_window_visible(false) &&
        nk_window_is_active(ui_context(), "Notifications") && !notification_history_locked() &&
        (nuklear_text_entry_active() || notification_history_contains(notification_history_bounds(false),
            ui_context()->input.mouse.pos.x, ui_context()->input.mouse.pos.y));
}

static void close_notification_history_windows() {
    nk_window_close(ui_context(), "Notifications");
    if (notifications_state.notification_context_initialized)
        nk_window_close(&notifications_state.notification_context, "Notifications");
}

static bool notification_owns_pointer(float x, float y) {
    if (notifications_state.notification_modal || compose_popup_owns_input()) return false;
    return wormedit::ui::nuklear::notification_pointer_owned(
        notifications_state.notification_state, x, y, notification_editor_gesture_active());
}

static bool capture_notification_key(const SDL_KeyboardEvent& event) {
    if (event.key != SDLK_ESCAPE || !frontend_event_window_matches(event.windowID))
        return false;
    if (notifications_state.notification_escape_captured) {
        if (event.type == SDL_EVENT_KEY_UP) notifications_state.notification_escape_captured = false;
        return true;
    }
    if (event.type != SDL_EVENT_KEY_DOWN || event.repeat) return false;
    if (window_focused() && notification_history_focused()) {
        notifications_state.notification_history_close_pending = true;
        close_notification_history_windows();
        notifications_state.notification_escape_captured = true;
        return true;
    }
    if (notifications_state.notification_state.count == 0) return false;
    const auto& compose = worm_ui_nuklear_compose_state();
    const auto target = wormedit::ui::nuklear::notification_escape_target(
        notifications_state.notification_view, window_focused(),
        nuklear_text_entry_active() || compose.inline_timing.inline_timing_open || compose.inline_offset.inline_offset_open ||
            compose.dialogs.go_to_measure_open || compose.bookmark_ui.bookmark_rename.active || compose.bookmark_ui.bookmark_rename.release_pending || compose_popup_owns_input() ||
            compose.layer_editor->semantic_layer_name_editor_visible || compose.layer_editor->semantic_layer_color_editor_visible,
        ime_composition_active(),
        notification_editor_gesture_active() || compose.input_queue.key_event_count != 0 ||
            compose_escape_has_selection(),
        notifications_state.notification_modal || is_new_project_wizard_open() || project_dialog_active());
    if (!target) return false;
    notifications_state.notification_state.dismiss_pending = *target;
    notifications_state.notification_escape_captured = true;
    return true;
}

static bool capture_notification_button(const SDL_MouseButtonEvent& event) {
    if (!window_focused() || (!ui_window() && !headless()) ||
        !frontend_event_window_matches(event.windowID, true) ||
        !std::isfinite(event.x) || !std::isfinite(event.y)) return false;
    const bool captured = wormedit::ui::nuklear::notification_pointer_edge(
        notifications_state.notification_state, event.x, event.y, event.button, event.down,
        !notifications_state.notification_modal && !notification_editor_gesture_active() &&
            !compose_popup_owns_input());
    if (captured) nk_input_motion(ui_context(), static_cast<int>(event.x), static_cast<int>(event.y));
    return captured;
}

bool frontend::capture_notification_event(const SDL_Event& event) {
    if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
        wormedit::ui::nuklear::notification_focus_lost(notifications_state.notification_state);
        notifications_state.notification_history_state.pointer_routes.fill(
            wormedit::ui::nuklear::notification_history_pointer_route_t::none);
        notifications_state.notification_escape_captured = false;
        return false;
    }
    if (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP)
        return capture_notification_key(event.key);
    if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP)
        return capture_notification_button(event.button);
    if (!window_focused()) return false;
    if (event.type == SDL_EVENT_MOUSE_MOTION && std::isfinite(event.motion.x) &&
        std::isfinite(event.motion.y) && notification_owns_pointer(event.motion.x, event.motion.y)) {
        nk_input_motion(ui_context(), static_cast<int>(event.motion.x), static_cast<int>(event.motion.y));
        return true;
    }
    return event.type == SDL_EVENT_MOUSE_WHEEL &&
        notification_owns_pointer(event.wheel.mouse_x, event.wheel.mouse_y);
}

static bool feed_history_event(const SDL_Event& event, bool interactive) {
    if (interactive) {
        SDL_Event copy = event;
        (void)nk_sdl_handle_event(ui_context(), &copy);
    }
    return true;
}

static bool history_pointer_capture_active() {
    using route_t = wormedit::ui::nuklear::notification_history_pointer_route_t;
    return std::ranges::any_of(notifications_state.notification_history_state.pointer_routes,
                               [](route_t route) { return route != route_t::none; });
}

static bool capture_history_button(const SDL_Event& event, bool available, bool interactive) {
    using route_t = wormedit::ui::nuklear::notification_history_pointer_route_t;
    const auto route = wormedit::ui::nuklear::notification_history_pointer_edge(
        notifications_state.notification_history_state, notification_history_bounds(!interactive),
        event.button.x, event.button.y, event.button.button, event.button.down,
        available && !notification_document_gesture_active() && !notification_external_pointer_active(),
        interactive);
    if (route == route_t::none) return false;
    return feed_history_event(event, route == route_t::interactive);
}

bool frontend::capture_notification_history_event(const SDL_Event& event) {
    const bool locked = notification_history_locked();
    const bool overlay = locked;
    const bool available = notifications_state.notification_view.history.visible && !notifications_state.notification_project_modal &&
        !notifications_state.notification_history_close_pending && window_focused() &&
        (!locked || notifications_state.notification_context_initialized) &&
        notification_history_window_visible(overlay);
    const bool interactive = available && !locked;
    if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP)
        return capture_history_button(event, available, interactive);
    if (!available) return false;
    if (event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP) {
        if (!notification_history_focused()) return false;
        queue_shortcut_key_event(&event.key);
        return feed_history_event(event, true);
    }
    if (event.type == SDL_EVENT_TEXT_INPUT && notification_history_focused())
        return feed_history_event(event, true);
    const auto bounds = notification_history_bounds(!interactive);
    if (event.type == SDL_EVENT_MOUSE_MOTION && (history_pointer_capture_active() ||
        notification_history_contains(bounds, event.motion.x, event.motion.y))) {
        if (notification_document_gesture_active() || notification_external_pointer_active()) return false;
        notifications_state.notification_history_state.pointer_owned_this_frame = true;
        return feed_history_event(event, interactive);
    }
    if (event.type == SDL_EVENT_MOUSE_WHEEL &&
        notification_history_contains(bounds, event.wheel.mouse_x, event.wheel.mouse_y) &&
        !notification_document_gesture_active() && !notification_external_pointer_active()) {
        notifications_state.notification_history_state.pointer_owned_this_frame = true;
        return feed_history_event(event, interactive);
    }
    return false;
}

bool frontend::notification_badge_visible(const wormedit::ui::notification_view_t& view) {
    return view.unread_warnings != 0 || view.unread_errors != 0;
}

nk_color frontend::notification_status_color(const wormedit::ui::notification_view_t& view) {
    using wormedit::ui::theme::UiColor;
    if (view.current_severity == wormedit::notification_severity_t::error)
        return wormedit::ui::theme::ui(UiColor::accent);
    if (view.current_severity == wormedit::notification_severity_t::warning)
        return wormedit::ui::theme::ui(UiColor::text_bright);
    return wormedit::ui::theme::ui(UiColor::text);
}

void frontend::render_notification_badge(const wormedit::ui::notification_view_t& view,
                                     wormedit::ui::notification_action_t& action) {
    char label[64]{};
    std::snprintf(label, sizeof(label), "%zu warnings · %zu errors", view.unread_warnings,
                  view.unread_errors);
    if (!view.history_available) {
        nk_label(ui_context(), label, NK_TEXT_LEFT);
        return;
    }
    const auto bounds = nk_widget_bounds(ui_context());
    const auto hovered_visible_badge = nk_widget_is_hovered(ui_context()) != 0;
    const auto clicked = wormedit::ui::chrome::button_label(ui_context(), label) != 0;
    const auto click_matches_visible_badge =
        nk_input_is_mouse_hovering_rect(&ui_context()->input, bounds) != 0 &&
        hovered_visible_badge;
    if (clicked && click_matches_visible_badge)
        action = {WORM_UI_NOTIFICATION_ACTION_OPEN_HISTORY, 0};
}

void frontend::render_notification_landing_status(const wormedit::ui::workspace_view_t& view,
                                               wormedit::ui::notification_action_t& action) {
    nk_layout_row_dynamic(ui_context(), 38, 1);
    const auto text = view.notifications.current_text.empty()
        ? view.status_text : view.notifications.current_text;
    nk_text_wrap(ui_context(), text.data(), static_cast<int>(text.size()));
    if (!notification_badge_visible(view.notifications)) return;
    nk_layout_row_dynamic(ui_context(), wormedit::ui::metrics::control_default, 1);
    render_notification_badge(view.notifications, action);
}

bool frontend::history_owns_content_input(const wormedit::ui::workspace_view_t& view) {
    if (!ui_context() || notifications_state.notification_project_modal || notification_editor_text_owned() ||
        notification_document_gesture_active() || notification_external_pointer_active()) return false;
    if (notifications_state.notification_history_state.pointer_owned_this_frame || history_pointer_capture_active()) return true;
    return view.notifications.history.visible && notification_history_contains(
        notification_history_bounds(false), ui_context()->input.mouse.pos.x, ui_context()->input.mouse.pos.y);
}

void frontend::remember_notification_frame(const wormedit::ui::workspace_view_t* view) {
    notifications_state.notification_view = view ? view->notifications : wormedit::ui::notification_view_t{};
    notifications_state.notification_project_modal = view && project_modal_active(*view);
    notifications_state.notification_modal = notifications_state.notification_project_modal || (view && view->options->visible);
}

static void render_notification_history(const wormedit::ui::notification_view_t& view,
    wormedit::ui::notification_action_t& action, int width, int height, bool project_modal) {
    if (notifications_state.notification_history_close_pending) {
        action = {WORM_UI_NOTIFICATION_ACTION_CLOSE_HISTORY, 0};
        notifications_state.notification_history_close_pending = false;
        close_notification_history_windows();
        return;
    }
    if (project_modal || !view.history.visible) return;
    const bool locked = notification_history_locked();
    if (locked && !notifications_state.notification_context_initialized) return;
    auto* context = locked ? &notifications_state.notification_context : ui_context();
    if (locked) context->style = ui_context()->style;
    wormedit::ui::nuklear::render_notification_panel(context, view.history,
        notifications_state.notification_history_state, action, width, height, !locked);
    if (action.kind == WORM_UI_NOTIFICATION_ACTION_CLOSE_HISTORY)
        close_notification_history_windows();
}

void frontend::render_notification_frame(const wormedit::ui::notification_view_t& view,
    wormedit::ui::notification_action_t& action, int width, int height, bool project_modal) {
    render_notification_history(view, action, width, height, project_modal);
    const bool valid_count = view.toasts.size() <= wormedit::ui::notification_view_t::maximum_visible_toasts;
    const wormedit::ui::notification_view_t empty;
    const auto& visible = project_modal || notifications_state.notification_modal || compose_popup_owns_input() || !valid_count
        ? empty : view;
    wormedit::ui::nuklear::render_notification_overlay(ui_context(),
        notifications_state.notification_context_initialized ? &notifications_state.notification_context : nullptr,
        visible, notifications_state.notification_state, width, height);
    wormedit::ui::nuklear::tooltip::render_deferred(
        notifications_state.notification_context_initialized ? &notifications_state.notification_context : nullptr);
    const auto pending = wormedit::ui::nuklear::notification_take_action(notifications_state.notification_state);
    if (pending.kind != WORM_UI_NOTIFICATION_ACTION_NONE &&
        action.kind == WORM_UI_NOTIFICATION_ACTION_NONE) action = pending;
}

size_t worm_ui_frontend_copy_drawn_text_for_testing(char* output, size_t capacity) {
    size_t length = 0;
    if (!headless() || !ui_context()) return 0;
    for (auto* context : {ui_context(), notifications_state.notification_context_initialized ? &notifications_state.notification_context : nullptr}) {
        if (!context) continue;
        const struct nk_command* command{};
        nk_foreach(command, context) {
            if (command->type != NK_COMMAND_TEXT) continue;
            const auto* text = reinterpret_cast<const struct nk_command_text*>(command);
            const auto count = static_cast<size_t>(text->length);
            if (output && length < capacity) {
                const auto copied = std::min(count, capacity - length);
                std::memcpy(output + length, text->string, copied);
            }
            length += count;
            if (output && length < capacity) output[length] = '\n';
            ++length;
        }
    }
    return length;
}

size_t worm_ui_frontend_copy_drawn_text_bounds_for_testing(wormedit::ui::testing_drawn_text_view_t* output,
                                                            size_t capacity) {
    size_t count = 0;
    if (!headless() || !ui_context()) return count;
    for (auto* context : {ui_context(), notifications_state.notification_context_initialized ? &notifications_state.notification_context : nullptr}) {
        if (!context) continue;
        const struct nk_command* command{};
        nk_foreach(command, context) {
            if (command->type != NK_COMMAND_TEXT) continue;
            const auto* text = reinterpret_cast<const struct nk_command_text*>(command);
            if (output && count < capacity) {
                auto& target = output[count];
                target.x = text->x;
                target.y = text->y;
                target.width = text->w;
                target.height = text->h;
                target.text.assign(text->string, static_cast<size_t>(text->length));
            }
            ++count;
        }
    }
    return count;
}

bool worm_ui_frontend_hide_notification_history_for_testing(void) {
    if (!headless() || !ui_context() || !nk_window_find(ui_context(), "Notifications")) return false;
    nk_window_show(ui_context(), "Notifications", NK_HIDDEN);
    if (notifications_state.notification_context_initialized &&
        nk_window_find(&notifications_state.notification_context, "Notifications"))
        nk_window_show(&notifications_state.notification_context, "Notifications", NK_HIDDEN);
    return true;
}

void frontend::remember_workspace_error_notifications(const notification_view_t* view, bool modal) {
    notifications_state.notification_view = view ? *view : notification_view_t{};
    notifications_state.notification_modal = modal;
    notifications_state.notification_project_modal = modal;
}

void frontend::render_workspace_error_notifications(notification_action_t& action, int width, int height, bool modal) {
    render_notification_frame(notifications_state.notification_view, action, width, height, modal);
}
