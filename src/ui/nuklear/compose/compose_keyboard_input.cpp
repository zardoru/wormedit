#include "ui/nuklear/compose/compose_gesture_registry.h"
#include "ui/nuklear/compose/compose_panel.h"
#include "ui/nuklear/render/theme.h"
#include "ui/compose_screen_axis.h"
#include "ui/nuklear/project/bms_branch_panel.h"
#include "ui/nuklear/compose/compose_markers.h"
#include "ui/nuklear/compose/compose_canvas.h"
#include "ui/nuklear/compose/compose_toolbar.h"
#include "ui/nuklear/compose/compose_recipe_menu.h"
#include "ui/nuklear/chrome/text_input.h"
#include "ui/nuklear/compose/compose_inspector.h"
#include "ui/nuklear/compose/compose_panel_internal.h"
#include "ui/nuklear/compose/compose_resources.h"
#include "ui/nuklear/compose/compose_state.h"
#include "ui/nuklear/timing/timing_stage_editor.h"

#include "wormedit/nuklear_config.h"

#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <optional>
#include <ranges>
#include <string>

#include "ui/nuklear/compose/compose_input_panel.h"
#include "ui/nuklear/compose/compose_area_menu.h"

#include "ui/nuklear/compose/compose_input_internal.h"
#include "ui/nuklear/compose/compose_keyboard_input.h"
#include "ui/nuklear/compose/compose_measure_resize_input.h"
#include "ui/nuklear/compose/compose_area_menu.h"
#include "ui/frontend/compose_semantic_layers_view.h"

static_assert(worm_ui_nuklear_lane_key_claims_t::scancode_count == SDL_SCANCODE_COUNT);

void worm_ui_nuklear_queue_compose_key(std::uint32_t keycode, std::uint32_t scancode,
                                       std::uint16_t modifiers, bool down, bool repeat,
                                       std::uint64_t sequence) {
    if (state.input_queue.cancel_pending) {
        return;
    }
    if (!down && (modifiers & SDL_KMOD_ALT) == 0)
        state.range_selection.alt_wheel_last_event_ms.reset();
    if (state.input_queue.key_event_count == state.input_queue.key_events.size()) {
        worm_ui_nuklear_discard_compose_keys(state);
        cancel_compose_gestures(nullptr);
        state.input_queue.keyboard_focus = false;
        return;
    }
    if (keycode == static_cast<std::uint32_t>(SDLK_TAB) && !repeat)
        state.keyboard_navigation.raw_tab_down = down;
    state.input_queue.key_events[state.input_queue.key_event_count++] = {
        .keycode = keycode,
        .scancode = scancode,
        .modifiers = modifiers,
        .down = down,
        .repeat = repeat,
        .sequence = sequence,
    };
}


static bool compose_navigation_action_for_key(uint32_t keycode, [[maybe_unused]] uint16_t modifiers,
                                              bool downscroll,
                                              wormedit::editor_navigation_action_t* action) {
    if (!action) return false;
    const bool visual_up = keycode == static_cast<uint32_t>(SDLK_UP) ||
                           keycode == static_cast<uint32_t>(SDLK_PAGEUP);
    const bool visual_down = keycode == static_cast<uint32_t>(SDLK_DOWN) ||
                             keycode == static_cast<uint32_t>(SDLK_PAGEDOWN);
    if (!visual_up && !visual_down) return false;
    bool page = keycode == static_cast<uint32_t>(SDLK_PAGEUP) ||
                keycode == static_cast<uint32_t>(SDLK_PAGEDOWN);
#if defined(__APPLE__)
    page = page || (modifiers & SDL_KMOD_ALT) != 0;
#endif
    const auto direction = wormedit::ui::compose_visual_navigation_direction(downscroll,
                                                                               visual_up);
    if (page) {
        *action = direction == wormedit::interaction_direction_t::backward
                      ? wormedit::editor_navigation_action_t::page_backward
                      : wormedit::editor_navigation_action_t::page_forward;
    } else {
        *action = direction == wormedit::interaction_direction_t::backward
                      ? wormedit::editor_navigation_action_t::cursor_backward
                      : wormedit::editor_navigation_action_t::cursor_forward;
    }
    return true;
}


