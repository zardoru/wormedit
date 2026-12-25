#pragma once

#include "ui/frontend/audio_slicer.h"
#include "wormedit/nuklear_config.h"

namespace wormedit::ui {
struct audio_waveform_axis_t;

// The notes to record as a piano roll, all of them in the row's width, and with `shows_file` also
// the notes of the file above them. Pointing at a note lights up the others it goes with.
void render_audio_midi_rolls(nk_context* context, const audio_midi_view_t& midi, float height, bool shows_file);

// The notes of a file over the sound that plays all of them, as far as the waveform's axis shows it.
// Pointing at a note lights up its chord.
void render_audio_part_roll(nk_context* context, const audio_midi_view_t& midi, struct nk_rect bounds,
                            const audio_waveform_axis_t& axis);

} // namespace wormedit::ui
