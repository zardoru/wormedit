#pragma once
#include <wormedit/core/export_audio.h>
#include <array>
#include <cmath>
#include <optional>
#include <cstdint>
#include <string>

namespace wormedit::ui {
struct preview_audio_range_view_t {
    bool available{};
    double begin_seconds{}, end_seconds{};
    [[nodiscard]] static auto from(double begin, double end) -> preview_audio_range_view_t {
        return {.available = std::isfinite(begin) && std::isfinite(end) && begin >= 0 && end > begin,
                .begin_seconds = begin, .end_seconds = end};
    }
};
struct preview_audio_export_action_t {
    std::uint64_t project{}, chart{}, revision{}, begin_row{}, end_row{};
    std::string filename{"preview.ogg"};
    double duration_seconds{};
    std::uint32_t fade_out_ms{};
    float quality{0.4F};
    bool replace_existing{};
};
// Which encoders this build offers for rendered chart audio.
struct chart_audio_codecs_view_t {
    std::array<bool, export_audio_codecs.size()> available{};
    [[nodiscard]] auto is_available(export_audio_codec_t codec) const -> bool {
        return available[static_cast<std::size_t>(codec)];
    }
};
// Renders the whole selected chart as autoplay to one audio file.
struct chart_audio_export_action_t {
    std::uint64_t project{}, chart{}, revision{};
    // Absolute, or relative to the project folder.
    std::string filename;
    wormedit::export_audio_settings_t encoding{.codec = wormedit::export_audio_codec_t::wav};
    bool replace_existing{};
};
// The rendered-audio exports the UI requested this frame.
struct audio_export_request_t {
    std::optional<preview_audio_export_action_t> preview;
    std::optional<chart_audio_export_action_t> chart;
};
}