static auto compose_shift_key(uint32_t keycode) -> std::uint8_t {
    if (keycode == static_cast<uint32_t>(SDLK_LSHIFT)) return 1;
    if (keycode == static_cast<uint32_t>(SDLK_RSHIFT)) return 2;
    return 0;
}

static auto compose_shift_keys(uint16_t modifiers) -> std::uint8_t {
    return ((modifiers & SDL_KMOD_LSHIFT) != 0 ? 1 : 0) |
           ((modifiers & SDL_KMOD_RSHIFT) != 0 ? 2 : 0);
}

static bool release_compose_key_hold(const auto& key_event, wormedit::ui::compose_ui_window_t* action) {
    if (!key_event.down) state.keyboard_navigation.lane_keys.release(key_event.scancode);
    if (!key_event.down) {
        const auto held = state.keyboard_navigation.tab_navigation.current_action();
        const bool tab_release = key_event.keycode == static_cast<std::uint32_t>(SDLK_TAB);
        const bool direction_release = key_event.scancode == state.keyboard_navigation.tab_navigation.direction_scancode;
        if (held && (state.keyboard_navigation.tab_navigation.tab_down || state.keyboard_navigation.tab_navigation.page_key) &&
            (tab_release || direction_release))
            append_compose_input(action, WORM_UI_COMPOSE_INPUT_NAVIGATION_RELEASE, 0.0, 0.0,
                                 0, false, wormedit::editor_area_selection_mode_t::replace, *held);
        if (tab_release) {
            state.keyboard_navigation.tab_navigation.release_tab(SDL_GetTicks());
            return true;
        }
        state.keyboard_navigation.tab_navigation.release_direction(key_event.scancode);
    }
    if (!key_event.down && state.keyboard_navigation.navigation_key_active &&
        key_event.scancode == state.keyboard_navigation.navigation_keycode) {
        append_compose_input(action, WORM_UI_COMPOSE_INPUT_NAVIGATION_RELEASE, 0.0, 0.0, 0,
                             false, wormedit::editor_area_selection_mode_t::replace, state.keyboard_navigation.navigation_action);
        state.keyboard_navigation.navigation_key_active = false;
        state.keyboard_navigation.navigation_keycode = 0;
        return true;
    }
    if (!key_event.down) {
        const auto held = std::find_if(state.keyboard_navigation.lane_holds.begin(),
                                       state.keyboard_navigation.lane_holds.begin() + state.keyboard_navigation.lane_hold_count,
                                       [&](const auto& hold) {
                                           return hold.scancode == key_event.scancode;
                                       });
        if (held != state.keyboard_navigation.lane_holds.begin() + state.keyboard_navigation.lane_hold_count) {
            append_compose_input(action, WORM_UI_COMPOSE_INPUT_LANE_KEY_RELEASE, 0.0, 0.0,
                                 held->lane_id);
            std::move(held + 1, state.keyboard_navigation.lane_holds.begin() + state.keyboard_navigation.lane_hold_count, held);
            --state.keyboard_navigation.lane_hold_count;
            state.range_selection.lane_hold_active = state.keyboard_navigation.lane_hold_count != 0;
            return true;
        }
    }
    if (!key_event.down && worm_ui_nuklear_release_shift_range(
            state, compose_shift_key(key_event.keycode))) {
        if (state.range_selection.space_range_hold_moved)
            append_compose_input(action, WORM_UI_COMPOSE_INPUT_SPACE_RANGE_SELECTION);
        else
            append_compose_cancel_once(action);
        state.range_selection.space_range_hold_active = false;
        state.range_selection.space_range_latched = false;
        state.range_selection.space_range_hold_moved = false;
        return true;
    }
    return false;
}

