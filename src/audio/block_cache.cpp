#include <wormedit/audio/block_cache.h>

#include <algorithm>
#include <limits>
#include <utility>

namespace wormedit::audio {
auto block_decode_result_t::from(operation_state_t<block_decode_phase_t> status, std::size_t frames,
                                 operation_state_t<read_phase_t> decoder_status) -> block_decode_result_t {
    return {.status = status, .frames = frames, .decoder_status = decoder_status};
}

decoded_block_cache_t::decoded_block_cache_t(block_cache_limits_t limits) : limits_(limits) {}

auto decoded_block_cache_t::find_entry(const audio_source_identity_t& source,
                                       std::uint64_t block_index) -> entry_iterator_t {
    return std::ranges::find_if(most_recent_first_, [&](const auto& entry) {
        return entry->key.block_index == block_index && entry->key.source == source;
    });
}

auto decoded_block_cache_t::pin_block(const audio_block_key_t& key)
    -> std::shared_ptr<const decoded_audio_block_t> {
    std::shared_ptr<const decoded_audio_block_t> block;
    static_cast<void>(with_locked_block(key.source, key.block_index, [&](const decoded_audio_block_t&) {
        block = most_recent_first_.front();
    }));
    return block;
}

auto decoded_block_cache_t::find(const audio_block_key_t& key)
    -> std::optional<decoded_audio_block_t> {
    const auto block = pin_block(key);
    if (!block) return std::nullopt;
    return *block;
}

auto decoded_block_cache_t::cached_frame_count(const audio_block_key_t& key)
    -> std::optional<std::size_t> {
    std::scoped_lock lock(mutex_);
    const auto found = find_entry(key.source, key.block_index);
    if (found == most_recent_first_.end()) {
        ++stats_.misses;
        return std::nullopt;
    }
    ++stats_.hits;
    const auto frame_count = (*found)->frame_count;
    most_recent_first_.splice(most_recent_first_.begin(), most_recent_first_, found);
    return frame_count;
}

auto decoded_block_cache_t::has_block(const audio_block_key_t& key) -> bool {
    return cached_frame_count(key).has_value();
}

// The public operations borrow the key only for the synchronous decode or store.
class decoded_block_cache_t::admitted_key_t {
  public:
    static auto from(const audio_block_key_t& key) -> std::optional<admitted_key_t> {
        if (!key.source.is_valid()) return std::nullopt;
        return admitted_key_t{key};
    }
    auto key() const -> const audio_block_key_t& { return key_; }

