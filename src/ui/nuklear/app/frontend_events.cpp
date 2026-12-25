#include "ui/nuklear/compose/compose_input_panel.h"
#include "ui/nuklear/app/frontend_events.h"
#include "ui/nuklear/app/frontend_menus.h"
#include "ui/nuklear/app/frontend_modal_input.h"
#include "ui/nuklear/app/frontend_notifications.h"
#include "ui/nuklear/app/frontend_platform.h"
#include "ui/nuklear/app/frontend_project_dialogs.h"
#include "ui/nuklear/app/frontend_transport.h"
#include "common/browser_wheel.h"
#include "ui/frontend/actions.h"
#include "ui/frontend/common.h"
#include "ui/frontend/lane_keys.h"
#include "ui/frontend/runtime.h"
#include "ui/frontend/compose.h"
#include "ui/frontend/workspace.h"
#include "ui/frontend/options_view.h"
#include "ui/field/rect.h"
#include "ui/nuklear/app/sdl_backend.h"
#include "ui/nuklear/app/command_menu.h"
#include "ui/nuklear/audio/audio_panel.h"
#include "ui/nuklear/audio/audio_state.h"
#include "ui/nuklear/audio/tap_timing_panel.h"
#include "ui/nuklear/chrome/modal_input.h"
#include "ui/nuklear/chrome/resize_cursor.h"
#include "ui/nuklear/chrome/text_input.h"
#include "ui/nuklear/compose/compose_area_menu.h"
#include "ui/nuklear/compose/compose_gesture_registry.h"
#include "ui/nuklear/compose/compose_input_queries.h"
#include "ui/nuklear/compose/compose_inspector.h"
#include "ui/nuklear/compose/compose_note_menu.h"
#include "ui/nuklear/compose/compose_panel.h"
#include "ui/nuklear/compose/compose_state.h"
#include "ui/nuklear/metadata/metadata_state.h"
#include "ui/nuklear/preferences/options_window.h"
#include "ui/nuklear/project/setup_panel.h"
#include "ui/nuklear/resources/sound_import_runtime.h"

#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <utility>
#include <vector>
#include "ui/nuklear/compose/compose_bga_catalog_state.h"
#include "ui/nuklear/compose/compose_layers_state.h"

namespace frontend = wormedit::ui::nuklear::frontend;
using namespace frontend;
using wormedit::ui::shortcut_event_t;
using wormedit::ui::shortcut_event_admission_limit;

namespace {
struct options_keyboard_capture_t {
    enum class escape_route_t { none, dialog, shortcut };
    bool shortcut_capturing{};
    escape_route_t escape_route{};
    auto operator==(const options_keyboard_capture_t&) const -> bool = default;
};

struct frontend_events_state_t {
    options_keyboard_capture_t options_keyboard{};
    // Characters with physical keys that vary by keyboard layout.
    std::array<char, 8> compose_text_hotkeys{};
    std::size_t compose_text_hotkey_count{};
    std::array<worm_ui_nuklear_pointer_click_t, 16> double_clicks{};
    size_t double_click_count{};
    uint64_t last_sequence{};
    std::uint64_t smooth_wheel_until_ms{};
    bool window_focused{true};
    std::array<shortcut_event_t, shortcut_event_admission_limit> shortcut_events{};
    size_t shortcut_event_count{};
    bool tap_timing_visible{};
    bool tap_key_captured{};
    bool shortcut_events_overflowed{};
    bool ime_composition_active{};
    bool compose_inline_playback_active{};
    bool chart_playing{};
    // Esc deselects before it dismisses a toast.
    bool compose_escape_has_selection{};
    bool compose_area_shortcuts_active{};
};
frontend_events_state_t events_state;
} // namespace

void frontend::discard_compose_text_hotkeys() { events_state.compose_text_hotkey_count = 0; }
auto frontend::double_clicks() -> std::span<const worm_ui_nuklear_pointer_click_t> {
    return {events_state.double_clicks.data(), events_state.double_click_count};
}
auto frontend::shortcut_event_count() -> std::size_t { return events_state.shortcut_event_count; }
bool frontend::window_focused() { return events_state.window_focused; }
void frontend::set_tap_timing_visible(bool active) { events_state.tap_timing_visible = active; }
bool frontend::ime_composition_active() { return events_state.ime_composition_active; }
bool frontend::compose_escape_has_selection() { return events_state.compose_escape_has_selection; }
void frontend::set_compose_area_shortcuts_active(bool active) { events_state.compose_area_shortcuts_active = active; }
bool frontend::compose_area_shortcuts_active() { return events_state.compose_area_shortcuts_active; }

