#pragma once

#include "wormedit/nuklear_config.h"

#include <cstdint>

namespace wormedit::ui {
struct audio_cuts_edit_t;
struct audio_slices_view_t;
struct audio_ui_window_t;
struct audio_waveform_axis_t;

// The start of the slices and the cuts placed by hand on the selected sound's waveform. A
// double-click adds or removes a cut, a drag moves one. They land on the slicer's grid; Alt places
// them freely. Dragging the start takes the grid and the cuts along; with Alt it moves alone.
struct audio_cut_editor_t {
    const audio_slices_view_t& view;
    const audio_waveform_axis_t& axis;
    struct nk_rect bounds;

    // The edit that makes the slices begin at `start`, with the placed cuts moved as far.
    [[nodiscard]] static auto with_start(const audio_slices_view_t& view, std::uint64_t start, bool moves_cuts = true)
        -> audio_cuts_edit_t;
    // How far a drag of the start has moved the grid and the cuts.
    [[nodiscard]] auto dragged_pixels(const nk_context* context) const -> float;
    // Whether the pointer is on a cut or places one, so that it neither pans nor plays a slice.
    [[nodiscard]] auto update(nk_context* context, audio_ui_window_t& action) const -> bool;
    // The start, the placed cuts, and dimly where a double-click would cut.
    void draw(nk_context* context, nk_command_buffer* canvas) const;
};

} // namespace wormedit::ui