static void append_measure_navigation_step(wormedit::ui::compose_ui_window_t* action,
                                       wormedit::editor_navigation_action_t navigation,
                                       std::uint16_t modifiers, const wormedit::ui::compose_view_t& view,
                                       bool pointer_paint_mode_active) {
    if (!view.paste_active && !pointer_paint_mode_active && !view.space_range_preview_visible &&
        !state.area_selection.area_selection_active && !state.area_selection.area_selection_candidate_active &&
        worm_ui_nuklear_begin_shift_range(state, compose_shift_keys(modifiers)))
        append_compose_input(action, WORM_UI_COMPOSE_INPUT_SPACE_RANGE_SELECTION);
    if (state.keyboard_navigation.navigation_key_active || state.keyboard_navigation.pointer_navigation_active)
        append_compose_input(action, WORM_UI_COMPOSE_INPUT_NAVIGATION_CANCEL);
    state.keyboard_navigation.navigation_key_active = false;
    state.keyboard_navigation.navigation_keycode = 0;
    state.keyboard_navigation.pointer_navigation_active = false;
    append_compose_input(action, WORM_UI_COMPOSE_INPUT_NAVIGATION_STEP, 0.0, 0.0, 0, false,
                         wormedit::editor_area_selection_mode_t::replace, navigation);
    state.keyboard_navigation.tab_navigation_needs_cancel = !state.input_queue.action_overflowed;
    if (!state.input_queue.action_overflowed && state.range_selection.space_range_hold_active)
        state.range_selection.space_range_hold_moved = true;
}

static auto compose_page_navigation(wormedit::editor_navigation_action_t action)
    -> wormedit::editor_navigation_action_t {
    if (action == wormedit::editor_navigation_action_t::page_backward)
        return wormedit::editor_navigation_action_t::double_page_backward;
    if (action == wormedit::editor_navigation_action_t::page_forward)
        return wormedit::editor_navigation_action_t::double_page_forward;
    return action == wormedit::editor_navigation_action_t::cursor_backward
               ? wormedit::editor_navigation_action_t::page_backward
               : wormedit::editor_navigation_action_t::page_forward;
}

static bool process_compose_tab_key(const auto& event, const wormedit::ui::compose_view_t& view,
                                    wormedit::ui::compose_ui_window_t* action, bool pointer_paint_mode_active) {
    if (event.keycode != static_cast<std::uint32_t>(SDLK_TAB)) return false;
    state.keyboard_navigation.raw_tab_down = true;
    const auto step = state.keyboard_navigation.tab_navigation.press_tab(SDL_GetTicks());
    if (step) append_measure_navigation_step(action, *step, event.modifiers, view,
                                         pointer_paint_mode_active);
    return true;
}

static bool process_compose_horizontal_tab_key(const auto& event,
                                               const wormedit::ui::compose_view_t& view,
                                               wormedit::ui::compose_ui_window_t* action,
                                               bool pointer_paint_mode_active) {
    if (event.keycode != static_cast<std::uint32_t>(SDLK_LEFT) &&
        event.keycode != static_cast<std::uint32_t>(SDLK_RIGHT)) return false;
    const auto navigation = event.keycode == static_cast<std::uint32_t>(SDLK_LEFT)
                                ? wormedit::editor_navigation_action_t::page_backward
                                : wormedit::editor_navigation_action_t::page_forward;
    const auto step = state.keyboard_navigation.tab_navigation.press_direction(navigation, event.scancode,
                                                           SDL_GetTicks());
    if (!state.keyboard_navigation.tab_navigation.tab_down) return false;
    if (step) append_measure_navigation_step(action, *step, event.modifiers, view,
                                         pointer_paint_mode_active);
    return true;
}

