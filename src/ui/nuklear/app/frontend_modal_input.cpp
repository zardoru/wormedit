#include "ui/nuklear/app/frontend_modal_input.h"
#include "ui/nuklear/compose/compose_sounds_state.h"
#include "ui/nuklear/app/frontend_compose_input.h"
#include "ui/nuklear/app/frontend_events.h"
#include "ui/nuklear/app/frontend_file_jobs.h"
#include "ui/nuklear/app/frontend_menus.h"
#include "ui/nuklear/app/frontend_notifications.h"
#include "ui/nuklear/app/frontend_platform.h"
#include "ui/nuklear/app/frontend_project_dialogs.h"
#include "ui/nuklear/app/frontend_transport.h"
#include "ui/frontend/compose.h"
#include "ui/frontend/lane_keys.h"
#include "ui/frontend/workspace.h"
#include "ui/frontend/setup_view.h"
#include "ui/frontend/audio_slices_view.h"
#include "ui/field/rect.h"
#include "ui/nuklear/app/command_menu.h"
#include "ui/nuklear/chrome/context_menu.h"
#include "ui/nuklear/chrome/modal_input.h"
#include "ui/nuklear/compose/compose_area_menu.h"
#include "ui/nuklear/compose/compose_input_queries.h"
#include "ui/nuklear/compose/compose_inspector.h"
#include "ui/nuklear/compose/compose_note_menu.h"
#include "ui/nuklear/compose/compose_recipe_menu.h"
#include "ui/nuklear/compose/compose_snap_grid.h"
#include "ui/nuklear/compose/compose_state.h"
#include "ui/nuklear/metadata/metadata_timing_links_section.h"
#include "ui/nuklear/resources/sound_import_runtime.h"
#include "ui/nuklear/audio/audio_state.h"

#include <SDL3/SDL.h>
#include "ui/nuklear/compose/compose_bga_catalog_state.h"
#include "ui/nuklear/compose/compose_layers_state.h"

namespace frontend = wormedit::ui::nuklear::frontend;
using namespace frontend;

namespace {
struct frontend_modal_input_state_t {
    bool context_invocation_allowed{};
    worm_ui_compose_target_t target{};
    bool project_export_available{};
    wormedit::workspace_tab_t context_tab{wormedit::workspace_tab_t::metadata};
};
frontend_modal_input_state_t modal_input_state;
} // namespace

void frontend::reset_context_invocation() { modal_input_state.context_invocation_allowed = false; }
auto frontend::frame_target() -> worm_ui_compose_target_t { return modal_input_state.target; }
bool frontend::project_export_available() { return modal_input_state.project_export_available; }
auto frontend::context_tab() -> wormedit::workspace_tab_t { return modal_input_state.context_tab; }

namespace wormedit::ui::nuklear::frontend {
namespace {

constexpr auto operator|(compose_modal_route_t left, compose_modal_route_t right) -> compose_modal_route_t {
    return static_cast<compose_modal_route_t>(static_cast<std::uint32_t>(left) |
                                              static_cast<std::uint32_t>(right));
}

} // namespace
} // namespace wormedit::ui::nuklear::frontend