// Ctrl+A with the pointer over the Sounds or BGA dock list selects the rows shown there instead
// of the chart's notes. An empty list selects nothing and still consumes the key.
static bool select_all_in_hovered_dock_list(const SDL_KeyboardEvent& event) {
    constexpr auto others = SDL_KMOD_SHIFT | SDL_KMOD_ALT | SDL_KMOD_GUI;
    if (!ui_context() || event.scancode != SDL_SCANCODE_A || (event.mod & SDL_KMOD_CTRL) == 0 ||
        (event.mod & others) != 0 || nuklear_text_entry_active() ||
        !events_state.compose_area_shortcuts_active) return false;
    auto& state = worm_ui_nuklear_compose_state();
    const auto x = ui_context()->input.mouse.pos.x;
    const auto y = ui_context()->input.mouse.pos.y;
    if (worm_ui_nuklear_select_sounds_at(x, y)) return true;
    const auto in_bga = state.bga_catalog->bga_list_valid && wormedit::ui::is_point_in_rect({state.bga_catalog->bga_list_x, state.bga_catalog->bga_list_y,
            state.bga_catalog->bga_list_width, state.bga_catalog->bga_list_height}, x, y);
    if (!in_bga) return false;
    worm_ui_keysound_select_all(state.bga_catalog->bga_selection, state.bga_catalog->bga_shown);
    return true;
}

void frontend::queue_shortcut_key_event(const SDL_KeyboardEvent* event, bool tap_capture,
                                     uint64_t sequence) {
    if (!event || (!ui_window() && !headless()) || !events_state.window_focused ||
        event->type != SDL_EVENT_KEY_DOWN || !event->down ||
        !frontend_event_window_matches(event->windowID) || events_state.shortcut_events_overflowed) {
        return;
    }

    if (worm_ui_nuklear_setup_popup_owns_input()) return;
    if (!tap_capture && select_all_in_hovered_dock_list(*event)) return;
    const auto transport_escape = worm_ui_nuklear_compose_state().range_selection.space_range_latched &&
        events_state.compose_inline_playback_active;
    if (!tap_capture && event->key == SDLK_ESCAPE &&
        context_tab() == wormedit::workspace_tab_t::compose && has_compose_gesture_capture() &&
        (!transport_escape || event->repeat)) return;

    if (!tap_capture && compose_area_consumes_shortcut({events_state.compose_area_shortcuts_active, events_state.window_focused,
        project_dialog_active() || is_new_project_wizard_open(),
        nuklear_text_entry_active(), compose_area_capture_active(),
        compose_area_band_visible() && worm_ui_nuklear_compose_state().input_queue.keyboard_focus &&
            !transport_escape,
        event->key == SDLK_ESCAPE})) return;

    // SDL documents the usage-page-0x07 scancodes as the USB Keyboard/Keypad
    // usages used by command_registry. Exclude unknown, modifier usages, and
    // SDL's non-keyboard scancode pages instead of interpreting keycode text.
    const auto hid_usage = static_cast<uint16_t>(event->scancode);
    if (hid_usage < 0x04 || hid_usage > 0xdf) {
        return;
    }

    // These modifiers do not have a corresponding command-registry bit. Drop
    // AltGr/Level5 input rather than accidentally turning it into an unmodified
    // shortcut on layouts where SDL reports it separately from right Alt.
    if ((event->mod & (SDL_KMOD_MODE | SDL_KMOD_LEVEL5)) != 0) {
        return;
    }

    if (events_state.shortcut_event_count == events_state.shortcut_events.size()) {
        events_state.shortcut_event_count = 0;
        events_state.shortcut_events_overflowed = true;
        return;
    }

    wormedit::shortcut_modifiers_t modifiers{};
    if ((event->mod & SDL_KMOD_SHIFT) != 0) {
        modifiers = modifiers | wormedit::shortcut_modifier_t::shift;
    }
    if ((event->mod & SDL_KMOD_CTRL) != 0) {
        modifiers = modifiers | wormedit::shortcut_modifier_t::control;
    }
    if ((event->mod & SDL_KMOD_ALT) != 0) {
        modifiers = modifiers | wormedit::shortcut_modifier_t::alt;
    }
    if ((event->mod & SDL_KMOD_GUI) != 0) {
        modifiers = modifiers | wormedit::shortcut_modifier_t::meta;
    }

    events_state.shortcut_events[events_state.shortcut_event_count++] = {
        .hid_usage = static_cast<wormedit::shortcut_key_t>(hid_usage),
        .modifiers = modifiers,
        .repeat = event->repeat,
        .timestamp_ns = event->timestamp,
        .tap_timing_space = tap_capture && event->scancode == SDL_SCANCODE_SPACE,
        .sequence = sequence,
    };
}

