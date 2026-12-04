#pragma once

#include <wormedit/audio/source_registry.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace wormedit::audio {

// Append a nonempty half-open source-frame range. Each cache key is added
// once, and the caller rejects the whole plan if any range exceeds its budget.
[[nodiscard]] inline auto append_block_keys(std::vector<audio_block_key_t>& plan,
                                            const audio_source_identity_t& source,
                                            std::uint64_t begin, std::uint64_t end,
                                            std::size_t maximum_blocks) -> bool {
    const auto last_block = (end - 1) / maximum_read_frames;
    for (auto block = begin / maximum_read_frames; block <= last_block; ++block) {
        if (std::ranges::any_of(plan, [&](const auto& key) {
                return key.block_index == block && key.source == source;
            })) {
            continue;
        }
        if (plan.size() >= maximum_blocks) return false;
        plan.push_back({source, block});
    }
    return true;
}

[[nodiscard]] inline auto block_plan_failure(operation_state_t<block_decode_phase_t> status)
    -> failure_code_t {
    if (status == failure_code_t::stale_generation)
        return failure_code_t::stale_generation;
    if (status == failure_code_t::invalid_request || status == failure_code_t::unavailable)
        return failure_code_t::unavailable;
    return failure_code_t::decode_failed;
}

// Caller supplies its success phase and any planning telemetry. Both pumps
// stop at the first failed key and retain the counts for earlier successful work.
template <class effect_t>
[[nodiscard]] auto decode_block_plan(decoded_source_registry_t& sources, transport_t& transport,
                                     session_token_t token, std::span<const audio_block_key_t> keys,
                                     effect_t effect) -> effect_t {
    effect.requested_blocks = keys.size();
    for (const auto& key : keys) {
        const auto decoded = sources.decode_source_block(transport, token, key);
        if (decoded.status == block_decode_phase_t::decoded) {
            ++effect.decoded_blocks;
        } else if (decoded.status == block_decode_phase_t::cache_hit) {
            ++effect.cached_blocks;
        } else {
            effect.status = block_plan_failure(decoded.status);
            effect.failure = decoded;
            break;
        }
    }
    return effect;
}

} // namespace wormedit::audio
