#include "sys/audio/tap_clock.h"
#include "sys/audio/tap_timing_runtime.h"

#include <SDL3/SDL_timer.h>

#if defined(WORMEDIT_HAS_AUDIO_DECODER)
#include "sys/audio/chart_preview_state.h"

#include <algorithm>
#include <functional>
#include <iterator>
#include <limits>
#endif

namespace wormedit::sys {

#if defined(WORMEDIT_HAS_AUDIO_DECODER)
namespace {

auto preview_music_frame(const preview_schedule_t& schedule, std::uint64_t frame)
    -> std::optional<std::uint64_t> {
    for (const auto& music : schedule.music_events())
        if (const auto source = preview_music_source_frame_at(music, frame)) return source;
    return std::nullopt;
}

} // namespace

tap_clock_t::tap_clock_t(const song_document_t& document, const runtime::chart_preview_t& preview,
                         const audio::preview_transport_bridge_t& bridge, const sdl_preview_output_t& output)
    : document_(document), preview_(preview), bridge_(bridge), output_(output) {}

void tap_clock_t::build_meter_entries(const chart_document_t& chart, std::vector<meter_entry_t>& entries) {
    entries.clear();
    std::uint64_t begin{};
    std::uint32_t beats = 4;
    for (const auto& measure : chart.measures) {
        if (measure.definition.meter) beats = measure.definition.meter->numerator;
        entries.push_back({.begin_row = begin, .beats_per_measure = beats});
        const auto capacity = measure_capacity_t::from(chart.divisions_per_standard_measure, measure.definition);
        if (!capacity || capacity->row_capacity > UINT64_MAX - begin) break;
        begin += capacity->row_capacity;
    }
}

auto tap_clock_t::meter_at(std::uint64_t source_frame) -> std::uint16_t {
    const auto chart_id = preview_.chart();
    const auto& timing = preview_.compiled.value().timing;
    if (!chart_id || !timing ||
        source_frame > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) return 4;
    const auto* chart = document_.read_chart(*chart_id);
    if (!chart) return 4;
    const auto position = timing->query_position({static_cast<std::int64_t>(source_frame), 44'100});
    if (!position) return 4;
    const auto row = position->value.numerator / static_cast<std::int64_t>(position->value.denominator);
    const meter_cache_key_t key{.document = document_stamp_t::from(document_),
                                .chart = *chart_id, .fingerprint = timing->source_fingerprint};
    const auto& entries = meters_.get_or_build(key, std::bind_front(build_meter_entries, std::cref(*chart)));
    const auto found = std::ranges::upper_bound(entries, row < 0 ? 0 : static_cast<std::uint64_t>(row),
                                                {}, &meter_entry_t::begin_row);
    const auto beats = found == entries.begin() ? 4 : std::prev(found)->beats_per_measure;
    return beats >= 1 && beats <= 32 ? static_cast<std::uint16_t>(beats) : 4;
}
#endif

auto tap_clock_t::read() -> tap_timing_clock_t {
    tap_timing_clock_t clock;
    clock.observed_ns = SDL_GetTicksNS();
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
    // Bracket the audible position with transport reads to reject a torn snapshot.
    const auto token = bridge_.session_token();
    const auto rate = output_.playback_rate();
    const auto keep_pitch = output_.keep_pitch();
    const auto playing = output_.playing();
    const auto frame = output_.timeline_frame();
    clock.observed_ns = SDL_GetTicksNS();
    const auto epoch = token ? token->generation : 0;
    if (epoch_ != epoch) {
        epoch_ = epoch;
        epoch_begin_ns_ = clock.observed_ns;
    }
    clock.chart = preview_.chart().value_or(chart_id_t{}).value;
    clock.revision = preview_.revision();
    clock.asset = preview_.music_asset().value_or(asset_id_t{}).value;
    clock.epoch = epoch_;
    clock.epoch_begin_ns = epoch_begin_ns_;
    clock.playback_rate = rate;
    clock.keep_pitch = keep_pitch;
    clock.playing = playing && output_.playing();
    if (token == bridge_.session_token() && rate == output_.playback_rate() &&
        keep_pitch == output_.keep_pitch() && preview_.compiled.value().schedule) {
        clock.source_frame = preview_music_frame(*preview_.compiled.value().schedule, frame);
        clock.beats_per_measure = meter_at(preview_.source_frame(frame));
    }
#endif
    return clock;
}

} // namespace wormedit::sys
