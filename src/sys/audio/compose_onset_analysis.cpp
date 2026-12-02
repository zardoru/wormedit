#include "sys/audio/compose_onset_analysis.h"

#include "sys/audio/stft_power.h"

#include <wormedit/audio/source_registry.h>

#include <cmath>
#include <optional>

namespace wormedit::sys {
namespace {

// About 45 ms at 44.1-48 kHz: short enough to place an attack, long enough for bands of a
// twelfth of an octave from the low mids up.
constexpr std::size_t window_frames = 2'048;
constexpr double lowest_hz = 30.0;
constexpr double highest_hz = 16'000.0;
constexpr double bands_per_octave = 12.0;
// The flux compares each spectrum with the one this many hops earlier.
constexpr std::size_t lag_hops = 2;
// log(1 + compression * amplitude): roughly -60 dBFS and below barely register.
constexpr double compression = 1'000.0;

struct band_t {
    std::size_t first{}, last{}; // [first, last) FFT bins
};

// Log-spaced bands, each at least one FFT bin wide: below the frequency where a twelfth of an
// octave is narrower than a bin, neighbouring bands share their bins as one.
auto make_bands(const stft_power_t& stft, std::uint32_t sample_rate) -> std::vector<band_t> {
    const auto bins = stft.power().size();
    const auto top = std::min(highest_hz, sample_rate / 2.0);
    std::vector<band_t> bands;
    auto first = static_cast<std::size_t>(std::ceil(lowest_hz / stft.bin_hz()));
    for (auto edge = lowest_hz; edge < top && first < bins;) {
        edge *= std::exp2(1.0 / bands_per_octave);
        const auto last = std::min(bins, static_cast<std::size_t>(std::ceil(std::min(edge, top) / stft.bin_hz())));
        if (last <= first) continue;
        bands.push_back({first, last});
        first = last;
    }
    return bands;
}

// Streams stereo frames and yields one flux value per hop, for the window centred on that hop's
// frame; the frames before the first are silence.
class flux_stream_t {
public:
    flux_stream_t(std::uint32_t sample_rate, std::size_t hop)
        : stft_(window_frames, sample_rate), bands_(make_bands(stft_, sample_rate)), hop_(hop),
          // Amplitudes relative to a full-scale sine in both channels.
          scale_(1.0 / std::sqrt(2.0 * stft_.full_scale_power())) {
        for (auto& channel : history_) channel.assign(window_frames, 0.0f);
        levels_.assign(lag_hops + 1, std::vector<float>(bands_.size(), 0.0f));
    }

    auto append(std::span<const float, 2> stereo) -> std::optional<float> {
        for (std::size_t channel = 0; channel < history_.size(); ++channel)
            history_[channel][write_] = std::isfinite(stereo[channel]) ? stereo[channel] : 0.0f;
        write_ = (write_ + 1) % window_frames;
        // The history [seen - N, seen) is centred on seen - N/2.
        if (++seen_ < window_frames / 2 || seen_ - window_frames / 2 != next_center_) return std::nullopt;
        next_center_ += hop_;
        return measure();
    }
    [[nodiscard]] auto next_center() const noexcept -> std::uint64_t { return next_center_; }

private:
    auto measure() -> float {
        stft_.transform(history_, write_);
        std::ranges::rotate(levels_, levels_.end() - 1);
        auto& current = levels_.front();
        const auto power = stft_.power();
        for (std::size_t band = 0; band < bands_.size(); ++band) {
            double sum{};
            for (auto bin = bands_[band].first; bin < bands_[band].last; ++bin) sum += power[bin];
            current[band] = static_cast<float>(std::log1p(compression * std::sqrt(sum) * scale_));
        }
        return rise(current, levels_.back());
    }