static bool process_compose_navigation_key(const auto& key_event,
                                           const wormedit::ui::compose_view_t* view,
                                           wormedit::ui::compose_ui_window_t* action,
                                           bool pointer_paint_mode_active) {
    const auto key = key_event.keycode;
    if (key != static_cast<uint32_t>(SDLK_UP) && key != static_cast<uint32_t>(SDLK_DOWN) &&
        key != static_cast<uint32_t>(SDLK_PAGEUP) &&
        key != static_cast<uint32_t>(SDLK_PAGEDOWN))
        return false;
    wormedit::editor_navigation_action_t navigation_action{};
    if (key == static_cast<uint32_t>(SDLK_UP) || key == static_cast<uint32_t>(SDLK_DOWN)) {
        if (!compose_navigation_action_for_key(key, key_event.modifiers, view->downscroll,
                                               &navigation_action))
            return true;
    } else {
        compose_navigation_action_for_key(key, key_event.modifiers, view->downscroll,
                                          &navigation_action);
    }
    const bool page = navigation_action == wormedit::editor_navigation_action_t::page_backward ||
                      navigation_action == wormedit::editor_navigation_action_t::page_forward;
    const auto step = state.keyboard_navigation.tab_navigation.press_direction(
        compose_page_navigation(navigation_action), key_event.scancode, SDL_GetTicks(), page);
    if (state.keyboard_navigation.tab_navigation.tab_down || page) {
        if (step) append_measure_navigation_step(action, *step, key_event.modifiers, *view,
                                             pointer_paint_mode_active);
        return true;
    }
    if (!view->paste_active && !pointer_paint_mode_active && !view->space_range_preview_visible &&
        !state.area_selection.area_selection_active && !state.area_selection.area_selection_candidate_active &&
        worm_ui_nuklear_begin_shift_range(
            state, compose_shift_keys(key_event.modifiers))) {
        append_compose_input(action, WORM_UI_COMPOSE_INPUT_SPACE_RANGE_SELECTION);
    }
    update_compose_pointer_navigation(action, std::nullopt);
    append_compose_input(action, WORM_UI_COMPOSE_INPUT_NAVIGATION_PRESS, 0.0, 0.0, 0, false,
                         wormedit::editor_area_selection_mode_t::replace, navigation_action);
    state.keyboard_navigation.navigation_key_active = !state.input_queue.action_overflowed;
    state.keyboard_navigation.navigation_keycode = key_event.scancode;
    state.keyboard_navigation.navigation_action = navigation_action;
    if (!state.input_queue.action_overflowed && state.range_selection.space_range_hold_active)
        state.range_selection.space_range_hold_moved = true;
    return true;
}

static bool process_compose_escape(const auto& key_event,
                                   const wormedit::ui::compose_view_t* view,
                                   wormedit::ui::compose_ui_window_t* action) {
    if (key_event.keycode != static_cast<uint32_t>(SDLK_ESCAPE)) return false;
    // Escape belongs to the transport first; the next non-repeated press cancels.
    if (state.range_selection.space_range_latched && view->inline_playback_active) return true;
    const auto pending = has_compose_gesture_capture();
    if (!pending && view->resource_paint_mode_active && action->compose.kind == WORM_UI_COMPOSE_ACTION_NONE)
        action->compose.kind = WORM_UI_COMPOSE_ACTION_SELECT_TOOL;
    cancel_compose_gestures(action);
    state.bga_stack.open = false;
    state.bmson_input.bmson_razor_mode = worm_ui_nuklear_bmson_razor_mode_t::off;
    if (!pending && (view->area_range_available || compose_area_capture_active()))
        cancel_compose_area_capture(*action);
    return true;
}

static void process_compose_lane_key(const auto& key_event, const wormedit::ui::compose_view_t* view,
                                    wormedit::ui::compose_ui_window_t* action) {
    if (!wormedit::ui::compose_notes_editable(compose_mode_of(*view)) || view->resource_paint_mode_active) return;
    if (!view->note_paint_mode_active && view->selected_note_count == 0 &&
        view->selected_bgm_event_count == 0) return;
    for (size_t binding_index = 0; binding_index < view->lane_key_bindings.size();
         ++binding_index) {
        const auto& binding = view->lane_key_bindings[binding_index];
        if (binding.scancode != key_event.scancode || binding.lane_id.value == 0) continue;
        append_compose_input(action, WORM_UI_COMPOSE_INPUT_LANE_KEY_PRESS, 0.0, 0.0,
                             binding.lane_id.value, (key_event.modifiers & SDL_KMOD_SHIFT) != 0);
        state.keyboard_navigation.lane_keys.take(key_event.scancode, key_event.sequence);
        if (!state.input_queue.action_overflowed && action->input.compose_inputs.size() > 0)
            action->input.compose_inputs[action->input.compose_inputs.size() - 1].resource_id.value =
                view->selected_note_count != 0
                    ? 0 : worm_ui_nuklear_armed_dock_sound(state, *view);
        if ((key_event.modifiers & SDL_KMOD_SHIFT) == 0 && !state.input_queue.action_overflowed &&
            state.keyboard_navigation.lane_hold_count < state.keyboard_navigation.lane_holds.size()) {
            state.range_selection.lane_hold_active = true;
            state.keyboard_navigation.lane_holds[state.keyboard_navigation.lane_hold_count++] = {key_event.scancode, binding.lane_id.value};
        }
        break;
    }
}

