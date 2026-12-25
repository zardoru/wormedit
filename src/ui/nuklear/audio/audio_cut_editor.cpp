#include "ui/nuklear/audio/audio_cut_editor.h"

#include "ui/frontend/audio_slices_view.h"
#include "ui/nuklear/audio/audio_state.h"
#include "ui/nuklear/audio/audio_ui_window.h"
#include "ui/nuklear/audio/audio_waveform_axis.h"
#include "ui/nuklear/chrome/chrome.h"
#include "ui/nuklear/chrome/color.h"
#include "ui/nuklear/render/theme.h"

#include <SDL3/SDL_keyboard.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace wormedit::ui {
namespace {

constexpr float grab_pixels = 5.0f;

auto nearest(std::span<const std::uint64_t> frames, std::uint64_t frame) -> std::optional<std::uint64_t> {
    if (frames.empty()) return std::nullopt;
    const auto after = std::ranges::lower_bound(frames, frame);
    if (after == frames.begin()) return *after;
    const auto before = *std::prev(after);
    return after == frames.end() || frame - before <= *after - frame ? before : *after;
}

auto placed_cuts(const audio_slicer_view_t& view) -> std::span<const std::uint64_t> {
    return view.has_placed_cuts ? std::span<const std::uint64_t>{view.cut_frames} : std::span<const std::uint64_t>{};
}

// The placed cut under the pointer.
auto cut_at(const audio_cut_editor_t& editor, float x) -> std::optional<std::uint64_t> {
    const auto cut = nearest(placed_cuts(editor.view.slicer), editor.axis.frame_at(x));
    if (!cut || std::abs(editor.axis.x_of(*cut) - x) > grab_pixels) return std::nullopt;
    return cut;
}

// Where a cut lands when it is placed at x: on the grid, or with Alt exactly there.
auto landing_frame(const audio_cut_editor_t& editor, float x) -> std::optional<std::uint64_t> {
    const auto frame = editor.axis.frame_at(x);
    const bool is_free = (SDL_GetModState() & SDL_KMOD_ALT) != 0;
    const auto landed = is_free ? frame : nearest(editor.view.slicer.snap_frames, frame).value_or(frame);
    if (landed == 0 || landed >= editor.view.total_frames) return std::nullopt;
    return landed;
}

// Asks for the placed cuts without `removed` and with `added`.
void request_cuts(const audio_cut_editor_t& editor, audio_ui_window_t& action,
                  std::optional<std::uint64_t> removed, std::optional<std::uint64_t> added) {
    const auto cuts = placed_cuts(editor.view.slicer);
    audio_cuts_edit_t edit{.resource = editor.view.selected_resource_id,
                           .document_revision = editor.view.document_revision, .cut_frames = {cuts.begin(), cuts.end()}};
    if (removed) std::erase(edit.cut_frames, *removed);
    if (added) edit.cut_frames.push_back(*added);
    action.audio_slicer = std::move(edit);
}

auto advance_drag(const audio_cut_editor_t& editor, nk_context* context, audio_ui_window_t& action) -> void {
    auto& state = worm_ui_nuklear_audio_state();
    const auto drag = *state.cut_drag;
    const bool is_stale = drag.resource_id != editor.view.selected_resource_id.value ||
                          drag.document_revision != editor.view.document_revision;
    if (is_stale || state.offset_escape_pending || (context->current->flags & NK_WINDOW_NO_INPUT)) {
        state.cut_drag.reset();
        return;
    }
    const auto x = context->input.mouse.pos.x;
    // A press that stays put is no move, even when the cut lies off the grid.
    if (std::abs(x - drag.anchor_x) >= 3.0f) state.cut_drag->has_moved = true;
    if (nk_input_is_mouse_down(&context->input, NK_BUTTON_LEFT)) return;
    const auto target = landing_frame(editor, x);
    if (state.cut_drag->has_moved && target && *target != drag.frame) request_cuts(editor, action, drag.frame, target);
    state.cut_drag.reset();
}

void describe_cut(const audio_cut_editor_t& editor, nk_context* context, std::uint64_t frame) {
    if (!nuklear::tooltip::hovered(context, editor.bounds)) return;
    std::array<char, 96> text{};
    std::snprintf(text.data(), text.size(), "Cut at %.3f s\nDrag to move · Double-click to remove",
                  static_cast<double>(frame) / editor.view.sample_rate);
    nuklear::tooltip::text(context, text.data());
}

void draw_cut(const audio_cut_editor_t& editor, nk_command_buffer* canvas, std::uint64_t frame, bool is_grabbed) {
    const auto x = editor.axis.x_of(frame);
    const auto& bounds = editor.bounds;
    if (x < bounds.x || x > bounds.x + bounds.w) return;
    const auto color = theme::ui(theme::UiColor::waveform_playhead);
    const float handle = is_grabbed ? 6.0f : 4.5f;
    nk_stroke_line(canvas, x, bounds.y, x, bounds.y + bounds.h, is_grabbed ? 3.0f : 2.0f, color);
    nk_fill_triangle(canvas, x - handle, bounds.y, x + handle, bounds.y, x, bounds.y + handle * 1.6f, color);
}

} // namespace

