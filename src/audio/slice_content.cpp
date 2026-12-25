#include <wormedit/audio/slice_content.h>

#include "slice_reading.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <utility>

namespace wormedit::audio {
namespace {

using pcm_t = std::vector<std::int16_t>;

constexpr float silence_peak = 0.001F; // -60 dBFS
constexpr std::size_t frames_per_millisecond = output_sample_rate / 1'000;

auto to_pcm(std::span<const float> samples) -> pcm_t {
    pcm_t pcm(samples.size());
    std::ranges::transform(samples, pcm.begin(), [](float sample) {
        const auto clipped = std::clamp(std::isfinite(sample) ? sample : 0.0F, -1.0F, 1.0F);
        return static_cast<std::int16_t>(std::lrint(clipped * 32767.0F));
    });
    return pcm;
}

auto is_silent(std::span<const float> samples) -> bool {
    return std::ranges::all_of(samples, [](float sample) { return std::abs(sample) <= silence_peak; });
}

// Samples up to the end of the last audible frame.
auto audible_length(std::span<const float> samples) -> std::size_t {
    while (!samples.empty() && is_silent(samples.last(output_channel_count)))
        samples = samples.first(samples.size() - output_channel_count);
    return samples.size();
}

// The first audible frame before `end`, or nothing when all of it is silent.
auto find_first_sound(decoder_t& decoder, std::uint64_t end, const std::stop_token& stop) -> std::optional<std::uint64_t> {
    constexpr std::uint64_t block = output_sample_rate / 4;
    std::vector<float> samples;
    for (std::uint64_t begin = 0; begin < end && !stop.stop_requested(); begin += block) {
        if (!read_slice(decoder, {begin, std::min(begin + block, end)}, samples)) break;
        const auto audible = std::ranges::find_if(samples, [](float sample) { return std::abs(sample) > silence_peak; });
        if (audible != samples.end())
            return begin + static_cast<std::uint64_t>(audible - samples.begin()) / output_channel_count;
    }
    return std::nullopt;
}

// Loudest 4 ms in the span: short enough to see an attack, and the maximum of several of them does
// not dip between the cycles of a low note.
auto loudest_window(std::span<const float> samples) -> double {
    constexpr auto window = 4 * frames_per_millisecond * output_channel_count;
    double loudest{};
    for (std::size_t begin = 0; begin < samples.size(); begin += window) {
        const auto part = samples.subspan(begin, std::min(window, samples.size() - begin));
        double energy{};
        for (const auto sample : part) energy += static_cast<double>(sample) * sample;
        loudest = std::max(loudest, energy / static_cast<double>(part.size()));
    }
    return std::sqrt(loudest);
}

// A sound starts at a cut when the audio right after it is clearly louder than right before.
auto starts_sound(std::span<const float> before, std::span<const float> after) -> bool {
    constexpr auto tail = 24 * frames_per_millisecond * output_channel_count;
    constexpr auto head = 50 * frames_per_millisecond * output_channel_count;
    const auto level_before = loudest_window(before.last(std::min(tail, before.size())));
    const auto level_after = loudest_window(after.first(std::min(head, after.size())));
    return level_after > level_before * 1.25 + 0.002;
}

struct fingerprint_t {
    double energy{};
    int peak{};

    [[nodiscard]] static auto from(const pcm_t& pcm) -> fingerprint_t {
        fingerprint_t result;
        for (const auto sample : pcm) {
            result.energy += static_cast<double>(sample) * sample;
            result.peak = std::max(result.peak, std::abs(static_cast<int>(sample)));
        }
        return result;
    }
    [[nodiscard]] auto is_close_to(const fingerprint_t& other) const -> bool {
        const auto close = [](double left, double right) {
            return std::abs(left - right) <= 0.2 * std::max(left, right);
        };
        return close(energy, other.energy) && close(peak, other.peak);
    }
};

// Compares `left` with `right` delayed by `shift` frames. The grid rounds each cut to a whole
// sample, so two renders of one note can sit a sample apart.
auto differs_little(const pcm_t& left, const pcm_t& right, int shift, double allowed_energy) -> bool {
    constexpr auto channels = static_cast<std::ptrdiff_t>(output_channel_count);
    const auto offset = shift * channels;
    const auto left_size = std::ssize(left);
    const auto right_size = std::ssize(right);
    double difference{};
    for (auto index = std::max<std::ptrdiff_t>(0, -offset);
         index < left_size && index + offset < right_size; ++index) {
        const auto delta = static_cast<double>(left[static_cast<std::size_t>(index)]) -
                           right[static_cast<std::size_t>(index + offset)];
        difference += delta * delta;
        if (difference > allowed_energy) return false;
    }
    return true;
}

// Groups pieces into sounds. Keeps one 16-bit copy of each distinct sound to compare against.
class sound_catalog_t {
  public:
    [[nodiscard]] auto find(const pcm_t& piece) const -> std::optional<std::size_t> {
        const auto print = fingerprint_t::from(piece);
        for (std::size_t index = 0; index < sounds_.size(); ++index)
            if (print.is_close_to(prints_[index]) && is_same(piece, sounds_[index], print.energy)) return index;
        return std::nullopt;
    }
    void add(pcm_t piece) {
        prints_.push_back(fingerprint_t::from(piece));
        sounds_.push_back(std::move(piece));
    }

