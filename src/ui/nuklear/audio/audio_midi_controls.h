#pragma once

#include "ui/frontend/audio_slicer.h"
#include "wormedit/nuklear_config.h"

#include <optional>

namespace wormedit::ui {

// What the selected sound is to the MIDI file, then the buttons that choose the file and save its notes
// to record, with the open file under them.
// Returns the file the user picked in either dialog, once.
[[nodiscard]] auto render_audio_midi_files(nk_context* context, const audio_slicer_view_t& view,
                                           audio_slicer_settings_t& draft)
    -> std::optional<audio_slicer_action_t>;
// The height of the same rows, without the spacing between them.
[[nodiscard]] auto audio_midi_files_height() -> float;
inline constexpr int audio_midi_file_rows = 3;

// One row: which notes of a whole part make one cut.
void render_audio_chord_setting(nk_context* context, audio_slicer_settings_t& draft);

// Which notes to record and how, and where the phrase goes in the chart.
void render_audio_midi_settings(nk_context* context, const audio_slicer_view_t& view, audio_slicer_settings_t& draft);
[[nodiscard]] auto audio_midi_settings_height() -> float;
inline constexpr int audio_midi_setting_rows = 4;

} // namespace wormedit::ui