auto audio_cut_editor_t::update(nk_context* context, audio_ui_window_t& action) const -> bool {
    if (!view.slicer.can_place_cuts()) return false;
    auto& state = worm_ui_nuklear_audio_state();
    if (state.cut_drag) {
        advance_drag(*this, context, action);
        return true;
    }
    const auto& input = context->input;
    if ((context->current->flags & NK_WINDOW_NO_INPUT) || state.waveform_pan_active || state.offset_drag_active ||
        nk_input_is_key_down(&input, NK_KEY_SHIFT) || !nk_input_is_mouse_hovering_rect(&input, bounds)) return false;
    const auto x = input.mouse.pos.x;
    const auto cut = cut_at(*this, x);
    if (nk_input_is_mouse_click_down_in_rect(&input, NK_BUTTON_DOUBLE, bounds, nk_true)) {
        const auto added = cut ? std::nullopt : landing_frame(*this, x);
        if (cut || added) request_cuts(*this, action, cut, added);
        return true;
    }
    if (!cut) return false;
    if (nk_input_is_mouse_click_down_in_rect(&input, NK_BUTTON_LEFT, bounds, nk_true))
        state.cut_drag = {.resource_id = view.selected_resource_id.value, .document_revision = view.document_revision,
                          .frame = *cut, .anchor_x = x};
    else describe_cut(*this, context, *cut);
    return true;
}

void audio_cut_editor_t::draw(nk_context* context, nk_command_buffer* canvas) const {
    if (!view.slicer.can_place_cuts()) return;
    const auto& state = worm_ui_nuklear_audio_state();
    const auto& drag = state.cut_drag;
    const auto x = context->input.mouse.pos.x;
    const bool is_hovered = !(context->current->flags & NK_WINDOW_NO_INPUT) && !state.waveform_pan_active &&
                            !state.offset_drag_active && nk_input_is_mouse_hovering_rect(&context->input, bounds);
    const auto pointed = is_hovered && !drag ? cut_at(*this, x) : std::nullopt;
    for (const auto frame : placed_cuts(view.slicer))
        if (!drag || frame != drag->frame) draw_cut(*this, canvas, frame, frame == pointed);
    const auto landing = landing_frame(*this, x);
    if (drag) draw_cut(*this, canvas, drag->has_moved ? landing.value_or(drag->frame) : drag->frame, true);
    else if (is_hovered && !pointed && landing)
        nk_stroke_line(canvas, axis.x_of(*landing), bounds.y, axis.x_of(*landing), bounds.y + bounds.h, 1.0f,
                       chrome::with_alpha(theme::ui(theme::UiColor::waveform_playhead), 90));
}

} // namespace wormedit::ui
