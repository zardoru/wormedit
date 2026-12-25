#include "ui/nuklear/audio/audio_waveform_panel.h"

#include "ui/field/rect.h"
#include "ui/frontend/audio_slices_view.h"
#include "ui/nuklear/app/sdl_backend.h"
#include "ui/nuklear/audio/audio_cut_editor.h"
#include "ui/nuklear/audio/audio_midi_guide.h"
#include "ui/nuklear/audio/audio_midi_roll.h"
#include "ui/nuklear/audio/audio_overview.h"
#include "ui/nuklear/audio/audio_slicer_panel.h"
#include "ui/nuklear/audio/audio_sound_selection.h"
#include "ui/nuklear/audio/audio_state.h"
#include "ui/nuklear/audio/audio_ui_window.h"
#include "ui/nuklear/audio/audio_waveform_axis.h"
#include "ui/nuklear/chrome/chrome.h"
#include "ui/nuklear/chrome/color.h"
#include "ui/nuklear/chrome/content_layout.h"
#include "ui/nuklear/compose/compose_pointer_chords.h"
#include "ui/nuklear/pointer_drag_anchor.h"
#include "ui/nuklear/render/theme.h"
#include "ui/nuklear/render/vector_icons.h"
#include "ui/nuklear/render/waveform_rows.h"

#include <wormedit/core/rational.h>
#include <wormedit/core/vocabulary.h>

#include <SDL3/SDL_keyboard.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string_view>
#include <utility>
#include <vector>

