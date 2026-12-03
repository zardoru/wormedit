#pragma once
#include "ui/frontend/compose.h"
#include "ui/frontend/preview_audio.h"
#include "ui/nuklear/chrome/dialog.h"
#include <array>
#include <optional>

namespace wormedit::ui {
struct preview_audio_dialog_t {
    bool open{};
    preview_audio_export_action_t draft;
    preview_audio_range_view_t range;
    std::array<char, 1024> filename{};
    double duration{};
    int fade_out_ms{};
    nk_bool replace_existing{};
    chrome::Dialog dialog;
    // From the selected area; a selection overrides the authored preview for one export.
    void begin(const wormedit::ui::compose_view_t& view);
    // From the authored song preview, or its audition default length when point-only.
    void begin_from_preview(const wormedit::ui::compose_view_t& view);
    void start(const wormedit::ui::compose_view_t& view, preview_audio_range_view_t source,
               std::uint64_t begin_row, std::uint64_t end_row);
    void render(nk_context* context, const wormedit::ui::compose_view_t& view, std::optional<wormedit::ui::preview_audio_export_action_t>& export_request);
};
// File > Export chart audio: renders the selected chart as autoplay to WAV, Ogg or MP3.
struct chart_audio_dialog_t {
    bool open{};
    // Set by the menu; the next render reads the chart from the view and opens.
    bool open_requested{};
    chart_audio_export_action_t draft;
    std::array<char, 1024> filename{};
    nk_bool replace_existing{};
    chrome::Dialog dialog;
    void request_open() { open_requested = true; }
    void render(nk_context* context, const wormedit::ui::compose_view_t& view,
                std::optional<chart_audio_export_action_t>& export_request);

  private:
    void begin(const wormedit::ui::compose_view_t& view);
    void render_encoding(nk_context* context, const chart_audio_codecs_view_t& codecs);
    void select_codec(export_audio_codec_t codec);
};
}
