#pragma once

#include "ui/frontend/audio_slicer.h"
#include "wormedit/nuklear_config.h"

namespace wormedit::ui {
struct audio_waveform_axis_t;

// The notes of the file as a piano roll and those to record under them, each roll in the row's width.
// Pointing at a note lights up the others it goes with.
void render_audio_midi_rolls(nk_context* context, const audio_midi_view_t& midi, float height);

// The notes the selected sound plays, as far as the waveform's axis shows it: those to record, or all
// of the file's for a whole part. Pointing at a note lights up its chord.
void render_audio_sound_roll(nk_context* context, const audio_slicer_view_t& slicer, struct nk_rect bounds,
                             const audio_waveform_axis_t& axis);

} // namespace wormedit::ui
