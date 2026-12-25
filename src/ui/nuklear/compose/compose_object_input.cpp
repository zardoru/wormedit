#include "ui/nuklear/app/frontend_compose_input.h"
#include "ui/nuklear/compose/compose_panel.h"
#include "ui/nuklear/render/theme.h"
#include "ui/compose_edge_handle.h"
#include "ui/nuklear/chrome/resize_cursor.h"
#include "ui/nuklear/chrome/tooltip.h"
#include "ui/nuklear/project/bms_branch_panel.h"
#include "ui/nuklear/compose/compose_markers.h"
#include "ui/nuklear/compose/compose_canvas.h"
#include "ui/nuklear/compose/compose_toolbar.h"
#include "ui/nuklear/compose/compose_recipe_menu.h"
#include "ui/nuklear/compose/compose_inspector.h"
#include "ui/nuklear/compose/compose_panel_internal.h"
#include "ui/nuklear/compose/compose_screen_point.h"
#include "ui/nuklear/compose/compose_resources.h"
#include "ui/nuklear/compose/compose_state.h"
#include "ui/nuklear/timing/timing_stage_editor.h"

#include "wormedit/nuklear_config.h"

#include <wormedit/core/vocabulary.h>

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
#include "ui/nuklear/compose/compose_area_menu.h"

#include "ui/nuklear/compose/compose_input_internal.h"
#include "ui/nuklear/compose/compose_object_input.h"
#include "ui/frontend/compose_semantic_layers_view.h"
#include "ui/frontend/compose_bga_event_view.h"

auto bmson_razor_eligible(const wormedit::ui::compose_view_t& view) -> bool {
    return view.scene_available && bool(view.selected_bmson_bgm_event_id) &&
           bool(view.selected_bmson_source_lane_id) && !view.note_paint_mode_active &&
           !view.semantic_layers->paint_mode_active && !view.timing_stage_active;
}


static auto pressed_bgm_mix_button(const ComposePointerEventContext& input)
    -> std::optional<std::pair<std::uint64_t, bool>> {
    for (const auto& lane : std::span(input.view->bgm_lanes)) {
        for (const auto solo : {false, true}) {
            const auto rect = compose_bgm_mix_button_rect(lane, *input.view, input.viewport, solo);
            if (rect.w > 0 && input.left_clicked_screen_x >= rect.x &&
                input.left_clicked_screen_x < rect.x + rect.w && input.left_clicked_screen_y >= rect.y &&
                input.left_clicked_screen_y < rect.y + rect.h)
                return std::pair{lane.source_lane_id.value, solo};
        }
    }
    return std::nullopt;
}

auto process_bgm_mix_controls(const ComposePointerEventContext& input,
                              bool other_pointer_captured) -> bool {
    if (state.stem_lanes.bgm_mix_pointer_active) {
        if (!input.left_down || !input.window_focused || wormedit::ui::nuklear::frontend::is_compose_input_occluded(*input.view))
            state.stem_lanes.bgm_mix_pointer_active = false;
        return true;
    }
    if (other_pointer_captured || !input.window_focused || wormedit::ui::nuklear::frontend::is_compose_input_occluded(*input.view) ||
        !input.view->scene_available || !input.pointer_started_in_view || !input.left_down) return false;
    const auto button = pressed_bgm_mix_button(input);
    if (!button) return false;
    state.stem_lanes.bgm_mix_pointer_active = true;
    if (input.view->bgm_mix_available)
        append_compose_input(input.action,
            button->second ? WORM_UI_COMPOSE_INPUT_BGM_SOLO : WORM_UI_COMPOSE_INPUT_BGM_MUTE,
            input.pointer_started_x, input.pointer_started_y, button->first);
    return true;
}

static auto stem_lane_resize_edge(const ComposePointerEventContext& input, double x, double y)
    -> const wormedit::ui::compose_bgm_lane_view_t* {
    const auto& view = *input.view;
    const auto tolerance = wormedit::ui::compose_edge_handle_tolerance(view.viewport_width_pixels, input.viewport.w);
    for (const auto& lane : std::span(view.bgm_lanes)) {
        if (!lane.stem || lane.resize_edge_pixels > lane.bounds.right + 1e-6 ||
            lane.resize_edge_pixels < lane.bounds.left || x < lane.bounds.left ||
            x > lane.bounds.right + tolerance) continue;
        if (wormedit::ui::compose_edge_handle_hit(x, y, lane.resize_edge_pixels, view.viewport_height_pixels,
                                                  tolerance)) return &lane;
    }
    return nullptr;
}
static auto update_stem_lane_resize(const ComposePointerEventContext& input) -> bool {
    if (!state.stem_lanes.stem_lane_resize) return false;
    const auto resize = *state.stem_lanes.stem_lane_resize;
    const auto [project, chart, lane] = resize.key;
    const auto& view = *input.view;
    if (!input.window_focused || wormedit::ui::nuklear::frontend::is_compose_input_occluded(view) || view.project_id.value != project ||
        view.chart_id.value != chart || compose_action_has_cancel(input.action) ||
        (!input.left_down && !input.left_released)) {
        worm_ui_nuklear_cancel_stem_lane_resize(state);
        return true;
    }
    state.stem_lanes.stem_lane_resize_cursor_requested = true;
    state.stem_lanes.stem_lane_resize_hover_lane = lane;
    worm_ui_nuklear_set_stem_lane_width(state, project, chart, lane,
        wormedit::ui::compose_edge_handle_dragged_value(resize.anchor_width, resize.anchor_x, input.pointer_x));
    if (input.left_released) worm_ui_nuklear_cancel_stem_lane_resize(state, false);
    return true;
}
static auto reset_stem_lane_from_double_click(const ComposePointerEventContext& input,
    const worm_ui_nuklear_pointer_click_t* clicks, std::size_t count) -> bool {
    for (const auto& click : std::span(clicks, count)) {
        if (click.x < input.viewport.x || click.x >= input.viewport.x + input.viewport.w ||
            click.y < input.viewport.y || click.y >= input.viewport.y + input.viewport.h) continue;
        const auto x = wormedit::ui::screen_length_to_view(click.x - input.viewport.x,
            input.view->viewport_width_pixels, input.viewport.w);
        const auto y = wormedit::ui::screen_length_to_view(click.y - input.viewport.y,
            input.view->viewport_height_pixels, input.viewport.h);
        if (const auto* lane = stem_lane_resize_edge(input, x, y)) {
            worm_ui_nuklear_cancel_stem_lane_resize(state, false);
            worm_ui_nuklear_set_stem_lane_width(state, input.view->project_id.value,
                input.view->chart_id.value, lane->source_lane_id.value, 36);
            state.stem_lanes.stem_lane_resize_cursor_requested = true;
            state.stem_lanes.stem_lane_resize_hover_lane = lane->source_lane_id.value;
            return true;
        }
    }
    return false;
}
auto process_stem_lane_resize(const ComposePointerEventContext& input,
    const worm_ui_nuklear_pointer_click_t* double_clicks, std::size_t double_click_count,
    bool other_pointer_captured) -> bool {
    state.stem_lanes.stem_lane_resize_hover_lane = 0;
    if (update_stem_lane_resize(input)) return true;
    const auto& view = *input.view;
    if (other_pointer_captured || !input.window_focused || wormedit::ui::nuklear::frontend::is_compose_input_occluded(view) ||
        !view.scene_available || !view.bmson_tools_available) return false;
    if (reset_stem_lane_from_double_click(input, double_clicks, double_click_count)) return true;
    const auto* hovered = stem_lane_resize_edge(input, input.pointer_x, input.pointer_y);
    if (hovered && input.pointer_inside) {
        state.stem_lanes.stem_lane_resize_cursor_requested = true;
        state.stem_lanes.stem_lane_resize_hover_lane = hovered->source_lane_id.value;
    }
    if (!input.pointer_started_in_view || !input.left_down) return false;
    const auto* lane = stem_lane_resize_edge(input, input.pointer_started_x, input.pointer_started_y);
    if (!lane) return false;
    state.stem_lanes.stem_lane_resize = worm_ui_nuklear_compose_state_t::stem_lane_resize_t{
        {view.project_id.value, view.chart_id.value, lane->source_lane_id.value}, input.pointer_started_x, lane->width_pixels};
    return update_stem_lane_resize(input);
}
static auto is_timing_region_resize_edge(const ComposePointerEventContext& input, double x, double y) -> bool {
    const auto& view = *input.view;
    const auto edge = wormedit::ui::compose_timing_right(view);
    return view.timing_lane_visibility_mask != 0 && edge > compose_measure_rail_width &&
           wormedit::ui::compose_edge_handle_hit(x, y, edge, view.viewport_height_pixels,
               wormedit::ui::compose_edge_handle_tolerance(view.viewport_width_pixels, input.viewport.w));
}
void cancel_timing_region_resize() {
    auto& region = state.timing_region;
    region.restore_pending |= region.drag_active && region.moved;
    region.capture.cancel();
    region.drag_active = region.moved = region.hovered = false;
}
static auto update_timing_region_resize(const ComposePointerEventContext& input) -> bool {
    auto& region = state.timing_region;
    if (!region.drag_active) return false;
    // The shared capture owner decides focus, identity and lost-button cancellation.
    const auto step = region.capture.anchor.advance(
        {input.left_down, input.left_released, input.pointer_x, input.pointer_y},
        input.window_focused && !compose_action_has_cancel(input.action) && region.capture.matches(*input.view),
        pointer_drag_release_policy_t::latched_planar, region.moved);
    if (step.phase == pointer_drag_phase_t::cancel) {
        cancel_timing_region_resize();
        return true;
    }
    region.hovered = true;
    wormedit::ui::nuklear::request_resize_cursor(wormedit::ui::nuklear::resize_cursor_t::horizontal);
    // A press without movement leaves the automatic width alone.
    region.moved = step.moved;
    if (region.moved)
        input.action->compose.timing_region.width_pixels = std::max(
            wormedit::ui::compose_edge_handle_dragged_value(region.anchor_width, region.capture.anchor.anchor_x, input.pointer_x),
            wormedit::ui::compose_timing_lane_minimum_width);
    if (input.left_released) {
        region.capture.cancel();
        region.drag_active = region.moved = false;
    }
    return true;
}
static auto timing_region_double_clicked(const ComposePointerEventContext& input,
    const worm_ui_nuklear_pointer_click_t* clicks, std::size_t count) -> bool {
    for (const auto& click : std::span(clicks, count)) {
        if (click.x < input.viewport.x || click.x >= input.viewport.x + input.viewport.w ||
            click.y < input.viewport.y || click.y >= input.viewport.y + input.viewport.h) continue;
        const auto x = wormedit::ui::screen_length_to_view(click.x - input.viewport.x,
            input.view->viewport_width_pixels, input.viewport.w);
        const auto y = wormedit::ui::screen_length_to_view(click.y - input.viewport.y,
            input.view->viewport_height_pixels, input.viewport.h);
        if (is_timing_region_resize_edge(input, x, y)) return true;
    }
    return false;
}
auto process_timing_region_resize(const ComposePointerEventContext& input,
    const worm_ui_nuklear_pointer_click_t* double_clicks, std::size_t double_click_count,
    bool other_pointer_captured) -> bool {
    auto& region = state.timing_region;
    region.hovered = false;
    if (region.restore_pending) {
        input.action->compose.timing_region.width_pixels = region.anchor_width;
        region.restore_pending = false;
    }
    if (update_timing_region_resize(input)) return true;
    const auto& view = *input.view;
    if (other_pointer_captured || !input.window_focused || wormedit::ui::nuklear::frontend::is_compose_input_occluded(view) || !view.scene_available)
        return false;
    // Double-click returns to the automatic width.
    if (timing_region_double_clicked(input, double_clicks, double_click_count)) {
        input.action->compose.timing_region.width_reset = true;
        region.hovered = true;
        return true;
    }
    if (input.pointer_inside && is_timing_region_resize_edge(input, input.pointer_x, input.pointer_y)) {
        region.hovered = true;
        wormedit::ui::nuklear::request_resize_cursor(wormedit::ui::nuklear::resize_cursor_t::horizontal);
    }
    if (!input.pointer_started_in_view || !input.left_down ||
        !is_timing_region_resize_edge(input, input.pointer_started_x, input.pointer_started_y)) return false;
    if (!region.capture.begin(view, input.pointer_started_x, input.pointer_started_y, false)) return false;
    region.drag_active = true;
    region.moved = false;
    region.anchor_width = wormedit::ui::compose_timing_right(view) - compose_measure_rail_width;
    return update_timing_region_resize(input);
}
static auto resource_pointer_can_start(const ComposePointerEventContext& input,
                                       bool paint_pointer_consumed) -> bool {
    const auto& view = *input.view;
    return !paint_pointer_consumed &&
           wormedit::ui::compose_notes_editable(compose_mode_of(view)) &&
           state.resource_picker.resource_pointer_mode != worm_ui_nuklear_compose_resource_pointer_mode_t::off &&
           view.scene_available && input.pointer_started_in_view && input.window_focused &&
           input.shortcut_event_count == 0 &&
           (input.pointer_modifiers & input.any_pointer_modifier) == 0 &&
           !input.compose_note_double_click_in_view && !input.compose_pointer_captured &&
           !state.note_move.note_move_candidate_active && !state.area_selection.area_selection_candidate_active &&
           !view.note_paint_mode_active && !view.semantic_layers->paint_mode_active && !view.resource_paint_mode_active;
}

