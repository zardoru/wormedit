#pragma once

#include "wormedit/nuklear_config.h"

#include <span>

namespace wormedit::ui {
struct audio_slices_view_t;
struct audio_ui_window_t;
struct waveform_row_view_t;

// Where a waveform is shown: the Audio Slices tab, or inside the Metadata page, whose wheel
// scrolls the page and which has no slicer.
enum class audio_waveform_host_t { audio_slices, metadata };

// The selected sound's waveform with its zoom controls, filling the rest of the group. It scrolls
// and zooms like Compose's field. Shift-drag aligns the song audio.
void render_audio_waveform_panel(nk_context* context, const audio_slices_view_t& view, audio_ui_window_t& action,
                                 audio_waveform_host_t host, std::span<const waveform_row_view_t> rows);

// Ends an alignment drag whose sound, chart or window focus is gone. Call before rendering.
void cancel_stale_audio_offset_drag(const audio_slices_view_t& view, audio_ui_window_t& action, bool window_focused);
} // namespace wormedit::ui
