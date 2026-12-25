#pragma once

#include <wormedit/core/vocabulary.h>

namespace wormedit::ui {
struct audio_slices_view_t;
struct audio_ui_window_t;

// Opens a sound of the tab's catalog; false when it is not there or the frame already has a request.
auto select_sound(const audio_slices_view_t& view, resource_id_t resource, audio_ui_window_t& action) -> bool;
void audition_sound(const audio_slices_view_t& view, resource_id_t resource, audio_ui_window_t& action);
// These play the sound on the waveform from its playhead.
void play_shown_sound(const audio_slices_view_t& view, audio_ui_window_t& action);
void pause_shown_sound(audio_ui_window_t& action);
void play_or_pause_shown_sound(const audio_slices_view_t& view, audio_ui_window_t& action);
} // namespace wormedit::ui