static bool open_bga_stack_for_event(const wormedit::ui::compose_view_t& view, std::uint64_t event_id) {
    if (event_id == 0) return false;
    const auto events = std::span(view.bga_events);
    const auto target = std::ranges::find(events, wormedit::object_id_t{event_id}, &wormedit::ui::compose_bga_event_view_t::event_id);
    if (target == events.end() || target->overlap_count <=
            WORM_UI_COMPOSE_BGA_OVERLAP_STACK_THRESHOLD) return false;
    state.bga_stack.open = true;
    state.bga_stack.release_pending = true;
    state.bga_stack.project_id = view.project_id.value;
    state.bga_stack.chart_id = view.chart_id.value;
    state.bga_stack.revision = view.document_revision;
    state.bga_stack.row = target->canvas_row;
    state.bga_stack.kind = static_cast<std::uint8_t>(target->kind);
    return true;
}

static bool prepare_bga_pointer_target(const wormedit::ui::compose_view_t& view, double x, double y,
                                       bool& in_placement_pane, std::uint64_t& target_id) {
    in_placement_pane = view.bga_lane_visible && view.bga_lane_bounds.contains(x, y);
    target_id = compose_bga_event_at(&view, x, y);
    return open_bga_stack_for_event(view, target_id);
}

static void set_bga_pointer_kind(wormedit::ui::compose_ui_window_t* action, std::uint8_t role,
                                 const wormedit::ui::compose_view_t& view, double x, double y) {
    if (role != WORM_UI_COMPOSE_RESOURCE_ROLE_BGA || action->input.compose_inputs.size() == 0) return;
    auto& output = action->input.compose_inputs[action->input.compose_inputs.size() - 1];
    output.bga_lane = wormedit::ui::make_bga_lane_target(view.bga_lane_at(x, y));
}

auto begin_compose_resource_pointer(const ComposePointerEventContext& input,
                                           bool paint_pointer_consumed) -> bool {
    if (compose_area_pointer_consumed()) return true;
    const auto& view = *input.view;
    auto* action = input.action;
    if (!resource_pointer_can_start(input, paint_pointer_consumed)) return false;
    const auto role = state.resource_picker.resource_filter == worm_ui_nuklear_compose_resource_filter_t::sample
                          ? WORM_UI_COMPOSE_RESOURCE_ROLE_SAMPLE
                      : state.resource_picker.resource_filter == worm_ui_nuklear_compose_resource_filter_t::bgm
                          ? WORM_UI_COMPOSE_RESOURCE_ROLE_BGM
                          : WORM_UI_COMPOSE_RESOURCE_ROLE_BGA;
    uint64_t target_lane_id = 0;
    bool in_placement_pane = input.pointer_started_in_note_field;
    if (role == WORM_UI_COMPOSE_RESOURCE_ROLE_BGM) {
        in_placement_pane = false;
        for (size_t index = 0; index < view.bgm_lanes.size(); ++index) {
            const auto& lane = view.bgm_lanes[index];
            if (input.pointer_started_x >= lane.bounds.left &&
                input.pointer_started_x < lane.bounds.right &&
                input.pointer_started_y >= lane.bounds.top &&
                input.pointer_started_y < lane.bounds.bottom) {
                target_lane_id = lane.source_lane_id.value;
                in_placement_pane = true;
                break;
            }
        }
    } else if (role == WORM_UI_COMPOSE_RESOURCE_ROLE_BGA) {
        if (prepare_bga_pointer_target(view, input.pointer_started_x,
                input.pointer_started_y, in_placement_pane, target_lane_id)) return true;
    }
    const auto existing_note = role == WORM_UI_COMPOSE_RESOURCE_ROLE_SAMPLE &&
                               compose_point_hits_note(&view, input.pointer_started_x,
                                                       input.pointer_started_y);
    const auto existing_bgm = role == WORM_UI_COMPOSE_RESOURCE_ROLE_BGM &&
                              compose_bgm_event_at(&view, input.pointer_started_x,
                                                   input.pointer_started_y) != 0;
    if (!in_placement_pane || existing_note ||
        (existing_bgm && state.resource_picker.resource_pointer_mode ==
                             worm_ui_nuklear_compose_resource_pointer_mode_t::place))
        return false;
    const auto replacing = state.resource_picker.resource_pointer_mode ==
                           worm_ui_nuklear_compose_resource_pointer_mode_t::replace;
    if (replacing && role == WORM_UI_COMPOSE_RESOURCE_ROLE_BGM)
        target_lane_id = compose_bgm_event_at(&view, input.pointer_started_x,
                                              input.pointer_started_y);
    if (replacing && role == WORM_UI_COMPOSE_RESOURCE_ROLE_BGA && target_lane_id == 0)
        return false;
    append_compose_input(action,
                         replacing ? WORM_UI_COMPOSE_INPUT_RESOURCE_POINTER_REPLACE
                                   : WORM_UI_COMPOSE_INPUT_RESOURCE_POINTER_PLACE,
                         input.pointer_started_x, input.pointer_started_y, target_lane_id, false,
                         wormedit::editor_area_selection_mode_t::replace,
                         wormedit::editor_navigation_action_t::cursor_backward,
                         state.resource_picker.armed_resource_id, role);
    set_bga_pointer_kind(action, role, view, input.pointer_started_x, input.pointer_started_y);
    return true;
}

auto selected_bmson_lane_at(const ComposePointerEventContext& input,
                                   double x, double y) -> bool {
    const auto& view = *input.view;
    for (size_t index = 0; index < view.bgm_lanes.size(); ++index) {
        const auto& lane = view.bgm_lanes[index];
        if (lane.source_lane_id.value == view.selected_bmson_source_lane_id.value &&
            x >= lane.bounds.left && x < lane.bounds.right &&
            y >= lane.bounds.top && y < lane.bounds.bottom)
            return true;
    }
    return false;
}

