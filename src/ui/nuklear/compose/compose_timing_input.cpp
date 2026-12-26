#include "ui/nuklear/app/frontend_compose_input.h"
#include "ui/nuklear/compose/compose_panel.h"
#include "ui/nuklear/compose/compose_screen_point.h"
#include "ui/nuklear/render/theme.h"
#include "ui/nuklear/project/bms_branch_panel.h"
#include "ui/nuklear/compose/compose_markers.h"
#include "ui/nuklear/compose/compose_canvas.h"
#include "ui/nuklear/compose/compose_toolbar.h"
#include "ui/nuklear/compose/compose_recipe_menu.h"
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
#include "ui/nuklear/compose/compose_area_menu.h"

#include "ui/nuklear/compose/compose_input_internal.h"
#include "ui/nuklear/compose/compose_timing_input.h"
#include "ui/compose_timing_geometry.h"

static constexpr double span_edge_tolerance_pixels = compose_drag_capture_t::edge_tolerance_pixels;

static void update_active_timing_stage_drag(const ComposePointerEventContext& input) {
    const auto& view = *input.view;
    const auto& timing = *input.timing_view;
    auto& action = *input.action;
    const auto& pointer = input.context->input.mouse.pos;
    const auto continuation = state.timing_drag.timing_stage_capture.anchor.advance(
        {.down = input.left_down, .released = input.left_released, .x = pointer.x, .y = pointer.y},
        input.window_focused && state.timing_drag.timing_stage_capture.matches(view, view.waveform_timing_locked) &&
            timing.stage_active && bool(timing.stage_existing_object_id),
        pointer_drag_release_policy_t::clear_on_release);
    // Overflow still cancels through the outer registry; release clears only the
    // UI capture, leaving the staged edit available for explicit confirmation.
    if (continuation.phase != pointer_drag_phase_t::update) {
        state.timing_drag.timing_stage_drag_active = false;
        state.timing_drag.timing_stage_capture.cancel();
    } else if (continuation.moved && nk_input_is_mouse_moved(&input.context->input) &&
               action.timing.stage_action == wormedit::ui::timing_stage_action_t::none) {
        action.timing.stage_action = wormedit::ui::timing_stage_action_t::move;
        action.timing.chart_id.value = state.timing_drag.timing_stage_capture.chart;
        action.timing.document_revision = state.timing_drag.timing_stage_capture.revision;
        action.timing.object_id.value = timing.stage_existing_object_id.value;
        action.timing.lane = timing.stage_lane;
        action.timing.has_target_y = true;
        action.timing.target = compose_timing_target(view, input.pointer_y);
    }
}

static void start_timing_stage_drag(const ComposePointerEventContext& input) {
    const auto& view = *input.view;
    const auto& timing = *input.timing_view;
    if (!input.window_focused || !input.pointer_started_in_view || !input.left_down ||
        !view.timing_stage_active || view.y_lock ||
        !timing.stage_active || !timing.stage_existing_object_id ||
        input.shortcut_event_count != 0 ||
        (input.pointer_modifiers & input.any_pointer_modifier) != 0)
        return;
    const auto extent = wormedit::ui::compose_timing_lane_extent(view, view.timing_stage_lane);
    if (!extent) return;
    const auto y_tolerance = wormedit::ui::screen_length_to_view(8.0, view.viewport_height_pixels, input.viewport.h);
    if (input.pointer_started_x >= extent->first && input.pointer_started_x < extent->second &&
        std::abs(input.pointer_started_y - view.timing_stage_y_pixels) <= y_tolerance)
        state.timing_drag.timing_stage_drag_active = state.timing_drag.timing_stage_capture.begin(
            view, input.context->input.mouse.buttons[NK_BUTTON_LEFT].clicked_pos.x,
            input.context->input.mouse.buttons[NK_BUTTON_LEFT].clicked_pos.y, view.waveform_timing_locked);
}

void update_timing_stage_drag(const ComposePointerEventContext& input) {
    if (compose_area_pointer_consumed()) return;
    if (state.timing_drag.timing_stage_drag_active)
        update_active_timing_stage_drag(input);
    else
        start_timing_stage_drag(input);
}