static auto compose_pointer_paint_mode_active(const wormedit::ui::compose_view_t* view,
                                              const wormedit::ui::compose_ui_window_t* action) -> bool {
    return view->note_paint_mode_active ||
           action->compose.kind == WORM_UI_COMPOSE_ACTION_TOGGLE_NOTE_PAINT_MODE ||
           view->semantic_layers->paint_mode_active ||
           action->compose.kind == WORM_UI_COMPOSE_ACTION_TOGGLE_SEMANTIC_LAYER_PAINT_MODE;
}

static void cancel_holds_for_pointer_paint(bool pointer_paint_mode_active,
                                          wormedit::ui::compose_ui_window_t* action) {
    if (!pointer_paint_mode_active) return;
    if (state.range_selection.space_range_hold_active) {
        append_compose_cancel_once(action);
        state.range_selection.space_range_hold_active = false;
        state.range_selection.space_range_latched = false;
        state.range_selection.space_range_hold_moved = false;
    }
    if (state.note_move.note_move_candidate_active || state.note_move.note_move_active) {
        if (state.note_move.note_move_active) append_compose_cancel_once(action);
        state.note_move.note_move_candidate_active = false;
        state.note_move.note_move_active = false;
    }
}

static bool process_compose_latched_range(const auto& event, const wormedit::ui::compose_view_t& view,
                                          wormedit::ui::compose_ui_window_t* action,
                                          bool pointer_paint_mode_active) {
    if (event.keycode != static_cast<std::uint32_t>(SDLK_SPACE) ||
        (event.modifiers & SDL_KMOD_CTRL) == 0 ||
        (event.modifiers & (SDL_KMOD_SHIFT | SDL_KMOD_ALT | SDL_KMOD_GUI |
                            SDL_KMOD_MODE | SDL_KMOD_LEVEL5)) != 0) return false;
    if (view.paste_active || pointer_paint_mode_active) return true;
    append_compose_input(action, WORM_UI_COMPOSE_INPUT_LATCHED_RANGE_SELECTION);
    const auto starting = !state.range_selection.space_range_hold_active;
    state.range_selection.space_range_hold_active = starting && !state.input_queue.action_overflowed;
    state.range_selection.space_range_latched = state.range_selection.space_range_hold_active;
    state.range_selection.space_range_hold_moved = false;
    state.range_selection.shift_range_keys = 0;
    return true;
}

static void process_compose_key_event(const auto& key_event, const wormedit::ui::compose_view_t* view,
                                      wormedit::ui::compose_ui_window_t* action, bool keyboard_ready,
                                      bool pointer_paint_mode_active) {
    if (release_compose_key_hold(key_event, action)) return;
    if (key_event.down && state.range_selection.space_range_hold_active && !state.range_selection.space_range_latched)
        state.range_selection.shift_range_keys |= compose_shift_key(key_event.keycode);
    if (!keyboard_ready || !key_event.down) return;
    // A fresh press decides lane ownership anew: only the lane handler below takes it back.
    if (key_event.repeat) {
        state.keyboard_navigation.lane_keys.take_repeat(key_event.scancode, key_event.sequence);
        return;
    }
    state.keyboard_navigation.lane_keys.release(key_event.scancode);
    if (view->paste_active && key_event.keycode == static_cast<uint32_t>(SDLK_RETURN)) {
        append_compose_input(action, WORM_UI_COMPOSE_INPUT_PASTE_COMMIT);
        return;
    }
    if (view->paste_active && key_event.keycode == static_cast<uint32_t>(SDLK_ESCAPE)) {
        append_compose_input(action, WORM_UI_COMPOSE_INPUT_PASTE_CANCEL);
        return;
    }
    if (process_compose_escape(key_event, view, action)) return;
    if (process_compose_latched_range(key_event, *view, action, pointer_paint_mode_active)) return;
    if (compose_shortcut_modifier(key_event.modifiers)) return;
    if (process_compose_tab_key(key_event, *view, action, pointer_paint_mode_active)) return;
    if (process_compose_horizontal_tab_key(key_event, *view, action, pointer_paint_mode_active)) return;
    if (process_compose_navigation_key(key_event, view, action, pointer_paint_mode_active)) return;
    if (view->paste_active || view->semantic_layers->paint_mode_active ||
        state.pointer_capture.note_paint_pointer_active || state.pointer_capture.semantic_layer_paint_pointer_active ||
        state.pointer_capture.resource_paint_pointer_active) return;
    if ((key_event.modifiers & (SDL_KMOD_ALT | SDL_KMOD_GUI | SDL_KMOD_CTRL | SDL_KMOD_MODE |
                                SDL_KMOD_LEVEL5)) != 0)
        return;
    process_compose_lane_key(key_event, view, action);
}