static auto bmson_move_lane_at(const ComposePointerEventContext& input,
                               double x, double y) -> uint64_t {
    const auto& view = *input.view;
    for (size_t index = 0; index < view.bgm_lanes.size(); ++index) {
        const auto& lane = view.bgm_lanes[index];
        if (x >= lane.bounds.left && x < lane.bounds.right &&
            y >= lane.bounds.top && y < lane.bounds.bottom &&
            (view.selected_bmson_bgm_event_id.value == 0 ||
             lane.source_lane_id.value == view.selected_bmson_source_lane_id.value))
            return lane.source_lane_id.value;
    }
    return 0;
}

auto bmson_razor_input_kind() -> WormUiComposeInputKind {
    return state.bmson_input.bmson_razor_mode == worm_ui_nuklear_bmson_razor_mode_t::restart
               ? WORM_UI_COMPOSE_INPUT_BMSON_RAZOR_RESTART
               : WORM_UI_COMPOSE_INPUT_BMSON_RAZOR_CONTINUE;
}

static auto bmson_razor_can_start(const ComposePointerEventContext& input,
                                  bool paint_pointer_consumed) -> bool {
    const auto& view = *input.view;
    return !paint_pointer_consumed && !input.compose_pointer_captured && view.scene_available &&
           input.window_focused && input.shortcut_event_count == 0 && input.left_down &&
           input.pointer_started_in_view &&
           state.bmson_input.bmson_razor_mode != worm_ui_nuklear_bmson_razor_mode_t::off &&
           bmson_razor_eligible(view) &&
           (input.pointer_modifiers & input.any_pointer_modifier) == 0 &&
           selected_bmson_lane_at(input, input.pointer_started_x, input.pointer_started_y);
}

static void update_active_bmson_razor(const ComposePointerEventContext& input) {
    const auto& view = *input.view;
    auto& action = *input.action;
    const auto input_kind = bmson_razor_input_kind();
    if (!input.window_focused || !view.scene_available ||
        state.bmson_input.bmson_razor_mode == worm_ui_nuklear_bmson_razor_mode_t::off ||
        input.shortcut_event_count != 0 ||
        (input.pointer_modifiers & input.any_pointer_modifier) != 0 ||
        (!input.left_down && !input.left_released)) {
        state.bmson_input.bmson_razor_pointer_active = false;
    } else if (input.left_released) {
        if (input.pointer_inside && selected_bmson_lane_at(input, input.pointer_x, input.pointer_y) &&
            std::abs(input.pointer_y - state.bmson_input.bmson_razor_last_y_pixels) > 0.1)
            append_compose_input(&action, input_kind, input.pointer_x, input.pointer_y, 0, false,
                                 wormedit::editor_area_selection_mode_t::replace,
                                 wormedit::editor_navigation_action_t::cursor_backward,
                                 view.selected_bmson_bgm_event_id.value);
        state.bmson_input.bmson_razor_pointer_active = false;
    } else if (input.left_down && nk_input_is_mouse_moved(&input.context->input) &&
               input.pointer_inside && selected_bmson_lane_at(input, input.pointer_x, input.pointer_y) &&
               std::abs(input.pointer_y - state.bmson_input.bmson_razor_last_y_pixels) > 0.1) {
        append_compose_input(&action, input_kind, input.pointer_x, input.pointer_y, 0, false,
                             wormedit::editor_area_selection_mode_t::replace,
                             wormedit::editor_navigation_action_t::cursor_backward,
                             view.selected_bmson_bgm_event_id.value);
        state.bmson_input.bmson_razor_last_y_pixels = input.pointer_y;
    }
}

auto process_bmson_razor_pointer(const ComposePointerEventContext& input,
                                        bool paint_pointer_consumed) -> bool {
    if (compose_area_pointer_consumed()) return true;
    if (state.bmson_input.bmson_razor_mode != worm_ui_nuklear_bmson_razor_mode_t::off &&
        !bmson_razor_eligible(*input.view))
        state.bmson_input.bmson_razor_mode = worm_ui_nuklear_bmson_razor_mode_t::off;
    if (state.bmson_input.bmson_razor_pointer_active) {
        update_active_bmson_razor(input);
        return true;
    }
    if (!bmson_razor_can_start(input, paint_pointer_consumed)) return paint_pointer_consumed;
    append_compose_input(input.action, bmson_razor_input_kind(), input.pointer_started_x,
                         input.pointer_started_y, 0, false,
                         wormedit::editor_area_selection_mode_t::replace,
                         wormedit::editor_navigation_action_t::cursor_backward,
                         input.view->selected_bmson_bgm_event_id.value, 0, true);
    state.bmson_input.bmson_razor_pointer_active = !state.input_queue.action_overflowed;
    state.bmson_input.bmson_razor_last_y_pixels = input.pointer_started_y;
    return true;
}

// Holding Ctrl during a drag keeps the dragged objects on their rows, like Y-lock. It reads the
// live keyboard state: input.pointer_modifiers stays latched from the press for the whole drag.
static auto move_y_lock_held(const ComposePointerEventContext&) -> bool {
    return (state.input_queue.pointer_modifiers & SDL_KMOD_CTRL) != 0;
}

static void append_bmson_move_input(const ComposePointerEventContext& input,
                                    WormUiComposeInputKind kind, double x, double y,
                                    uint64_t lane_id) {
    const auto count = input.action->input.compose_inputs.size();
    append_compose_input(input.action, kind, x, y, lane_id, false,
                         wormedit::editor_area_selection_mode_t::replace,
                         wormedit::editor_navigation_action_t::cursor_backward,
                         state.bmson_input.bmson_marker_move_event_id);
    if (input.action->input.compose_inputs.size() > count)
        input.action->input.compose_inputs[count].move_y_lock_held = move_y_lock_held(input);
}

// The playfield lane whose column holds the pointer, or 0 outside the playable field.
static auto field_lane_under_pointer(const ComposePointerEventContext& input) -> uint64_t {
    const auto& view = *input.view;
    if (!input.pointer_inside || input.pointer_x < input.note_field_left || input.pointer_x >= input.note_field_right)
        return 0;
    for (size_t index = 0; index < view.lanes.size(); ++index) {
        const auto& lane = view.lanes[index];
        if (input.pointer_x >= lane.bounds.left && input.pointer_x < lane.bounds.right) return lane.lane_id.value;
    }
    return 0;
}

// Releasing a BGM drag: into a BGM column it moves there, onto a playfield lane it becomes a note,
// anywhere else it is canceled.
static void release_bmson_marker_move(const ComposePointerEventContext& input, uint64_t bgm_lane, uint64_t field_lane) {
    if (bgm_lane != 0) {
        append_bmson_move_input(input, WORM_UI_COMPOSE_INPUT_BMSON_BGM_MOVE_RELEASE, input.pointer_x, input.pointer_y, bgm_lane);
    } else {
        append_bmson_move_input(input, WORM_UI_COMPOSE_INPUT_BMSON_BGM_MOVE_CANCEL, input.pointer_x, input.pointer_y, 0);
        if (field_lane != 0)
            append_compose_input(input.action, WORM_UI_COMPOSE_INPUT_BGM_MOVE_TO_LANE, input.pointer_x, input.pointer_y,
                                 field_lane, false, wormedit::editor_area_selection_mode_t::replace,
                                 wormedit::editor_navigation_action_t::cursor_backward, state.bmson_input.bmson_marker_move_event_id);
    }
    reset_bmson_marker_move_capture();
}

static void update_active_bmson_marker_move(const ComposePointerEventContext& input) {
    const auto lane_id = bmson_move_lane_at(input, input.pointer_x, input.pointer_y);
    const auto field_lane = lane_id == 0 ? field_lane_under_pointer(input) : 0;
    state.bmson_input.bmson_marker_drop_lane = field_lane;
    if (!input.window_focused || !input.view->scene_available || input.shortcut_event_count != 0 ||
        (input.pointer_modifiers & input.any_pointer_modifier & ~SDL_KMOD_CTRL) != 0 ||
        (!input.left_down && !input.left_released)) {
        append_bmson_move_input(input, WORM_UI_COMPOSE_INPUT_BMSON_BGM_MOVE_CANCEL,
                                input.pointer_x, input.pointer_y, lane_id);
        reset_bmson_marker_move_capture();
        return;
    }
    if (input.left_released) {
        release_bmson_marker_move(input, input.pointer_inside ? lane_id : 0, input.pointer_inside ? field_lane : 0);
        return;
    }
    // Over a BGM column the drag previews its move; over a playfield lane it previews its drop;
    // over anything else (the gap between player sides, outside the field) it simply waits.
    if (lane_id != 0 && (nk_input_is_mouse_moved(&input.context->input) ||
                         move_y_lock_held(input) != state.bmson_input.bmson_marker_move_y_lock_held))
        append_bmson_move_input(input, WORM_UI_COMPOSE_INPUT_BMSON_BGM_MOVE_UPDATE,
                                input.pointer_x, input.pointer_y, lane_id);
    state.bmson_input.bmson_marker_move_y_lock_held = move_y_lock_held(input);
}

