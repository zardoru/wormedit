#include "ui/nuklear/audio/audio_midi_roll.h"

#include "ui/field/rect.h"
#include "ui/nuklear/audio/audio_waveform_axis.h"
#include "ui/nuklear/chrome/chrome.h"
#include "ui/nuklear/chrome/color.h"
#include "ui/nuklear/chrome/ui_metrics.h"
#include "ui/nuklear/render/theme.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>

namespace wormedit::ui {
namespace {

// Middle C is C4.
auto pitch_name(std::uint8_t pitch) -> std::string {
    constexpr std::array names{"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    return names[pitch % names.size()] + std::to_string(pitch / static_cast<int>(names.size()) - 1);
}

auto beats_text(double beats) -> std::string {
    std::array<char, 32> text{};
    std::snprintf(text.data(), text.size(), "%.4g %s", beats, beats == 1.0 ? "beat" : "beats");
    return text.data();
}

auto describe_note(const audio_midi_view_t& midi, const audio_midi_view_t::note_t& note) -> std::string {
    const auto length = static_cast<double>(note.end_frame - note.begin_frame) / midi.frames_per_beat;
    const auto& use = midi.uses[note.group];
    auto text = pitch_name(note.pitch) + " · " + beats_text(length) + " · velocity " + std::to_string(note.velocity) +
                "\nRecorded once for " + (use.notes == 1 ? "this one note" : std::to_string(use.notes) + " notes") + " of the file";
    if (use.sounds > 1) text += ", with " + std::to_string(use.sounds) + " sounds so that repeats overlap";
    return text;
}

auto describe_part_note(const audio_midi_view_t& midi, const audio_midi_view_t::note_t& note) -> std::string {
    std::array<char, 96> text{};
    std::snprintf(text.data(), text.size(), " · velocity %u · at %.3f s\nCut %zu of %zu", static_cast<unsigned>(note.velocity),
                  static_cast<double>(note.begin_frame) / midi.sample_rate, note.group + 1, midi.uses.size());
    const auto notes = midi.uses[note.group].notes;
    return pitch_name(note.pitch) + text.data() + (notes == 1 ? "" : ", for " + std::to_string(notes) + " notes");
}

// A note fills the row of its pitch, between the lowest and the highest one there is.
struct roll_layout_t {
    // Shows all of the roll.
    [[nodiscard]] static auto from(const audio_midi_view_t::roll_t& roll, struct nk_rect bounds) -> roll_layout_t {
        return over(roll, bounds, {.left = bounds.x, .viewport = {.frames_per_pixel =
            static_cast<double>(std::max<std::uint64_t>(1, roll.end_frame)) / bounds.w}});
    }
    // Shows what a waveform below it does.
    [[nodiscard]] static auto over(const audio_midi_view_t::roll_t& roll, struct nk_rect bounds,
                                   const audio_waveform_axis_t& axis) -> roll_layout_t {
        constexpr int fewest_rows = 12; // so that one pitch does not fill the roll
        const auto [low, high] = std::ranges::minmax(roll.notes, {}, &audio_midi_view_t::note_t::pitch);
        const int spare = std::max(0, fewest_rows - (high.pitch - low.pitch + 1));
        const int rows = high.pitch - low.pitch + 1 + spare;
        return {.bounds = bounds, .axis = axis,
                .row_height = bounds.h / static_cast<float>(rows), .top_pitch = high.pitch + spare / 2};
    }
    [[nodiscard]] auto rect_of(const audio_midi_view_t::note_t& note) const -> struct nk_rect {
        const auto left = axis.x_of(note.begin_frame);
        const auto y = bounds.y + static_cast<float>(top_pitch - note.pitch) * row_height;
        return nk_rect(left, y, std::max(2.0f, axis.x_of(note.end_frame) - left), std::max(2.0f, row_height - 1.0f));
    }
    struct nk_rect bounds;
    audio_waveform_axis_t axis;
    float row_height{};
    int top_pitch{};
};

// The note under the pointer, or in the same column as the pointer when none is.
auto pointed_note(nk_context* context, const audio_midi_view_t::roll_t& roll, const roll_layout_t& layout)
    -> const audio_midi_view_t::note_t* {
    const auto pointer = context->input.mouse.pos;
    if ((context->current->flags & NK_WINDOW_NO_INPUT) || !nk_input_is_mouse_hovering_rect(&context->input, layout.bounds))
        return nullptr;
    constexpr float reach = 2.0f;
    const audio_midi_view_t::note_t* before{};
    for (const auto& note : roll.notes) {
        const auto rect = layout.rect_of(note);
        if (rect.x > pointer.x + reach) break;
        const bool is_in_row = pointer.y >= rect.y - reach && pointer.y <= rect.y + rect.h + reach;
        if (is_in_row && pointer.x <= rect.x + rect.w + reach) return &note;
        before = &note;
    }
    return before;
}

void draw_beats(nk_command_buffer* canvas, double frames_per_beat, const audio_midi_view_t::roll_t& roll,
                const roll_layout_t& layout) {
    constexpr double minimum_line_pixels = 8.0;
    auto spacing = frames_per_beat;
    if (spacing <= 0.0) return;
    while (spacing / layout.axis.viewport.frames_per_pixel < minimum_line_pixels) spacing *= 4;
    // The first note to record is on a beat, also when it starts late by the offset.
    const auto phase = std::fmod(static_cast<double>(roll.notes.front().begin_frame), spacing);
    const auto color = chrome::with_alpha(theme::ui(theme::UiColor::text_muted), 60);
    for (auto frame = phase; frame < static_cast<double>(roll.end_frame); frame += spacing) {
        const auto x = layout.axis.x_of(static_cast<std::uint64_t>(frame));
        nk_stroke_line(canvas, x, layout.bounds.y, x, layout.bounds.y + layout.bounds.h, 1.0f, color);
    }
}

void draw_background(nk_command_buffer* canvas, const roll_layout_t& layout) {
    nk_fill_rect(canvas, layout.bounds, 2.0f, theme::ui(theme::UiColor::waveform_background));
}

void draw_notes(nk_command_buffer* canvas, const audio_midi_view_t::roll_t& roll, const roll_layout_t& layout,
                const audio_midi_view_t::note_t* pointed) {
    for (const auto& note : roll.notes) {
        const auto loudness = static_cast<nk_byte>(90 + note.velocity * 165 / 127);
        const bool is_lit = pointed && note.group == pointed->group;
        const auto rect = layout.rect_of(note);
        if (rect.x > layout.bounds.x + layout.bounds.w) break;
        if (rect.x + rect.w < layout.bounds.x) continue;
        nk_fill_rect(canvas, rect, 1.0f, is_lit ? theme::ui(theme::UiColor::waveform_playhead)
            : chrome::with_alpha(theme::ui(theme::UiColor::waveform_peak), loudness));
    }
}

void draw_roll(nk_command_buffer* canvas, double frames_per_beat, const audio_midi_view_t::roll_t& roll,
               const roll_layout_t& layout, const audio_midi_view_t::note_t* pointed) {
    draw_background(canvas, layout);
    draw_beats(canvas, frames_per_beat, roll, layout);
    draw_notes(canvas, roll, layout, pointed);
}

auto next_roll(nk_context* context, const audio_midi_view_t::roll_t& roll, float height) -> std::optional<roll_layout_t> {
    nk_layout_row_dynamic(context, height, 1);
    struct nk_rect bounds{};
    if (nk_widget(&bounds, context) == NK_WIDGET_INVALID || roll.notes.empty() || bounds.w <= 1.0f) return std::nullopt;
    return roll_layout_t::from(roll, bounds);
}

} // namespace

void render_audio_midi_rolls(nk_context* context, const audio_midi_view_t& midi, float height) {
    const auto roll_height = (height - context->style.window.spacing.y) * 0.5f;
    const auto file = next_roll(context, midi.file, roll_height);
    const auto recording = next_roll(context, midi.recording, roll_height);
    const auto* pointed = file ? pointed_note(context, midi.file, *file) : nullptr;
    if (!pointed && recording) pointed = pointed_note(context, midi.recording, *recording);
    auto* canvas = nk_window_get_canvas(context);
    if (file) draw_roll(canvas, midi.frames_per_beat, midi.file, *file, pointed);
    if (recording) draw_roll(canvas, midi.frames_per_beat, midi.recording, *recording, pointed);
    if (pointed) nuklear::tooltip::text(context, describe_note(midi, *pointed).c_str());
}

void render_audio_sound_roll(nk_context* context, const audio_slicer_view_t& slicer, struct nk_rect bounds,
                             const audio_waveform_axis_t& axis) {
    const auto& midi = slicer.midi;
    const auto& roll = slicer.notes_of_sound();
    if (roll.notes.empty() || axis.viewport.frames_per_pixel <= 0) return;
    const auto layout = roll_layout_t::over(roll, bounds, axis);
    const auto* pointed = pointed_note(context, roll, layout);
    auto* canvas = nk_window_get_canvas(context);
    const auto parent_clip = canvas->clip;
    const auto visible = rect_intersection({bounds.x, bounds.y, bounds.w, bounds.h},
                                           {parent_clip.x, parent_clip.y, parent_clip.w, parent_clip.h});
    nk_push_scissor(canvas, nk_rect(visible.x, visible.y, visible.w, visible.h));
    draw_background(canvas, layout);
    draw_notes(canvas, roll, layout, pointed);
    nk_push_scissor(canvas, parent_clip);
    if (pointed)
        nuklear::tooltip::text(context, (slicer.draft.cuts_whole_part() ? describe_part_note(midi, *pointed)
                                                                        : describe_note(midi, *pointed)).c_str());
}

} // namespace wormedit::ui