// A press in the Kiai lane either grabs an edge (head or tail), selects an area by its body, or
// starts a new area on empty lane; releasing after a drag commits one edit. Timing markers keep
// priority wherever they sit, and the gesture stays out of any other active pointer capture.
static auto kiai_gesture_blocked(const ComposePointerEventContext& input) -> bool {
    // Y-lock: Kiai and speed spans only move vertically.
    return !input.window_focused || !input.view->scene_available || input.shortcut_event_count != 0 ||
           input.view->y_lock || input.view->waveform_timing_locked || wormedit::ui::nuklear::frontend::is_compose_input_occluded(*input.view) ||
           (input.pointer_modifiers & input.any_pointer_modifier) != 0 ||
           input.timing_view->stage_active || state.timing_drag.timing_stage_drag_active ||
           state.inline_timing.inline_timing_open || state.timing_marker.timing_marker_candidate_active ||
           state.timing_marker.timing_marker_drag_active || compose_area_pointer_consumed();
}

static void begin_speed_drag(const ComposePointerEventContext& input);
static void begin_speed_stretch(const ComposePointerEventContext& input);

static auto begin_span_capture(const ComposePointerEventContext& input, compose_drag_capture_t& capture)
    -> bool {
    const auto& press = input.context->input.mouse.buttons[NK_BUTTON_LEFT].clicked_pos;
    return capture.begin(*input.view, press.x, press.y, input.view->waveform_timing_locked);
}

// Shared continuation policy; each verb only supplies its commit payload.
static auto continue_span_capture(const ComposePointerEventContext& input, compose_drag_capture_t& capture,
                                  bool& active, bool& moved, double& current_y) -> bool {
    const auto& pointer = input.context->input.mouse.pos;
    const auto continuation = capture.anchor.advance(
        {.down = input.left_down, .released = input.left_released, .x = pointer.x, .y = pointer.y},
        input.window_focused && !state.input_queue.action_overflowed &&
            capture.matches(*input.view, input.view->waveform_timing_locked),
        pointer_drag_release_policy_t::latched_vertical, moved);
    if (continuation.phase == pointer_drag_phase_t::cancel) {
        active = moved = false;
        capture.cancel();
        return false;
    }
    current_y = std::clamp(input.pointer_y, 0.0, input.view->viewport_height_pixels);
    moved = continuation.moved;
    if (continuation.phase == pointer_drag_phase_t::update) return false;
    active = false;
    return continuation.phase == pointer_drag_phase_t::commit;
}

static void begin_kiai_drag(const ComposePointerEventContext& input) {
    state.timing_drag.kiai_drag_speed = false;
    const auto& view = *input.view;
    const auto extent = compose_timing_lane_inner_extent(view, wormedit::timing_lane_kind_t::kiai);
    const auto x = input.pointer_started_x;
    const auto y = input.pointer_started_y;
    if (!extent || x < extent->first || x >= extent->second ||
        compose_timing_marker_at(view, x, y) != nullptr) return;
    const auto tolerance = wormedit::ui::screen_length_to_view(span_edge_tolerance_pixels, view.viewport_height_pixels, input.viewport.h);
    const auto target = compose_span_target_t::from(view, x, y, tolerance);
    state.timing_drag.kiai_drag_edge = target ? std::optional{target->edge} : std::nullopt;
    state.timing_drag.kiai_drag_head_id = target ? target->id : 0;
    if (target) {
        append_compose_input(input.action, WORM_UI_COMPOSE_INPUT_KIAI_SPAN_SELECT, x, y, 0, false,
                             wormedit::editor_area_selection_mode_t::replace,
                             wormedit::editor_navigation_action_t::cursor_backward, target->id);
    }
    state.timing_drag.kiai_drag_active = begin_span_capture(input, state.timing_drag.span_capture);
    state.timing_drag.kiai_drag_moved = false;
    state.timing_drag.kiai_drag_anchor_y = y;
    state.timing_drag.kiai_drag_current_y = y;
}