bool frontend::nuklear_text_entry_active(void) {
    if (worm_ui_nuklear_compose_state().inline_offset.bgm_column_count_edit.input_owned) {
        return true;
    }
    return wormedit::ui::chrome::has_active_text_edit(ui_context());
}

// A press (or auto-repeat) Compose claimed as lane input belongs to the lane, not to a command
// shortcut on the same key.
static void drop_lane_key_presses(std::vector<wormedit::ui::shortcut_event_t>& events) {
    auto& lane_keys = worm_ui_nuklear_compose_state().keyboard_navigation.lane_keys;
    std::erase_if(events, [&](const auto& event) { return lane_keys.is_claimed(event.sequence); });
    lane_keys.end_frame();
}

// A dialog keeps every shortcut from the document behind it. Lane keys is the exception: it reads
// the frame's shortcuts itself to capture the key being assigned.
static bool dialog_blocks_shortcuts(const wormedit::ui::workspace_view_t* view) {
    if (!view) return has_help_dialog() || is_new_project_wizard_open();
    if (view->lane_keys && view->lane_keys->visible) return false;
    return external_project_modal_active(*view) || has_bms_encoding_dialog() ||
        worm_ui_nuklear_setup_popup_owns_input();
}

void frontend::expose_shortcut_input(wormedit::ui::workspace_action_t* action,
                                     const wormedit::ui::workspace_view_t* view, bool compose_lane_focused,
                                     uint64_t focused_lane_id) {
    if (!action) {
        worm_ui_nuklear_compose_state().keyboard_navigation.lane_keys.end_frame();
        return;
    }
    action->input.shortcuts.events.resize(dialog_blocks_shortcuts(view) ? 0 : events_state.shortcut_event_count);
    for (size_t index = 0; index < action->input.shortcuts.events.size(); ++index) {
        action->input.shortcuts.events[index] = events_state.shortcut_events[index];
    }
    drop_lane_key_presses(action->input.shortcuts.events);
    action->input.shortcuts.overflowed = events_state.shortcut_events_overflowed;
    action->input.shortcuts.window_focused = events_state.window_focused;
    action->input.shortcuts.notification_history_focused = notification_history_focused();
    auto& compose_state = worm_ui_nuklear_compose_state();
    action->input.shortcuts.text_entry_active = command_menu_owns_input() || nuklear_text_entry_active() ||
                                         compose_state.inline_timing.inline_timing_input_consumed ||
                                         compose_state.inline_offset.inline_offset_input_consumed ||
                                         compose_state.layer_editor->layers_menu_input_consumed ||
                                         compose_note_menu_consumed() || compose_quantize_owns_input() ||
                                         compose_state.has_palette_context_menu();
    compose_state.inline_timing.inline_timing_input_consumed = false;
    compose_state.inline_offset.inline_offset_input_consumed = false;
    compose_state.layer_editor->layers_menu_input_consumed = false;
    action->input.shortcuts.ime_composition_active = events_state.ime_composition_active;
    action->input.shortcuts.compose_lane_focused = compose_lane_focused && events_state.window_focused;
    action->input.shortcuts.focused_lane_id.value = action->input.shortcuts.compose_lane_focused ? focused_lane_id : 0;

    events_state.shortcut_event_count = 0;
    events_state.shortcut_events_overflowed = false;
}

static void queue_compose_text_hotkeys(const char* text) {
    if (!text || !events_state.compose_area_shortcuts_active || !events_state.window_focused ||
        notification_editor_text_owned())
        return;
    for (const char* character = text; *character != '\0'; ++character) {
        if (std::strchr("+-[]{}", *character) == nullptr ||
            events_state.compose_text_hotkey_count == events_state.compose_text_hotkeys.size())
            continue;
        events_state.compose_text_hotkeys[events_state.compose_text_hotkey_count++] = *character;
    }
}