auto frontend::compose_modal_routes(const worm_ui_nuklear_compose_state_t& state,
                                    bool export_confirmation_required) -> compose_modal_routes_t {
    using enum compose_modal_route_t;
    constexpr auto canvas_popup = canvas | popup;
    constexpr auto inline_editor = editor | context_menu;
    const auto& dialogs = state.dialogs;
    const auto& group_menu = state.sounds->catalog.keysound_group_menu;
    struct modal_t {
        bool active;
        compose_modal_route_t routes;
    };
    const modal_t modals[] = {
        {compose_quantize_owns_input(), canvas_popup},
        {group_menu.open, canvas_popup | keys_review_menu},
        {group_menu.release_pending, canvas_popup},
        {state.sounds->catalog.keysound_group_review.open, canvas_popup | external_project | keys_review},
        {wormedit::ui::chrome::context_menu_owns_input(state.layer_editor->layers_menu), canvas_popup},
        {state.has_palette_context_menu(), canvas_popup},
        {state.bga_stack.open, canvas_popup | keys_bga_stack},
        {state.bga_stack.release_pending, canvas_popup},
        {state.bga_catalog->bga_renumber_confirmation_open || state.bga_catalog->bga_renumber_release_pending,
            canvas_popup},
        {compose_note_menu_consumed(), canvas_popup},
        {worm_ui_nuklear_bookmark_chooser_owns_input(state.bookmark_ui.bookmark_chooser),
            canvas_popup | keys_bookmark_chooser},
        {state.bookmark_ui.bookmark_rename.active || state.bookmark_ui.bookmark_rename.release_pending,
            canvas | editor | canvas_editor | keys_bookmark_rename},
        {compose_sound_picker_owns_input(state.sound_picker_ui.sound_picker), canvas_popup | keys_picker},
        {compose_area_menu_open() || compose_area_menu_consumed(), popup},
        {compose_recipe_menu_open() || compose_recipe_menu_consumed(), popup},
        {compose_note_menu_open(), popup},
        {dialogs.export_dialog_open, popup | project | keys_forward},
        // The projected confirmation locks the workspace even before its local dialog opens.
        {export_confirmation_required, project},
        {dialogs.export_confirmation_dialog.open, popup | keys_forward},
        {dialogs.compose_dialog_release_pending, popup},
        {state.layer_editor->layer_creation_context.has_value(), popup | project | keys_forward},
        // Audio export dialogs lock the workspace and receive keys. General popup gates
        // keep their previous policy for these two dialogs.
        {state.preview_audio.open, project | keys_forward},
        {state.chart_audio.open, project | keys_forward},
        {state.sounds->slots.keysound_slot_confirmation_open, popup | keys_slot_confirmation},
        {state.sounds->slots.keysound_slot_batch.open, popup | external_project | keys_slot_batch},
        {state.sounds->filters.is_popup_open() || state.sounds->filters.keysound_filter_release_pending,
            popup | keys_filter_escape},
        {state.inline_timing.inline_timing_open, inline_editor | canvas_editor},
        {state.inline_offset.inline_offset_open, inline_editor | keys_inline_offset},
        {dialogs.go_to_measure_open, inline_editor},
        {wormedit::ui::chrome::context_menu_owns_input(state.snap_grid.snap_grid_menu), keys_snap},
    };
    compose_modal_routes_t result;
    for (const auto& modal : modals) {
        if (modal.active) result.routes = result.routes | modal.routes;
    }
    return result;
}

bool frontend::compose_popup_owns_input(bool include_menu) {
    const auto& compose = worm_ui_nuklear_compose_state();
    return (include_menu && menu_owns_input()) ||
        compose_input_queries_t{compose}.has_popup_input();
}

bool frontend::capture_sound_slot_key(const SDL_KeyboardEvent& event) {
    if (!compose_modal_routes(worm_ui_nuklear_compose_state()).has(
            compose_modal_route_t::keys_slot_confirmation)) return false;
    wormedit::ui::chrome::forward_modal_key(ui_context(), event);
    return true;
}

bool frontend::capture_inline_offset_key(const SDL_KeyboardEvent& event) {
    auto& compose = worm_ui_nuklear_compose_state();
    if (!compose_modal_routes(compose).has(compose_modal_route_t::keys_inline_offset)) return false;
    compose.inline_offset.inline_offset_input_consumed = true;
    if (event.key == SDLK_ESCAPE) {
        if (event.down) compose.inline_offset.inline_offset_cancel_pending = true;
        return true;
    }
    wormedit::ui::chrome::forward_modal_key(ui_context(), event);
    return true;
}

static void capture_keysound_group_review_key(const SDL_KeyboardEvent& event) {
    auto& review = worm_ui_nuklear_compose_state().sounds->catalog.keysound_group_review;
    auto& compose = worm_ui_nuklear_compose_state();
    if (event.down && !event.repeat && event.key == SDLK_ESCAPE) {
        review.open = false;
        compose.sounds->catalog.keysound_group_menu.release_pending = true;
    } else {
        wormedit::ui::chrome::forward_modal_key(ui_context(), event);
    }
}

