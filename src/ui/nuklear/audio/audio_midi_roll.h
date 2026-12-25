#pragma once

#include "ui/frontend/audio_slicer.h"
#include "wormedit/nuklear_config.h"

namespace wormedit::ui {

// The notes to record as a piano roll, all of them in the row's width, and with `shows_file` also
// the notes of the file above them. Pointing at a note lights up the others it goes with.
void render_audio_midi_rolls(nk_context* context, const audio_midi_view_t& midi, float height, bool shows_file);

} // namespace wormedit::ui
