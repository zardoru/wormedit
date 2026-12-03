#if defined(WORMEDIT_HAS_AUDIO_DECODER)
#include "sys/audio/chart_audio_mix.h"
#include "sys/audio/audio_source_registration.h"
#include <wormedit/audio/hitsound_resolver.h>

namespace wormedit::sys {
auto chart_audio_mix_t::include_music(const song_document_t& document, const chart_document_t& chart)
    -> result_t<void, error_t<failure_code_t>> {
    const auto selected = audio::preview_music_selection_t::from(document, chart);
    if (!selected.ok()) return std::unexpected(error_t<failure_code_t>{failure_code_t::invalid_request, selected.diagnostics.front().message});
    if (!selected.value) return {};
    const auto source = sources.open_source_binding(selected.value->asset);
    if (!source) return std::unexpected(source.error());
    bindings.append_music(selected.value->resource, *source, schedule);
    return {};
}

auto chart_audio_mix_t::prepare(const song_document_t& document, const chart_document_t& chart,
    const timing_index_t& timing, const chart_audio_sources_t& locations)
    -> result_t<void, error_t<failure_code_t>> {
    (void)register_audition_sources(document, locations.asset_base, 1, sources);
    auto built = preview_schedule_t::from(chart, timing,
        {.sample_rate = audio::output_sample_rate, .include_metronome = false});
    if (!built.value) return std::unexpected(error_t<failure_code_t>{failure_code_t::invalid_request, "The chart's audio schedule is invalid."});
    schedule = std::move(*built.value);
    audio::hitsound_resolver_t hitsounds;
    hitsounds.environment = {.map_directory = locations.asset_base, .skin_directory = locations.skin_directory,
        .bundle_directory = locations.bundle_directory};
    const auto extras = hitsounds.bindings(document, chart, sources, 1);
    auto resolved = audio::preview_bindings_resolution_t::from(document, chart.id, schedule,
        sources.bindings(), {.hitsounds = extras});
    if (!resolved.diagnostics.empty())
        return std::unexpected(error_t<failure_code_t>{failure_code_t::invalid_request, resolved.diagnostics.front().message});
    bindings = std::move(resolved.value);
    return include_music(document, chart);
}

auto chart_audio_mix_t::is_silent() const -> bool { return bindings.bindings.empty(); }
} // namespace wormedit::sys
#endif