static void capture_bookmark_editor_key(const SDL_KeyboardEvent& event, bool chooser) {
    auto& compose = worm_ui_nuklear_compose_state();
    wormedit::ui::chrome::forward_modal_key(ui_context(), event);
    if (event.down && !event.repeat && event.key == SDLK_ESCAPE) {
        if (chooser) worm_ui_nuklear_bookmark_chooser_cancel(ui_context(), compose.bookmark_ui.bookmark_chooser);
        else cancel_compose_bookmark_rename(compose.bookmark_ui.bookmark_rename);
    }
}

static void capture_sound_picker_key(const SDL_KeyboardEvent& event) {
    // Enter commits IME composition before it can confirm a sound.
    if (ime_composition_active() && event.down &&
        (event.key == SDLK_RETURN || event.key == SDLK_KP_ENTER)) return;
    wormedit::ui::chrome::forward_modal_key(ui_context(), event);
    if (event.down && !event.repeat && event.key == SDLK_ESCAPE)
        cancel_compose_sound_picker(worm_ui_nuklear_compose_state().sound_picker_ui.sound_picker);
}

bool frontend::capture_compose_modal_key(const SDL_KeyboardEvent& event) {
    using enum compose_modal_route_t;
    const auto routes = compose_modal_routes(worm_ui_nuklear_compose_state());
    if (routes.has(keys_forward)) {
        if (!ime_composition_active() || !event.down ||
            (event.key != SDLK_RETURN && event.key != SDLK_KP_ENTER))
            wormedit::ui::chrome::forward_modal_key(ui_context(), event);
        return true;
    }
    if (routes.has(keys_snap)) {
        wormedit::ui::chrome::forward_modal_key(ui_context(), event);
        return true;
    }
    if (routes.has(keys_picker)) {
        capture_sound_picker_key(event);
        return true;
    }
    const bool chooser = routes.has(keys_bookmark_chooser);
    if (chooser || routes.has(keys_bookmark_rename)) {
        capture_bookmark_editor_key(event, chooser);
        return true;
    }
    const bool escape_menu = menu_owns_input() || routes.has(keys_filter_escape);
    if ((escape_menu && event.key == SDLK_ESCAPE) ||
        routes.has(keys_bga_stack) || routes.has(keys_review_menu)) {
        wormedit::ui::chrome::forward_modal_key(ui_context(), event);
        return true;
    }
    if (!routes.has(keys_review)) return false;
    capture_keysound_group_review_key(event);
    return true;
}

bool frontend::capture_sound_slot_batch_key(const SDL_KeyboardEvent& event) {
    auto& compose = worm_ui_nuklear_compose_state();
    if (!compose_modal_routes(compose).has(compose_modal_route_t::keys_slot_batch)) return false;
    if (event.down && !event.repeat && event.key == SDLK_ESCAPE)
        worm_ui_sound_slot_batch_cancel(compose.sounds->slots.keysound_slot_batch);
    else
        wormedit::ui::chrome::forward_modal_key(ui_context(), event);
    return true;
}

static auto context_key(SDL_Keycode key) -> wormedit::ui::chrome::ContextMenuKey {
    using Key = wormedit::ui::chrome::ContextMenuKey;
    switch (key) {
    case SDLK_UP: return Key::up;
    case SDLK_DOWN: return Key::down;
    case SDLK_HOME: return Key::home;
    case SDLK_END: return Key::end;
    case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE: return Key::activate;
    case SDLK_ESCAPE: return Key::escape;
    case SDLK_LEFT: return Key::left;
    case SDLK_RIGHT: return Key::right;
    default: return Key::none;
    }
}

bool frontend::command_menu_dialog_blocked() {
    const auto& compose = worm_ui_nuklear_compose_state();
    return is_new_project_wizard_open() || has_help_dialog() ||
        menu_owns_input() ||
        compose_input_queries_t{compose}.is_editor_modal_blocked() ||
        notification_document_gesture_active() ||
        (!command_menu_owns_input() && notification_editor_gesture_active());
}

bool frontend::context_invocation_blocked() {
    const auto& compose = worm_ui_nuklear_compose_state();
    return !modal_input_state.context_invocation_allowed || !window_focused() || nuklear_text_entry_active() || ime_composition_active() ||
        notification_modal() || is_new_project_wizard_open() || project_dialog_active() ||
        has_help_dialog() || menu_owns_input() ||
        compose_input_queries_t{compose}.is_context_invocation_blocked() ||
        notification_editor_gesture_active();
}

