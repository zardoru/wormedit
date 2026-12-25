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
constexpr float flag_height = 18.0f;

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

auto is_alt_down() -> bool { return (SDL_GetModState() & SDL_KMOD_ALT) != 0; }

// Where a cut lands when it is placed at x: on the grid, or with Alt exactly there. Nowhere next to
// the start, where the first slice begins without one.
auto landing_frame(const audio_cut_editor_t& editor, float x) -> std::optional<std::uint64_t> {
    const auto& slicer = editor.view.slicer;
    const auto frame = editor.axis.frame_at(x);
    const auto landed = is_alt_down() ? frame : nearest(slicer.snap_frames, frame).value_or(frame);
    if (frame <= slicer.start_frame || landed <= slicer.start_frame || landed >= editor.view.total_frames) return std::nullopt;
    const bool is_nearer_start = frame - slicer.start_frame < (landed > frame ? landed - frame : 0);
    return is_nearer_start ? std::nullopt : std::optional{landed};
}

// The label at the foot of the start's line.
auto start_flag(const audio_cut_editor_t& editor, const nk_context* context) -> struct nk_rect {
    const auto* font = context->style.font;
    const auto width = font->width(font->userdata, font->height, "Start", 5) + 10.0f;
    return nk_rect(editor.axis.x_of(editor.view.slicer.start_frame), editor.bounds.y + editor.bounds.h - flag_height,
                   width, flag_height);
}

auto is_on_start(const audio_cut_editor_t& editor, const nk_context* context) -> bool {
    const auto flag = start_flag(editor, context);
    return std::abs(flag.x - context->input.mouse.pos.x) <= grab_pixels ||
           nk_input_is_mouse_hovering_rect(&context->input, flag);
}

// The frame `pixels` from the start, inside the sound. It catches on the first note.
auto start_moved_by(const audio_cut_editor_t& editor, float pixels) -> std::uint64_t {
    const auto frame = static_cast<double>(editor.view.slicer.start_frame) +
                       static_cast<double>(pixels) * editor.axis.viewport.frames_per_pixel;
    if (const auto note = editor.view.slicer.first_note_frame;
        note && std::abs(static_cast<double>(*note) - frame) <= grab_pixels * editor.axis.viewport.frames_per_pixel) return *note;
    return static_cast<std::uint64_t>(std::clamp(frame, 0.0, static_cast<double>(editor.view.total_frames - 1)));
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
    const bool has_moved = state.cut_drag->has_moved;
    state.cut_drag.reset();
    if (!has_moved) return;
    if (drag.moves_start) {
        action.audio_slicer = audio_cut_editor_t::with_start(editor.view, start_moved_by(editor, x - drag.anchor_x), !is_alt_down());
        return;
    }
    const auto target = landing_frame(editor, x);
    if (target && *target != drag.frame) request_cuts(editor, action, drag.frame, target);
}

void describe_cut(const audio_cut_editor_t& editor, nk_context* context, std::uint64_t frame) {
    if (!nuklear::tooltip::hovered(context, editor.bounds)) return;
    std::array<char, 96> text{};
    std::snprintf(text.data(), text.size(), "Cut at %.3f s\nDrag to move · Double-click to remove",
                  static_cast<double>(frame) / editor.view.sample_rate);
    nuklear::tooltip::text(context, text.data());
}

void describe_start(const audio_cut_editor_t& editor, nk_context* context) {
    if (!nuklear::tooltip::hovered(context, editor.bounds)) return;
    std::array<char, 320> text{};
    std::snprintf(text.data(), text.size(), "This plays on the beat: %.3f s into the sound\n%s",
                  static_cast<double>(editor.view.slicer.start_frame) / editor.view.sample_rate,
                  editor.view.slicer.can_move_start()
                      ? "Drag it to the first note: the grid and your cuts move along\nAlt-drag: only the start · Double-click: back to 0"
                      : "The cuts of this stem hold it in place.");
    nuklear::tooltip::text(context, text.data());
}