static void update_bmson_marker_move_candidate(const ComposePointerEventContext& input) {
    if (!input.window_focused || !input.view->scene_available || input.shortcut_event_count != 0 ||
        (input.pointer_modifiers & input.any_pointer_modifier) != 0 ||
        (!input.left_down && !input.left_released)) {
        reset_bmson_marker_move_capture();
        return;
    }
    const auto dx = input.context->input.mouse.pos.x - state.bmson_input.bmson_marker_move_anchor_screen_x;
    const auto dy = input.context->input.mouse.pos.y - state.bmson_input.bmson_marker_move_anchor_screen_y;
    const auto moved_far_enough = std::hypot(dx, dy) >= 4.0f;
    const auto lane_id = bmson_move_lane_at(input, input.pointer_x, input.pointer_y);
    if (input.left_released && moved_far_enough && lane_id == 0 && field_lane_under_pointer(input) != 0) {
        append_compose_input(input.action, WORM_UI_COMPOSE_INPUT_BGM_MOVE_TO_LANE, input.pointer_x, input.pointer_y,
                             field_lane_under_pointer(input), false, wormedit::editor_area_selection_mode_t::replace,
                             wormedit::editor_navigation_action_t::cursor_backward, state.bmson_input.bmson_marker_move_event_id);
        reset_bmson_marker_move_capture();
        return;
    }
    if (input.left_released) {
        if (moved_far_enough && input.pointer_inside && lane_id != 0) {
            append_bmson_move_input(input, WORM_UI_COMPOSE_INPUT_BMSON_BGM_MOVE_BEGIN,
                                    state.bmson_input.bmson_marker_move_anchor_x,
                                    state.bmson_input.bmson_marker_move_anchor_y, 0);
            append_bmson_move_input(input, WORM_UI_COMPOSE_INPUT_BMSON_BGM_MOVE_RELEASE,
                                    input.pointer_x, input.pointer_y, lane_id);
        } else {
            append_bmson_move_input(input, WORM_UI_COMPOSE_INPUT_BGM_EVENT_CLICK,
                                    state.bmson_input.bmson_marker_move_anchor_x,
                                    state.bmson_input.bmson_marker_move_anchor_y, 0);
        }
        reset_bmson_marker_move_capture();
    } else if (input.left_down && moved_far_enough) {
        append_bmson_move_input(input, WORM_UI_COMPOSE_INPUT_BMSON_BGM_MOVE_BEGIN,
                                state.bmson_input.bmson_marker_move_anchor_x,
                                state.bmson_input.bmson_marker_move_anchor_y, 0);
        state.bmson_input.bmson_marker_move_candidate_active = false;
        state.bmson_input.bmson_marker_move_active = !state.input_queue.action_overflowed;
        if (state.bmson_input.bmson_marker_move_active && input.pointer_inside && lane_id != 0)
            append_bmson_move_input(input, WORM_UI_COMPOSE_INPUT_BMSON_BGM_MOVE_UPDATE,
                                    input.pointer_x, input.pointer_y, lane_id);
    }
}

// The BGM event under the press, selected or not: dragging an unselected one moves it alone.
static auto bgm_drag_reference(const ComposePointerEventContext& input) -> uint64_t {
    return compose_bgm_event_at(input.view, input.pointer_started_x, input.pointer_started_y);
}

static auto bmson_marker_move_can_start(const ComposePointerEventContext& input,
                                        bool paint_pointer_consumed) -> bool {
    const auto& view = *input.view;
    return !paint_pointer_consumed && !input.compose_pointer_captured && view.scene_available &&
           input.pointer_started_in_view && input.left_down && input.window_focused &&
           input.shortcut_event_count == 0 &&
           (input.pointer_modifiers & input.any_pointer_modifier) == 0 &&
           state.bmson_input.bmson_razor_mode == worm_ui_nuklear_bmson_razor_mode_t::off &&
           state.resource_picker.resource_pointer_mode == worm_ui_nuklear_compose_resource_pointer_mode_t::off &&
           !view.note_paint_mode_active && !view.semantic_layers->paint_mode_active && !view.resource_paint_mode_active &&
           bgm_drag_reference(input) != 0;
}

static void begin_bmson_marker_move_candidate(const ComposePointerEventContext& input) {
    state.bmson_input.bmson_marker_move_candidate_active = true;
    state.bmson_input.bmson_marker_move_event_id = bgm_drag_reference(input);
    state.bmson_input.bmson_marker_move_anchor_x = input.pointer_started_x;
    state.bmson_input.bmson_marker_move_anchor_y = input.pointer_started_y;
    state.bmson_input.bmson_marker_move_anchor_screen_x = input.left_clicked_screen_x;
    state.bmson_input.bmson_marker_move_anchor_screen_y = input.left_clicked_screen_y;
}

auto process_bmson_marker_move_pointer(const ComposePointerEventContext& input,
                                              bool paint_pointer_consumed) -> bool {
    if (compose_area_pointer_consumed()) return true;
    if (state.bmson_input.bmson_marker_move_active) {
        update_active_bmson_marker_move(input);
        return true;
    }
    if (state.bmson_input.bmson_marker_move_candidate_active) {
        update_bmson_marker_move_candidate(input);
        return true;
    }
    if (!bmson_marker_move_can_start(input, paint_pointer_consumed)) return paint_pointer_consumed;
    begin_bmson_marker_move_candidate(input);
    return true;
}

namespace {
auto resource_paint_intersects(const wormedit::ui::compose_rect_t& bounds,
    double x0, double y0, double x1, double y1) -> bool {
    const SDL_FRect rect{static_cast<float>(bounds.left), static_cast<float>(bounds.top),
        static_cast<float>(bounds.right - bounds.left), static_cast<float>(bounds.bottom - bounds.top)};
    auto begin_x = static_cast<float>(x0), begin_y = static_cast<float>(y0);
    auto end_x = static_cast<float>(x1), end_y = static_cast<float>(y1);
    return SDL_GetRectAndLineIntersectionFloat(&rect, &begin_x, &begin_y, &end_x, &end_y);
}
void queue_resource_paint_target(const ComposePointerEventContext& input,
    const wormedit::ui::compose_rect_t& bounds, wormedit::object_id_t id) {
    if (state.input_queue.action_overflowed || !resource_paint_intersects(bounds,
        state.pointer_capture.resource_paint_last_x, state.pointer_capture.resource_paint_last_y,
        input.pointer_x, input.pointer_y)) return;
    append_compose_input(input.action, WORM_UI_COMPOSE_INPUT_RESOURCE_PAINT_UPDATE,
                         input.pointer_x, input.pointer_y);
    if (!state.input_queue.action_overflowed) input.action->input.compose_inputs.back().object_id = id;
}
void queue_resource_paint_pointer(const ComposePointerEventContext& input, std::size_t phase) {
    if (phase == 0) {
        state.pointer_capture.resource_paint_last_x = input.pointer_started_x;
        state.pointer_capture.resource_paint_last_y = input.pointer_started_y;
        append_compose_input(input.action, WORM_UI_COMPOSE_INPUT_RESOURCE_PAINT_BEGIN,
                             input.pointer_started_x, input.pointer_started_y);
    }
    for (const auto& note : input.view->note_endpoints)
        queue_resource_paint_target(input, note.bounds, note.note_id);
    for (const auto& hold : input.view->hold_bodies)
        queue_resource_paint_target(input, hold.bounds, hold.note_id);
    state.pointer_capture.resource_paint_last_x = input.pointer_x;
    state.pointer_capture.resource_paint_last_y = input.pointer_y;
    if (phase == 2 && !state.input_queue.action_overflowed)
        append_compose_input(input.action, WORM_UI_COMPOSE_INPUT_RESOURCE_PAINT_RELEASE,
                             input.pointer_x, input.pointer_y);
}

struct object_paint_pointer_t {
    bool& active;
    bool enabled{};
    bool accepts_bgm{};
    bool can_start_empty{};
    SDL_Keymod allowed_modifiers{SDL_KMOD_NONE};
    std::array<WormUiComposeInputKind, 3> kinds;

    void queue(const ComposePointerEventContext& input, std::size_t phase) const {
        if (can_start_empty) { queue_resource_paint_pointer(input, phase); return; }
        append_compose_input(input.action, kinds[phase],
            phase == 0 ? input.paint_anchor_x : input.paint_pointer_x,
            phase == 0 ? input.paint_anchor_y : input.paint_pointer_y);
        if (phase == 0 && !state.input_queue.action_overflowed)
            input.action->input.compose_inputs.back().paint_intent = (input.pointer_modifiers & SDL_KMOD_ALT) != 0 ? 2 : 1;
    }
    auto has_target(const ComposePointerEventContext& input) const -> bool {
        return can_start_empty || compose_point_hits_note(input.view, input.paint_anchor_x, input.paint_anchor_y) ||
            (accepts_bgm && compose_bgm_event_at(input.view, input.paint_anchor_x, input.paint_anchor_y) != 0);
    }
    void revise(const ComposePointerEventContext& input) const {
        const auto& view = *input.view;
        if (!input.window_focused || !view.scene_available || !enabled ||
            input.shortcut_event_count != 0 ||
            (input.pointer_modifiers & input.any_pointer_modifier & ~allowed_modifiers) != 0 ||
            (!input.left_down && !input.left_released)) {
            append_compose_cancel_once(input.action);
            active = false;
        } else if (input.left_released) {
            queue(input, 2);
            active = false;
        } else if (input.left_down && nk_input_is_mouse_moved(&input.context->input)) {
            queue(input, 1);
        }
    }