static void commit_kiai_drag(const ComposePointerEventContext& input) {
    const auto edge = state.timing_drag.kiai_drag_edge;
    if (state.timing_drag.kiai_drag_speed && !edge) return;
    append_compose_input(input.action,
                         state.timing_drag.kiai_drag_speed ? WORM_UI_COMPOSE_INPUT_SPEED_SPAN_EDIT
                                               : WORM_UI_COMPOSE_INPUT_KIAI_SPAN_EDIT,
                         input.pointer_started_x, state.timing_drag.kiai_drag_current_y, 0, false,
                         wormedit::editor_area_selection_mode_t::replace,
                         wormedit::editor_navigation_action_t::cursor_backward, state.timing_drag.kiai_drag_head_id, 0,
                         false,
                         state.timing_drag.kiai_drag_speed ? wormedit::timing_lane_kind_t::speed : wormedit::timing_lane_kind_t::kiai,
                         state.timing_drag.span_capture.chart, state.timing_drag.span_capture.revision);
    if (input.action->input.compose_inputs.size() == 0) return;
    auto& queued = input.action->input.compose_inputs[input.action->input.compose_inputs.size() - 1];
    if (edge) queued.span_selector = *edge;
    else queued.span_selector = wormedit::ui::kiai_span_create_t{};
    queued.span_anchor_y_pixels = state.timing_drag.kiai_drag_anchor_y;
}

static void continue_kiai_drag(const ComposePointerEventContext& input) {
    if (continue_span_capture(input, state.timing_drag.span_capture, state.timing_drag.kiai_drag_active,
                              state.timing_drag.kiai_drag_moved, state.timing_drag.kiai_drag_current_y))
        commit_kiai_drag(input);
    if (!state.timing_drag.kiai_drag_active) state.timing_drag.span_capture.cancel();
}

void update_kiai_span_drag(const ComposePointerEventContext& input) {
    if (state.timing_drag.kiai_drag_active) {
        continue_kiai_drag(input);
        return;
    }
    if (input.pointer_started_in_view && input.left_down && !input.left_released &&
        !kiai_gesture_blocked(input)) {
        begin_kiai_drag(input);
        if (!state.timing_drag.kiai_drag_active) begin_speed_drag(input);
    } else if (input.pointer_started_in_view && input.left_down && !input.left_released) {
        begin_speed_stretch(input);
    }
}

// SV recipe areas share the Kiai gesture shape: a press on a begin or end edge resizes, a press
// on the body selects and drags the whole span, a click on empty lane clears the selection.
// Releasing after a drag commits one edit; markers keep priority wherever they sit.
static auto recipe_gesture_blocked(const ComposePointerEventContext& input) -> bool {
    return kiai_gesture_blocked(input) || state.timing_drag.kiai_drag_active;
}

static auto recipe_area_extent(const wormedit::ui::compose_view_t& view, const wormedit::ui::compose_recipe_area_view_t& area) {
    return compose_timing_lane_inner_extent(view, static_cast<wormedit::timing_lane_kind_t>(area.lane));
}

static auto point_in_recipe_lane(const wormedit::ui::compose_view_t& view, double x) -> bool {
    for (const auto lane : {wormedit::timing_lane_kind_t::scroll, wormedit::timing_lane_kind_t::speed}) {
        const auto extent = compose_timing_lane_inner_extent(view, lane);
        if (extent && x >= extent->first && x < extent->second) return true;
    }
    return false;
}

static auto recipe_edge_at(const wormedit::ui::compose_view_t& view,
                           const wormedit::ui::compose_recipe_area_view_t& area, double y, double tolerance)
    -> std::optional<wormedit::span_handle_t> {
    const auto begin_y = view.downscroll ? area.bounds.bottom : area.bounds.top;
    const auto end_y = view.downscroll ? area.bounds.top : area.bounds.bottom;
    if (area.begin_visible && std::abs(y - begin_y) <= tolerance) return wormedit::span_handle_t::begin;
    if (area.end_visible && std::abs(y - end_y) <= tolerance) return wormedit::span_handle_t::end;
    return std::nullopt;
}

// The recipes drawn at x, the selected one first, then the topmost.
static auto recipes_at_x(const wormedit::ui::compose_view_t& view, double x)
    -> std::vector<const wormedit::ui::compose_recipe_area_view_t*> {
    std::vector<const wormedit::ui::compose_recipe_area_view_t*> areas;
    for (std::size_t index = view.recipe_areas.size(); index-- > 0;) {
        const auto& area = view.recipe_areas[index];
        const auto extent = recipe_area_extent(view, area);
        if (extent && x >= extent->first && x < extent->second) areas.push_back(&area);
    }
    std::ranges::stable_partition(areas, &wormedit::ui::compose_recipe_area_view_t::selected);
    return areas;
}

static auto is_inside_recipe(const wormedit::ui::compose_recipe_area_view_t& area, double y) -> bool {
    return y > area.bounds.top && y < area.bounds.bottom;
}