// Turns the first queued hotkey into a Compose action; the rest are dropped.
void frontend::consume_compose_text_hotkeys(wormedit::ui::workspace_action_t& action) {
    const auto count = std::exchange(events_state.compose_text_hotkey_count, std::size_t{});
    if (count == 0 || action.compose.kind != WORM_UI_COMPOSE_ACTION_NONE ||
        worm_ui_nuklear_compose_state().inline_offset.bgm_column_count_edit.input_owned ||
        worm_ui_nuklear_compose_state().layer_editor->layers_menu_input_consumed || compose_note_menu_consumed() || compose_quantize_owns_input() ||
        worm_ui_nuklear_compose_state().has_palette_context_menu() || nuklear_text_entry_active())
        return;
    switch (events_state.compose_text_hotkeys[0]) {
    case '+': action.compose.kind = WORM_UI_COMPOSE_ACTION_ZOOM_IN; break;
    case '-': action.compose.kind = WORM_UI_COMPOSE_ACTION_ZOOM_OUT; break;
    case '[':
    case '{': action.compose.kind = WORM_UI_COMPOSE_ACTION_RATE_SLOWER; break;
    case ']':
    case '}': action.compose.kind = WORM_UI_COMPOSE_ACTION_RATE_FASTER; break;
    default: break;
    }
}

static void queue_compose_wheel_event(const SDL_MouseWheelEvent* event) {
    if (event && take_player_preview_wheel(event)) return;
    if (!event || !events_state.window_focused || (!ui_window() && !headless()) ||
        !frontend_event_window_matches(event->windowID, true) ||
        !std::isfinite(event->x) || !std::isfinite(event->y) || !std::isfinite(event->mouse_x) ||
        !std::isfinite(event->mouse_y)) {
        return;
    }
    const auto wheel = worm_ui_nuklear_normalize_compose_wheel(event->x, event->y,
        event->mouse_x, event->mouse_y, static_cast<std::uint16_t>(SDL_GetModState()),
        event->direction == SDL_MOUSEWHEEL_FLIPPED);
    if (!wheel) return;
    auto coarse = wheel->coarse_steps;
    if constexpr (worm_ui_nuklear_wheel_smooth_below_one_unit) {
        // A strong flick can emit an event of a full unit or more between smooth ones. Once a
        // gesture has established smooth scrolling, its next events stay smooth until it goes quiet.
        constexpr std::uint64_t smooth_gesture_hold_ms = 250;
        const auto now_ms = SDL_GetTicks();
        // The page knows whether this came from a trackpad or a notched wheel and says so in `which`;
        // that wins over magnitude.
        const auto hint = event->which == wormedit::platform::browser_wheel_trackpad ? 1
                        : event->which == wormedit::platform::browser_wheel_notch ? 2 : 0;
        if (hint == 1 || (hint == 0 && (!coarse || now_ms < events_state.smooth_wheel_until_ms))) {
            coarse = false;
            events_state.smooth_wheel_until_ms = now_ms + smooth_gesture_hold_ms;
        } else if (hint == 2) {
            coarse = true;
            events_state.smooth_wheel_until_ms = 0;
        }
    }
    worm_ui_nuklear_queue_compose_wheel(wheel->delta_x, wheel->delta_y,
        wheel->mouse_x, wheel->mouse_y, wheel->modifiers, coarse);
}

void worm_ui_frontend_begin_input(void) {
    worm_ui_nuklear_compose_state().stem_lanes.stem_lane_resize_cursor_requested = false;
    wormedit::ui::nuklear::resize_cursor_request() = wormedit::ui::nuklear::resize_cursor_t::none;
    if (ui_context()) {
        // Before this frame's input is converted, so a resize refits the scale consistently.
        fit_interface_scale();
        nk_sdl_begin_frame(ui_context());
        nk_input_begin(ui_context());
        begin_notification_input();
        events_state.shortcut_event_count = 0;
        events_state.shortcut_events_overflowed = false;
        events_state.double_click_count = 0;
    }
}