    // The summed rise of each band over the largest of its neighbourhood in the earlier spectrum.
    auto rise(const std::vector<float>& current, const std::vector<float>& earlier) const -> float {
        double total{};
        for (std::size_t band = 0; band < current.size(); ++band) {
            const auto low = band == 0 ? 0 : band - 1;
            const auto high = std::min(current.size(), band + 2);
            const auto reference = *std::max_element(earlier.begin() + static_cast<std::ptrdiff_t>(low),
                                                     earlier.begin() + static_cast<std::ptrdiff_t>(high));
            total += std::max(0.0f, current[band] - reference);
        }
        return current.empty() ? 0.0f : static_cast<float>(total / static_cast<double>(current.size()));
    }

    stft_power_t stft_;
    std::vector<band_t> bands_;
    std::array<std::vector<float>, 2> history_;
    std::vector<std::vector<float>> levels_;
    std::size_t hop_{};
    double scale_{};
    std::size_t write_{};
    std::uint64_t seen_{};
    std::uint64_t next_center_{};
};

auto hop_frames(std::uint32_t sample_rate) -> std::size_t {
    return std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(sample_rate / 200.0)));
}

// Peak picking over the whole flux, as librosa's onset detection does it: a hop is an onset when
// it is the largest within 30 ms on either side, rises by `delta` over the mean of the flux from
// 100 ms before to 70 ms after it, and comes 30 ms or more after the previous onset. The flux is
// first scaled so its loud end (the 99.5th percentile) reads 1, so the threshold follows the song.
struct peak_picker_t {
    static constexpr double delta = 0.07;
    // Noise rises and falls band by band all the time; an onset also stands this far above the
    // flux around it.
    static constexpr double ratio = 3.0;
    // The flux a quiet hi-hat over a sustained chord reaches is several times this; a song whose
    // loudest rises stay below it (a held tone's vibrato) is scaled as if it reached it.
    static constexpr double minimum_scale = 0.3;

    peak_picker_t(std::span<const float> flux, double hops_per_second)
        : flux(flux), maximum_reach(hops(0.03, hops_per_second)), before(hops(0.1, hops_per_second)),
          after(hops(0.07, hops_per_second)), wait(hops(0.03, hops_per_second)), scale(loud_end()) {}

    static auto hops(double seconds, double hops_per_second) -> std::size_t {
        return static_cast<std::size_t>(std::lround(seconds * hops_per_second));
    }

    auto loud_end() const -> double {
        if (flux.empty()) return minimum_scale;
        std::vector<float> sorted(flux.begin(), flux.end());
        const auto at = sorted.begin() + static_cast<std::ptrdiff_t>((sorted.size() - 1) * 995 / 1000);
        std::ranges::nth_element(sorted, at);
        return std::max<double>(*at, minimum_scale);
    }

    auto window(std::size_t hop, std::size_t lower, std::size_t upper) const -> std::span<const float> {
        const auto first = hop - std::min(hop, lower);
        return flux.subspan(first, std::min(flux.size(), hop + upper + 1) - first);
    }

    auto is_peak(std::size_t hop) const -> bool {
        const auto around = window(hop, maximum_reach, maximum_reach);
        if (flux[hop] < *std::ranges::max_element(around)) return false;
        const auto local = window(hop, before, after);
        double sum{};
        for (const auto value : local) sum += value;
        const auto mean = sum / static_cast<double>(local.size());
        return flux[hop] >= ratio * mean && (flux[hop] - mean) / scale >= delta;
    }

    auto pick() const -> std::vector<std::size_t> {
        std::vector<std::size_t> peaks;
        for (std::size_t hop = 0; hop < flux.size(); ++hop)
            if ((peaks.empty() || hop - peaks.back() >= wait) && is_peak(hop)) peaks.push_back(hop);
        return peaks;
    }

    std::span<const float> flux;
    std::size_t maximum_reach{}, before{}, after{}, wait{};
    double scale{};
};

// Collects the flux of a song's frames and turns its peaks into source frames.
struct onset_pass_t {
    explicit onset_pass_t(std::uint32_t sample_rate)
        : hop(hop_frames(sample_rate)), stream(sample_rate, hop), rate(sample_rate) {}

