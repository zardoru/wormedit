#pragma once

#include "ui/frontend/audio_slicer.h"
#include "wormedit/nuklear_config.h"

#include <optional>

namespace wormedit::ui {

struct audio_slices_view_t;
struct audio_ui_window_t;
struct audio_waveform_axis_t;

// Height the slicer controls take.
[[nodiscard]] auto audio_slicer_controls_height(nk_context* context, const audio_slicer_view_t& view) -> float;

// Tempo, division, options, the sound's own cuts and the Slice button.
void render_audio_slicer_controls(nk_context* context, const audio_slices_view_t& view, audio_ui_window_t& action);

// Silent and repeated pieces go under the waveform; the dotted proposed cuts go over it.
void draw_audio_slicer_fills(nk_command_buffer* canvas, struct nk_rect bounds, const audio_slicer_view_t& view,
                             const audio_waveform_axis_t& axis);
void draw_audio_slicer_cuts(nk_command_buffer* canvas, struct nk_rect bounds, const audio_slicer_view_t& view,
                            const audio_waveform_axis_t& axis);

// The dim measure and beat lines over the waveform.
void draw_audio_grid(nk_context* context, nk_command_buffer* canvas, struct nk_rect bounds, const audio_slicer_view_t& view,
                     const audio_waveform_axis_t& axis);

// The slice under a source frame: a found piece, or a grid cell while the sound is still being read.
[[nodiscard]] auto audio_slicer_piece_at(const audio_slicer_view_t& view, std::uint64_t frame,
                                         std::uint64_t total_frames) -> std::optional<audio_slicer_piece_t>;

} // namespace wormedit::ui