static bool capture_tap_timing_key(const SDL_KeyboardEvent& event) {
    if (event.scancode != SDL_SCANCODE_T) return false;
    bool& captured = events_state.tap_key_captured;
    if (event.type == SDL_EVENT_KEY_UP) {
        const bool consumed = captured;
        captured = false;
        return consumed;
    }
    if (event.repeat) return captured;
    if (!events_state.tap_timing_visible || !events_state.window_focused || (!ui_window() && !headless()) ||
        !frontend_event_window_matches(event.windowID) || project_dialog_active() ||
        is_new_project_wizard_open() || events_state.ime_composition_active ||
        nuklear_text_entry_active()) return false;
    const auto modifiers = SDL_KMOD_SHIFT | SDL_KMOD_CTRL | SDL_KMOD_ALT |
                           SDL_KMOD_GUI | SDL_KMOD_MODE | SDL_KMOD_LEVEL5;
    if ((event.mod & modifiers) != 0) return false;
    captured = true;
    if (!event.repeat) queue_shortcut_key_event(&event, true);
    return true;
}

static bool capture_audio_list_key(const SDL_KeyboardEvent& event) {
    if (!frontend_event_window_matches(event.windowID) || !events_state.window_focused ||
        context_tab() != wormedit::workspace_tab_t::audio_slices ||
        notification_modal() || project_dialog_active() || command_menu_dialog_blocked() ||
        nuklear_text_entry_active() || events_state.ime_composition_active ||
        (event.mod & (SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI | SDL_KMOD_SHIFT))) return false;
    const auto direction = event.key == SDLK_UP ? -1 : event.key == SDLK_DOWN ? 1 : 0;
    const auto audition = event.key == SDLK_SPACE;
    if (!direction && !audition) return false;
    // Space stops the chart when it plays, and taps the tempo while that tool is open.
    if (audition && !events_state.chart_playing && !events_state.tap_timing_visible &&
        worm_ui_nuklear_audio_play_pause_key(event.down && !event.repeat)) return true;
    if (!event.down) return worm_ui_nuklear_audio_state().sound_list_focused;
    return worm_ui_nuklear_audio_list_key_command(direction, audition && !event.repeat);
}

static bool capture_options_escape(const SDL_KeyboardEvent& event) {
    if (event.key != SDLK_ESCAPE || !frontend_event_window_matches(event.windowID)) return false;
    using route_t = options_keyboard_capture_t::escape_route_t;
    const bool options_active = notification_modal() && !notification_project_modal();
    auto& capture = events_state.options_keyboard;
    if (!options_active && capture.escape_route == route_t::none) return false;
    const bool started = event.down && capture.escape_route == route_t::none;
    if (started) capture.escape_route = capture.shortcut_capturing ? route_t::shortcut : route_t::dialog;
    if (capture.escape_route == route_t::shortcut) {
        if (started) queue_shortcut_key_event(&event);
    } else if (options_active && !event.repeat)
        wormedit::ui::chrome::forward_modal_key(ui_context(), event);
    if (!event.down) capture.escape_route = route_t::none;
    return true;
}

static void queue_uncaptured_keyboard_event(const SDL_KeyboardEvent& event) {
    const bool down = event.type == SDL_EVENT_KEY_DOWN;
    if (down && !event.repeat && event.key == SDLK_ESCAPE)
        worm_ui_nuklear_audio_state().offset_escape_pending = true;
    const auto sequence = down ? ++events_state.last_sequence : 0;
    if (down) worm_ui_nuklear_queue_compose_key(static_cast<std::uint32_t>(event.key),
                                              static_cast<std::uint32_t>(event.scancode),
                                              static_cast<std::uint16_t>(event.mod), down,
                                              event.repeat, sequence);
    const bool tab_horizontal = worm_ui_nuklear_compose_state().keyboard_navigation.raw_tab_down &&
        (event.key == SDLK_LEFT || event.key == SDLK_RIGHT);
    if (!tab_horizontal) queue_shortcut_key_event(&event, false, sequence);
}

