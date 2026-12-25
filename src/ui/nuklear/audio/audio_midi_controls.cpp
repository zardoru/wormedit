#include "ui/nuklear/audio/audio_midi_controls.h"

#include "common/file_dialog.h"
#include "ui/nuklear/audio/audio_setting_fields.h"
#include "ui/nuklear/chrome/chrome.h"
#include "ui/nuklear/chrome/file_dialog_slot.h"
#include "ui/nuklear/chrome/ui_metrics.h"

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_keyboard.h>

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace wormedit::ui {
namespace {

file_dialog_slot_t open_picker, save_picker;
std::string opened_path, dialog_error;

constexpr SDL_DialogFileFilter midi_filter{"MIDI file", "mid;midi"};

template <file_dialog_slot_t& Picker>
void SDLCALL picked(void* generation, const char* const* paths, int) {
    Picker.complete(reinterpret_cast<std::uintptr_t>(generation), paths && paths[0] ? paths[0] : "",
                    paths ? "" : SDL_GetError(), paths && !paths[0]);
}

void show_open_dialog() {
    if (const auto generation = open_picker.begin())
        platform::show_open_file_dialog(picked<open_picker>, reinterpret_cast<void*>(static_cast<std::uintptr_t>(*generation)),
                                        SDL_GetKeyboardFocus(), &midi_filter, 1, nullptr, false);
}

// Suggests a name beside the open file: "lead.mid" gives "lead-notes.mid".
void show_save_dialog() {
    const auto suggested = opened_path.substr(0, opened_path.find_last_of('.')) + "-notes.mid";
    if (const auto generation = save_picker.begin())
        platform::show_save_file_dialog(picked<save_picker>, reinterpret_cast<void*>(static_cast<std::uintptr_t>(*generation)),
                                        SDL_GetKeyboardFocus(), &midi_filter, 1, suggested.c_str());
}

auto take_path(file_dialog_slot_t& picker) -> std::optional<std::string> {
    auto result = picker.take();
    if (!result) return std::nullopt;
    dialog_error = *result ? std::string{} : result->error().message;
    if (!*result || result->value().canceled || result->value().path.empty()) return std::nullopt;
    return std::move(result->value().path);
}

using order_t = midi_recording_order_t;
constexpr std::array orders{
    setting_choice_t<order_t>{"pitch, length, velocity", order_t::pitch_length_velocity},
    setting_choice_t<order_t>{"pitch, velocity, length", order_t::pitch_velocity_length},
    setting_choice_t<order_t>{"length, pitch, velocity", order_t::length_pitch_velocity},
    setting_choice_t<order_t>{"length, velocity, pitch", order_t::length_velocity_pitch},
    setting_choice_t<order_t>{"velocity, pitch, length", order_t::velocity_pitch_length},
    setting_choice_t<order_t>{"velocity, length, pitch", order_t::velocity_length_pitch},
    setting_choice_t<order_t>{"as first played", order_t::as_played}};

using gap_t = std::optional<rational_t>;
constexpr std::array repeat_gaps{
    setting_choice_t<gap_t>{"share one sound", std::nullopt},
    setting_choice_t<gap_t>{"overlap", rational_t{0, 1}},
    setting_choice_t<gap_t>{"overlap within 1/4 beat", rational_t{1, 4}},
    setting_choice_t<gap_t>{"overlap within 1/2 beat", rational_t{1, 2}},
    setting_choice_t<gap_t>{"overlap within 1 beat", rational_t{1, 1}},
    setting_choice_t<gap_t>{"overlap within 2 beats", rational_t{2, 1}},
    setting_choice_t<gap_t>{"overlap within 4 beats", rational_t{4, 1}}};

constexpr std::array leads{
    setting_choice_t<std::uint32_t>{"starts at once", 0}, setting_choice_t<std::uint32_t>{"starts after 1 beat", 1},
    setting_choice_t<std::uint32_t>{"starts after 2 beats", 2}, setting_choice_t<std::uint32_t>{"starts after 4 beats", 4}};

constexpr std::array tails{
    setting_choice_t<std::uint32_t>{"up to the next beat", 0}, setting_choice_t<std::uint32_t>{"1 beat of silence", 1},
    setting_choice_t<std::uint32_t>{"2 beats of silence", 2}, setting_choice_t<std::uint32_t>{"4 beats of silence", 4},
    setting_choice_t<std::uint32_t>{"8 beats of silence", 8}, setting_choice_t<std::uint32_t>{"16 beats of silence", 16}};

constexpr std::array length_tolerances{
    setting_choice_t<rational_t>{"exactly equal", rational_t{0, 1}},
    setting_choice_t<rational_t>{"equal within 1/16 beat", rational_t{1, 16}},
    setting_choice_t<rational_t>{"equal within 1/8 beat", rational_t{1, 8}},
    setting_choice_t<rational_t>{"equal within 1/4 beat", rational_t{1, 4}},
    setting_choice_t<rational_t>{"equal within 1/2 beat", rational_t{1, 2}},
    setting_choice_t<rational_t>{"equal within 1 beat", rational_t{1, 1}},
    setting_choice_t<rational_t>{"equal within 4 beats", rational_t{4, 1}}};

constexpr std::array velocity_tolerances{
    setting_choice_t<std::uint8_t>{"exactly equal", 0}, setting_choice_t<std::uint8_t>{"equal within 5", 5},
    setting_choice_t<std::uint8_t>{"equal within 10", 10}, setting_choice_t<std::uint8_t>{"equal within 20", 20},
    setting_choice_t<std::uint8_t>{"equal within 40", 40}, setting_choice_t<std::uint8_t>{"any", 127}};

constexpr std::array chord_spreads{
    setting_choice_t<rational_t>{"start at the same time", rational_t{0, 1}},
    setting_choice_t<rational_t>{"start within 1/32 beat", rational_t{1, 32}},
    setting_choice_t<rational_t>{"start within 1/16 beat", rational_t{1, 16}},
    setting_choice_t<rational_t>{"start within 1/8 beat", rational_t{1, 8}},
    setting_choice_t<rational_t>{"start within 1/4 beat", rational_t{1, 4}}};

// Two labels with a field each.
void begin_choice_row(nk_context* context) {
    nk_layout_row_template_begin(context, metrics::control_default);
    for (int field = 0; field < 2; ++field) {
        nk_layout_row_template_push_static(context, 64.0f);
        nk_layout_row_template_push_dynamic(context);
    }
    nk_layout_row_template_end(context);
}

void render_place_in_chart(nk_context* context, const audio_slicer_view_t& view, audio_slicer_settings_t& draft) {
    nk_layout_row_template_begin(context, metrics::control_default);
    nk_layout_row_template_push_static(context, 96.0f);
    nk_layout_row_template_push_static(context, 56.0f);
    nk_layout_row_template_push_static(context, 12.0f);
    nk_layout_row_template_push_dynamic(context);
    nk_layout_row_template_end(context);
    nk_label(context, "From measure", NK_TEXT_LEFT);
    const auto measure_cell = nk_widget_bounds(context);
    edit_setting_text<8>(context, draft.start_measure, nk_filter_decimal);
    if (nuklear::tooltip::hovered(context, measure_cell))
        nuklear::tooltip::text(context, "The measure where the MIDI file starts, numbered as in the chart. Empty: the first.");
    nk_spacing(context, 1);
    const auto& blocked = view.placement.blocked;
    render_setting_checkbox(context, "Place in BGM",
                            blocked.empty() ? "Puts every note of the MIDI file at its place in the chart, in empty BGM columns."
                                            : blocked.c_str(), draft.place_in_chart, blocked.empty());
}

// File dialogs may leave the ending out.
auto with_midi_extension(std::string path) -> std::string {
    const std::string_view name = std::string_view{path}.substr(path.find_last_of("/\\") + 1);
    return name.contains('.') ? path : path + ".mid";
}

} // namespace

auto render_audio_midi_files(nk_context* context, const audio_slicer_view_t& view, audio_slicer_settings_t& draft)
    -> std::optional<audio_slicer_action_t> {
    constexpr std::array<const char*, 2> sounds{"Notes to record", "Whole part"};
    nk_layout_row_dynamic(context, metrics::control_default, 1);
    draft.midi_sound = static_cast<audio_midi_sound_t>(chrome::Segmented{.labels = sounds.data(),
        .count = static_cast<int>(sounds.size()), .selected = std::to_underlying(draft.midi_sound),
        .tooltip = "Notes to record: you record each different note once, and the slices play every note of the file.\n"
                   "Whole part: you have the part as the song plays it, such as a stem. It is cut where a note starts."}.render(context));
    const bool records_notes = draft.midi_sound == audio_midi_sound_t::recorded_notes;
    nk_layout_row_dynamic(context, metrics::control_default, records_notes ? 2 : 1);
    if (chrome::Button{.label = "Choose MIDI…",
            .tooltip = "The notes one instrument plays. All tracks of the file count as that instrument."}.render(context))
        show_open_dialog();
    if (records_notes && chrome::Button{.label = "Save notes to record…",
            .tooltip = "Writes a MIDI file with every different note once, sorted and spaced out. Play it with the instrument and record it.\n"
                       "Choose the settings below first: the recording is cut by them too.",
            .enabled = !view.midi.summary.empty()}.render(context))
        show_save_dialog();
    nk_layout_row_dynamic(context, metrics::row_text, 1);
    const auto* status = !dialog_error.empty() ? dialog_error.c_str()
        : !view.midi.summary.empty() ? view.midi.summary.c_str()
        : records_notes ? "Records each different note once and plays it for all."
                        : "Cuts the sound where a note of the file starts.";
    nk_label(context, status, NK_TEXT_LEFT);
    if (auto path = take_path(open_picker)) {
        opened_path = *path;
        return audio_midi_open_t{std::move(*path)};
    }
    if (auto path = take_path(save_picker)) return audio_midi_save_t{with_midi_extension(std::move(*path))};
    return std::nullopt;
}

void render_audio_chord_setting(nk_context* context, audio_slicer_settings_t& draft) {
    nk_layout_row_template_begin(context, metrics::control_default);
    nk_layout_row_template_push_static(context, 64.0f);
    nk_layout_row_template_push_dynamic(context);
    nk_layout_row_template_end(context);
    render_setting_choice<rational_t>(context, "Chords",
        "Notes that make one cut together, at the first of them. Use more for chords played by hand or strummed.",
        chord_spreads, draft.chord_spread);
}

void render_audio_midi_settings(nk_context* context, const audio_slicer_view_t& view, audio_slicer_settings_t& draft) {
    auto& midi = draft.midi;
    begin_choice_row(context);
    render_setting_choice<std::uint8_t>(context, "Velocity",
        "Notes of one pitch are recorded once when their velocities are equal, or nearly.\n"
        "Fewer sounds, but less of the playing's dynamics.", velocity_tolerances, midi.velocity_tolerance);
    render_setting_choice<rational_t>(context, "Length",
        "Notes of one pitch are recorded once when their lengths are equal, or nearly. The longest is recorded.",
        length_tolerances, midi.length_tolerance);
    begin_choice_row(context);
    render_setting_choice<order_t>(context, "Order",
        "What the notes to record are sorted by, most important first: low before high, long before short, loud before soft.\n"
        "Neighbours that sound alike disturb each other less, for example in a reverb or a portamento.", orders, midi.order);
    render_setting_choice<gap_t>(context, "Repeats",
        "A player stops a sound when its WAV ID plays again. Repeats that come sooner after a note than this get\n"
        "another WAV ID, so that the note's tail is not cut off.", repeat_gaps, midi.repeat_gap);
    begin_choice_row(context);
    render_setting_choice<std::uint32_t>(context, "First",
        "Silence in front of the first note to record, for a DAW that cuts off what sounds at the very start.",
        leads, midi.lead_beats);
    render_setting_choice<std::uint32_t>(context, "Tail",
        "Silence after each recorded note, so that a long release or reverb stays with its note.\n"
        "The next note starts on a beat.", tails, midi.tail_beats);
    render_place_in_chart(context, view, draft);
}

auto audio_midi_settings_height() -> float {
    return static_cast<float>(audio_midi_setting_rows) * metrics::control_default;
}

auto audio_midi_files_height() -> float { return 2.0f * metrics::control_default + metrics::row_text; }

} // namespace wormedit::ui
