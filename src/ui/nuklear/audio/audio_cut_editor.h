#pragma once

#include "wormedit/nuklear_config.h"

namespace wormedit::ui {
struct audio_slices_view_t;
struct audio_ui_window_t;
struct audio_waveform_axis_t;

// Cuts placed by hand on the selected sound's waveform: a double-click adds or removes one, a drag
// moves one. They land on the slicer's grid; Alt places them freely.
struct audio_cut_editor_t {
    const audio_slices_view_t& view;
    const audio_waveform_axis_t& axis;
    struct nk_rect bounds;

    // Whether the pointer is on a cut or places one, so that it neither pans nor plays a slice.
    [[nodiscard]] auto update(nk_context* context, audio_ui_window_t& action) const -> bool;
    // The placed cuts, and dimly where a double-click would cut.
    void draw(nk_context* context, nk_command_buffer* canvas) const;
};

} // namespace wormedit::ui