static bool handle_frontend_keyboard_event(const SDL_KeyboardEvent& event) {
    if (capture_options_escape(event)) return true;
    if (frontend_event_window_matches(event.windowID) &&
        capture_command_menu_key(ui_context(), event, events_state.ime_composition_active)) return true;
    if (capture_context_menu_key(event)) return true;
    if (has_help_dialog()) {
        wormedit::ui::chrome::forward_modal_key(ui_context(), event);
        return true;
    }
    if (capture_compose_modal_key(event)) return true;
    if (capture_sound_slot_batch_key(event)) return true;
    if (worm_ui_nuklear_sound_import_active()) {
        if (event.down && !event.repeat && event.key == SDLK_ESCAPE)
            worm_ui_nuklear_reset_sound_import();
        else {
            wormedit::ui::chrome::forward_modal_key(ui_context(), event);
        }
        return true;
    }
    if (capture_audio_list_key(event)) return true;
    if (capture_sound_slot_key(event)) return true;
    if (capture_inline_offset_key(event)) return true;
    if (capture_tap_timing_key(event)) return true;
    queue_uncaptured_keyboard_event(event);
    return false;
}

static bool queue_compose_pinch_event(const SDL_Event& event) {
#if SDL_VERSION_ATLEAST(3, 4, 0)
    using phase = worm_ui_nuklear_pinch_phase_t;
    if (event.type != SDL_EVENT_PINCH_BEGIN && event.type != SDL_EVENT_PINCH_UPDATE &&
        event.type != SDL_EVENT_PINCH_END) return false;
    if ((!ui_window() && !headless()) || !events_state.window_focused ||
        !frontend_event_window_matches(event.pinch.windowID, true)) {
        queue_compose_pinch_input(phase::cancel, 0.0, 0.0, 0.0);
        return true;
    }
    float x{}, y{};
    SDL_GetMouseState(&x, &y);
    x = interface_scale().logical(x);
    y = interface_scale().logical(y);
    const auto input_phase = event.type == SDL_EVENT_PINCH_BEGIN ? phase::begin :
        event.type == SDL_EVENT_PINCH_END ? phase::end : phase::update;
    queue_compose_pinch_input(input_phase, event.pinch.scale, x, y);
    return true;
#else
    (void)event;
    return false;
#endif
}

static void track_compose_draw_pointer(const SDL_Event& event) {
    auto& state = worm_ui_nuklear_compose_state();
    if (!events_state.window_focused || (!ui_window() && !headless())) return;
    if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN || event.type == SDL_EVENT_MOUSE_BUTTON_UP) {
        if (event.button.button != SDL_BUTTON_RIGHT ||
            !frontend_event_window_matches(event.button.windowID, true) ||
            !std::isfinite(event.button.x) || !std::isfinite(event.button.y)) return;
        state.pointer_capture.draw_right_native_down = event.button.down;
        state.pointer_capture.draw_right_current_screen_x = event.button.x;
        state.pointer_capture.draw_right_current_screen_y = event.button.y;
        if (event.button.down) {
            state.pointer_capture.draw_right_press_pending = true;
            state.pointer_capture.draw_right_release_pending = false;
            state.pointer_capture.draw_right_dragged = false;
            state.pointer_capture.draw_right_screen_x = event.button.x;
            state.pointer_capture.draw_right_screen_y = event.button.y;
        } else {
            state.pointer_capture.draw_right_release_pending = true;
        }
    } else if (event.type == SDL_EVENT_MOUSE_MOTION && state.pointer_capture.draw_right_native_down &&
        frontend_event_window_matches(event.motion.windowID, true)) {
        state.pointer_capture.draw_right_current_screen_x = event.motion.x;
        state.pointer_capture.draw_right_current_screen_y = event.motion.y;
        state.pointer_capture.draw_right_dragged = state.pointer_capture.draw_right_dragged ||
            std::hypot(event.motion.x - state.pointer_capture.draw_right_screen_x,
                       event.motion.y - state.pointer_capture.draw_right_screen_y) >= 3.0;
    }
}

static bool handle_frontend_text_input(const SDL_Event& event) {
    if (capture_command_menu_text(ui_context(), event)) {
        events_state.ime_composition_active = false;
        return true;
    }
    events_state.ime_composition_active = false;
    if (wormedit::ui::chrome::context_menu_keyboard_owned()) return true;
    queue_compose_text_hotkeys(event.text.text);
    if (context_tab() == wormedit::workspace_tab_t::audio_slices && events_state.window_focused &&
        !nuklear_text_entry_active() && !notification_modal() && !project_dialog_active())
        worm_ui_nuklear_audio_zoom_text(event.text.text);
    auto copy = event;
    return nk_sdl_handle_event(ui_context(), &copy) != 0;
}