    auto process(const ComposePointerEventContext& input, bool& consumed) const -> bool {
        if (compose_area_pointer_consumed()) return true;
        if (state.input_queue.action_overflowed) return false;
        if (active) { consumed = true; revise(input); return true; }
        if (!input.view->scene_available || !enabled || !input.pointer_started_in_view ||
            !input.window_focused || input.shortcut_event_count != 0 ||
            (input.pointer_modifiers & input.any_pointer_modifier & ~allowed_modifiers) != 0 ||
            state.pointer_capture.pointer_hold_active || state.range_selection.lane_hold_active ||
            state.area_selection.area_selection_active || state.area_selection.area_selection_candidate_active)
            return false;
        consumed = true;
        if (can_start_empty && !input.pointer_started_in_note_field) return true;
        if (has_target(input)) {
            queue(input, 0);
            active = !state.input_queue.action_overflowed && input.left_down;
            if (!state.input_queue.action_overflowed && !input.left_down) queue(input, 2);
        }
        return true;
    }
};
}

auto process_resource_paint_pointer(const ComposePointerEventContext& input, bool& consumed) -> bool {
    return object_paint_pointer_t{.active = state.pointer_capture.resource_paint_pointer_active,
        .enabled = input.view->resource_paint_mode_active, .can_start_empty = true,
        .kinds = {WORM_UI_COMPOSE_INPUT_RESOURCE_PAINT_BEGIN, WORM_UI_COMPOSE_INPUT_RESOURCE_PAINT_UPDATE,
                  WORM_UI_COMPOSE_INPUT_RESOURCE_PAINT_RELEASE}}.process(input, consumed);
}

auto process_semantic_layer_paint_pointer(const ComposePointerEventContext& input, bool& consumed) -> bool {
    return object_paint_pointer_t{.active = state.pointer_capture.semantic_layer_paint_pointer_active,
        .enabled = input.view->semantic_layers->paint_mode_active, .accepts_bgm = true,
        .allowed_modifiers = SDL_KMOD_ALT,
        .kinds = {WORM_UI_COMPOSE_INPUT_SEMANTIC_LAYER_PAINT_BEGIN, WORM_UI_COMPOSE_INPUT_SEMANTIC_LAYER_PAINT_UPDATE,
                  WORM_UI_COMPOSE_INPUT_SEMANTIC_LAYER_PAINT_RELEASE}}.process(input, consumed);
}


// The BGM source lane under a Draw press. On a BMSON chart only packed (non-stem) columns
// resolve here; stem lanes keep their own point capture and are never drawn as strokes.
static auto bgm_draw_lane_at(const wormedit::ui::compose_view_t& view, double x, double y)
    -> const wormedit::ui::compose_bgm_lane_view_t* {
    for (const auto& lane : std::span(view.bgm_lanes))
        if (!(view.bmson_tools_available && lane.stem) && x >= lane.bounds.left && x < lane.bounds.right &&
            y >= lane.bounds.top && y < lane.bounds.bottom) return &lane;
    return nullptr;
}

// A sound is the current Draw source and, on BMSON, an ordinary column takes it: it has no stem lane,
// or comes down as its slices.
static auto bgm_draw_source_ready(const wormedit::ui::compose_view_t& view) -> bool {
    return state.pointer_capture.draw_source.is_sound() && state.pointer_capture.draw_source.id.value != 0 &&
           (view.draw_source_is_sliced || (!view.draw_source_stem_lane_id.value && !view.draw_source_is_stem));
}

static void emit_draw_stroke(const ComposePointerEventContext& input,
    WormUiComposeInputKind kind, double x, double y, bool erase = false) {
    auto* action = input.action;
    append_compose_input(action, kind, x, y);
    if (!action->input.compose_inputs.size() || state.input_queue.action_overflowed) return;
    auto& output = action->input.compose_inputs[action->input.compose_inputs.size() - 1];
    output.paint_intent = erase ? 2 : 1;
    output.resource_id = erase ? wormedit::resource_id_t{} : state.pointer_capture.draw_source.id;
    if (kind == WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN) {
        const auto* pressed = erase
            ? bgm_draw_lane_at(*input.view, state.pointer_capture.draw_right_anchor_x, state.pointer_capture.draw_right_anchor_y)
            : bgm_draw_lane_at(*input.view, input.pointer_started_x, input.pointer_started_y);
        state.pointer_capture.draw_stroke_bgm_lane = pressed ? pressed->source_lane_id.value : 0;
    }
    if (state.pointer_capture.draw_stroke_bga) {
        output.resource_role = wormedit::resource_role_t::bga;
        output.bga_lane = wormedit::ui::make_bga_lane_target(input.view->bga_lane_at(x, y));
    } else if (state.pointer_capture.draw_stroke_bgm_lane != 0) {
        output.resource_role = wormedit::resource_role_t::bgm;
        output.lane_id.value = state.pointer_capture.draw_stroke_bgm_lane;
    } else if (!erase && !state.pointer_capture.draw_source.is_sound()) {
        output.resource_id.value = 0;
    }
    if (kind == WORM_UI_COMPOSE_INPUT_NOTE_PAINT_RELEASE) state.pointer_capture.draw_stroke_bgm_lane = 0;
}

void append_note_paint_begin(const ComposePointerEventContext& input) {
    state.pointer_capture.draw_stroke_bga = state.pointer_capture.draw_source.is_bga();
    emit_draw_stroke(input, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN,
        state.pointer_capture.draw_stroke_bga ? input.pointer_started_x : input.paint_anchor_x,
        input.paint_anchor_y);
}

bool process_draw_right_pointer(const ComposePointerEventContext& input) {
    auto& mouse = input.context->input.mouse;
    const auto& button = mouse.buttons[NK_BUTTON_RIGHT];
    if (!input.view->note_paint_mode_active || !input.window_focused ||
        wormedit::ui::nuklear::frontend::is_compose_input_occluded(*input.view) || input.view->timing_focus) {
        if (state.pointer_capture.draw_erase_pointer_active) append_compose_cancel_once(input.action);
        worm_ui_nuklear_reset_draw_right_capture(state);
        return false;
    }
    const auto started_inside = state.pointer_capture.draw_right_screen_x >= input.viewport.x &&
        state.pointer_capture.draw_right_screen_x < input.editor_input_right && state.pointer_capture.draw_right_screen_y >= input.viewport.y &&
        state.pointer_capture.draw_right_screen_y <= input.viewport.y + input.viewport.h;
    if (state.pointer_capture.draw_right_press_pending && !state.pointer_capture.draw_right_candidate && started_inside) {
        state.pointer_capture.draw_right_candidate = true;
        state.pointer_capture.draw_right_anchor_x = wormedit::ui::screen_length_to_view(
            state.pointer_capture.draw_right_screen_x - input.viewport.x, input.view->viewport_width_pixels, input.viewport.w);
        state.pointer_capture.draw_right_anchor_y = wormedit::ui::screen_length_to_view(
            state.pointer_capture.draw_right_screen_y - input.viewport.y, input.view->viewport_height_pixels, input.viewport.h);
    }
    state.pointer_capture.draw_right_press_pending = false;
    if (!state.pointer_capture.draw_right_candidate) { state.pointer_capture.draw_right_release_pending = false; return false; }
    const auto moved = state.pointer_capture.draw_right_dragged ||
        std::hypot(state.pointer_capture.draw_right_current_screen_x - state.pointer_capture.draw_right_screen_x,
            state.pointer_capture.draw_right_current_screen_y - state.pointer_capture.draw_right_screen_y) >= 3.0;
    if (moved && !state.pointer_capture.draw_erase_pointer_active) {
        state.pointer_capture.draw_stroke_bga = input.view->bga_lane_at(
            state.pointer_capture.draw_right_anchor_x, state.pointer_capture.draw_right_anchor_y).has_value();
        emit_draw_stroke(input, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN,
            state.pointer_capture.draw_right_anchor_x, state.pointer_capture.draw_right_anchor_y, true);
        state.pointer_capture.draw_erase_pointer_active = state.pointer_capture.draw_right_dragged = true;
    }
    if (state.pointer_capture.draw_erase_pointer_active) {
        emit_draw_stroke(input, button.down ? WORM_UI_COMPOSE_INPUT_NOTE_PAINT_UPDATE :
            WORM_UI_COMPOSE_INPUT_NOTE_PAINT_RELEASE, input.pointer_x, input.pointer_y, true);
    }
    const auto consumed = state.pointer_capture.draw_erase_pointer_active;
    if (!button.down) {
        worm_ui_nuklear_reset_draw_right_capture(state);
    }
    return consumed;
}

// Hold and Roll need an explicit end, so their press goes to the click-click hold gesture and
// never starts a paint stroke (the core rejects the stroke and the UI would keep updating it).
static auto armed_kind_uses_hold_gesture(const wormedit::ui::compose_view_t& view) -> bool {
    return view.armed_note_kind == wormedit::note_kind_t::hold ||
           view.armed_note_kind == wormedit::note_kind_t::roll;
}

static void update_draw_left_pointer(const ComposePointerEventContext& input) {
    const auto& view = *input.view;
    auto* action = input.action;
    if (!input.window_focused || !view.scene_available || !view.note_paint_mode_active ||
        input.shortcut_event_count != 0 ||
        (input.pointer_modifiers & input.any_pointer_modifier) != 0 ||
        (!input.left_down && !input.left_released)) {
        append_compose_cancel_once(action);
        state.pointer_capture.note_paint_pointer_active = false;
    } else if (input.left_released) {
        emit_draw_stroke(input, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_RELEASE,
            state.pointer_capture.draw_stroke_bga ? input.pointer_x : input.paint_pointer_x, input.paint_pointer_y);
        state.pointer_capture.note_paint_pointer_active = false;
    } else if (input.left_down && nk_input_is_mouse_moved(&input.context->input)) {
        emit_draw_stroke(input, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_UPDATE,
            state.pointer_capture.draw_stroke_bga ? input.pointer_x : input.paint_pointer_x, input.paint_pointer_y);
    }
}

