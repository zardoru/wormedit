#include "ui/nuklear/compose/compose_measure_resize_input.h"
#include "ui/nuklear/compose/compose_screen_point.h"

#include <wormedit/core/rational.h>
#include <wormedit/core/snap.h>

#include "ui/nuklear/compose/measure_resize.h"

#include <SDL3/SDL_keyboard.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>
#include <span>
#include <string>

namespace {
constexpr float hit_band_screen_pixels = 6.0f;

struct line_hit_t {
    std::uint64_t measure_id{};
    std::size_t row{};
    double y_pixels{};
    double direction{1.0};
};

// Which way time grows on screen. Downscroll projects later rows higher, so y falls as time
// grows. Taken from the view rather than from a neighboring bar line, which a deep zoom can
// push off screen.
auto time_direction(const wormedit::ui::compose_view_t& view) -> double { return view.downscroll ? -1.0 : 1.0; }

// The measure whose end line lies under the press, if any: end lines are numbered measure + 2.
auto bar_line_at(const ComposeBeatFitInput& input, bool move_line) -> std::optional<line_hit_t> {
    const auto& view = *input.view;
    const auto band = wormedit::ui::screen_length_to_view(hit_band_screen_pixels, view.viewport_height_pixels, input.viewport.h);
    std::optional<line_hit_t> best;
    double best_distance = band;
    for (const auto& line : std::span(view.grid_lines)) {
        if (line.measure_number < 2 || line.measure_number - 2 >= view.measure_rows.size()) continue;
        const auto distance = std::abs(line.y_pixels - input.pointer_started_y);
        if (distance > best_distance) continue;
        // Moving only the line needs the next measure on the list as well.
        if (move_line && line.measure_number - 1 >= view.measure_rows.size()) continue;
        const auto row = static_cast<std::size_t>(line.measure_number - 2);
        best = line_hit_t{view.measure_rows[row].measure_index, row, line.y_pixels, time_direction(view)};
        best_distance = distance;
    }
    return best;
}

auto carries_later_content(std::uint16_t modifiers) -> bool {
    return (modifiers & SDL_KMOD_CTRL) != 0 && (modifiers & SDL_KMOD_SHIFT) != 0;
}

auto start_allowed(const ComposeBeatFitInput& input) -> bool {
    const auto& view = *input.view;
    // Ctrl only means something here together with Shift (see carries_later_content).
    const std::uint16_t other_modifiers = carries_later_content(input.pointer_modifiers)
        ? SDL_KMOD_GUI : SDL_KMOD_CTRL | SDL_KMOD_GUI;
    return view.scene_available && view.measure_rows.size() != 0 && view.pixels_per_standard_measure > 0.0 &&
           input.window_focused && input.pointer_started_in_view && input.left_down &&
           input.shortcut_event_count == 0 && (input.pointer_modifiers & SDL_KMOD_ALT) != 0 &&
           (input.pointer_modifiers & other_modifiers) == 0 && !state.measure_resize.measure_resize_blocked_until_release;
}

void begin(const ComposeBeatFitInput& input, const line_hit_t& hit, bool move_line) {
    const auto& view = *input.view;
    state.measure_resize.measure_resize_move_line = move_line;
    state.measure_resize.measure_resize_carries = carries_later_content(input.pointer_modifiers);
    if (move_line) {
        state.measure_resize.measure_resize_next_numerator = view.measure_rows[hit.row + 1].length_numerator;
        state.measure_resize.measure_resize_next_denominator = view.measure_rows[hit.row + 1].length_denominator;
    }
    const auto& row = view.measure_rows[hit.row];
    state.measure_resize.measure_resize_active = true;
    state.measure_resize.measure_resize_valid = false;
    state.measure_resize.measure_resize_measure_id = hit.measure_id;
    state.measure_resize.measure_resize_chart_id = view.chart_id.value;
    state.measure_resize.measure_resize_revision = view.document_revision;
    state.measure_resize.measure_resize_old_numerator = row.length_numerator;
    state.measure_resize.measure_resize_old_denominator = row.length_denominator;
    state.measure_resize.measure_resize_anchor_y_pixels = input.pointer_started_y;
    state.measure_resize.measure_resize_line_y_pixels = hit.y_pixels;
    state.measure_resize.measure_resize_direction = hit.direction;
    state.measure_resize.measure_resize_ghost_y_pixels = hit.y_pixels;
    state.measure_resize.measure_resize_anchor_screen_y = input.context->input.mouse.buttons[NK_BUTTON_LEFT].clicked_pos.y;
    state.measure_resize.measure_resize_label[0] = '\0';
}

void preview(const ComposeBeatFitInput& input) {
    const auto& view = *input.view;
    const auto delta = state.measure_resize.measure_resize_direction *
                       (std::clamp(input.pointer_y, 0.0, view.viewport_height_pixels) -
                        state.measure_resize.measure_resize_anchor_y_pixels) / view.pixels_per_standard_measure;
    // Off snaps single standard rows, like every other edit (wormedit::effective_edit_snap_grid).
    const auto grid = view.edit_snap_enabled
        ? wormedit::snap_grid_t{.denominator = view.area_snap_denominator, .space = view.area_snap_space}
        : wormedit::snap_grid_t{.denominator = view.area_rows_per_measure};
    const auto step = [&](std::uint64_t numerator, std::uint64_t denominator) {
        return wormedit::snap_length_step(view.area_rows_per_measure, grid, {numerator, denominator})
            .value_or(wormedit::rational_t{0, 1});
    };
    const auto& resize = state.measure_resize;
    const auto old_length = wormedit::to_double(wormedit::rational_t{
        resize.measure_resize_old_numerator, resize.measure_resize_old_denominator});
    double new_length = 0.0;
    std::string label;
    if (state.measure_resize.measure_resize_move_line) {
        const auto moved = worm_ui_move_bar_line(
            state.measure_resize.measure_resize_old_numerator, state.measure_resize.measure_resize_old_denominator,
            state.measure_resize.measure_resize_next_numerator, state.measure_resize.measure_resize_next_denominator, delta,
            step(resize.measure_resize_old_numerator, resize.measure_resize_old_denominator),
            step(resize.measure_resize_next_numerator, resize.measure_resize_next_denominator));
        state.measure_resize.measure_resize_valid = moved.valid;
        state.measure_resize.measure_resize_numerator = moved.first_numerator;
        state.measure_resize.measure_resize_denominator = moved.first_denominator;
        state.measure_resize.measure_resize_second_numerator = moved.second_numerator;
        state.measure_resize.measure_resize_second_denominator = moved.second_denominator;
        new_length = moved.first_length_whole_notes;
        label = moved.label;
    } else {
        const auto result = worm_ui_resize_measure(state.measure_resize.measure_resize_old_numerator,
                                                   state.measure_resize.measure_resize_old_denominator, delta,
                                                   step(resize.measure_resize_old_numerator,
                                                        resize.measure_resize_old_denominator));
        state.measure_resize.measure_resize_valid = result.valid;
        state.measure_resize.measure_resize_numerator = result.numerator;
        state.measure_resize.measure_resize_denominator = result.denominator;
        new_length = result.length_whole_notes;
        label = result.label;
        if (result.valid && (resize.measure_resize_carries ||
                             view.measure_lane.bar_line_time == wormedit::bar_line_time_t::propagate))
            label += " · carries later content";
    }
    state.measure_resize.measure_resize_ghost_y_pixels =
        state.measure_resize.measure_resize_line_y_pixels +
        state.measure_resize.measure_resize_direction * (new_length - old_length) * view.pixels_per_standard_measure;
    std::snprintf(state.measure_resize.measure_resize_label.data(), state.measure_resize.measure_resize_label.size(), "%s",
                  label.c_str());
}

void commit(const ComposeBeatFitInput& input) {
    if (!state.measure_resize.measure_resize_valid || input.action->compose.kind != WORM_UI_COMPOSE_ACTION_NONE) return;
    const auto& view = *input.view;
    const auto original = wormedit::reduce_fraction(wormedit::rational_t{
        state.measure_resize.measure_resize_old_numerator, state.measure_resize.measure_resize_old_denominator});
    const auto resized = wormedit::reduce_fraction(wormedit::rational_t{
        state.measure_resize.measure_resize_numerator, state.measure_resize.measure_resize_denominator});
    if (original == resized) return;
    auto& action = *input.action;
    action.compose.kind = state.measure_resize.measure_resize_move_line ? WORM_UI_COMPOSE_ACTION_MOVE_BAR_LINE
                                                           : WORM_UI_COMPOSE_ACTION_SET_MEASURES_METER;
    action.compose.measure.second_meter_numerator = state.measure_resize.measure_resize_second_numerator;
    action.compose.measure.second_meter_denominator = state.measure_resize.measure_resize_second_denominator;
    action.stamp.chart_id.value = view.chart_id.value;
    action.stamp.document_revision = view.document_revision;
    action.compose.measure.ids = {state.measure_resize.measure_resize_measure_id};
    action.compose.measure.carry_later_content = state.measure_resize.measure_resize_carries;
    action.compose.measure.meter_numerator_text = std::to_string(state.measure_resize.measure_resize_numerator);
    action.compose.measure.meter_denominator_text = std::to_string(state.measure_resize.measure_resize_denominator);
}

void update_active(const ComposeBeatFitInput& input) {
    const auto& view = *input.view;
    const auto matches = input.window_focused && view.scene_available &&
                         view.chart_id.value == state.measure_resize.measure_resize_chart_id &&
                         view.document_revision == state.measure_resize.measure_resize_revision &&
                         view.pixels_per_standard_measure > 0.0;
    if (!matches || (!input.left_down && !input.left_released)) {
        cancel_compose_measure_resize();
        return;
    }
    preview(input);
    if (!input.left_released) return;
    const auto moved = std::abs(input.context->input.mouse.pos.y - state.measure_resize.measure_resize_anchor_screen_y) >= 4.0f;
    if (moved) commit(input);
    state.measure_resize.measure_resize_active = false;
}
} // namespace

void cancel_compose_measure_resize() {
    if (!state.measure_resize.measure_resize_active) return;
    state.measure_resize.measure_resize_active = false;
    state.measure_resize.measure_resize_blocked_until_release = true;
}

bool process_compose_measure_resize_pointer(const ComposeBeatFitInput& input) {
    if (!input.left_down) state.measure_resize.measure_resize_blocked_until_release = false;
    if (state.measure_resize.measure_resize_active) {
        update_active(input);
        return true;
    }
    if (!start_allowed(input)) return false;
    const auto move_line = (input.pointer_modifiers & SDL_KMOD_SHIFT) != 0 &&
                           !carries_later_content(input.pointer_modifiers);
    const auto hit = bar_line_at(input, move_line);
    if (!hit) return false;
    begin(input, *hit, move_line);
    return true;
}
