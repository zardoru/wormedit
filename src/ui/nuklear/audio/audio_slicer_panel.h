#pragma once

#include "ui/frontend/audio_slicer.h"
#include "wormedit/nuklear_config.h"

#include <optional>
#include <utility>

namespace wormedit::ui {

struct audio_slices_view_t;
struct audio_ui_window_t;
struct audio_waveform_axis_t;

// The slicer's settings, as three groups that each have a panel. Draw them in this order: the button of
// the result waits while a setting in any of them has just changed.
class audio_slicer_form_t {
public:
    [[nodiscard]] static auto from(const audio_slices_view_t& view) -> audio_slicer_form_t;

    // The rows of each group, for panels that need no scroll bar.
    struct heights_t { float source, options, result; };
    [[nodiscard]] auto heights(const nk_context* context) const -> heights_t;
    [[nodiscard]] auto records_notes() const -> bool { return draft_.cuts_recorded_notes(); }

    // Where the cuts come from: the chart, a typed tempo or a MIDI file.
    void render_source(nk_context* context, audio_ui_window_t& action);
    // Which pieces are kept or, for notes to record, which notes are.
    void render_options(nk_context* context);
    // What the button does to the chart, and the button.
    void render_result(nk_context* context, audio_ui_window_t& action);

private:
    explicit audio_slicer_form_t(const audio_slices_view_t& view, audio_slicer_settings_t draft)
        : view_{view}, draft_{std::move(draft)} {}

    const audio_slices_view_t& view_;
    audio_slicer_settings_t draft_;
};

// Two cells: turns the proposed cuts into the sound's own or takes those away again, and lines the
// start up with the first note.
void render_audio_cut_buttons(nk_context* context, const audio_slices_view_t& view, audio_ui_window_t& action);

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
