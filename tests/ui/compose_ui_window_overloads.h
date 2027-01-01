#pragma once

// Test-only adapters: tests build the whole workspace_action_t while the Compose Nuklear panels
// take their narrower window. The frontend builds the window explicitly in app/frontend.cpp.
#include "ui/nuklear/compose/compose_ui_window_of.h"
#include "ui/nuklear/compose/compose_sound_picker.h"
#include "ui/nuklear/compose/compose_state.h"

inline void worm_ui_nuklear_update_inline_offset(worm_ui_nuklear_compose_state_t& state,
    const wormedit::ui::compose_view_t& view, wormedit::ui::workspace_action_t& action,
    bool committed, bool deactivated) {
    auto window = wormedit::ui::compose_ui_window_of(action);
    worm_ui_nuklear_update_inline_offset(state, view, window, committed, deactivated);
}

[[nodiscard]] inline auto worm_ui_nuklear_inline_timing_review_new_stage(
    worm_ui_nuklear_compose_state_t& state, const wormedit::ui::timing_view_t& view,
    wormedit::ui::workspace_action_t& action, float anchor_x, float anchor_y) -> bool {
    const auto window = wormedit::ui::compose_ui_window_of(action);
    return worm_ui_nuklear_inline_timing_review_new_stage(state, view, window, anchor_x, anchor_y);
}

inline void worm_ui_nuklear_inline_timing_cancel(worm_ui_nuklear_compose_state_t& state,
                                                 wormedit::ui::workspace_action_t& action) {
    auto window = wormedit::ui::compose_ui_window_of(action);
    worm_ui_nuklear_inline_timing_cancel(state, window);
}

inline void worm_ui_nuklear_inline_timing_update(worm_ui_nuklear_compose_state_t& state,
    const wormedit::ui::timing_view_t& view, wormedit::ui::workspace_action_t& action,
    bool committed, bool deactivated) {
    auto window = wormedit::ui::compose_ui_window_of(action);
    worm_ui_nuklear_inline_timing_update(state, view, window, committed, deactivated);
}

inline void worm_ui_nuklear_pick_draw_source(worm_ui_nuklear_compose_state_t& state,
    wormedit::ui::workspace_action_t& action, wormedit::ui::draw_source_t source) {
    auto window = wormedit::ui::compose_ui_window_of(action);
    worm_ui_nuklear_pick_draw_source(state, window, source);
}

inline void render_compose_sound_picker(nk_context* context, const wormedit::ui::compose_view_t& view,
    wormedit::ui::workspace_action_t& action, worm_ui_nuklear_compose_state_t& state, bool focused) {
    auto window = wormedit::ui::compose_ui_window_of(action);
    render_compose_sound_picker(context, view, window, state, focused);
}

inline void cancel_inline_timing() {
    wormedit::ui::workspace_action_t canceled;
    worm_ui_nuklear_inline_timing_cancel(worm_ui_nuklear_compose_state(), canceled);
}
