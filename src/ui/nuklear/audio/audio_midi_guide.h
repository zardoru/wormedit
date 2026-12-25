#pragma once

#include "wormedit/nuklear_config.h"

namespace wormedit::ui {
struct audio_slices_view_t;
struct audio_ui_window_t;

// A MIDI file is missing, or the sound that goes with it, so the steps to get both have to be shown.
[[nodiscard]] auto needs_audio_midi_guide(const audio_slices_view_t& view) -> bool;

// What the author needs and does, one numbered step after the other, with the steps that are done
// checked off. Takes the height it needs, at most the rest of the group, and scrolls in that.
void render_audio_midi_guide(nk_context* context, const audio_slices_view_t& view, audio_ui_window_t& action);

} // namespace wormedit::ui