static bool draw_left_can_start(const ComposePointerEventContext& input) {
    const auto& view = *input.view;
    const auto bga = state.pointer_capture.draw_source.is_bga();
    const auto bgm = bgm_draw_source_ready(view) &&
        bgm_draw_lane_at(view, input.pointer_started_x, input.pointer_started_y) != nullptr;
    const auto target = bga ? view.bga_lane_at(input.pointer_started_x,
        input.pointer_started_y).has_value() : (input.pointer_started_in_note_field || bgm);
    // A sample or BGA stroke starts only from a press or a release this frame. The pointer
    // started position is stale between clicks, so hovering must not emit empty strokes.
    if ((bga || bgm) && !input.left_down && !input.left_released) return false;
    return !state.input_queue.action_overflowed && view.scene_available && view.note_paint_mode_active &&
        (bga || bgm || !armed_kind_uses_hold_gesture(view)) && target && input.window_focused &&
        input.shortcut_event_count == 0 &&
        (input.pointer_modifiers & input.any_pointer_modifier) == 0 &&
        !state.pointer_capture.pointer_hold_active && !state.range_selection.lane_hold_active && !state.area_selection.area_selection_active &&
        !state.area_selection.area_selection_candidate_active;
}

static auto bmson_lane_at(const wormedit::ui::compose_view_t& view, double x, double y)
    -> const wormedit::ui::compose_bgm_lane_view_t* {
    for (const auto& lane : std::span(view.bgm_lanes))
        if (x >= lane.bounds.left && x < lane.bounds.right &&
            y >= lane.bounds.top && y < lane.bounds.bottom) return &lane;
    return nullptr;
}

static void finish_bmson_point_capture(const ComposePointerEventContext& input) {
    const auto capture = *state.bmson_input.bmson_point_capture;
    state.bmson_input.bmson_point_capture.reset();
    const auto* lane = bmson_lane_at(*input.view, input.pointer_x, input.pointer_y);
    if (capture.dock && (!lane || !lane->stem || lane->source_lane_id.value != capture.lane)) return;
    const auto kind = capture.packed ? WORM_UI_COMPOSE_INPUT_BMSON_PACKED_DRAW :
        capture.restart ? WORM_UI_COMPOSE_INPUT_BMSON_STEM_POINT_RESTART :
                          WORM_UI_COMPOSE_INPUT_BMSON_STEM_POINT_CONTINUE;
    append_compose_input(input.action, kind, capture.dock ? input.pointer_x : capture.x,
        capture.dock ? input.pointer_y : capture.y, capture.lane);
    if (input.action->input.compose_inputs.size()) {
        auto& output = input.action->input.compose_inputs[input.action->input.compose_inputs.size() - 1];
        output.resource_id.value = capture.resource;
        output.resource_role = capture.dock ? std::optional{wormedit::resource_role_t::bgm} : std::nullopt;
    }
}

static bool bmson_point_capture_current(const ComposePointerEventContext& input) {
    const auto& view = *input.view;
    const auto& capture = *state.bmson_input.bmson_point_capture;
    return input.window_focused && view.scene_available && !wormedit::ui::nuklear::frontend::is_compose_input_occluded(view) && !view.timing_focus &&
        view.note_paint_mode_active && capture.project == view.project_id.value &&
        capture.chart == view.chart_id.value && capture.revision == view.document_revision;
}

static bool bmson_draw_can_start(const ComposePointerEventContext& input) {
    const auto& view = *input.view;
    return view.bmson_tools_available && view.note_paint_mode_active && !view.timing_focus &&
        input.window_focused && !state.pointer_capture.draw_source.is_bga() && input.pointer_inside &&
        input.pointer_started_in_view && !input.shortcut_event_count && !input.compose_pointer_captured &&
        state.bmson_input.bmson_razor_mode == worm_ui_nuklear_bmson_razor_mode_t::off &&
        !compose_bgm_event_at(input.view, input.pointer_started_x, input.pointer_started_y) &&
        !(input.pointer_modifiers & input.any_pointer_modifier & ~SDL_KMOD_SHIFT);
}

static bool packed_draw_source_available(const wormedit::ui::compose_view_t& view) {
    return bgm_draw_source_ready(view);
}

static void show_packed_draw_source_tip(const ComposePointerEventContext& input) {
    const auto& view = *input.view;
    const auto* lane = bmson_lane_at(view, input.pointer_x, input.pointer_y);
    if (!view.note_paint_mode_active || view.timing_focus || !view.bmson_tools_available ||
        !input.pointer_inside || !lane || lane->stem || packed_draw_source_available(view)) return;
    const auto name = view.draw_source_stem_lane_name.c_str() ? view.draw_source_stem_lane_name.c_str() : "";
    wormedit::ui::nuklear::tooltip::text(input.context, (view.draw_source_stem_lane_id.value || view.draw_source_is_stem) ?
        std::string("This source belongs to stem lane ") + name + "." :
        std::string("Pick a keysound source to draw in this packed column."));
}

auto bgm_draw_hover_at(const ComposePointerEventContext& input) -> std::optional<wormedit::ui::bgm_draw_hover_t> {
    const auto& view = *input.view;
    const auto& capture = state.bmson_input.bmson_point_capture;
    if (!input.pointer_inside || !input.window_focused || view.timing_focus || !view.scene_available) return std::nullopt;
    const auto* lane = bmson_lane_at(view, input.pointer_x, input.pointer_y);
    if (!lane) return std::nullopt;
    const bool is_stem = view.bmson_tools_available && lane->stem;
    // A stem dragged in from the Sounds dock always starts anew.
    if (capture && capture->dock)
        return is_stem && lane->source_lane_id.value == capture->lane
            ? std::optional{wormedit::ui::bgm_draw_hover_t{input.pointer_x, input.pointer_y, true}} : std::nullopt;
    const bool can_draw = is_stem ? !state.pointer_capture.draw_source.is_bga() : bgm_draw_source_ready(view);
    if (!view.note_paint_mode_active || view.draw_source_missing || view.paste_active || input.compose_pointer_captured ||
        input.left_down || !can_draw || compose_bgm_event_at(input.view, input.pointer_x, input.pointer_y)) return std::nullopt;
    return wormedit::ui::bgm_draw_hover_t{input.pointer_x, input.pointer_y,
                                          is_stem && (input.pointer_modifiers & SDL_KMOD_SHIFT) != 0};
}

static bool process_bmson_draw_pointer(const ComposePointerEventContext& input) {
    const auto& view = *input.view;
    show_packed_draw_source_tip(input);
    if (state.bmson_input.bmson_point_capture) {
        if (!bmson_point_capture_current(input)) state.bmson_input.bmson_point_capture.reset();
        else if (input.left_released) finish_bmson_point_capture(input);
        else if (!input.left_down) state.bmson_input.bmson_point_capture.reset();
        return true;
    }
    if (!bmson_draw_can_start(input)) return false;
    const auto* lane = bmson_lane_at(view, input.pointer_started_x, input.pointer_started_y);
    if (!lane) return false;
    // Packed columns draw as BGM-style strokes; only the missing-source case stops here.
    if (!lane->stem) return !packed_draw_source_available(view);
    state.bmson_input.bmson_point_capture = worm_ui_nuklear_compose_state_t::bmson_point_capture_t{
        view.project_id.value, view.chart_id.value, view.document_revision, lane->source_lane_id.value,
        state.pointer_capture.draw_source.id.value, input.pointer_started_x, input.pointer_started_y,
        (input.pointer_modifiers & SDL_KMOD_SHIFT) != 0, !lane->stem, false};
    if (!input.left_down) finish_bmson_point_capture(input);
    return true;
}

static auto bgm_draw_press_without_source(const ComposePointerEventContext& input) -> bool {
    const auto& view = *input.view;
    return view.note_paint_mode_active && !bgm_draw_source_ready(view) && input.pointer_started_in_view &&
        (input.left_down || input.left_released) &&
        bgm_draw_lane_at(view, input.pointer_started_x, input.pointer_started_y) != nullptr;
}

void process_note_paint_pointer(const ComposePointerEventContext& input,
                                       bool& paint_pointer_consumed) {
    if (input.view->note_paint_mode_active && input.view->draw_source_missing) {
        if (state.pointer_capture.note_paint_pointer_active || state.bmson_input.bmson_point_capture)
            append_compose_cancel_once(input.action);
        state.pointer_capture.note_paint_pointer_active = false;
        state.bmson_input.bmson_point_capture.reset();
        paint_pointer_consumed = true;
        return;
    }
    if (state.pointer_capture.draw_left_cancelled_until_release) {
        if (!input.left_down) state.pointer_capture.draw_left_cancelled_until_release = false;
        paint_pointer_consumed = true;
        return;
    }
    if (process_bmson_draw_pointer(input)) { paint_pointer_consumed = true; return; }
    if (input.view->paste_active) { paint_pointer_consumed = true; return; }
    if (compose_area_pointer_consumed()) return;
    const auto& view = *input.view;
    if (state.pointer_capture.draw_source.is_bga() && view.note_paint_mode_active &&
        input.pointer_started_in_note_field && !state.pointer_capture.note_paint_pointer_active) {
        paint_pointer_consumed = true;
        return;
    }

    if (!state.input_queue.action_overflowed && state.pointer_capture.note_paint_pointer_active) {
        update_draw_left_pointer(input);
        return;
    }
    // Without a sound there is nothing to draw in a BGM lane; the press must not fall through
    // to a marquee or a selection.
    if (bgm_draw_press_without_source(input)) {
        paint_pointer_consumed = true;
        return;
    }
    if (draw_left_can_start(input)) {
        append_note_paint_begin(input);
        paint_pointer_consumed = true;
        state.pointer_capture.note_paint_pointer_active = !state.input_queue.action_overflowed && input.left_down;
        if (!state.input_queue.action_overflowed && !input.left_down)
            emit_draw_stroke(input, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_RELEASE,
                state.pointer_capture.draw_stroke_bga ? input.pointer_x : input.paint_pointer_x, input.paint_pointer_y);
    }
}

