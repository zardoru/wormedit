#pragma once

#include "wormedit/nuklear_config.h"

namespace wormedit::ui {
struct audio_slices_view_t;
struct audio_ui_window_t;

inline constexpr float audio_overview_height = 48.0f;

void draw_audio_playhead(nk_command_buffer* canvas, struct nk_rect bounds, float x);

// The whole sound in one row, with its playhead, and a frame around the part that the waveform shows.
// Pressing the sound puts the playhead there. The strip below scrolls the waveform: drag the frame by its
// grip, or press beside it.
void render_audio_overview(nk_context* context, const audio_slices_view_t& view, audio_ui_window_t& action);

} // namespace wormedit::ui