  private:
    static auto is_same(const pcm_t& piece, const pcm_t& sound, double energy) -> bool {
        constexpr std::size_t length_slack = 2 * output_channel_count;
        const auto longer = std::max(piece.size(), sound.size());
        if (longer - std::min(piece.size(), sound.size()) > length_slack) return false;
        // The difference must be at least 26 dB quieter than the piece itself.
        const auto allowed = energy * 0.0025;
        return std::ranges::any_of(std::array{0, 1, -1}, [&](int shift) {
            return differs_little(piece, sound, shift, allowed);
        });
    }

    std::vector<pcm_t> sounds_;
    std::vector<fingerprint_t> prints_;
};

class content_builder_t {
  public:
    explicit content_builder_t(const slice_content_options_t& options) : options_(options) {}

    void add(audio_slice_range_t cut, std::span<const float> samples) {
        if (options_.skip_silence && is_silent(samples)) {
            finish_piece();
            if (!content_.silences.empty() && content_.silences.back().end_frame == cut.begin_frame)
                content_.silences.back().end_frame = cut.end_frame;
            else content_.silences.push_back(cut);
            return;
        }
        if (options_.trim_tails) {
            samples = samples.first(audible_length(samples));
            cut.end_frame = cut.begin_frame + samples.size() / output_channel_count;
        }
        const bool continues = options_.join_held && !piece_.empty() && !starts_sound(piece_, samples);
        if (!continues) {
            finish_piece();
            range_ = cut;
        }
        range_.end_frame = cut.end_frame;
        piece_.insert(piece_.end(), samples.begin(), samples.end());
    }

    [[nodiscard]] auto finish() -> slice_content_t {
        finish_piece();
        return std::move(content_);
    }

  private:
    void finish_piece() {
        if (piece_.empty()) return;
        auto pcm = options_.reuse_repeats ? to_pcm(piece_) : pcm_t{};
        const auto known = options_.reuse_repeats ? catalog_.find(pcm) : std::nullopt;
        content_.events.push_back({range_, known.value_or(content_.sounds.size()), known.has_value()});
        if (!known) {
            content_.sounds.push_back(range_);
            catalog_.add(std::move(pcm));
        }
        piece_.clear();
    }

    const slice_content_options_t& options_;
    slice_content_t content_;
    sound_catalog_t catalog_;
    audio_slice_range_t range_;
    std::vector<float> piece_;
};

} // namespace

auto slice_content_t::from(decoder_t& decoder, std::span<const audio_slice_range_t> cuts,
                           const slice_content_options_t& options)
    -> result_t<slice_content_t, error_t<failure_code_t>> {
    content_builder_t builder{options};
    std::vector<float> samples;
    for (const auto& cut : cuts) {
        if (options.stop.stop_requested())
            return std::unexpected(error_t<failure_code_t>{failure_code_t::cancelled, "cancelled"});
        if (cut.end_frame <= cut.begin_frame || !read_slice(decoder, cut, samples))
            return std::unexpected(error_t<failure_code_t>{failure_code_t::decode_failed,
                "The sound could not be read to its end."});
        builder.add(cut, samples);
    }
    auto content = builder.finish();
    if (!cuts.empty()) content.first_sound_frame = find_first_sound(decoder, cuts.back().end_frame, options.stop);
    return content;
}

} // namespace wormedit::audio