static bool go_to_measure_can_open(nk_context* context, const wormedit::ui::compose_view_t& view,
                                   bool window_focused, bool ime_composition_active) {
    return context && context->current && window_focused && !ime_composition_active &&
        view.visible && view.scene_available && !state.inline_timing.inline_timing_open &&
        !context->current->edit.active && (context->current->flags & NK_WINDOW_ROM) == 0;
}

static bool go_to_measure_shortcut(const worm_ui_nuklear_compose_key_event_t& event) {
    return event.down && !event.repeat && event.keycode == static_cast<uint32_t>(SDLK_G) &&
        (event.modifiers & SDL_KMOD_CTRL) != 0 &&
        (event.modifiers & (SDL_KMOD_ALT | SDL_KMOD_GUI | SDL_KMOD_SHIFT | SDL_KMOD_MODE |
                            SDL_KMOD_LEVEL5)) == 0;
}

static bool process_go_to_measure_keys(nk_context* context, const wormedit::ui::compose_view_t& view,
                                       wormedit::ui::compose_ui_window_t* action, bool window_focused,
                                       bool ime_composition_active) {
    if (state.dialogs.go_to_measure_open) {
        for (size_t index = 0; index < state.input_queue.key_event_count; ++index) {
            const auto& event = state.input_queue.key_events[index];
            if (event.down && event.keycode == static_cast<uint32_t>(SDLK_ESCAPE)) {
                state.dialogs.go_to_measure_cancel_pending = true;
            }
        }
        return true;
    }
    if (!go_to_measure_can_open(context, view, window_focused, ime_composition_active))
        return false;
    for (size_t index = 0; index < state.input_queue.key_event_count; ++index) {
        const auto& event = state.input_queue.key_events[index];
        if (!go_to_measure_shortcut(event)) continue;
        cancel_compose_navigation(action);
        cancel_compose_gestures(action);
        append_compose_cancel_once(action);
        state.dialogs.go_to_measure_open = true;
        state.dialogs.go_to_measure_cancel_pending = false;
        state.dialogs.go_to_measure_focus_pending = true;
        state.dialogs.go_to_measure_chart_id = view.chart_id.value;
        state.dialogs.go_to_measure_revision = view.document_revision;
        state.dialogs.go_to_measure_text.fill('\0');
        state.dialogs.go_to_measure_error.fill('\0');
        return true;
    }
    return false;
}

bool compose_text_owned(const nk_context* context) {
    if (state.inline_offset.bgm_column_count_edit.input_owned) return true;
    return wormedit::ui::chrome::has_active_text_edit(context);
}

static void release_discarded_compose_keys(wormedit::ui::compose_ui_window_t* action) {
    worm_ui_nuklear_dispatch_compose_keys(state, false, [&](const auto& event) {
        (void)release_compose_key_hold(event, action);
    });
}

static void cancel_compose_shift_range(wormedit::ui::compose_ui_window_t* action) {
    if (!state.range_selection.space_range_hold_active || state.range_selection.space_range_latched) return;
    append_compose_cancel_once(action);
    state.range_selection.space_range_hold_active = false;
    state.range_selection.space_range_latched = false;
    state.range_selection.space_range_hold_moved = false;
    state.range_selection.shift_range_keys = 0;
}

