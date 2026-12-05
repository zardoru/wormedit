#pragma once
#include "sys/audio/rendered_audio_export.h"
#include <wormedit/audio/audition_resolver.h>
#include <wormedit/audio/source_registry.h>

namespace wormedit::sys {
// The sources, schedule and voice bindings that play a chart as autoplay, exactly as
// playback does (BGM, playable-note keysounds, hitsounds and the song's music).
struct chart_audio_mix_t {
    audio::decoded_source_registry_t sources;
    preview_schedule_t schedule;
    audio::preview_bindings_resolution_t bindings;

    [[nodiscard]] auto prepare(const song_document_t& document, const chart_document_t& chart,
        const timing_index_t& timing, const chart_audio_sources_t& locations)
        -> result_t<void, error_t<failure_code_t>>;
    [[nodiscard]] auto is_silent() const -> bool;

  private:
    auto include_music(const song_document_t& document, const chart_document_t& chart)
        -> result_t<void, error_t<failure_code_t>>;
};
} // namespace wormedit::sys