// A line like a cut's, and a flag that says what it is: the first slice needs no cut.
void draw_start(const audio_cut_editor_t& editor, const nk_context* context, nk_command_buffer* canvas, bool is_grabbed) {
    const auto flag = start_flag(editor, context);
    const auto& bounds = editor.bounds;
    if (flag.x + flag.w < bounds.x || flag.x > bounds.x + bounds.w) return;
    const auto color = theme::ui(theme::UiColor::waveform_playhead);
    nk_stroke_line(canvas, flag.x, bounds.y, flag.x, bounds.y + bounds.h, is_grabbed ? 4.0f : 3.0f, color);
    nk_fill_rect(canvas, flag, 0.0f, color);
    const auto* font = context->style.font;
    nk_draw_text(canvas, nk_rect(flag.x + 5.0f, flag.y + (flag.h - font->height) * 0.5f, flag.w - 5.0f, font->height),
                 "Start", 5, font, color, theme::ui(theme::UiColor::background));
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

auto audio_cut_editor_t::with_start(const audio_slices_view_t& view, std::uint64_t start, bool moves_cuts)
    -> audio_cuts_edit_t {
    audio_cuts_edit_t edit{.resource = view.selected_resource_id, .document_revision = view.document_revision,
                           .start_frame = start};
    for (const auto cut : placed_cuts(view.slicer)) {
        const auto moved = moves_cuts ? cut - view.slicer.start_frame + start : cut;
        if (moved > start && moved < view.total_frames) edit.cut_frames.push_back(moved);
    }
    return edit;
}

auto audio_cut_editor_t::dragged_pixels(const nk_context* context) const -> float {
    const auto& drag = worm_ui_nuklear_audio_state().cut_drag;
    if (!drag || !drag->moves_start || !drag->has_moved || is_alt_down()) return 0.0f;
    const auto start = start_moved_by(*this, context->input.mouse.pos.x - drag->anchor_x);
    return axis.x_of(start) - axis.x_of(view.slicer.start_frame);
}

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
    const bool is_double_click = nk_input_is_mouse_click_down_in_rect(&input, NK_BUTTON_DOUBLE, bounds, nk_true);
    if (!cut && is_on_start(*this, context)) {
        const bool can_move = view.slicer.can_move_start();
        if (is_double_click && can_move && view.slicer.start_frame) action.audio_slicer = with_start(view, 0);
        else if (can_move && nk_input_is_mouse_click_down_in_rect(&input, NK_BUTTON_LEFT, bounds, nk_true))
            state.cut_drag = {.resource_id = view.selected_resource_id.value, .document_revision = view.document_revision,
                              .frame = view.slicer.start_frame, .anchor_x = x, .moves_start = true};
        else describe_start(*this, context);
        return true;
    }
    if (is_double_click) {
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
    const bool drags_start = drag && drag->moves_start;
    const audio_cut_editor_t moved{view, axis.shifted(dragged_pixels(context)), bounds};
    for (const auto frame : placed_cuts(view.slicer))
        if (!drag || drags_start || frame != drag->frame) draw_cut(moved, canvas, frame, frame == pointed);
    const bool points_at_start = is_hovered && !pointed && is_on_start(*this, context);
    if (drags_start && drag->has_moved) {
        const auto shift = axis.x_of(start_moved_by(*this, x - drag->anchor_x)) - axis.x_of(view.slicer.start_frame);
        const audio_cut_editor_t start{view, axis.shifted(shift), bounds};
        draw_start(start, context, canvas, true);
        return;
    }
    draw_start(*this, context, canvas, drags_start || points_at_start);
    if (drags_start || points_at_start) return;
    const auto landing = landing_frame(*this, x);
    if (drag) draw_cut(*this, canvas, drag->has_moved ? landing.value_or(drag->frame) : drag->frame, true);
    else if (is_hovered && !pointed && landing)
        nk_stroke_line(canvas, axis.x_of(*landing), bounds.y, axis.x_of(*landing), bounds.y + bounds.h, 1.0f,
                       chrome::with_alpha(theme::ui(theme::UiColor::waveform_playhead), 90));
}

} // namespace wormedit::ui
