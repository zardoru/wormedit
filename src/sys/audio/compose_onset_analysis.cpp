#include "sys/audio/compose_onset_analysis.h"

#include "sys/audio/stft_power.h"

#include <wormedit/audio/source_registry.h>

#include <cmath>
#include <optional>

namespace wormedit::sys {
namespace {

// Finds the onsets. About 45 ms at 44.1-48 kHz: long enough to tell neighbouring notes apart from
// the mids up, so a melody that only changes pitch still counts.
constexpr std::size_t finding_window_frames = 2'048;
// Places each onset found, to about a millisecond.
constexpr std::size_t placing_window_frames = 512;
constexpr double lowest_hz = 30.0;
constexpr double highest_hz = 16'000.0;
constexpr double bands_per_octave = 24.0;
// The flux compares each spectrum with the ones from `lag_hops` to `lag_hops + held_hops` earlier.
// Noise keeps returning to levels it had moments ago, so its rises over all of them stay small.
constexpr std::size_t lag_hops = 2;
constexpr std::size_t held_hops = 4;
// log(1 + compression * amplitude): roughly -50 dBFS and below barely register.
constexpr double compression = 300.0;

struct band_t {
    std::size_t first{}, last{}; // [first, last) FFT bins
};

// Log-spaced bands, each at least one FFT bin wide: below the frequency where a band's share of an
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
    flux_stream_t(std::uint32_t sample_rate, std::size_t window_frames, std::size_t hop)
        : stft_(window_frames, sample_rate), bands_(make_bands(stft_, sample_rate)), hop_(hop),
          // Amplitudes relative to a full-scale sine in both channels.
          scale_(1.0 / std::sqrt(2.0 * stft_.full_scale_power())) {
        for (auto& channel : history_) channel.assign(window_frames, 0.0f);
        levels_.assign(bands_.size(), 0.0f);
        widened_.assign(lag_hops + held_hops, levels_);
    }

    auto append(std::span<const float, 2> stereo) -> std::optional<float> {
        for (std::size_t channel = 0; channel < history_.size(); ++channel)
            history_[channel][write_] = std::isfinite(stereo[channel]) ? stereo[channel] : 0.0f;
        const auto window_frames = stft_.frames();
        write_ = (write_ + 1) % window_frames;
        // The history [seen - N, seen) is centred on seen - N/2.
        if (++seen_ < window_frames / 2 || seen_ - window_frames / 2 != next_center_) return std::nullopt;
        next_center_ += hop_;
        return measure();
    }
    [[nodiscard]] auto next_center() const noexcept -> std::uint64_t { return next_center_; }
    [[nodiscard]] auto hop() const noexcept -> std::size_t { return hop_; }

private:
    auto measure() -> float {
        stft_.transform(history_, write_);
        const auto power = stft_.power();
        for (std::size_t band = 0; band < bands_.size(); ++band) {
            double sum{};
            for (auto bin = bands_[band].first; bin < bands_[band].last; ++bin) sum += power[bin];
            levels_[band] = static_cast<float>(std::log1p(compression * std::sqrt(sum) * scale_));
        }
        const auto value = rise();
        std::ranges::rotate(widened_, widened_.end() - 1);
        for (std::size_t band = 0; band < bands_.size(); ++band) {
            const auto low = band == 0 ? 0 : band - 1;
            widened_.front()[band] = std::ranges::max(std::span(levels_).subspan(low, std::min(bands_.size(), band + 2) - low));
        }
        return value;
    }

    // The mean squared rise of each band over the largest of its neighbourhood in the earlier
    // spectra. Squaring favours a few bands that jump, a new note, over many that waver.
    auto rise() const -> float {
        double total{};
        for (std::size_t band = 0; band < levels_.size(); ++band) {
            auto earlier = 0.0f;
            for (const auto& widened : std::span(widened_).subspan(lag_hops - 1)) earlier = std::max(earlier, widened[band]);
            const auto over = std::max(0.0f, levels_[band] - earlier);
            total += over * over;
        }
        return levels_.empty() ? 0.0f : static_cast<float>(total / static_cast<double>(levels_.size()));
    }

    stft_power_t stft_;
    std::vector<band_t> bands_;
    std::array<std::vector<float>, 2> history_;
    std::vector<float> levels_; // this hop's, by band
    // The largest level of each band's neighbourhood in the hops before this one, latest first.
    std::vector<std::vector<float>> widened_;
    std::size_t hop_{};
    double scale_{};
    std::size_t write_{};
    std::uint64_t seen_{};
    std::uint64_t next_center_{};
};

auto hop_frames(std::uint32_t sample_rate, double hops_per_second) -> std::size_t {
    return std::max<std::size_t>(1, static_cast<std::size_t>(std::lround(sample_rate / hops_per_second)));
}

// The compressed levels rise as soon as an attack enters the window, so the flux peaks while the
// attack is still ahead of the centre, by a share of the window that was measured on songs
// rendered from keysounds, where every attack is known.
constexpr double finding_lead_frames = 0.08 * finding_window_frames;
constexpr double placing_lead_frames = 0.2 * placing_window_frames;

// Peak picking over the whole flux: a hop is an onset when it is the largest within 30 ms on
// either side and stands `threshold` above the flux between the hits around it.
struct peak_picker_t {
    // The threshold is this share of the song's loud end (the 99.5th percentile of its flux), so a
    // quiet song's hits count too...
    static constexpr double loud_end_share = 0.05;
    // ...but no lower than steady noise reaches, and no higher than a quiet hi-hat over a sustained
    // chord does.
    static constexpr double noise_threshold = 0.009;
    static constexpr double hat_threshold = 0.012;