  private:
    explicit admitted_key_t(const audio_block_key_t& key) : key_(key) {}
    const audio_block_key_t& key_;
};

auto decoded_block_cache_t::store(const audio_block_key_t& key, std::size_t frame_count,
                                  std::span<const float> interleaved_stereo)
    -> result_t<void, failure_code_t> {
    const auto admitted = admitted_key_t::from(key);
    if (admitted) return store(*admitted, frame_count, interleaved_stereo);
    std::scoped_lock lock(mutex_);
    ++stats_.rejected_stores;
    return std::unexpected(failure_code_t::invalid_request);
}

auto decoded_block_cache_t::store(const admitted_key_t& admitted, std::size_t frame_count,
                                  std::span<const float> interleaved_stereo)
    -> result_t<void, failure_code_t> {
    const auto& key = admitted.key();
    if (frame_count == 0 ||
        frame_count > maximum_read_frames ||
        interleaved_stereo.size() != frame_count * output_channel_count) {
        std::scoped_lock lock(mutex_);
        ++stats_.rejected_stores;
        return std::unexpected(failure_code_t::invalid_data);
    }
    const auto required_bytes = interleaved_stereo.size_bytes();
    if (frame_count > limits_.maximum_frames || required_bytes > limits_.maximum_bytes ||
        frame_count > limits_.maximum_frames_per_asset ||
        required_bytes > limits_.maximum_bytes_per_asset) {
        std::scoped_lock lock(mutex_);
        ++stats_.rejected_stores;
        return std::unexpected(failure_code_t::capacity_exceeded);
    }

    entry_list_t replacement;
    replacement.push_front(std::make_shared<const decoded_audio_block_t>(decoded_audio_block_t{
        .key = key,
        .frame_count = frame_count,
        .interleaved_stereo = {interleaved_stereo.begin(), interleaved_stereo.end()},
    }));
    entry_list_t retired;
    std::scoped_lock lock(mutex_);
    if (const auto existing = find_entry(key.source, key.block_index); existing != most_recent_first_.end()) {
        retire(existing, retired, false);
    }

    while (true) {
        const auto [asset_frames, asset_bytes] = asset_usage(key.source.asset_identity);
        const auto asset_over_capacity =
            asset_frames > limits_.maximum_frames_per_asset - frame_count ||
            asset_bytes > limits_.maximum_bytes_per_asset - required_bytes;
        const auto global_over_capacity =
            stats_.cached_frames > limits_.maximum_frames - frame_count ||
            stats_.cached_bytes > limits_.maximum_bytes - required_bytes;
        if (!asset_over_capacity && !global_over_capacity) {
            break;
        }

        auto victim = most_recent_first_.end();
        if (asset_over_capacity) {
            for (auto entry = most_recent_first_.rbegin(); entry != most_recent_first_.rend();
                 ++entry) {
                if ((*entry)->key.source.asset_identity == key.source.asset_identity) {
                    victim = std::prev(entry.base());
                    break;
                }
            }
        } else if (!most_recent_first_.empty()) {
            victim = std::prev(most_recent_first_.end());
        }
        if (victim == most_recent_first_.end()) {
            ++stats_.rejected_stores;
            return std::unexpected(failure_code_t::capacity_exceeded);
        }
        retire(victim, retired, true);
    }

    most_recent_first_.splice(most_recent_first_.begin(), replacement);
    ++mutation_revision_;
    ++stats_.entries;
    stats_.cached_frames += frame_count;
    stats_.cached_bytes += required_bytes;
    return {};
}

auto decoded_block_cache_t::asset_usage(std::string_view asset_identity) const
    -> std::pair<std::size_t, std::size_t> {
    std::pair<std::size_t, std::size_t> usage{};
    for (const auto& entry : most_recent_first_) {
        if (entry->key.source.asset_identity == asset_identity) {
            usage.first += entry->frame_count;
            usage.second += entry->interleaved_stereo.size() * sizeof(float);
        }
    }
    return usage;
}

void decoded_block_cache_t::retire(entry_iterator_t entry, entry_list_t& retired, bool eviction) {
    ++mutation_revision_;
    stats_.cached_frames -= (*entry)->frame_count;
    stats_.cached_bytes -= (*entry)->interleaved_stereo.size() * sizeof(float);
    --stats_.entries;
    if (eviction) {
        ++stats_.evictions;
    }
    retired.splice(retired.end(), most_recent_first_, entry);
}

void decoded_block_cache_t::clear() {
    entry_list_t retired;
    std::scoped_lock lock(mutex_);
    if (!most_recent_first_.empty()) ++mutation_revision_;
    retired.splice(retired.end(), most_recent_first_);
    stats_.entries = 0;
    stats_.cached_frames = 0;
    stats_.cached_bytes = 0;
}

void decoded_block_cache_t::clear_source(const audio_source_identity_t& source) {
    entry_list_t retired;
    std::scoped_lock lock(mutex_);
    for (auto entry = most_recent_first_.begin(); entry != most_recent_first_.end();) {
        if ((*entry)->key.source == source) {
            const auto removed = entry++;
            retire(removed, retired, false);
        } else {
            ++entry;
        }
    }
}

auto decoded_block_cache_t::limits() const noexcept -> block_cache_limits_t {
    return limits_;
}

auto decoded_block_cache_t::mutation_revision() const -> std::uint64_t {
    std::scoped_lock lock(mutex_);
    return mutation_revision_;
}

auto decoded_block_cache_t::stats() const -> block_cache_stats_t {
    std::scoped_lock lock(mutex_);
    return stats_;
}

auto decode_session_t::start() -> std::optional<session_token_t> {
    std::scoped_lock lock(mutex_);
    if (generation_ == std::numeric_limits<std::uint64_t>::max()) {
        active_ = false;
        current_generation_.store(0, std::memory_order_release);
        return std::nullopt;
    }
    ++generation_;
    active_ = true;
    current_generation_.store(generation_, std::memory_order_release);
    return session_token_t{generation_};
}

void decode_session_t::stop() noexcept {
    std::scoped_lock lock(mutex_);
    if (!active_) return;
    active_ = false;
    current_generation_.store(0, std::memory_order_release);
    if (generation_ != std::numeric_limits<std::uint64_t>::max()) {
        ++generation_;
    }
}

auto decode_session_t::is_current(session_token_t token) const noexcept -> bool {
    return token.generation != 0
        && token.generation == current_generation_.load(std::memory_order_acquire);
}

auto decoded_block_cache_t::decode_block(decoder_t& decoder, const audio_block_key_t& key,
                                         std::optional<block_decode_session_t> session) -> block_decode_result_t {
    const auto admitted = admitted_key_t::from(key);
    if (!admitted) {
        return block_decode_result_t::from(wormedit::failure_code_t::invalid_request);
    }

    if (const auto frame_count = cached_frame_count(admitted->key()); frame_count.has_value()) {
        return block_decode_result_t::from(block_decode_phase_t::cache_hit, *frame_count,
                                           read_phase_t::success);
    }

    const auto stream_info = decoder.info();
    if (!stream_info.has_value()) {
        return block_decode_result_t::from(wormedit::failure_code_t::unavailable);
    }
    if (key.block_index > std::numeric_limits<std::uint64_t>::max() / maximum_read_frames) {
        return block_decode_result_t::from(wormedit::failure_code_t::not_found);
    }
    const auto start_frame = key.block_index * maximum_read_frames;
    if (start_frame >= stream_info->output_frame_count) {
        return block_decode_result_t::from(wormedit::failure_code_t::not_found, 0,
                                           read_phase_t::end_of_stream);
    }
    const auto remaining_frames = stream_info->output_frame_count - start_frame;
    const auto requested_frames =
        static_cast<std::size_t>(std::min<std::uint64_t>(remaining_frames, maximum_read_frames));
    std::vector<float> block(maximum_read_frames * output_channel_count);
    const auto read = decoder.read_at(start_frame, block, requested_frames);
    if (read.status == wormedit::failure_code_t::seek_failed) {
        return block_decode_result_t::from(wormedit::failure_code_t::seek_failed, 0, read.status);
    }
    if (read.status == wormedit::failure_code_t::decode_failed || read.status == wormedit::failure_code_t::not_started ||
        read.status == wormedit::failure_code_t::capacity_exceeded ||
        read.status == wormedit::failure_code_t::invalid_request) {
        return block_decode_result_t::from(wormedit::failure_code_t::decode_failed, read.frames_read,
                                           read.status);
    }
    if (read.frames_read == 0) {
        return block_decode_result_t::from(wormedit::failure_code_t::not_found, 0, read.status);
    }
    if (session && !session->session.is_current(session->token))
        return block_decode_result_t::from(failure_code_t::stale_generation, read.frames_read, read.status);

    const auto sample_count = read.frames_read * output_channel_count;
    const auto stored =
        store(*admitted, read.frames_read, std::span<const float>(block.data(), sample_count));
    if (!stored) {
        return block_decode_result_t::from(wormedit::failure_code_t::allocation_failed,
                                           read.frames_read, read.status);
    }
    return block_decode_result_t::from(block_decode_phase_t::decoded, read.frames_read, read.status);
}

} // namespace wormedit::audio