static void lose_workspace_focus() {
    events_state.window_focused = false;
    events_state.options_keyboard.escape_route = options_keyboard_capture_t::escape_route_t::none;
    cancel_command_menu();
    wormedit::ui::chrome::context_menu_cancel_keyboard();
    events_state.tap_key_captured = false;
    worm_ui_nuklear_audio_state().offset_cancel_pending = true;
    worm_ui_nuklear_compose_state().inline_offset.inline_offset_cancel_pending = true;
    events_state.shortcut_event_count = 0;
    events_state.double_click_count = 0;
    worm_ui_nuklear_compose_handle_focus_lost();
    worm_ui_nuklear_cancel_setup_drag();
    worm_ui_nuklear_cancel_options_drag();
    worm_ui_nuklear_cancel_metadata_tag_drag();
    apply_stem_resize_cursor(false);
    events_state.ime_composition_active = false;
}

static void reconcile_workspace_focus(const SDL_Event& event) {
    if (!ui_window() || headless() || SDL_GetWindowFromEvent(&event) != ui_window()) return;
    const auto input = event.type >= SDL_EVENT_KEY_DOWN && event.type <= SDL_EVENT_MOUSE_WHEEL;
    if (!input && event.type != SDL_EVENT_WINDOW_EXPOSED) return;
    const auto focused = SDL_GetKeyboardFocus() == ui_window();
    if (events_state.window_focused && !focused) lose_workspace_focus();
    else events_state.window_focused = focused;
}

static bool handle_workspace_frontend_event(const SDL_Event* event) {
    if (!ui_context() || !event) {
        return false;
    }
    reconcile_workspace_focus(*event);
    track_compose_draw_pointer(*event);
    if (queue_compose_pinch_event(*event)) return true;
    if (event->type == SDL_EVENT_WINDOW_FOCUS_LOST) {
        lose_workspace_focus();
    } else if (event->type == SDL_EVENT_WINDOW_FOCUS_GAINED) {
        events_state.window_focused = true;
    } else if (event->type == SDL_EVENT_KEY_DOWN || event->type == SDL_EVENT_KEY_UP) {
        if (handle_frontend_keyboard_event(event->key)) return true;
    } else if (event->type == SDL_EVENT_TEXT_EDITING &&
               frontend_event_window_matches(event->edit.windowID)) {
        events_state.ime_composition_active = event->edit.text && event->edit.text[0] != '\0';
    } else if (event->type == SDL_EVENT_TEXT_EDITING_CANDIDATES &&
               frontend_event_window_matches(event->edit_candidates.windowID)) {
        if (event->edit_candidates.num_candidates > 0) {
            events_state.ime_composition_active = true;
        }
    } else if (event->type == SDL_EVENT_TEXT_INPUT &&
               frontend_event_window_matches(event->text.windowID)) {
        return handle_frontend_text_input(*event);
    } else if (event->type == SDL_EVENT_MOUSE_WHEEL) {
        queue_compose_wheel_event(&event->wheel);
    } else if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN && event->button.down &&
               event->button.button == SDL_BUTTON_MIDDLE && events_state.window_focused &&
               (ui_window() || headless()) &&
               frontend_event_window_matches(event->button.windowID, true) &&
               std::isfinite(event->button.x) && std::isfinite(event->button.y)) {
        worm_ui_nuklear_queue_compose_middle_click(event->button.x, event->button.y);
    } else if (event->type == SDL_EVENT_MOUSE_BUTTON_DOWN && event->button.down &&
               event->button.button == SDL_BUTTON_LEFT && event->button.clicks >= 2 &&
               events_state.window_focused && (ui_window() || headless()) &&
               frontend_event_window_matches(event->button.windowID, true) &&
               std::isfinite(event->button.x) && std::isfinite(event->button.y) &&
               events_state.double_click_count < events_state.double_clicks.size()) {
        events_state.double_clicks[events_state.double_click_count++] = {event->button.x, event->button.y};
    }
    SDL_Event mutable_event = *event;
    return nk_sdl_handle_event(ui_context(), &mutable_event) != 0;
}