void process_compose_key_events(struct nk_context* context, const wormedit::ui::compose_view_t* view,
                                       wormedit::ui::compose_ui_window_t* action, bool window_focused,
                                       bool ime_composition_active) {
    if (state.inline_timing.inline_timing_open || state.dialogs.go_to_measure_open || ime_composition_active ||
        compose_text_owned(context)) {
        action->input.compose_input_ownership = state.dialogs.go_to_measure_open ? 1 : 2;
        cancel_compose_gestures(action);
        state.keyboard_navigation.lane_keys.release_all();
    }
    if (process_go_to_measure_keys(context, *view, action, window_focused,
                                   ime_composition_active)) {
        action->input.compose_input_ownership = 1;
        cancel_compose_gestures(action);
        release_discarded_compose_keys(action);
        state.input_queue.key_event_count = 0;
        return;
    }
    if (state.inline_timing.inline_timing_open) {
        cancel_compose_navigation(action);
        state.inline_timing.inline_timing_input_consumed = true;
        for (size_t index = 0; index < state.input_queue.key_event_count; ++index) {
            const auto& event = state.input_queue.key_events[index];
            if (event.down && event.keycode == static_cast<uint32_t>(SDLK_ESCAPE)) {
                worm_ui_nuklear_inline_timing_cancel(state, *action);
                break;
            }
        }
        release_discarded_compose_keys(action);
        return;
    }
    const bool keyboard_ready = context && worm_ui_nuklear_compose_canvas_input_available(
        view, window_focused, compose_text_owned(context), ime_composition_active);
    if (!keyboard_ready) {
        cancel_compose_navigation(action);
        cancel_compose_shift_range(action);
        state.keyboard_navigation.lane_keys.release_all();
    }
    const bool pointer_paint_mode_active = compose_pointer_paint_mode_active(view, action);
    if (ime_composition_active) {
        release_discarded_compose_keys(action);
        cancel_compose_navigation(action);
        state.input_queue.key_event_count = 0;
        return;
    }
    cancel_holds_for_pointer_paint(pointer_paint_mode_active, action);
    worm_ui_nuklear_dispatch_compose_keys(state, keyboard_ready, [&](const auto& key_event) {
        if (key_event.down && compose_area_capture_active() &&
            key_event.keycode != static_cast<uint32_t>(SDLK_ESCAPE)) return;
        process_compose_key_event(key_event, view, action, keyboard_ready,
                                  pointer_paint_mode_active);
    });
    const auto step = state.keyboard_navigation.tab_navigation.advance(SDL_GetTicks(), keyboard_ready &&
                                                   !state.input_queue.action_overflowed &&
                                                   !compose_area_capture_active());
    if (step) append_measure_navigation_step(action, *step, SDL_GetModState(), *view,
                                         pointer_paint_mode_active);
}

static bool is_preview_page_key(const worm_ui_nuklear_compose_key_event_t& event) {
    constexpr auto chord_modifiers = SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI | SDL_KMOD_MODE;
    return (event.keycode == static_cast<uint32_t>(SDLK_PAGEUP) ||
            event.keycode == static_cast<uint32_t>(SDLK_PAGEDOWN)) &&
        (event.modifiers & chord_modifiers) == 0;
}

// Under a full-screen player preview Compose is not drawn, so only navigation that needs no canvas
// stays live: Go to measure (Ctrl+G) and the page keys. Other presses are dropped so nothing edits
// the chart out of sight; their releases still end any held navigation.
void process_compose_preview_navigation_keys(struct nk_context* context,
                                             const wormedit::ui::compose_view_t* view,
                                             wormedit::ui::compose_ui_window_t* action,
                                             bool window_focused, bool ime_composition_active) {
    if (process_go_to_measure_keys(context, *view, action, window_focused, ime_composition_active)) {
        action->input.compose_input_ownership = 1;
        release_discarded_compose_keys(action);
        return;
    }
    const bool keyboard_ready = context && !ime_composition_active &&
        worm_ui_nuklear_compose_canvas_input_available(view, window_focused, compose_text_owned(context),
                                                       ime_composition_active);
    if (!keyboard_ready) {
        cancel_compose_navigation(action);
        release_discarded_compose_keys(action);
        return;
    }
    worm_ui_nuklear_dispatch_compose_keys(state, true, [&](const auto& key_event) {
        if (release_compose_key_hold(key_event, action)) return;
        if (key_event.down && is_preview_page_key(key_event))
            (void)process_compose_navigation_key(key_event, view, action, false);
    });
    const auto step = state.keyboard_navigation.tab_navigation.advance(
        SDL_GetTicks(), !state.input_queue.action_overflowed);
    if (step) append_measure_navigation_step(action, *step, SDL_GetModState(), *view, false);
}
