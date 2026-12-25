#include <wormedit/audio/slice_content.h>

#include "slice_reading.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <ranges>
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

// The frame of the first audible sample; there must be one.
auto first_audible_frame(std::span<const float> samples) -> std::size_t {
    const auto audible = std::ranges::find_if(samples, [](float sample) { return std::abs(sample) > silence_peak; });
    return static_cast<std::size_t>(audible - samples.begin()) / output_channel_count;
}

// The first audible frame before `end`, or nothing when all of it is silent.
auto find_first_sound(decoder_t& decoder, std::uint64_t end, const std::stop_token& stop) -> std::optional<std::uint64_t> {
    constexpr std::uint64_t block = output_sample_rate / 4;
    std::vector<float> samples;
    for (std::uint64_t begin = 0; begin < end && !stop.stop_requested(); begin += block) {
        if (!read_slice(decoder, {begin, std::min(begin + block, end)}, samples)) break;
        if (!is_silent(samples)) return begin + first_audible_frame(samples);
    }
    return std::nullopt;
}

// Levels of one stretch in steps of `window` frames: of the waveform, and of its slope, where a
// struck note stands out from a swell that is as loud.
struct level_curve_t {
    static constexpr std::size_t window = 5 * frames_per_millisecond;

    [[nodiscard]] static auto from(std::span<const float> samples, bool uses_slope) -> level_curve_t {
        level_curve_t curve;
        const auto frames = samples.size() / output_channel_count;
        for (std::size_t begin = 0; begin < frames; begin += window) {
            double energy{};
            for (auto index = begin * output_channel_count; index < std::min(begin + window, frames) * output_channel_count; ++index) {
                const auto before = uses_slope && index >= output_channel_count ? samples[index - output_channel_count] : 0.0F;
                const auto value = static_cast<double>(samples[index]) - before;
                energy += value * value;
            }
            curve.levels.push_back(std::sqrt(energy / static_cast<double>(window * output_channel_count)));
        }
        return curve;
    }
    // The first window twice as loud as the 20 ms before the previous one, and not just a faint noise.
    // The strike lies in it or in the previous one, which may have caught part of it.
    [[nodiscard]] auto find_attack() const -> std::optional<std::size_t> {
        constexpr std::size_t memory = 4;
        if (levels.empty()) return std::nullopt;
        const auto faint = 0.15 * std::ranges::max(levels);
        // Right at the start there is nothing to compare with but what follows: a swell grows on.
        const auto next = std::span{levels}.first(std::min<std::size_t>(levels.size(), 10));
        if (levels.front() >= faint && levels.front() >= 0.5 * std::ranges::max(next)) return 0;
        for (std::size_t index = 1; index < levels.size(); ++index) {
            const auto end = std::max<std::size_t>(index - 1, 1);
            const auto begin = end - std::min(end, memory);
            const auto before = std::ranges::max(std::span{levels}.subspan(begin, end - begin));
            if (levels[index] >= faint && levels[index] >= 2.0 * before) return index;
        }
        return std::nullopt;
    }

    std::vector<double> levels;
};

// Where the first note is struck after `first_sound`, looking a few seconds ahead.
auto find_first_attack(decoder_t& decoder, std::uint64_t first_sound, std::uint64_t end) -> std::uint64_t {
    constexpr std::uint64_t reach = 10 * output_sample_rate;
    std::vector<float> samples;
    if (!read_slice(decoder, {first_sound, std::min(first_sound + reach, end)}, samples)) return first_sound;
    std::optional<std::size_t> window;
    for (const bool uses_slope : {false, true}) {
        const auto found = level_curve_t::from(samples, uses_slope).find_attack();
        if (found) window = std::min(window.value_or(*found), *found);
    }
    // A note that starts from silence is struck where it is first heard.
    if (!window || *window < 2) return first_sound;
    // The first sample that rises above everything just before it, in that window or right ahead of it.
    const auto search = (*window - 1) * level_curve_t::window * output_channel_count;
    const auto memory = std::min(search, 4 * level_curve_t::window * output_channel_count);
    const auto magnitude = [](float sample) { return std::abs(sample); };
    const auto before = std::ranges::max(std::span{samples}.subspan(search - memory, memory) | std::views::transform(magnitude));
    const auto rest = std::span{samples}.subspan(search);
    const auto struck = std::ranges::find_if(rest, [&](float sample) { return std::abs(sample) > 1.25F * before; });
    const auto offset = std::min<std::size_t>(static_cast<std::size_t>(struck - rest.begin()),
                                              2 * level_curve_t::window * output_channel_count);
    return first_sound + (search + offset) / output_channel_count;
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
        const bool is_lead_in = cut.end_frame == options_.lead_in_end;
        if ((options_.skip_silence || is_lead_in) && is_silent(samples)) {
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
        if (is_lead_in) {
            const auto audible = first_audible_frame(samples);
            samples = samples.subspan(audible * output_channel_count);
            cut.begin_frame += audible;
        }
        const bool follows_lead_in = range_.end_frame == options_.lead_in_end;
        const bool continues = options_.join_held && !piece_.empty() && !follows_lead_in && !starts_sound(piece_, samples);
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
        const bool can_repeat = options_.reuse_repeats && range_.end_frame != options_.lead_in_end;
        auto pcm = can_repeat ? to_pcm(piece_) : pcm_t{};
        const auto known = can_repeat ? catalog_.find(pcm) : std::nullopt;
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
    if (cuts.empty()) return content;
    const auto end = cuts.back().end_frame;
    content.first_sound_frame = find_first_sound(decoder, end, options.stop);
    if (content.first_sound_frame) content.first_attack_frame = find_first_attack(decoder, *content.first_sound_frame, end);
    return content;
}

} // namespace wormedit::audio