static auto logical_frontend_event(const SDL_Event& native) -> SDL_Event {
    auto event = native;
    switch (event.type) {
    case SDL_EVENT_MOUSE_MOTION:
        event.motion.x = interface_scale().logical(event.motion.x);
        event.motion.y = interface_scale().logical(event.motion.y);
        event.motion.xrel = interface_scale().logical(event.motion.xrel);
        event.motion.yrel = interface_scale().logical(event.motion.yrel);
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        event.button.x = interface_scale().logical(event.button.x);
        event.button.y = interface_scale().logical(event.button.y);
        break;
    case SDL_EVENT_MOUSE_WHEEL:
        if (wormedit::platform::is_browser_wheel(event.wheel.which)) {
            // Injected by the browser page, which cannot read SDL's window state from its own thread;
            // the window is resolved here on the editor thread. The pointer position and `which`
            // (the wheel class) travelled with the event.
            if (ui_window()) event.wheel.windowID = SDL_GetWindowID(ui_window());
        }
        event.wheel.mouse_x = interface_scale().logical(event.wheel.mouse_x);
        event.wheel.mouse_y = interface_scale().logical(event.wheel.mouse_y);
        break;
    default: break;
    }
    return event;
}

bool worm_ui_frontend_handle_event(const SDL_Event* event) {
    if (!ui_context() || !event) return false;
    const auto logical = logical_frontend_event(*event);
    // A capture can consume key up and disappear before Compose renders. Preserve
    // the release for existing holds; releases never start gestures.
    if (logical.type == SDL_EVENT_KEY_UP && frontend_event_window_matches(logical.key.windowID))
        worm_ui_nuklear_queue_compose_key(static_cast<std::uint32_t>(logical.key.key),
                                          static_cast<std::uint32_t>(logical.key.scancode),
                                          static_cast<std::uint16_t>(logical.key.mod), false,
                                          logical.key.repeat);
    if (capture_notification_event(logical)) return true;
    if (capture_notification_history_event(logical)) return true;
    return handle_workspace_frontend_event(&logical);
}

void worm_ui_frontend_end_input(void) {
    if (ui_context()) {
        nk_input_end(ui_context());
    }
}

void frontend::render_tap_timing_tool(const WorkspaceRenderContext& frame) {
    auto tap = frame.view.tap_timing;
    const auto& compose = worm_ui_nuklear_compose_state();
    tap.input_blocked = frame.view.options->visible || notification_modal() ||
        command_menu_owns_input() || is_new_project_wizard_open() || has_help_dialog() ||
        menu_owns_input() ||
        compose_input_queries_t{compose}.is_editor_modal_blocked() ||
        notification_document_gesture_active();
    for (std::size_t index = 0; index < events_state.shortcut_event_count; ++index) {
        const auto& key = events_state.shortcut_events[index];
        if (key.hid_usage == static_cast<wormedit::shortcut_key_t>(SDL_SCANCODE_ESCAPE) && key.modifiers == 0) tap.close_key_pressed = true;
    }
    worm_ui_nuklear_render_tap_timing_panel(ui_context(), tap, frame.action.tap_timing);
    if (!frame.action.tap_timing.close) return;
    std::size_t count = 0;
    for (std::size_t index = 0; index < events_state.shortcut_event_count; ++index) {
        const auto& key = events_state.shortcut_events[index];
        if (key.hid_usage == static_cast<wormedit::shortcut_key_t>(SDL_SCANCODE_ESCAPE) && key.modifiers == 0) continue;
        events_state.shortcut_events[count++] = key;
    }
    events_state.shortcut_event_count = count;
}

void frontend::remember_keyboard_frame(const workspace_view_t* view) {
    events_state.options_keyboard.shortcut_capturing = view && view->options->visible && view->options->shortcut_capturing;
    events_state.compose_inline_playback_active = view && view->compose.inline_playback_active;
    events_state.chart_playing = view && view->transport_playing;
    events_state.compose_escape_has_selection = view && view->active_tab == wormedit::workspace_tab_t::compose &&
        (view->compose.selected_note_count != 0 || view->compose.selected_object_count != 0 ||
         view->compose.selected_bgm_event_count != 0 || view->compose.area_range_available);
}

void frontend::reset_frontend_events(bool initializing) {
    events_state.options_keyboard = {};
    events_state.shortcut_event_count = 0;
    events_state.shortcut_events_overflowed = false;
    events_state.ime_composition_active = false;
    events_state.double_click_count = 0;
    if (initializing) {
        events_state.window_focused = true;
        events_state.compose_inline_playback_active = false;
        events_state.chart_playing = false;
        events_state.compose_escape_has_selection = false;
        events_state.compose_area_shortcuts_active = false;
    }
}