// The pointer is over the BGM area, to the right of the playable field.
static auto note_move_over_bgm_pane(const ComposePointerEventContext& input) -> bool {
    return (input.view->bgm_lanes.size() != 0 || input.view->bms_measure_labels ||
            input.view->bmson_tools_available) && input.pointer_inside &&
           input.pointer_x >= input.note_field_right;
}

// The BGM source lane whose column holds the pointer, or 0 between or beyond the columns.
static auto bgm_lane_under_pointer(const ComposePointerEventContext& input) -> uint64_t {
    const auto& view = *input.view;
    for (size_t index = 0; index < view.bgm_lanes.size(); ++index) {
        const auto& lane = view.bgm_lanes[index];
        if (input.pointer_x >= lane.bounds.left && input.pointer_x < lane.bounds.right)
            return lane.source_lane_id.value;
    }
    return 0;
}

static void append_note_move_input(const ComposePointerEventContext& input,
                                    WormUiComposeInputKind kind) {
    const auto count = input.action->input.compose_inputs.size();
    append_compose_input(input.action, kind, input.pointer_x, input.pointer_y,
                         bgm_lane_under_pointer(input));
    if (input.action->input.compose_inputs.size() > count) {
        input.action->input.compose_inputs[count].note_move_to_bgm = note_move_over_bgm_pane(input);
        input.action->input.compose_inputs[count].move_y_lock_held = move_y_lock_held(input);
    }
}

static auto update_note_move_candidate(const ComposePointerEventContext& input,
                                      bool paint_pointer_consumed) -> bool {
    if (state.input_queue.action_overflowed || paint_pointer_consumed || !state.note_move.note_move_candidate_active)
        return false;
    if (!input.window_focused || (!input.left_down && !input.left_released)) {
        state.note_move.note_move_candidate_active = false;
    } else if (input.left_released) {
        if (state.note_move.note_move_select_on_release)
            append_compose_input(input.action, WORM_UI_COMPOSE_INPUT_POINTER_CLICK,
                                 state.note_move.note_move_anchor_x, state.note_move.note_move_anchor_y,
                                 0, false, state.note_move.selection_mode);
        state.note_move.note_move_candidate_active = false;
    } else if (input.left_down && state.note_move.selection_mode == wormedit::editor_area_selection_mode_t::replace &&
               wormedit::ui::compose_notes_editable(compose_mode_of(*input.view))) {
        constexpr float drag_threshold_pixels = 4.0f;
        const auto dx = input.context->input.mouse.pos.x - state.note_move.note_move_anchor_screen_x;
        const auto dy = input.context->input.mouse.pos.y - state.note_move.note_move_anchor_screen_y;
        if (std::hypot(dx, dy) >= drag_threshold_pixels) {
            append_compose_input(input.action, WORM_UI_COMPOSE_INPUT_NOTE_MOVE_BEGIN,
                                 state.note_move.note_move_anchor_x, state.note_move.note_move_anchor_y);
            state.note_move.note_move_candidate_active = false;
            state.note_move.note_move_active = !state.input_queue.action_overflowed;
            if (state.note_move.note_move_active)
                append_note_move_input(input, WORM_UI_COMPOSE_INPUT_NOTE_MOVE_UPDATE);
        }
    }
    return true;
}

static auto update_note_move_active(const ComposePointerEventContext& input,
                                    bool paint_pointer_consumed) -> bool {
    if (state.input_queue.action_overflowed || paint_pointer_consumed || !state.note_move.note_move_active)
        return false;
    if (!input.window_focused || (!input.left_down && !input.left_released)) {
        append_compose_input(input.action, WORM_UI_COMPOSE_INPUT_CANCEL_GESTURE);
        state.note_move.note_move_active = false;
    } else if (input.left_released) {
        append_note_move_input(input, WORM_UI_COMPOSE_INPUT_NOTE_MOVE_RELEASE);
        state.note_move.note_move_active = false;
    } else if (input.left_down && (nk_input_is_mouse_moved(&input.context->input) ||
                                   move_y_lock_held(input) != state.note_move.note_move_y_lock_held)) {
        append_note_move_input(input, WORM_UI_COMPOSE_INPUT_NOTE_MOVE_UPDATE);
    }
    state.note_move.note_move_y_lock_held = move_y_lock_held(input);
    return true;
}

static void reset_bar_line_move_capture() {
    state.bar_line_move = {};
}

static void append_bar_line_select(const ComposePointerEventContext& input,
                                   std::uint64_t measure_id) {
    append_compose_input(input.action, WORM_UI_COMPOSE_INPUT_BAR_LINE_SELECT,
                         input.pointer_x, input.pointer_y, 0, false,
                         wormedit::editor_area_selection_mode_t::replace,
                         wormedit::editor_navigation_action_t::cursor_backward, measure_id);
}

static auto update_bar_line_move_capture(const ComposePointerEventContext& input) -> bool {
    auto& move = state.bar_line_move;
    if (!move.capture.active) return false;
    const auto valid = input.window_focused && input.view->measure_lane.visible &&
        !state.input_queue.action_overflowed && move.capture.matches(*input.view);
    const auto continuation = move.capture.anchor.advance(
        {.down = input.left_down,
         .released = input.left_released,
         .x = input.context->input.mouse.pos.x,
         .y = input.context->input.mouse.pos.y},
        valid, pointer_drag_release_policy_t::latched_planar, move.active);
    if (continuation.phase == pointer_drag_phase_t::cancel) {
        if (state.bar_line_move.active)
            append_compose_input(input.action, WORM_UI_COMPOSE_INPUT_CANCEL_GESTURE);
        reset_bar_line_move_capture();
        return true;
    }
    state.bar_line_move.current_y = input.pointer_y;
    if (input.left_released) {
        if (state.bar_line_move.active)
            append_compose_input(input.action, WORM_UI_COMPOSE_INPUT_BAR_LINE_MOVE_RELEASE,
                                 input.pointer_x, input.pointer_y, 0, false,
                                 wormedit::editor_area_selection_mode_t::replace,
                                 wormedit::editor_navigation_action_t::cursor_backward,
                                 state.bar_line_move.measure_id);
        else if (state.bar_line_move.select_on_release)
            append_bar_line_select(input, state.bar_line_move.measure_id);
        reset_bar_line_move_capture();
        return true;
    }
    if (!state.bar_line_move.active && continuation.moved) {
        append_compose_input(input.action, WORM_UI_COMPOSE_INPUT_BAR_LINE_MOVE_BEGIN,
                             state.bar_line_move.anchor_x, state.bar_line_move.anchor_y, 0, false,
                             wormedit::editor_area_selection_mode_t::replace,
                             wormedit::editor_navigation_action_t::cursor_backward,
                             state.bar_line_move.measure_id);
        state.bar_line_move.active = !state.input_queue.action_overflowed;
    }
    if (state.bar_line_move.active && nk_input_is_mouse_moved(&input.context->input))
        append_compose_input(input.action, WORM_UI_COMPOSE_INPUT_BAR_LINE_MOVE_UPDATE,
                             input.pointer_x, input.pointer_y, 0, false,
                             wormedit::editor_area_selection_mode_t::replace,
                             wormedit::editor_navigation_action_t::cursor_backward,
                             state.bar_line_move.measure_id);
    return true;
}

static auto begin_bar_line_move_capture(const ComposePointerEventContext& input,
                                        bool paint_pointer_consumed) -> bool {
    const auto& view = *input.view;
    if (state.input_queue.action_overflowed || paint_pointer_consumed || !view.scene_available ||
        !view.measure_lane.visible || !input.window_focused || !input.left_down ||
        !input.pointer_started_in_view || state.bar_line_move.capture.active ||
        (input.pointer_modifiers & input.any_pointer_modifier) != 0 ||
        compose_selection_mode(input.pointer_modifiers) != wormedit::editor_area_selection_mode_t::replace)
        return false;
    const auto* line = wormedit::ui::compose_bar_line_at(
        view, input.pointer_started_x, input.pointer_started_y);
    if (!line) return false;
    if (!state.bar_line_move.capture.begin(
            view, input.left_clicked_screen_x, input.left_clicked_screen_y, false))
        return false;
    state.bar_line_move.select_on_release = view.measure_lane.is_selected(line->measure_id);
    state.bar_line_move.measure_id = line->measure_id.value;
    state.bar_line_move.anchor_x = input.pointer_started_x;
    state.bar_line_move.anchor_y = input.pointer_started_y;
    state.bar_line_move.current_y = input.pointer_started_y;
    if (!state.bar_line_move.select_on_release)
        append_bar_line_select(input, state.bar_line_move.measure_id);
    return true;
}

static bool area_selection_drag_threshold_reached(const ComposePointerEventContext& input) {
    const auto dx = input.context->input.mouse.pos.x - state.area_selection.area_selection_anchor_screen_x;
    const auto dy = input.context->input.mouse.pos.y - state.area_selection.area_selection_anchor_screen_y;
    return std::hypot(dx, dy) >= 4.0f;
}

