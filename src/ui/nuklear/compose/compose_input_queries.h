#pragma once

#include "ui/nuklear/compose/compose_state.h"
#include "ui/nuklear/app/frontend_compose_modal_routes.h"

#include <algorithm>
#include <array>

// Borrow live state: callers query again after handlers that can acquire input.
struct compose_input_queries_t {
    const worm_ui_nuklear_compose_state_t& state;

    auto is_canvas_input_blocked() const -> bool {
        return modal_routes().has(route::canvas) || state.dock_layout.pointer.is_active();
    }

    auto is_canvas_hover_blocked() const -> bool {
        return modal_routes().has(route::canvas_editor) || has_gesture_input(canvas_consumer_t::hover);
    }

    auto is_paint_blocked() const -> bool {
        return modal_routes().has(route::canvas_editor) || has_gesture_input(canvas_consumer_t::paint);
    }

    auto has_popup_input() const -> bool {
        return modal_routes().has(route::popup);
    }

    auto is_editor_modal_blocked() const -> bool {
        const auto routes = modal_routes();
        return routes.has(route::popup) || routes.has(route::editor);
    }

    auto is_context_invocation_blocked() const -> bool {
        const auto routes = modal_routes();
        return routes.has(route::popup) || routes.has(route::context_menu);
    }

private:
    using route = wormedit::ui::nuklear::frontend::compose_modal_route_t;

    auto modal_routes() const -> wormedit::ui::nuklear::frontend::compose_modal_routes_t {
        return wormedit::ui::nuklear::frontend::compose_modal_routes(state);
    }

    enum class canvas_consumer_t { hover, paint };

    auto has_gesture_input(canvas_consumer_t consumer) const -> bool {
        struct participation_t {
            bool active;
            bool hover;
            bool paint;
            auto operator==(const participation_t&) const -> bool = default;
        };
        // One declaration per capture flag that reserves either consumer. Other
        // captures keep their ordered handler's admission policy. Rebuild on each
        // query: an earlier handler may have acquired or released a capture.
        const auto participation = std::to_array<participation_t>({
            {.active = state.pointer_capture.note_paint_pointer_active, .hover = true, .paint = true},
            {.active = state.bmson_input.bmson_razor_pointer_active, .hover = true, .paint = true},
            {.active = state.bmson_input.bmson_marker_move_active, .hover = true, .paint = true},
            {.active = state.pointer_capture.semantic_layer_paint_pointer_active, .hover = true, .paint = true},
            {.active = state.timing_drag.timing_stage_drag_active, .hover = true, .paint = true},
            {.active = state.timing_drag.kiai_drag_active, .hover = true, .paint = true},
            {.active = state.timing_drag.recipe_drag_active, .hover = true, .paint = true},
            {.active = state.pointer_capture.pointer_hold_active, .hover = true, .paint = false},
            {.active = state.pointer_capture.pointer_hold_begin_pending, .hover = true, .paint = false},
            {.active = state.range_selection.lane_hold_active, .hover = true, .paint = false},
            {.active = state.note_move.note_move_active, .hover = true, .paint = false},
            {.active = state.note_move.note_move_candidate_active, .hover = true, .paint = false},
            {.active = state.bar_line_move.active, .hover = true, .paint = false},
            {.active = state.bar_line_move.capture.active, .hover = true, .paint = false},
            {.active = state.area_selection.area_selection_active, .hover = true, .paint = false},
            {.active = state.timing_marker.timing_marker_candidate_active, .hover = true, .paint = false},
            {.active = state.timing_marker.timing_marker_drag_active, .hover = true, .paint = false},
            {.active = state.waveform_drag.waveform_beat_zero_drag_active, .hover = true, .paint = false},
            {.active = state.waveform_drag.waveform_overview_drag_active, .hover = true, .paint = false},
            {.active = state.bmson_input.bmson_marker_move_candidate_active, .hover = false, .paint = true},
        });
        return std::ranges::any_of(participation, [consumer](const auto& capture) {
            return capture.active && (consumer == canvas_consumer_t::hover ? capture.hover : capture.paint);
        });
    }
};