bool frontend::capture_context_menu_key(const SDL_KeyboardEvent& event) {
    namespace chrome = wormedit::ui::chrome;
    if (!frontend_event_window_matches(event.windowID) || !window_focused()) return false;
    const auto down = event.type == SDL_EVENT_KEY_DOWN;
    if (chrome::context_menu_capture_key(context_key(event.key), event.scancode, down, event.repeat))
        return true;
    const auto modifiers = event.mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI | SDL_KMOD_SHIFT);
    const bool invocation = (event.key == SDLK_APPLICATION && modifiers == 0) ||
                            (event.key == SDLK_F10 && (modifiers & SDL_KMOD_SHIFT) != 0 &&
                             (modifiers & ~SDL_KMOD_SHIFT) == 0);
    if (!invocation) return false;
    if (!down || event.repeat || context_invocation_blocked()) return true;
    auto target = chrome::KeyboardContextTarget::charts;
    if (compose_area_shortcuts_active()) {
        target = chrome::context_menu_focused_target();
        if (worm_ui_nuklear_compose_state().input_queue.keyboard_focus ||
            (target != chrome::KeyboardContextTarget::sounds && target != chrome::KeyboardContextTarget::layers))
            target = chrome::KeyboardContextTarget::compose;
    } else if (modal_input_state.context_tab == wormedit::workspace_tab_t::audio_slices)
        target = chrome::KeyboardContextTarget::sounds;
    chrome::context_menu_request_open(target);
    (void)chrome::context_menu_capture_key(chrome::ContextMenuKey::none, event.scancode, true, false);
    return true;
}

bool frontend::modeless_window_owns_pointer(const char* name, struct nk_rect fallback) {
    if (!ui_context()) return false;
    const auto* window = nk_window_find(ui_context(), name);
    const auto bounds = window ? window->bounds : fallback;
    if (nk_input_is_mouse_hovering_rect(&ui_context()->input, bounds)) return true;
    for (const auto& button : ui_context()->input.mouse.buttons) {
        if ((button.down || button.clicked) &&
            wormedit::ui::is_point_in_rect({bounds.x, bounds.y, bounds.w, bounds.h},
                button.clicked_pos.x, button.clicked_pos.y, wormedit::ui::rect_edges_t::inclusive))
            return true;
    }
    return false;
}

static bool modeless_timing_owns_pointer(const wormedit::ui::workspace_view_t& view) {
    return (view.timing_settings_visible && modeless_window_owns_pointer(
                "Timing Settings", nk_rect(340, 120, 420, 430))) ||
           (view.tap_timing.visible && modeless_window_owns_pointer(
                "Tap timing", nk_rect(300, 110, 470, 530)));
}

bool frontend::options_owns_content_input(const wormedit::ui::workspace_view_t& view) {
    if (view.close_confirmation.visible) return true;
    if (menu_owns_input()) return true;
    if (history_owns_content_input(view)) return true;
    if (modeless_timing_owns_pointer(view) || file_jobs_own_pointer(view.file_jobs)) return true;
    const auto& compose = worm_ui_nuklear_compose_state();
    const bool text_active = nuklear_text_entry_active() || ime_composition_active() ||
                             compose.inline_timing.inline_timing_open || compose.dialogs.go_to_measure_open ||
                             compose_popup_owns_input();
    if (notifications_occlude_content(text_active)) return true;
    if (!view.is_options_open() || !ui_context()) return false;
    const auto* window = nk_window_find(ui_context(), "Options");
    const auto bounds = window ? window->bounds : nk_rect(180, 110, 800, 450);
    if (nk_input_is_mouse_hovering_rect(&ui_context()->input, bounds)) return true;
    for (const auto& button : ui_context()->input.mouse.buttons) {
        if (button.down && wormedit::ui::is_point_in_rect({bounds.x, bounds.y, bounds.w, bounds.h},
                button.clicked_pos.x, button.clicked_pos.y, wormedit::ui::rect_edges_t::inclusive)) return true;
    }
    return nk_window_is_active(ui_context(), "Options") && nuklear_text_entry_active();
}