static auto request_pointer_hold(const ComposePointerEventContext& input,
                                 double x, double y, bool without_alt) -> bool {
    append_compose_input(input.action, WORM_UI_COMPOSE_INPUT_ALT_POINTER_BEGIN,
                         x, y);
    worm_ui_nuklear_tag_last_compose_input_sound(state, *input.view, *input.action);
    state.pointer_capture.pointer_hold_begin_pending = !state.input_queue.action_overflowed;
    state.pointer_capture.pointer_hold_without_alt = without_alt && state.pointer_capture.pointer_hold_begin_pending;
    return state.pointer_capture.pointer_hold_begin_pending;
}

static void emit_pointer_hold_motion(const ComposePointerEventContext& input, bool released) {
    append_compose_input(input.action,
                         released ? WORM_UI_COMPOSE_INPUT_ALT_POINTER_RELEASE
                                  : WORM_UI_COMPOSE_INPUT_ALT_POINTER_UPDATE,
                         input.pointer_x, input.pointer_y);
    if (released) {
        state.pointer_capture.pointer_hold_begin_pending = false;
        state.pointer_capture.pointer_hold_active = false;
        state.pointer_capture.pointer_hold_without_alt = false;
    }
}

// With Hold/Roll armed, a drag starts the same pointer lifecycle as Alt/Option.
static void begin_pointer_hold_drag(const ComposePointerEventContext& input, bool released) {
    state.area_selection.area_selection_candidate_active = false;
    if (request_pointer_hold(input, state.area_selection.area_selection_anchor_x,
                             state.area_selection.area_selection_anchor_y, true))
        emit_pointer_hold_motion(input, released);
}

static void begin_area_selection_drag(const ComposePointerEventContext& input, bool released) {
    if (input.view->note_paint_mode_active && armed_kind_uses_hold_gesture(*input.view)) {
        begin_pointer_hold_drag(input, released);
        return;
    }
    append_compose_input(input.action, WORM_UI_COMPOSE_INPUT_AREA_SELECTION_BEGIN,
                         state.area_selection.area_selection_anchor_x, state.area_selection.area_selection_anchor_y,
                         0, false, state.area_selection.area_selection_mode);
    state.area_selection.area_selection_candidate_active = false;
    state.area_selection.area_selection_active = !state.input_queue.action_overflowed;
    if (!state.area_selection.area_selection_active) return;
    append_compose_input(input.action, WORM_UI_COMPOSE_INPUT_AREA_SELECTION_UPDATE,
                         input.pointer_x, input.pointer_y);
    if (released) {
        append_compose_input(input.action, WORM_UI_COMPOSE_INPUT_AREA_SELECTION_RELEASE,
                             input.pointer_x, input.pointer_y);
        state.area_selection.area_selection_active = false;
    }
}

static void release_compose_selection_click(const ComposePointerEventContext& input) {
    if (state.area_selection.area_selection_anchor_x >= input.note_field_left &&
        state.area_selection.area_selection_anchor_x < input.note_field_right) {
        append_compose_input(input.action, WORM_UI_COMPOSE_INPUT_POINTER_CLICK,
                             state.area_selection.area_selection_anchor_x, state.area_selection.area_selection_anchor_y,
                             0, false, state.area_selection.area_selection_mode);
        worm_ui_nuklear_tag_last_compose_input_sound(state, *input.view, *input.action);
    } else if (input.view->bms_measure_labels &&
               state.area_selection.area_selection_anchor_x < compose_measure_rail_width) {
        append_compose_input(input.action, WORM_UI_COMPOSE_INPUT_MEASURE_SELECT,
                             state.area_selection.area_selection_anchor_x, state.area_selection.area_selection_anchor_y);
    } else {
        append_compose_input(input.action, WORM_UI_COMPOSE_INPUT_BMSON_EMPTY_SELECT,
                             state.area_selection.area_selection_anchor_x, state.area_selection.area_selection_anchor_y);
    }
}

static auto update_area_selection_candidate(const ComposePointerEventContext& input,
                                            bool paint_pointer_consumed) -> bool {
    if (state.input_queue.action_overflowed || paint_pointer_consumed ||
        !state.area_selection.area_selection_candidate_active)
        return false;
    if (!input.window_focused || (!input.left_down && !input.left_released)) {
        if (input.window_focused)
            append_compose_input(input.action, WORM_UI_COMPOSE_INPUT_CANCEL_GESTURE);
        state.area_selection.area_selection_candidate_active = false;
    } else if (input.left_released) {
        if (area_selection_drag_threshold_reached(input)) {
            begin_area_selection_drag(input, true);
        } else {
            release_compose_selection_click(input);
            state.area_selection.area_selection_candidate_active = false;
        }
    } else if (input.left_down && area_selection_drag_threshold_reached(input)) {
        begin_area_selection_drag(input, false);
    }
    return true;
}

static auto update_area_selection_active(const ComposePointerEventContext& input,
                                         bool paint_pointer_consumed) -> bool {
    if (state.input_queue.action_overflowed || paint_pointer_consumed || !state.area_selection.area_selection_active)
        return false;
    if (!input.window_focused || (!input.left_down && !input.left_released)) {
        append_compose_input(input.action, WORM_UI_COMPOSE_INPUT_CANCEL_GESTURE);
        state.area_selection.area_selection_active = false;
    } else if (input.left_released) {
        append_compose_input(input.action, WORM_UI_COMPOSE_INPUT_AREA_SELECTION_RELEASE,
                             input.pointer_x, input.pointer_y);
        state.area_selection.area_selection_active = false;
    } else if (input.left_down && nk_input_is_mouse_moved(&input.context->input)) {
        append_compose_input(input.action, WORM_UI_COMPOSE_INPUT_AREA_SELECTION_UPDATE,
                             input.pointer_x, input.pointer_y);
    }
    return true;
}

void process_compose_drag_gestures(const ComposePointerEventContext& input,
                                          bool paint_pointer_consumed) {
    if (input.view->paste_active) return;
    if (compose_area_pointer_consumed()) return;
    if (update_bar_line_move_capture(input)) return;
    if (begin_bar_line_move_capture(input, paint_pointer_consumed)) return;
    if (update_note_move_candidate(input, paint_pointer_consumed)) return;
    if (update_note_move_active(input, paint_pointer_consumed)) return;
    if (update_area_selection_candidate(input, paint_pointer_consumed)) return;
    update_area_selection_active(input, paint_pointer_consumed);
}

static auto is_compose_rail_click(const ComposePointerEventContext& input, bool paint_pointer_consumed) -> bool {
    return !state.input_queue.action_overflowed && !paint_pointer_consumed && input.view->scene_available &&
        input.pointer_clicked && input.pointer_inside && input.pointer_x < compose_measure_rail_width &&
        input.window_focused && !state.pointer_capture.pointer_hold_active &&
        !state.range_selection.lane_hold_active && !state.note_move.note_move_active &&
        !state.bar_line_move.active && !state.bar_line_move.capture.active &&
        !state.area_selection.area_selection_active && !state.area_selection.area_selection_candidate_active &&
        !state.timing_drag.timing_stage_drag_active;
}

// The measure lane selects the bar line under the pointer, or in Draw mode places one.
static auto handle_compose_measure_lane_click(const ComposePointerEventContext& input) -> bool {
    const auto& view = *input.view;
    if (!wormedit::ui::is_compose_measure_lane_press(view, input.pointer_started_x, input.pointer_started_y))
        return false;
    if (const auto* line = wormedit::ui::compose_bar_line_at(view, input.pointer_started_x, input.pointer_started_y))
        append_compose_input(input.action, WORM_UI_COMPOSE_INPUT_BAR_LINE_SELECT, input.pointer_x,
                             input.pointer_y, 0, false, compose_selection_mode(input.pointer_modifiers),
                             wormedit::editor_navigation_action_t::cursor_backward, line->measure_id.value);
    else
        append_compose_input(input.action, WORM_UI_COMPOSE_INPUT_BAR_LINE_PLACE, input.pointer_x,
                             input.pointer_y);
    return true;
}

auto handle_compose_measure_click(const ComposePointerEventContext& input,
                                         bool paint_pointer_consumed) -> bool {
    if (!is_compose_rail_click(input, paint_pointer_consumed)) return false;
    if (handle_compose_measure_lane_click(input)) return true;
    if (!input.view->bms_measure_labels) return false;
    append_compose_input(input.action, WORM_UI_COMPOSE_INPUT_MEASURE_SELECT,
                         input.pointer_x, input.pointer_y);
    return true;
}

auto handle_compose_alt_pointer(const ComposePointerEventContext& input,
                                       bool paint_pointer_consumed) -> bool {
    auto* action = input.action;
    if (!state.input_queue.action_overflowed && !paint_pointer_consumed && input.view->scene_available &&
        input.pointer_started_in_note_field && input.alt_down &&
        !state.pointer_capture.pointer_hold_active && !state.pointer_capture.pointer_hold_begin_pending &&
        input.window_focused && !input.compose_note_double_click_in_view &&
        wormedit::ui::compose_notes_editable(compose_mode_of(*input.view))) {
        if (request_pointer_hold(input, input.pointer_started_x, input.pointer_started_y, false) &&
            input.left_released)
            emit_pointer_hold_motion(input, true);
        return true;
    }
    if (state.input_queue.action_overflowed || paint_pointer_consumed || !state.pointer_capture.pointer_hold_active)
        return false;
    if (!input.window_focused || (!input.alt_down && !state.pointer_capture.pointer_hold_without_alt)) {
        append_compose_cancel_once(action);
        state.pointer_capture.pointer_hold_active = false;
        state.pointer_capture.pointer_hold_without_alt = false;
    } else if (input.left_released) {
        emit_pointer_hold_motion(input, true);
    } else if (input.left_down && nk_input_is_mouse_moved(&input.context->input)) {
        emit_pointer_hold_motion(input, false);
    }
    return true;
}
