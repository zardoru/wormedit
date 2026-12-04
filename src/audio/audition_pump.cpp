#include <wormedit/audio/audition_pump.h>

#include "block_plan.h"
#include "frame_range.h"

namespace wormedit::audio {

namespace {

auto is_valid_options(std::span<const audition_clip_t> clips, audition_pump_options_t options)
    -> bool {
    return !clips.empty() && clips.size() <= maximum_audition_pump_clips &&
           options.lookahead_frames != 0 && options.lookahead_frames <= maximum_read_frames &&
           options.maximum_blocks != 0 && options.maximum_blocks <= maximum_audition_pump_blocks;
}

struct audition_key_plan_t {
    std::vector<audio_block_key_t> keys;
    bool active{};
    auto operator==(const audition_key_plan_t&) const -> bool = default;
};

auto append_clip_keys(const audition_clip_t& clip, std::uint64_t timeline_frame,
                      std::uint64_t window_end, std::size_t maximum_blocks,
                      audition_key_plan_t& plan) -> bool {
    if (timeline_frame >= clip.frame_count) {
        return true;
    }
    plan.active = true;
    const auto clip_window_end = std::min<std::uint64_t>(window_end, clip.frame_count);
    const auto source_begin = clip.source_start_frame + timeline_frame;
    const auto source_end = clip.source_start_frame + clip_window_end;
    return append_block_keys(plan.keys, clip.source, source_begin, source_end, maximum_blocks);
}

auto plan_audition_keys(std::span<const audition_clip_t> clips, std::uint64_t timeline_frame,
                        std::uint64_t window_end, std::size_t maximum_blocks)
    -> result_t<audition_key_plan_t, failure_code_t> {
    audition_key_plan_t plan;
    plan.keys.reserve(maximum_blocks);
    // Keep clip order so failure in a layered one-shot is reported in the
    // same order as the caller supplied its clips.
    for (const auto& clip : clips) {
        if (!clip.is_valid()) {
            return std::unexpected(failure_code_t::invalid_request);
        }
        if (!append_clip_keys(clip, timeline_frame, window_end, maximum_blocks, plan)) {
            return std::unexpected(failure_code_t::capacity_exceeded);
        }
    }
    return plan;
}

} // namespace

auto prime_resident_audition_blocks(transport_t& transport, session_token_t token,
                                    std::span<const audition_clip_t> clips)
    -> std::optional<audition_pump_effect_t> {
    const audition_pump_options_t options;
    if (!is_valid_options(clips, options))
        return std::nullopt;
    const auto plan =
        plan_audition_keys(clips, 0, options.lookahead_frames, options.maximum_blocks);
    if (!plan)
        return std::nullopt;
    audition_pump_effect_t result{.status = audition_pump_phase_t::ready,
                                  .requested_blocks = plan->keys.size()};
    for (const auto& key : plan->keys) {
        const auto hit = transport.resident_block_hit(token, key);
        if (!hit || hit->status != block_decode_phase_t::cache_hit)
            return std::nullopt;
        ++result.cached_blocks;
    }
    return result;
}

auto pump_audition_blocks(decoded_source_registry_t& sources, transport_t& transport,
                          session_token_t token, std::span<const audition_clip_t> clips,
                          std::uint64_t timeline_frame, audition_pump_options_t options)
    -> audition_pump_effect_t {
    if (!transport.is_current(token)) {
        return audition_pump_effect_t{.status = failure_code_t::stale_generation};
    }
    if (!is_valid_options(clips, options)) {
        return audition_pump_effect_t{.status = failure_code_t::invalid_request};
    }
    const auto window_end = checked_frame_end(timeline_frame, options.lookahead_frames);
    if (!window_end.has_value()) {
        return audition_pump_effect_t{.status = failure_code_t::invalid_request};
    }
    const auto plan =
        plan_audition_keys(clips, timeline_frame, *window_end, options.maximum_blocks);
    if (!plan) {
        audition_pump_effect_t result{.status = plan.error()};
        if (plan.error() == failure_code_t::capacity_exceeded) {
            result.requested_blocks = options.maximum_blocks + 1U;
        }
        return result;
    }
    if (!plan->active) {
        return audition_pump_effect_t{.status = audition_pump_phase_t::complete};
    }
    return decode_block_plan(sources, transport, token, plan->keys,
                             audition_pump_effect_t{.status = audition_pump_phase_t::ready});
}

} // namespace wormedit::audio