// Which recipe edge or body a press at (x, y) lands on. Edges win over bodies, so a stack's inner
// edges stay reachable; among equals the selected recipe wins, then the topmost one.
static auto recipe_press_at(const wormedit::ui::compose_view_t& view, double x, double y, double tolerance)
    -> std::optional<compose_span_target_t> {
    const auto areas = recipes_at_x(view, x);
    for (const auto* area : areas)
        if (const auto edge = recipe_edge_at(view, *area, y, tolerance))
            return compose_span_target_t{.family = compose_span_family_t::recipe,
                .id = area->recipe_id.value, .edge = *edge};
    for (const auto* area : areas)
        if (is_inside_recipe(*area, y))
            return compose_span_target_t{.family = compose_span_family_t::recipe,
                .id = area->recipe_id.value, .edge = wormedit::span_handle_t::body};
    return std::nullopt;
}

// The recipe under `current` at (x, y), going back to the topmost one after the lowest.
static auto recipe_beneath(const wormedit::ui::compose_view_t& view, double x, double y, std::uint64_t current)
    -> std::optional<std::uint64_t> {
    std::vector<std::uint64_t> stacked;
    for (const auto& area : view.recipe_areas) {
        const auto extent = recipe_area_extent(view, area);
        if (extent && x >= extent->first && x < extent->second && is_inside_recipe(area, y))
            stacked.push_back(area.recipe_id.value);
    }
    const auto found = std::ranges::find(stacked, current);
    if (found == stacked.end() || stacked.size() < 2) return std::nullopt;
    return found == stacked.begin() ? stacked.back() : *std::prev(found);
}

static auto kiai_target_at(const wormedit::ui::compose_view_t& view, double y, double tolerance)
    -> std::optional<compose_span_target_t> {
    std::optional<compose_span_target_t> body;
    for (const auto& span : view.kiai_spans) {
        const auto head_y = view.downscroll ? span.bounds.bottom : span.bounds.top;
        const auto tail_y = view.downscroll ? span.bounds.top : span.bounds.bottom;
        if (span.head_visible && std::abs(y - head_y) <= tolerance)
            return compose_span_target_t{.family = compose_span_family_t::kiai,
                .id = span.head_object_id.value, .edge = wormedit::span_handle_t::begin};
        if (span.tail_visible && std::abs(y - tail_y) <= tolerance)
            return compose_span_target_t{.family = compose_span_family_t::kiai,
                .id = span.head_object_id.value, .edge = wormedit::span_handle_t::end};
        if (y > span.bounds.top && y < span.bounds.bottom)
            body = compose_span_target_t{.family = compose_span_family_t::kiai,
                .id = span.head_object_id.value, .edge = wormedit::span_handle_t::body};
    }
    return body;
}

static auto speed_target_at(const wormedit::ui::compose_view_t& view, double y, double tolerance)
    -> std::optional<compose_span_target_t> {
    for (const auto& span : view.speed_spans) {
        const auto begin_y = view.downscroll ? span.bounds.bottom : span.bounds.top;
        const auto end_y = view.downscroll ? span.bounds.top : span.bounds.bottom;
        // An instant Speed grows from its end edge.
        if (std::abs(y - end_y) <= tolerance)
            return compose_span_target_t{.family = compose_span_family_t::speed,
                .id = span.object_id.value, .edge = wormedit::span_handle_t::end};
        if (std::abs(y - begin_y) <= tolerance)
            return compose_span_target_t{.family = compose_span_family_t::speed,
                .id = span.object_id.value, .edge = wormedit::span_handle_t::begin};
        if (y > span.bounds.top && y < span.bounds.bottom)
            return compose_span_target_t{.family = compose_span_family_t::speed,
                .id = span.object_id.value, .edge = wormedit::span_handle_t::body};
    }
    return std::nullopt;
}

auto compose_span_target_t::from(const wormedit::ui::compose_view_t& view, double x, double y,
                                  double tolerance) -> std::optional<compose_span_target_t> {
    if (compose_timing_marker_at(view, x, y)) return std::nullopt;
    const auto lane = wormedit::ui::compose_timing_lane_at(view, x);
    if (!lane) return std::nullopt;
    const auto extent = compose_timing_lane_inner_extent(view, *lane);
    if (!extent || x < extent->first || x >= extent->second) return std::nullopt;
    if (*lane == wormedit::timing_lane_kind_t::kiai) return kiai_target_at(view, y, tolerance);
    if (const auto recipe = recipe_press_at(view, x, y, tolerance))
        return recipe;
    if (*lane == wormedit::timing_lane_kind_t::speed) return speed_target_at(view, y, tolerance);
    return std::nullopt;
}

