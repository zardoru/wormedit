#include <wormedit/audio/preview_pump.h>

#include <algorithm>
#include "block_plan.h"
#include "frame_range.h"
#include <ranges>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace wormedit::audio {

namespace {

struct preview_key_plan_t {
    operation_state_t<std::monostate> status;
    std::vector<audio_block_key_t> keys;
    std::size_t overlapping_voices{};
    auto operator==(const preview_key_plan_t&) const -> bool = default;
};

auto append_voice_keys(const transport_voice_t& voice, std::uint64_t timeline_frame,
                       std::uint64_t window_end, std::size_t maximum_blocks,
                       preview_key_plan_t& plan) -> bool {
    const auto voice_end = checked_frame_end(voice.timeline_start_frame, voice.frame_count);
    if (!voice_end.has_value()) {
        plan.status = failure_code_t::invalid_request;
        return false;
    }
    const auto overlap_begin = std::max(timeline_frame, voice.timeline_start_frame);
    const auto overlap_end = std::min(window_end, *voice_end);
    if (overlap_begin >= overlap_end) {
        return true;
    }
    ++plan.overlapping_voices;
    const auto source_begin =
        voice.source_start_frame + (overlap_begin - voice.timeline_start_frame);
    const auto source_end = voice.source_start_frame + (overlap_end - voice.timeline_start_frame);
    if (append_block_keys(plan.keys, voice.source, source_begin, source_end, maximum_blocks))
        return true;
    plan.status = failure_code_t::capacity_exceeded;
    return false;
}

auto plan_preview_keys(std::span<const transport_voice_t> voices, std::uint64_t timeline_frame,
                       std::uint64_t window_end, std::size_t maximum_blocks)
    -> preview_key_plan_t {
    preview_key_plan_t plan;
    plan.keys.reserve(maximum_blocks);
    for (const auto& voice : voices) {
        if (!append_voice_keys(voice, timeline_frame, window_end, maximum_blocks, plan)) {
            return plan;
        }
    }
    // Voice slots are reused, so scheduling order is arbitrary. Compressed
    // sources seek in time proportional to the stream position, so decode each
    // source in ascending block order and let its cursor continue forward.
    std::ranges::sort(plan.keys, [](const auto& left, const auto& right) {
        if (left.source.source_identity != right.source.source_identity)
            return left.source.source_identity < right.source.source_identity;
        return left.block_index < right.block_index;
    });
    return plan;
}

auto maximum_cached_plan_blocks(std::size_t maximum_frames, std::size_t maximum_bytes)
    -> std::size_t {
    constexpr auto bytes_per_frame = static_cast<std::size_t>(output_channel_count) * sizeof(float);
    const auto byte_frame_limit = maximum_bytes / bytes_per_frame;
    return std::min(maximum_frames, byte_frame_limit) / maximum_read_frames;
}

auto is_plan_within_cache(const preview_key_plan_t& plan, block_cache_limits_t limits) -> bool {
    const auto global_block_limit =
        maximum_cached_plan_blocks(limits.maximum_frames, limits.maximum_bytes);
    if (plan.keys.size() > global_block_limit) {
        return false;
    }
    const auto asset_block_limit =
        maximum_cached_plan_blocks(limits.maximum_frames_per_asset, limits.maximum_bytes_per_asset);
    if (plan.keys.size() <= asset_block_limit)
        return true;
    std::unordered_map<std::string_view, std::size_t> blocks_by_asset;
    for (const auto& key : plan.keys) {
        auto& blocks = blocks_by_asset[key.source.asset_identity];
        ++blocks;
        if (blocks > asset_block_limit) {
            return false;
        }
    }
    return true;
}

} // namespace

auto pump_preview_blocks(decoded_source_registry_t& sources, transport_t& transport,
                         session_token_t token, std::uint64_t timeline_frame,
                         preview_pump_options_t options) -> preview_pump_effect_t {
    if (options.lookahead_frames == 0 || options.lookahead_frames > maximum_read_frames ||
        options.maximum_voices == 0 || options.maximum_voices > maximum_preview_pump_voices ||
        options.maximum_blocks == 0 || options.maximum_blocks > maximum_preview_pump_blocks) {
        return preview_pump_effect_t{.status = failure_code_t::invalid_request};
    }
    const auto window_end = checked_frame_end(timeline_frame, options.lookahead_frames);
    if (!window_end.has_value())
        return preview_pump_effect_t{.status = failure_code_t::invalid_request};

    auto snapshot = transport.snapshot_voices(token, options.maximum_voices);
    const auto snapshot_status = snapshot ? std::nullopt : std::optional{snapshot.error()};
    if (snapshot_status == failure_code_t::stale_generation)
        return preview_pump_effect_t{.status = failure_code_t::stale_generation};
    if (snapshot_status == failure_code_t::capacity_exceeded) {
        return preview_pump_effect_t{.status = failure_code_t::capacity_exceeded,
                                  .active_voices = options.maximum_voices + 1};
    }

    const auto plan =
        plan_preview_keys(snapshot.value(), timeline_frame, *window_end, options.maximum_blocks);
    if (plan.status.has_failure()) {
        preview_pump_effect_t result{.status = plan.status};
        result.active_voices = snapshot.value().size();
        result.overlapping_voices = plan.overlapping_voices;
        if (plan.status == failure_code_t::capacity_exceeded) {
            result.requested_blocks = options.maximum_blocks + 1U;
        }
        return result;
    }
    if (!is_plan_within_cache(plan, transport.block_cache_limits())) {
        preview_pump_effect_t result{.status = failure_code_t::capacity_exceeded};
        result.active_voices = snapshot.value().size();
        result.overlapping_voices = plan.overlapping_voices;
        result.requested_blocks = plan.keys.size();
        return result;
    }
    preview_pump_effect_t result{.status = std::monostate{}};
    result.active_voices = snapshot.value().size();
    result.overlapping_voices = plan.overlapping_voices;
    return decode_block_plan(sources, transport, token, plan.keys, result);
}

} // namespace wormedit::audio