    void append(std::span<const float, 2> stereo) {
        if (const auto value = stream.append(stereo)) flux.push_back(*value);
    }

    // Runs silence past the end until every hop up to it is measured, then picks the peaks.
    auto finish(std::uint64_t total_frames) -> std::vector<std::uint64_t> {
        constexpr std::array<float, 2> silence{};
        while (stream.next_center() < total_frames) append(silence);
        std::vector<std::uint64_t> frames;
        for (const auto peak : peak_picker_t(flux, static_cast<double>(rate) / static_cast<double>(hop)).pick())
            frames.push_back(onset_frame(peak, total_frames));
        return frames;
    }

    // The peak's centre between hops, from the parabola through it and its neighbours.
    auto peak_center(std::size_t peak) const -> double {
        auto position = static_cast<double>(peak);
        if (peak > 0 && peak + 1 < flux.size()) {
            const double before = flux[peak - 1], at = flux[peak], after = flux[peak + 1];
            const auto curvature = before - 2 * at + after;
            if (curvature < 0) position += std::clamp(0.5 * (before - after) / curvature, -0.5, 0.5);
        }
        return position * static_cast<double>(hop);
    }

    // The compressed levels rise as soon as an attack enters the window, so the flux peaks while
    // the attack is still a fifth of a window ahead of the centre.
    auto onset_frame(std::size_t peak, std::uint64_t total_frames) const -> std::uint64_t {
        const auto frame = peak_center(peak) + 0.2 * static_cast<double>(window_frames);
        return static_cast<std::uint64_t>(std::clamp(std::round(frame), 0.0, static_cast<double>(total_frames - 1)));
    }

    std::size_t hop{};
    flux_stream_t stream;
    std::vector<float> flux;
    std::uint32_t rate{};
};

} // namespace

auto compose_onset_analysis_t::from(std::span<const float> interleaved_stereo, std::uint32_t sample_rate)
    -> compose_onset_analysis_t {
    compose_onset_analysis_t result{.sample_rate = sample_rate, .total_frames = interleaved_stereo.size() / 2};
    if (sample_rate == 0 || result.total_frames == 0) return result;
    onset_pass_t pass(sample_rate);
    for (std::size_t frame = 0; frame < result.total_frames; ++frame)
        pass.append(std::span<const float, 2>{interleaved_stereo.data() + frame * 2, 2U});
    result.frames = pass.finish(result.total_frames);
    return result;
}

auto compose_onset_analysis_t::from(audio::decoded_source_registry_t& sources,
                                    const audio::decoded_source_binding_t& binding,
                                    std::stop_token stop, std::atomic<unsigned>* progress)
    -> std::shared_ptr<const compose_onset_analysis_t> {
    if (binding.output_frame_count == 0 || binding.output_sample_rate == 0) return {};
    auto result = std::make_shared<compose_onset_analysis_t>();
    result->source = binding.source;
    result->sample_rate = binding.output_sample_rate;
    result->total_frames = binding.output_frame_count;
    onset_pass_t pass(binding.output_sample_rate);
    audio::decoded_block_cache_t blocks;
    const auto last_block = (binding.output_frame_count - 1) / audio::maximum_read_frames;
    for (std::uint64_t index = 0; index <= last_block; ++index) {
        const audio::audio_block_key_t key{binding.source, index};
        if (stop.stop_requested() || !sources.decode_block_into(blocks, key)) return {};
        const auto appended = blocks.with_block(key, [&](const audio::decoded_audio_block_t& block) {
            for (std::uint64_t i = 0; i < block.frame_count; ++i)
                pass.append(std::span<const float, 2>{block.interleaved_stereo.data() + i * 2, 2U});
        });
        if (!appended) return {};
        if (progress)
            progress->store(static_cast<unsigned>(100 * (index + 1) / (last_block + 1)), std::memory_order_relaxed);
    }
    result->frames = pass.finish(binding.output_frame_count);
    return result;
}

} // namespace wormedit::sys