// A press on the begin or end edge of a Speed span grabs it: the begin edge moves the event, the
// end edge sets how long it interpolates. Recipe areas sharing the lane keep priority, and the
// drag reuses the Kiai drag state (kiai_drag_speed marks it).
static void begin_speed_drag(const ComposePointerEventContext& input) {
    const auto& view = *input.view;
    const auto extent = compose_timing_lane_inner_extent(view, wormedit::timing_lane_kind_t::speed);
    const auto x = input.pointer_started_x;
    const auto y = input.pointer_started_y;
    if (!extent || x < extent->first || x >= extent->second || state.timing_drag.recipe_drag_active ||
        compose_timing_marker_at(view, x, y) != nullptr) return;
    const auto tolerance = wormedit::ui::screen_length_to_view(span_edge_tolerance_pixels, view.viewport_height_pixels, input.viewport.h);
    const auto target = compose_span_target_t::from(view, x, y, tolerance);
    if (!target || target->family != compose_span_family_t::speed) return;
    append_compose_input(input.action, WORM_UI_COMPOSE_INPUT_TIMING_MARKER_SELECT, x, y, 0, false,
                         wormedit::editor_area_selection_mode_t::replace,
                         wormedit::editor_navigation_action_t::cursor_backward, target->id, 0, false,
                         wormedit::timing_lane_kind_t::speed, view.chart_id.value, view.document_revision);
    state.timing_drag.kiai_drag_edge = target->edge;
    state.timing_drag.kiai_drag_head_id = target->id;
    state.timing_drag.kiai_drag_speed = true;
    state.timing_drag.kiai_drag_active = begin_span_capture(input, state.timing_drag.span_capture);
    state.timing_drag.kiai_drag_moved = false;
    state.timing_drag.kiai_drag_anchor_y = y;
    state.timing_drag.kiai_drag_current_y = y;
}

// Shift+drag on a Speed marker stretches it into a span: the marker stays where it is and the
// pointer sets where the transition ends. The marker covers its own edge, so this is the way to
// grow an instant Speed; it shares the Kiai drag state like the edge grab above.
static void begin_speed_stretch(const ComposePointerEventContext& input) {
    constexpr auto other_modifiers = SDL_KMOD_CTRL | SDL_KMOD_ALT | SDL_KMOD_GUI;
    if (state.timing_drag.kiai_drag_active || !input.window_focused || !input.view->scene_available ||
        input.view->y_lock || input.view->waveform_timing_locked || wormedit::ui::nuklear::frontend::is_compose_input_occluded(*input.view) ||
        input.shortcut_event_count != 0 || (input.pointer_modifiers & SDL_KMOD_SHIFT) == 0 ||
        (input.pointer_modifiers & other_modifiers) != 0 || input.timing_view->stage_active ||
        state.timing_drag.timing_stage_drag_active || state.inline_timing.inline_timing_open || compose_area_pointer_consumed())
        return;
    const auto* marker = compose_timing_marker_at(*input.view, input.pointer_started_x,
                                                  input.pointer_started_y);
    if (!marker || marker->lane != wormedit::timing_lane_kind_t::speed || marker->object_id.value == 0 ||
        marker->fixed_initial)
        return;
    state.timing_drag.kiai_drag_edge = wormedit::span_handle_t::end;
    state.timing_drag.kiai_drag_head_id = marker->object_id.value;
    state.timing_drag.kiai_drag_speed = true;
    state.timing_drag.kiai_drag_active = begin_span_capture(input, state.timing_drag.span_capture);
    state.timing_drag.kiai_drag_moved = false;
    state.timing_drag.kiai_drag_anchor_y = input.pointer_started_y;
    state.timing_drag.kiai_drag_current_y = input.pointer_started_y;
}