    peak_picker_t(std::span<const float> flux, double hops_per_second)
        : flux(flux), maximum_reach(hops(0.03, hops_per_second)), floor_reach(hops(0.07, hops_per_second)),
          threshold(std::clamp(loud_end_share * quantile(flux, 0.995), noise_threshold, hat_threshold)) {}

    static auto quantile(std::span<const float> values, double share) -> double {
        if (values.empty()) return 0.0;
        std::vector<float> sorted(values.begin(), values.end());
        const auto at = sorted.begin() + static_cast<std::ptrdiff_t>(static_cast<double>(sorted.size() - 1) * share);
        std::ranges::nth_element(sorted, at);
        return *at;
    }

    static auto hops(double seconds, double hops_per_second) -> std::size_t {
        return static_cast<std::size_t>(std::lround(seconds * hops_per_second));
    }

    auto window(std::size_t hop, std::size_t reach) const -> std::span<const float> {
        const auto first = hop - std::min(hop, reach);
        return flux.subspan(first, std::min(flux.size(), hop + reach + 1) - first);
    }

    // The flux between hits, as a median: a mean would rise with every hit nearby, so the hits of a
    // fast stream would hide each other.
    auto floor_around(std::size_t hop) const -> double { return quantile(window(hop, floor_reach), 0.5); }

    auto is_peak(std::size_t hop) const -> bool {
        // The first of equal hops counts.
        const auto near = window(hop, maximum_reach);
        const auto largest = static_cast<std::size_t>(std::ranges::max_element(near) - near.begin());
        return largest == std::min(hop, maximum_reach) && flux[hop] - floor_around(hop) >= threshold;
    }

    auto pick() const -> std::vector<std::size_t> {
        std::vector<std::size_t> peaks;
        for (std::size_t hop = 0; hop < flux.size(); ++hop)
            if (is_peak(hop)) peaks.push_back(hop);
        return peaks;
    }

    std::span<const float> flux;
    std::size_t maximum_reach{}, floor_reach{};
    double threshold{};
};

// Collects the flux of a song's frames and turns its peaks into source frames.
struct onset_pass_t {
    explicit onset_pass_t(std::uint32_t sample_rate)
        : finding(sample_rate, finding_window_frames, hop_frames(sample_rate, 200.0)),
          placing(sample_rate, placing_window_frames, hop_frames(sample_rate, 1'000.0)), rate(sample_rate) {}

    void append(std::span<const float, 2> stereo) {
        if (const auto value = finding.append(stereo)) finding_flux.push_back(*value);
        if (const auto value = placing.append(stereo)) placing_flux.push_back(*value);
    }

    // Runs silence past the end until every hop up to it is measured, then picks the peaks.
    auto finish(std::uint64_t total_frames) -> std::vector<std::uint64_t> {
        constexpr std::array<float, 2> silence{};
        while (std::min(finding.next_center(), placing.next_center()) < total_frames) append(silence);
        std::vector<std::uint64_t> frames;
        const auto hops_per_second = static_cast<double>(rate) / static_cast<double>(finding.hop());
        for (const auto peak : peak_picker_t(finding_flux, hops_per_second).pick())
            frames.push_back(onset_frame(peak, total_frames));
        return frames;
    }

    // The peak's centre between hops, from the parabola through it and its neighbours.
    auto peak_center(std::size_t peak) const -> double {
        auto position = static_cast<double>(peak);
        if (peak > 0 && peak + 1 < finding_flux.size()) {
            const double before = finding_flux[peak - 1], at = finding_flux[peak], after = finding_flux[peak + 1];
            const auto curvature = before - 2 * at + after;
            if (curvature < 0) position += std::clamp(0.5 * (before - after) / curvature, -0.5, 0.5);
        }
        return position * static_cast<double>(finding.hop());
    }

    // The steepest rise of the short window within one finding hop of where the long window saw
    // the onset. Looking further would find the hit next to it instead.
    auto onset_frame(std::size_t peak, std::uint64_t total_frames) const -> std::uint64_t {
        const auto near = peak_center(peak) + finding_lead_frames - placing_lead_frames;
        const auto reach = static_cast<double>(finding.hop());
        const auto placing_hop = static_cast<double>(placing.hop());
        const auto hop_at = [&](double center) {
            return static_cast<std::size_t>(std::clamp(std::round(center / placing_hop), 0.0,
                                                       static_cast<double>(placing_flux.size() - 1)));
        };
        const auto first = placing_flux.begin() + static_cast<std::ptrdiff_t>(hop_at(near - reach));
        const auto last = placing_flux.begin() + static_cast<std::ptrdiff_t>(hop_at(near + reach)) + 1;
        const auto steepest = std::max_element(first, last) - placing_flux.begin();
        const auto frame = static_cast<double>(steepest) * placing_hop + placing_lead_frames;
        return static_cast<std::uint64_t>(std::clamp(std::round(frame), 0.0, static_cast<double>(total_frames - 1)));
    }

    flux_stream_t finding, placing;
    std::vector<float> finding_flux, placing_flux;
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