namespace wormedit::ui {
namespace {
auto& state = worm_ui_nuklear_audio_state();

void cancel_offset_pointer_drag() {
    state.offset_drag_active = false;
    state.offset_drag_anchor_x = 0.0f;
    state.offset_drag_width = 0.0f;
    state.offset_drag_frames_per_pixel = 0.0;
    state.offset_drag_chart_id = 0;
    state.offset_drag_document_revision = 0;
    state.offset_drag_asset_id = 0;
    state.offset_drag_total_frames = 0;
    state.offset_drag_sample_rate = 0;
    state.offset_drag_delta_frames = 0;
}

auto offset_pointer_drag_matches(const audio_slices_view_t* view) -> bool {
    return view && state.offset_drag_active && view->visible && view->waveform_available &&
           view->has_chart && view->has_selected_asset && view->offset_drag_active &&
           !view->timing_locked && view->chart_id.value == state.offset_drag_chart_id &&
           view->document_revision == state.offset_drag_document_revision &&
           view->selected_asset_id.value == state.offset_drag_asset_id &&
           view->total_frames == state.offset_drag_total_frames &&
           view->sample_rate == state.offset_drag_sample_rate;
}

auto offset_pointer_delta(float pointer_x) -> std::int64_t {
    if (state.offset_drag_width <= 0.0f || state.offset_drag_total_frames == 0) {
        return 0;
    }
    const auto frames = (static_cast<long double>(pointer_x) - state.offset_drag_anchor_x) *
                        state.offset_drag_frames_per_pixel;
    const auto minimum = static_cast<long double>(std::numeric_limits<std::int64_t>::min());
    const auto maximum = static_cast<long double>(std::numeric_limits<std::int64_t>::max());
    if (frames <= minimum) {
        return std::numeric_limits<std::int64_t>::min();
    }
    if (frames >= maximum) {
        return std::numeric_limits<std::int64_t>::max();
    }
    return static_cast<std::int64_t>(std::round(frames));
}

void set_offset_drag_action(audio_ui_window_t* action, WormUiAudioOffsetDragAction kind,
                            std::int64_t delta_frames) {
    if (!action || action->audio_offset_drag.action != WORM_UI_AUDIO_OFFSET_DRAG_NONE) {
        return;
    }
    action->audio_offset_drag.action = kind;
    action->audio_offset_drag.chart_id = chart_id_t{state.offset_drag_chart_id};
    action->audio_offset_drag.document_revision = state.offset_drag_document_revision;
    action->audio_offset_drag.sample_rate = state.offset_drag_sample_rate;
    action->audio_offset_drag.delta_frames = delta_frames;
}

void update_offset_pointer_drag(struct nk_context* context, const audio_slices_view_t& view,
                                audio_ui_window_t& action, struct nk_rect bounds) {
    if (context->current->flags & NK_WINDOW_NO_INPUT) return;
    const bool can_drag_offset = view.has_chart && !view.timing_locked && view.selected_asset_is_song;
    const auto& left_button = context->input.mouse.buttons[NK_BUTTON_LEFT];
    const bool left_released = nk_input_is_mouse_released(&context->input, NK_BUTTON_LEFT);
    if (state.offset_drag_active) {
        const auto delta = offset_pointer_delta(context->input.mouse.pos.x);
        state.offset_drag_delta_frames = delta;
        // Source/runtime/focus validity is checked by cancel_stale_offset_drag
        // before rendering. This channel commits even a zero-distance release.
        const pointer_drag_anchor_t anchor{.anchor_x = state.offset_drag_anchor_x};
        const auto& pointer = context->input.mouse.pos;
        const auto continuation = anchor.advance(
            {.down = left_button.down != 0, .released = left_released, .x = pointer.x, .y = pointer.y},
            true, pointer_drag_release_policy_t::commit_on_release);
        if (continuation.phase == pointer_drag_phase_t::commit) {
            set_offset_drag_action(&action, WORM_UI_AUDIO_OFFSET_DRAG_COMMIT, delta);
            cancel_offset_pointer_drag();
        } else if (continuation.phase == pointer_drag_phase_t::cancel) {
            set_offset_drag_action(&action, WORM_UI_AUDIO_OFFSET_DRAG_CANCEL, delta);
            cancel_offset_pointer_drag();
        } else if (nk_input_is_mouse_moved(&context->input)) {
            set_offset_drag_action(&action, WORM_UI_AUDIO_OFFSET_DRAG_UPDATE, delta);
        }
    } else if (can_drag_offset && nk_input_is_key_down(&context->input, NK_KEY_SHIFT) &&
               action.audio_offset_drag.action == WORM_UI_AUDIO_OFFSET_DRAG_NONE &&
               nk_input_is_mouse_click_down_in_rect(&context->input, NK_BUTTON_LEFT, bounds, nk_true)) {
        state.offset_drag_active = true;
        state.offset_drag_anchor_x = context->input.mouse.pos.x;
        state.offset_drag_width = bounds.w;
        state.offset_drag_frames_per_pixel = state.waveform_viewport.frames_per_pixel;
        state.offset_drag_chart_id = view.chart_id.value;
        state.offset_drag_document_revision = view.document_revision;
        state.offset_drag_asset_id = view.selected_asset_id.value;
        state.offset_drag_total_frames = view.total_frames;
        state.offset_drag_sample_rate = view.sample_rate;
        state.offset_drag_delta_frames = 0;
        set_offset_drag_action(&action, WORM_UI_AUDIO_OFFSET_DRAG_BEGIN, 0);
    }
}

// Pixels a wheel notch scrolls, as in Compose.
constexpr float wheel_scroll_pixels = 48.0f;
constexpr double zoom_step = 1.25;

// The whole sound when it has no tempo; otherwise the chosen px/measure, from the start.
auto opening_viewport(const audio_slices_view_t& view, std::uint32_t width) -> wormedit::audio::waveform_viewport_t {
    auto viewport = wormedit::audio::fit_waveform_viewport(view.total_frames, width);
    if (view.slicer.grid.frames_per_measure > 0.0)
        viewport.frames_per_pixel = view.slicer.grid.frames_per_measure / state.waveform_pixels_per_measure;
    return wormedit::audio::clamp_waveform_viewport(viewport);
}

void zoom_waveform(const audio_slices_view_t& view, double anchor_pixel, double factor) {
    state.waveform_viewport = wormedit::audio::zoom_waveform_viewport(state.waveform_viewport, anchor_pixel, factor);
    if (view.slicer.grid.frames_per_measure > 0.0)
        state.waveform_pixels_per_measure = view.slicer.grid.frames_per_measure / state.waveform_viewport.frames_per_pixel;
}

void fit_viewport_to_width(const audio_slices_view_t& view, std::uint32_t width) {
    using namespace wormedit::audio;
    auto& viewport = state.waveform_viewport;
    if (state.waveform_asset_id != view.selected_asset_id.value || viewport.total_frames != view.total_frames) {
        viewport = opening_viewport(view, width);
        state.waveform_asset_id = view.selected_asset_id.value;
        state.waveform_pan_active = false;
    } else if (viewport.pixel_width != width) {
        state.waveform_pan_active = false;
        const bool fitted = viewport.begin_frame == 0 &&
            waveform_viewport_end_frame(viewport) == viewport.total_frames;
        viewport.pixel_width = width;
        viewport = fitted ? fit_waveform_viewport(view.total_frames, width) : clamp_waveform_viewport(viewport);
    }
}

// Compose's wheel: it scrolls, and with Ctrl it zooms around the pointer.
void scroll_waveform_by_wheel(nk_context* context, const audio_slices_view_t& view, struct nk_rect bounds) {
    auto& wheel = context->input.mouse.scroll_delta;
    if (state.waveform_pan_active || state.offset_drag_active || (wheel.x == 0.0f && wheel.y == 0.0f) ||
        !nk_input_is_mouse_hovering_rect(&context->input, bounds)) return;
    if (compose_wheel_zooms(static_cast<std::uint16_t>(SDL_GetModState())))
        zoom_waveform(view, context->input.mouse.pos.x - bounds.x, std::pow(zoom_step, wheel.y));
    else
        state.waveform_viewport = wormedit::audio::pan_waveform_viewport(state.waveform_viewport,
            static_cast<double>(wheel.x - wheel.y) * wheel_scroll_pixels);
    wheel = nk_vec2(0, 0);
}

void update_waveform_viewport(nk_context* context, const audio_slices_view_t& view, struct nk_rect bounds,
                              audio_waveform_host_t host, bool can_pan) {
    const auto zoom_steps = std::exchange(state.waveform_zoom_steps_pending, 0);
    const auto& input = context->input;
    if (context->current->flags & NK_WINDOW_NO_INPUT) return;
    if (zoom_steps != 0) zoom_waveform(view, bounds.w * 0.5, std::pow(zoom_step, zoom_steps));
    if (host == audio_waveform_host_t::audio_slices) scroll_waveform_by_wheel(context, view, bounds);
    if (state.waveform_pan_active) {
        state.waveform_viewport = wormedit::audio::pan_waveform_viewport(state.waveform_pan_origin,
                                                               state.waveform_pan_anchor_x - input.mouse.pos.x);
        if (!nk_input_is_mouse_down(&input, NK_BUTTON_LEFT)) state.waveform_pan_active = false;
    } else if (can_pan && !state.offset_drag_active && !nk_input_is_key_down(&input, NK_KEY_SHIFT) &&
               nk_input_is_mouse_click_down_in_rect(&input, NK_BUTTON_LEFT, bounds, nk_true)) {
        state.waveform_pan_active = true;
        state.waveform_pan_anchor_x = input.mouse.pos.x;
        state.waveform_pan_origin = state.waveform_viewport;
    }
    state.waveform_revision = view.document_revision;
}

auto waveform_navigation_hint(audio_waveform_host_t host, bool can_cut) -> const char* {
    if (host == audio_waveform_host_t::metadata) return "Wheel: scroll page · Drag: pan";
    return can_cut ? "Drag: pan · Ctrl+wheel: zoom · Double-click: cut" : "Drag: pan · Ctrl+wheel: zoom";
}

auto waveform_height(nk_context* context, audio_waveform_host_t host) -> float {
    if (host == audio_waveform_host_t::metadata) return 180.0f;
    return layout::remaining_content_height(context,
        {.minimum = 80.0f, .reserved = metrics::row_text + metrics::gap_small + audio_overview_height +
                                       context->style.window.spacing.y});
}

void render_list_fold_button(nk_context* context) {
    const bool is_folded = state.sound_list_folded;
    if (!chrome::DrawnIconButton{vector_icons::left_panel,
                                 is_folded ? "Show the sounds" : "Hide the sounds, for a wider waveform"}.render(context)) return;
    state.sound_list_folded = !is_folded;
    state.sound_list_focused = false;
}

void render_play_pause_button(nk_context* context, const audio_slices_view_t& view, audio_ui_window_t& action) {
    const bool is_playing = view.playhead.has_value();
    if (chrome::IconButton{is_playing ? lucide::Glyph::pause : lucide::Glyph::play,
                           is_playing ? "Pause the sound (Space)" : "Play the sound from the playhead (Space)",
                           is_playing}.render(context)) play_or_pause_shown_sound(view, action);
}

// The sound, then the buttons for its cuts, then Compose's zoom buttons.
void render_waveform_header(nk_context* context, const audio_slices_view_t& view, audio_ui_window_t& action,
                            audio_waveform_host_t host) {
    constexpr float roomy_width = 840.0f;
    constexpr float sample_rate_width = 1000.0f;
    const auto width = nk_window_get_content_region(context).w;
    const bool is_sliced = host == audio_waveform_host_t::audio_slices;
    const bool shows_cut_buttons = is_sliced && view.slicer.can_place_cuts();
    const bool shows_zoom = !shows_cut_buttons || width >= roomy_width;
    nk_layout_row_template_begin(context, metrics::control_default);
    if (is_sliced) chrome::IconButton::layout_columns(context, 2);
    nk_layout_row_template_push_dynamic(context);
    for (int button = 0; shows_cut_buttons && button < 2; ++button) nk_layout_row_template_push_static(context, 156.0f);
    if (shows_zoom) nk_layout_row_template_push_static(context, 124.0f);
    chrome::IconButton::layout_columns(context, 3);
    nk_layout_row_template_push_static(context, 44.0f);
    nk_layout_row_template_end(context);
    if (is_sliced) {
        render_list_fold_button(context);
        render_play_pause_button(context, view, action);
    }
    const auto seconds = wormedit::to_double(wormedit::rational_t{view.total_frames, view.sample_rate});
    const auto played = wormedit::to_double(wormedit::rational_t{state.playhead.frame(), view.sample_rate});
    const auto sound = std::ranges::find(view.sound_rows, view.selected_resource_id, &sound_row_view_t::resource_id);
    if (is_sliced && sound != view.sound_rows.end() && width < sample_rate_width)
        nk_labelf(context, NK_TEXT_LEFT, "%s · %.2f / %.2f s", sound->name.c_str(), played, seconds);
    else if (is_sliced && sound != view.sound_rows.end())
        nk_labelf(context, NK_TEXT_LEFT, "%s · %.2f / %.2f s · %u Hz", sound->name.c_str(), played, seconds, view.sample_rate);
    else nk_labelf(context, NK_TEXT_LEFT, "%.2f s · %u Hz", seconds, view.sample_rate);
    if (shows_cut_buttons) render_audio_cut_buttons(context, view, action);
    if (shows_zoom) {
        const auto frames_per_measure = view.slicer.grid.frames_per_measure;
        if (frames_per_measure > 0.0 && state.waveform_viewport.frames_per_pixel > 0.0)
            nk_labelf(context, NK_TEXT_RIGHT, "%.0f px/measure", frames_per_measure / state.waveform_viewport.frames_per_pixel);
        else nk_label(context, "", NK_TEXT_LEFT);
    }
    const auto centre = state.waveform_viewport.pixel_width * 0.5;
    if (chrome::IconButton{lucide::Glyph::zoom_out, "Zoom out"}.render(context)) zoom_waveform(view, centre, 1.0 / zoom_step);
    if (chrome::IconButton{lucide::Glyph::zoom_in, "Zoom in"}.render(context)) zoom_waveform(view, centre, zoom_step);
    if (chrome::IconButton{lucide::Glyph::maximize, "Reset view"}.render(context)) {
        state.waveform_pixels_per_measure = wormedit::default_pixels_per_standard_measure;
        state.waveform_viewport = opening_viewport(view, state.waveform_viewport.pixel_width);
    }
    if (chrome::Button{.label = "Fit", .tooltip = "Show the whole sound"}.render(context))
        zoom_waveform(view, 0.0, 1.0e-9);
}

// Beside the waveform: an arrow where the sound goes on, which shows the next part. Empty where it ends.
void render_waveform_edge(nk_context* context, struct nk_rect edge, bool is_left) {
    auto& viewport = state.waveform_viewport;
    const bool goes_on = is_left ? viewport.begin_frame > 0
                                 : wormedit::audio::waveform_viewport_end_frame(viewport) < viewport.total_frames;
    if (!goes_on) return;
    constexpr double page = 0.8;
    constexpr float arrow = 5.0f;
    const auto& input = context->input;
    const bool is_hovered = !(context->current->flags & NK_WINDOW_NO_INPUT) && !state.waveform_pan_active && !state.cut_drag &&
                            nk_input_is_mouse_hovering_rect(&input, edge);
    auto* canvas = nk_window_get_canvas(context);
    nk_fill_rect(canvas, edge, 0.0f, theme::ui(is_hovered ? theme::UiColor::surface_hover : theme::UiColor::surface));
    const auto x = edge.x + edge.w * 0.5f;
    const auto y = edge.y + edge.h * 0.5f;
    const auto tip = is_left ? -arrow * 0.5f : arrow * 0.5f;
    nk_fill_triangle(canvas, x - tip, y - arrow, x - tip, y + arrow, x + tip, y,
                     theme::ui(is_hovered ? theme::UiColor::text_bright : theme::UiColor::text_muted));
    if (!is_hovered) return;
    nuklear::tooltip::text(context, is_left ? "Show the part before this" : "Show the part after this");
    if (nk_input_is_mouse_pressed(&input, NK_BUTTON_LEFT))
        viewport = wormedit::audio::pan_waveform_viewport(viewport, (is_left ? -page : page) * viewport.pixel_width);
}

// Leaves room for the edges; returns what is left for the sound itself.
auto render_waveform_edges(nk_context* context, struct nk_rect bounds) -> struct nk_rect {
    constexpr auto width = audio_waveform_edge_width;
    render_waveform_edge(context, nk_rect(bounds.x, bounds.y, width, bounds.h), true);
    render_waveform_edge(context, nk_rect(bounds.x + bounds.w - width, bounds.y, width, bounds.h), false);
    return nk_rect(bounds.x + width, bounds.y, bounds.w - 2.0f * width, bounds.h);
}

// Pointing at a slice says where it is; clicking it plays it. A drag pans instead.
void update_slice_pointer(nk_context* context, const audio_slices_view_t& view,
                          audio_ui_window_t& action, struct nk_rect bounds, bool was_panning) {
    const audio_waveform_axis_t axis{.left = bounds.x, .viewport = state.waveform_viewport};
    using kind_t = audio_slicer_piece_kind_t;
    constexpr float click_slop = 3.0f;
    const auto piece = audio_slicer_piece_at(view.slicer, axis.frame_at(context->input.mouse.pos.x), view.total_frames);
    if (!piece || (context->current->flags & NK_WINDOW_NO_INPUT)) return;
    const auto moved = std::abs(context->input.mouse.pos.x - state.waveform_pan_anchor_x);
    const bool clicked = was_panning && !state.waveform_pan_active && moved < click_slop;
    if (clicked && piece->kind != kind_t::silence && !action.audio_slicer)
        action.audio_slicer = audio_slicer_audition_t{view.selected_resource_id, piece->begin_frame, piece->end_frame};
    if (state.waveform_pan_active || !nuklear::tooltip::hovered(context, bounds)) return;
    const auto* kind = piece->kind == kind_t::silence ? "Silence, skipped"
                     : piece->kind == kind_t::lead_in ? "Lead-in, plays just before the beat · click to hear"
                     : piece->kind == kind_t::repeat ? "Repeat of an earlier slice · click to hear" : "Slice · click to hear";
    std::array<char, 96> text{};
    std::snprintf(text.data(), text.size(), "%s\n%.3f – %.3f s", kind,
                  static_cast<double>(piece->begin_frame) / view.sample_rate,
                  static_cast<double>(piece->end_frame) / view.sample_rate);
    nuklear::tooltip::text(context, text.data());
}

// Whose the cuts on the waveform are, and whether a stem still has to be cut there; null when there is
// nothing to tell.
auto describe_cut_state(const audio_slicer_view_t& slicer) -> const char* {
    if (slicer.draft.cuts_recorded_notes() && !slicer.cut_frames.empty())
        return slicer.midi.is_saved_outdated ? "What to record changed since you saved the notes"
                                             : "A dotted line belongs where a note starts. If not, change the offset";
    if (slicer.draft.cuts_whole_part() && !slicer.midi.aligned_offset.empty())
        return "The notes are not over their sound yet: Line up first note";
    if (!slicer.can_place_cuts() || slicer.cut_frames.empty()) return nullptr;
    const bool awaits_cut = slicer.placement.missing_cuts > 0;
    if (slicer.has_placed_cuts) return awaits_cut ? "Your cuts, not in the chart yet" : nullptr;
    if (awaits_cut) return "Dotted lines: proposed cuts, not in the chart yet";
    const bool has_repeats = std::ranges::contains(slicer.pieces, audio_slicer_piece_kind_t::repeat, &audio_slicer_piece_t::kind);
    return has_repeats ? "Dotted lines: proposed cuts · Tinted: repeats" : "Dotted lines: proposed cuts";
}

// The offset preview while dragging, otherwise the navigation hint and what a drag would do.
void render_waveform_status(nk_context* context, const audio_slices_view_t& view, std::int64_t displayed_delta,
                            audio_waveform_host_t host) {
    std::array<char, 192> text{};
    if (state.offset_drag_active || view.offset_drag_active) {
        const auto length = std::snprintf(text.data(), text.size(), "Offset preview: %lld frames (%+.6f s)",
            static_cast<long long>(displayed_delta), static_cast<double>(displayed_delta) / view.sample_rate);
        if (view.offset_drag_active)
            std::snprintf(text.data() + length, text.size() - static_cast<std::size_t>(length),
                " · beat zero at %lld/%llu s", static_cast<long long>(view.proposed_offset_numerator),
                static_cast<unsigned long long>(view.proposed_offset_denominator));
    } else {
        const auto* align = view.timing_locked ? " · Timing locked"
                          : view.has_chart && view.selected_asset_is_song ? " · Shift-drag: align" : "";
        std::snprintf(text.data(), text.size(), "%s%s", waveform_navigation_hint(host, view.slicer.can_place_cuts()), align);
    }
    const auto& slicer = view.slicer;
    const auto* cuts = host == audio_waveform_host_t::audio_slices ? describe_cut_state(slicer) : nullptr;
    nk_layout_row_dynamic(context, metrics::row_text, cuts ? 2 : 1);
    nk_label(context, text.data(), NK_TEXT_LEFT);
    if (cuts) nk_label_colored(context, cuts, NK_TEXT_RIGHT, theme::ui(theme::UiColor::waveform_playhead));
}

// Compose's song waveform turned on its side, through the same field renderer: the left
// channel above the centre line and the right below, each as its absolute peak with its RMS
// inside; once zoomed past one frame per pixel, the PCM sample points of both channels.
void draw_waveform_rows(nk_context* context, nk_command_buffer* canvas, struct nk_rect bounds,
                        std::span<const waveform_row_view_t> source, float scale, float shift) {
    const auto center = bounds.y + bounds.h * 0.5f;
    nk_stroke_line(canvas, bounds.x, center, bounds.x + bounds.w, center, 1.0f,
                   theme::ui(theme::UiColor::waveform_guide));
    // Rows sit at their pixel's place; the plot keeps Compose's margin around the peaks.
    const auto plot = nk_rect(bounds.x, bounds.y + bounds.h * 0.03f, bounds.w, bounds.h * 0.94f);
    const auto origin = -static_cast<double>(shift);
    static std::vector<field::envelope_row_t> rows;
    static std::vector<field::sample_row_t> samples;
    nuklear::collect_sample_rows(source, 0.0, scale, samples);
    if (samples.empty()) nuklear::collect_envelope_rows(source, 0.0, scale, rows);
    else rows.clear();
    const auto color = [](nk_color value) { return field::color_t{value.r, value.g, value.b, value.a}; };
    const field::envelope_style_t style{color(theme::ui(theme::UiColor::waveform_rms)),
                                        color(theme::ui(theme::UiColor::waveform_peak)), false};
    (void)nuklear::draw_compose_envelope_overlay(context, canvas, plot, rows, origin, style,
        field::envelope_axis_t::horizontal, samples,
        {color(theme::waveform_sample_color(0)), color(theme::waveform_sample_color(1))});
}

// How far the drawn waveform is moved by an alignment drag, in frames.
auto displayed_offset_delta(const audio_slices_view_t& view) -> std::int64_t {
    if (state.offset_drag_active) return state.offset_drag_delta_frames;
    return view.offset_drag_active ? view.offset_drag_delta_frames : 0;
}

void fill_stretch(nk_command_buffer* canvas, struct nk_rect bounds, const audio_waveform_axis_t& axis,
                  std::uint64_t begin_frame, std::uint64_t end_frame, nk_color color) {
    const auto left = std::max(bounds.x, axis.x_of(begin_frame));
    const auto right = std::min(bounds.x + bounds.w, axis.x_of(end_frame));
    if (right > left) nk_fill_rect(canvas, nk_rect(left, bounds.y, right - left, bounds.h), 0.0f, color);
}

// The slice a click would play, or while a sound plays, its stretch.
void draw_played_slice(nk_context* context, nk_command_buffer* canvas, struct nk_rect bounds,
                       const audio_slices_view_t& view, const audio_waveform_axis_t& axis, bool is_sliced) {
    const auto color = theme::ui(theme::UiColor::text_bright);
    if (view.playhead) {
        fill_stretch(canvas, bounds, axis, view.playhead->begin_frame, view.playhead->end_frame, chrome::with_alpha(color, 26));
        return;
    }
    if (!is_sliced || state.waveform_pan_active || state.cut_drag || (context->current->flags & NK_WINDOW_NO_INPUT) ||
        !nk_input_is_mouse_hovering_rect(&context->input, bounds)) return;
    const auto piece = audio_slicer_piece_at(view.slicer, axis.frame_at(context->input.mouse.pos.x), view.total_frames);
    if (piece && piece->kind != audio_slicer_piece_kind_t::silence)
        fill_stretch(canvas, bounds, axis, piece->begin_frame, piece->end_frame, chrome::with_alpha(color, 16));
}

// The counterpart of Start's line and flag, where the sound is over.
void draw_sound_end(const nk_context* context, nk_command_buffer* canvas, struct nk_rect bounds, float x) {
    constexpr float flag_height = 18.0f;
    constexpr float margin = 5.0f;
    constexpr std::string_view label{"End"};
    if (x > bounds.x + bounds.w + 1.0f) return;
    const auto* font = context->style.font;
    const auto width = font->width(font->userdata, font->height, label.data(), static_cast<int>(label.size())) + 2.0f * margin;
    const auto flag = nk_rect(x - width, bounds.y + bounds.h - flag_height, width, flag_height);
    const auto color = theme::ui(theme::UiColor::text_muted);
    nk_stroke_line(canvas, x - 1.0f, bounds.y, x - 1.0f, bounds.y + bounds.h, 2.0f, color);
    nk_fill_rect(canvas, flag, 0.0f, color);
    nk_draw_text(canvas, nk_rect(flag.x + margin, flag.y + (flag.h - font->height) * 0.5f, width - margin, font->height),
                 label.data(), static_cast<int>(label.size()), font, color, theme::ui(theme::UiColor::background));
}

void draw_waveform(nk_context* context, struct nk_rect bounds, const audio_slices_view_t& view, float shift,
                   audio_waveform_host_t host, std::span<const waveform_row_view_t> rows) {
    auto* canvas = nk_window_get_canvas(context);
    const auto& viewport = state.waveform_viewport;
    const auto parent_clip = canvas->clip;
    // Clip to the visible part of the widget: the page scrolls, and a scissor of the full
    // bounds would paint the waveform over the tabs above the content group.
    const auto overlap = rect_intersection({bounds.x, bounds.y, bounds.w, bounds.h},
                                           {parent_clip.x, parent_clip.y, parent_clip.w, parent_clip.h});
    nk_push_scissor(canvas, nk_rect(overlap.x, overlap.y, overlap.w, overlap.h));
    nk_fill_rect(canvas, bounds, 2.0f, theme::ui(theme::UiColor::waveform_background));
    const bool sliced = host == audio_waveform_host_t::audio_slices;
    const audio_waveform_axis_t axis{.left = bounds.x, .viewport = viewport, .shift = shift};
    if (sliced) draw_audio_slicer_fills(canvas, bounds, view.slicer, axis);
    draw_waveform_rows(context, canvas, bounds, rows,
                       bounds.w / static_cast<float>(std::max(1U, view.waveform_pixel_width)), shift);
    if (sliced) {
        const audio_cut_editor_t cuts{view, axis, bounds};
        const auto grid_axis = axis.shifted(cuts.dragged_pixels(context));
        draw_audio_grid(context, canvas, bounds, view.slicer, grid_axis);
        draw_audio_slicer_cuts(canvas, bounds, view.slicer, grid_axis);
        draw_sound_end(context, canvas, bounds, axis.x_of(view.total_frames));
        cuts.draw(context, canvas);
    }
    draw_played_slice(context, canvas, bounds, view, axis, sliced);
    if (sliced) draw_audio_playhead(canvas, bounds, axis.x_of(state.playhead.frame()));
    else if (view.playhead) draw_audio_playhead(canvas, bounds, axis.x_of(view.playhead->frame));
    if (state.offset_drag_active || view.offset_drag_active)
        nk_stroke_line(canvas, state.offset_drag_anchor_x, bounds.y, state.offset_drag_anchor_x,
                       bounds.y + bounds.h, 1.0f, theme::ui(theme::UiColor::waveform_playhead));
    nk_push_scissor(canvas, parent_clip);
}


auto missing_waveform_text(const audio_slices_view_t& view) -> const char* {
    if (!view.has_selected_asset) return "Select a sound to see its waveform.";
    if (view.analysis_pending) return "Reading the sound…";
    return view.waveform_available ? nullptr : "This sound has no waveform to show.";
}

void render_midi_notes(nk_context* context, const audio_midi_view_t& midi) {
    const auto beats = static_cast<double>(midi.recording.end_frame) / midi.frames_per_beat;
    nk_layout_row_dynamic(context, metrics::row_text, 1);
    nk_labelf(context, NK_TEXT_LEFT, "Above: the file. Below, to record: %zu notes · %.0f beats · %.1f s",
              midi.recording.notes.size(), beats, static_cast<double>(midi.recording.end_frame) / midi.sample_rate);
    render_audio_midi_rolls(context, midi, layout::remaining_content_height(context, {.minimum = 84.0f}));
}

// The steps to a MIDI file and its sound. The notes to record take the waveform's place under them
// while there is no recording, if there is room. True when there is no waveform to show.
auto render_midi_steps(nk_context* context, const audio_slices_view_t& view, audio_ui_window_t& action) -> bool {
    constexpr float minimum_rolls = 150.0f;
    constexpr float minimum_waveform = 220.0f;
    const auto& slicer = view.slicer;
    render_audio_midi_guide(context, view, action);
    const auto left = layout::remaining_content_height(context, {});
    if (!slicer.draft.cuts_recorded_notes()) return !view.has_selected_asset || left < minimum_waveform;
    if (!slicer.midi.recording.notes.empty() && left >= minimum_rolls) render_midi_notes(context, slicer.midi);
    return true;
}

// The place for the notes the sound plays, right above its waveform; none without a file.
auto next_sound_roll(nk_context* context, const audio_slicer_view_t& slicer) -> std::optional<struct nk_rect> {
    constexpr float roll_height = 84.0f;
    if (slicer.notes_of_sound().notes.empty()) return std::nullopt;
    nk_layout_row_dynamic(context, roll_height, 1);
    struct nk_rect bounds{};
    if (nk_widget(&bounds, context) == NK_WIDGET_INVALID || bounds.w <= 1.0f) return std::nullopt;
    return bounds;
}

// The playhead of the shown sound, and the Space key for it.
void update_playhead(const nk_context* context, const audio_slices_view_t& view, audio_ui_window_t& action) {
    state.playhead.follow(view.selected_asset_id, view.playhead ? &*view.playhead : nullptr);
    state.can_play_shown_sound = !(context->current->flags & NK_WINDOW_NO_INPUT) &&
                                 state.selected_resource_id == view.selected_resource_id.value;
    if (std::exchange(state.play_pause_pending, false) && state.can_play_shown_sound) play_or_pause_shown_sound(view, action);
}

} // namespace

void render_audio_waveform_panel(nk_context* context, const audio_slices_view_t& view, audio_ui_window_t& action,
                                 audio_waveform_host_t host, std::span<const waveform_row_view_t> rows) {
    if (host == audio_waveform_host_t::audio_slices && needs_audio_midi_guide(view)) {
        if (render_midi_steps(context, view, action)) return;
    } else state.sounds_before_guided_import.reset();
    if (const auto* missing = missing_waveform_text(view)) {
        const bool fills_panel = host == audio_waveform_host_t::audio_slices;
        nk_layout_row_dynamic(context, fills_panel ? layout::remaining_content_height(context, {.minimum = metrics::control_compact})
                                                   : metrics::control_compact, 1);
        nk_label(context, missing, fills_panel ? NK_TEXT_CENTERED : NK_TEXT_LEFT);
        return;
    }
    if (host == audio_waveform_host_t::audio_slices) update_playhead(context, view, action);
    render_waveform_header(context, view, action, host);
    const auto roll = host == audio_waveform_host_t::audio_slices ? next_sound_roll(context, view.slicer) : std::nullopt;
    nk_layout_row_dynamic(context, waveform_height(context, host), 1);
    struct nk_rect bounds{};
    if (nk_widget(&bounds, context) == NK_WIDGET_INVALID || bounds.h <= 1.0f ||
        bounds.w <= 2.0f * audio_waveform_edge_width + 1.0f) return;
    bounds = render_waveform_edges(context, bounds);
    const bool was_panning = state.waveform_pan_active;
    fit_viewport_to_width(view, static_cast<std::uint32_t>(std::max(1.0f, bounds.w)));
    const audio_waveform_axis_t axis{.left = bounds.x, .viewport = state.waveform_viewport};
    const bool is_cutting = host == audio_waveform_host_t::audio_slices &&
                            audio_cut_editor_t{view, axis, bounds}.update(context, action);
    // Dragging and scrolling work on the notes as on the waveform under them.
    const auto top = roll ? roll->y : bounds.y;
    update_waveform_viewport(context, view, nk_rect(bounds.x, top, bounds.w, bounds.y + bounds.h - top), host, !is_cutting);
    if (host == audio_waveform_host_t::audio_slices && !is_cutting) update_slice_pointer(context, view, action, bounds, was_panning);
    update_offset_pointer_drag(context, view, action, bounds);
    const auto delta = displayed_offset_delta(view);
    const auto shift = static_cast<float>(static_cast<double>(delta) / state.waveform_viewport.frames_per_pixel);
    draw_waveform(context, bounds, view, shift, host, rows);
    // After the waveform, which may just have moved.
    if (roll)
        render_audio_sound_roll(context, view.slicer, nk_rect(bounds.x, roll->y, bounds.w, roll->h),
                                {.left = bounds.x, .viewport = state.waveform_viewport});
    if (host == audio_waveform_host_t::audio_slices)
        render_audio_overview(context, view, action);
    render_waveform_status(context, view, delta, host);
}

void cancel_stale_audio_offset_drag(const audio_slices_view_t& view, audio_ui_window_t& action, bool window_focused) {
    if (state.offset_drag_active &&
        (!offset_pointer_drag_matches(&view) || state.offset_escape_pending ||
         state.offset_cancel_pending || !window_focused)) {
        set_offset_drag_action(&action, WORM_UI_AUDIO_OFFSET_DRAG_CANCEL,
                               state.offset_drag_delta_frames);
        cancel_offset_pointer_drag();
    }
    state.offset_cancel_pending = false;
}

} // namespace wormedit::ui