static void begin_recipe_drag(const ComposePointerEventContext& input) {
    if (input.view->y_lock) return;
    const auto& view = *input.view;
    const auto x = input.pointer_started_x;
    const auto y = input.pointer_started_y;
    if (!point_in_recipe_lane(view, x) || compose_timing_marker_at(view, x, y) != nullptr) return;
    const auto tolerance = wormedit::ui::screen_length_to_view(span_edge_tolerance_pixels, view.viewport_height_pixels, input.viewport.h);
    const auto press = compose_span_target_t::from(view, x, y, tolerance);
    if (press && press->family != compose_span_family_t::recipe) return;
    if (!press) {
        const bool any_selected = std::ranges::any_of(
            std::span(view.recipe_areas),
            [](const auto& area) { return area.selected; });
        if (any_selected)
            append_compose_input(input.action, WORM_UI_COMPOSE_INPUT_RECIPE_SELECT, x, y);
        return;
    }
    append_compose_input(input.action, WORM_UI_COMPOSE_INPUT_RECIPE_SELECT, x, y, 0, false,
                         wormedit::editor_area_selection_mode_t::replace,
                         wormedit::editor_navigation_action_t::cursor_backward, press->id);
    state.timing_drag.recipe_drag_active = begin_span_capture(input, state.timing_drag.recipe_capture);
    state.timing_drag.recipe_drag_moved = false;
    state.timing_drag.recipe_drag_edge = press->edge;
    state.timing_drag.recipe_drag_id = press->id;
    state.timing_drag.recipe_drag_was_selected = std::ranges::any_of(view.recipe_areas, [&](const auto& area) {
        return area.selected && area.recipe_id.value == press->id;
    });
    state.timing_drag.recipe_drag_anchor_y = y;
    state.timing_drag.recipe_drag_current_y = y;
}

static void commit_recipe_drag(const ComposePointerEventContext& input) {
    append_compose_input(input.action, WORM_UI_COMPOSE_INPUT_RECIPE_RANGE_EDIT,
                         input.pointer_started_x, state.timing_drag.recipe_drag_current_y, 0, false,
                         wormedit::editor_area_selection_mode_t::replace,
                         wormedit::editor_navigation_action_t::cursor_backward, state.timing_drag.recipe_drag_id, 0, false,
                         wormedit::timing_lane_kind_t::scroll, state.timing_drag.recipe_capture.chart,
                         state.timing_drag.recipe_capture.revision);
    if (input.action->input.compose_inputs.size() == 0) return;
    auto& queued = input.action->input.compose_inputs[input.action->input.compose_inputs.size() - 1];
    queued.span_selector = state.timing_drag.recipe_drag_edge;
    queued.span_anchor_y_pixels = state.timing_drag.recipe_drag_anchor_y;
}

// A click on the selected recipe's body reaches the one it covers.
static void select_recipe_beneath(const ComposePointerEventContext& input) {
    const auto& drag = state.timing_drag;
    if (!drag.recipe_drag_was_selected || drag.recipe_drag_edge != wormedit::span_handle_t::body) return;
    const auto x = input.pointer_started_x, y = drag.recipe_drag_anchor_y;
    if (const auto next = recipe_beneath(*input.view, x, y, drag.recipe_drag_id))
        append_compose_input(input.action, WORM_UI_COMPOSE_INPUT_RECIPE_SELECT, x, y, 0, false,
                             wormedit::editor_area_selection_mode_t::replace,
                             wormedit::editor_navigation_action_t::cursor_backward, *next);
}

static void continue_recipe_drag(const ComposePointerEventContext& input) {
    auto& drag = state.timing_drag;
    const auto had_moved = drag.recipe_drag_moved;
    if (continue_span_capture(input, drag.recipe_capture, drag.recipe_drag_active,
                              drag.recipe_drag_moved, drag.recipe_drag_current_y))
        commit_recipe_drag(input);
    else if (drag.recipe_drag_active && drag.recipe_drag_moved)
        input.action->input.recipe_drag = wormedit::ui::recipe_drag_input_t{
            .recipe = wormedit::recipe_id_t{drag.recipe_drag_id}, .handle = drag.recipe_drag_edge,
            .anchor_y_pixels = drag.recipe_drag_anchor_y, .y_pixels = drag.recipe_drag_current_y};
    else if (!drag.recipe_drag_active && !had_moved && !drag.recipe_drag_moved && input.left_released)
        select_recipe_beneath(input);
    if (!state.timing_drag.recipe_drag_active) state.timing_drag.recipe_capture.cancel();
}

void update_recipe_drag(const ComposePointerEventContext& input) {
    if (state.timing_drag.recipe_drag_active) {
        continue_recipe_drag(input);
        return;
    }
    if (input.pointer_started_in_view && input.left_down && !input.left_released &&
        !recipe_gesture_blocked(input))
        begin_recipe_drag(input);
}