static bool is_compose_content_input_occluded(const wormedit::ui::workspace_view_t& view) {
    return options_owns_content_input(view) || command_menu_owns_input();
}

// Runs once per frame: press ownership must be tracked even while another owner occludes Compose.
bool frontend::is_compose_input_occluded_this_frame(const wormedit::ui::workspace_view_t& view) {
    const bool preview_owns_press = update_player_preview_press_ownership(ui_context()->input.mouse);
    return is_compose_content_input_occluded(view) || preview_owns_press;
}

bool frontend::audio_content_interactive(const wormedit::ui::workspace_view_t& view) {
    return window_focused() && !view.is_options_open() && !options_owns_content_input(view) &&
        !project_modal_active(view) && !project_dialog_active() && !notification_modal() &&
        !is_menu_open();
}

bool frontend::external_project_modal_active(const wormedit::ui::workspace_view_t& view) {
    return (view.lane_keys && view.lane_keys->visible) || view.file_jobs.opening.active || has_help_dialog() || view.close_confirmation.visible || view.chart_import.visible ||
           is_new_project_wizard_open() ||
           worm_ui_nuklear_sound_import_active() ||
           compose_modal_routes(worm_ui_nuklear_compose_state()).has(compose_modal_route_t::external_project) ||
           !view.pending_bms_encoding_path.empty() || !view.updates.first_run_step.empty() ||
           metadata_timing_links_own_input();
}

bool frontend::project_modal_active(const wormedit::ui::workspace_view_t& view) {
    return external_project_modal_active(view) ||
        compose_modal_routes(worm_ui_nuklear_compose_state(), view.compose.export_confirmation_required)
            .has(compose_modal_route_t::project);
}

void frontend::remember_context_menu_scope(const wormedit::ui::workspace_view_t* view) {
    namespace chrome = wormedit::ui::chrome;
    auto& compose = worm_ui_nuklear_compose_state();
    const auto& catalog = compose.sounds->catalog;
    if (!view || catalog.keysound_slots_project != view->project_id.value ||
        catalog.keysound_slots_chart != view->selected_chart_id.value)
        compose.clear_sound_slot_cursor();
    const auto target = view
        ? worm_ui_compose_target_t{view->project_id.value, view->compose.chart_id.value, view->document_revision}
        : worm_ui_compose_target_t{};
    const auto tab = view ? view->active_tab : wormedit::workspace_tab_t::metadata;
    const auto& previous = modal_input_state.target;
    const bool changed = target.project != previous.project || target.chart != previous.chart ||
        tab != modal_input_state.context_tab;
    const bool content = view && ((tab == wormedit::workspace_tab_t::setup && view->setup->visible) ||
        (tab == wormedit::workspace_tab_t::audio_slices && view->audio_slices->visible) ||
        (tab == wormedit::workspace_tab_t::compose && view->compose.visible && !is_compose_input_occluded(view->compose)));
    modal_input_state.context_invocation_allowed = content && view->project_loaded && window_focused() &&
        !view->is_options_open() && !project_modal_active(*view) &&
        !menu_owns_input();
    if (changed || !modal_input_state.context_invocation_allowed) chrome::context_menu_close_active_keyboard();
    if (changed || !view || !view->audio_slices->visible) {
        worm_ui_nuklear_audio_state().sound_list_focused = false;
        worm_ui_nuklear_audio_state().sound_list_valid = false;
        worm_ui_nuklear_audio_state().import_drop_valid = false;
        worm_ui_nuklear_audio_state().list_move_pending = 0;
        worm_ui_nuklear_audio_state().list_audition_pending = false;
        worm_ui_nuklear_audio_state().waveform_pan_active = false;
    }
    modal_input_state.target = target;
    modal_input_state.project_export_available = view && view->project_loaded && !view->is_options_open() &&
        !project_modal_active(*view);
    modal_input_state.context_tab = tab;
}

bool worm_ui_frontend_open_command_menu(void) {
    if (!ui_context() || !window_focused() || nuklear_text_entry_active() ||
        ime_composition_active() || notification_modal() || project_dialog_active() ||
        command_menu_dialog_blocked() ||
        wormedit::ui::chrome::context_menu_keyboard_owned()) return false;
    return open_command_menu();
}
