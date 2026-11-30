#include "sys/audio/compose_spectrogram.h"

#include <pocketfft_hdronly.h>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace wormedit::sys {

// One FFT size: a long window resolves the low bands, whose log spacing is finer than a short
// window's bins, and a short one keeps the rest sharp in time. Both centre on the same frame.
struct compose_spectrogram_t::resolution_t {
    resolution_t(std::size_t frames, double sample_rate)
        : fft(frames), window(frames), scratch(frames), power(frames / 2 + 1),
          bin_hz(sample_rate / static_cast<double>(frames)),
          // A full-scale sine under a Hann window peaks at (N/4)^2 power: that reads as 0 dB.
          full_scale_power((frames / 4.0) * (frames / 4.0)) {
        for (std::size_t i = 0; i < frames; ++i)
            window[i] = static_cast<float>(0.5 - 0.5 * std::cos(2 * std::numbers::pi * static_cast<double>(i) / frames));
    }
    pocketfft::detail::pocketfft_r<float> fft;
    std::vector<float> window, scratch, power;
    double bin_hz{};
    double full_scale_power{};
};

// A band reads the strongest bin inside it; a band narrower than one bin interpolates the power
// at its centre between the two nearest bins instead.
struct compose_spectrogram_t::band_t {
    std::size_t resolution{};
    std::size_t first{}, last{}; // [first, last) bins; empty when interpolating
    std::size_t below{};
    float weight{};
};

namespace {
constexpr std::size_t long_frames = compose_spectrogram_t::history_frames;
constexpr std::size_t short_frames = compose_spectrogram_t::window_frames;
// Bands centred below this use the long window.
constexpr double long_window_below_hz = 500.0;
} // namespace

compose_spectrogram_t::compose_spectrogram_t(std::uint32_t sample_rate, std::uint64_t first_frame,
                                             std::uint64_t first_center, std::uint64_t hop)
    : frames_seen_(first_frame), next_center_(first_center), hop_(std::max<std::uint64_t>(hop, 1)) {
    resolutions_.push_back(std::make_unique<resolution_t>(long_frames, sample_rate));
    resolutions_.push_back(std::make_unique<resolution_t>(short_frames, sample_rate));
    for (auto& channel : history_) channel.assign(history_frames, 0.0f);
    const auto top = std::min(highest_hz, sample_rate / 2.0 - resolutions_.back()->bin_hz);
    const auto ratio = std::pow(top / lowest_hz, 1.0 / ui::compose_spectrum_band_count);
    bands_.resize(ui::compose_spectrum_band_count);
    for (std::size_t band = 0; band < bands_.size(); ++band) {
        const auto low = lowest_hz * std::pow(ratio, static_cast<double>(band));
        const auto high = low * ratio;
        auto& entry = bands_[band];
        entry.resolution = std::sqrt(low * high) < long_window_below_hz ? 0 : 1;
        const auto& resolution = *resolutions_[entry.resolution];
        entry.first = static_cast<std::size_t>(std::ceil(low / resolution.bin_hz));
        entry.last = std::min(resolution.power.size(), static_cast<std::size_t>(std::ceil(high / resolution.bin_hz)));
        const auto center = std::sqrt(low * high) / resolution.bin_hz;
        entry.below = std::min(resolution.power.size() - 2, static_cast<std::size_t>(center));
        entry.weight = static_cast<float>(center - static_cast<double>(entry.below));
    }
}

compose_spectrogram_t::~compose_spectrogram_t() = default;
compose_spectrogram_t::compose_spectrogram_t(compose_spectrogram_t&&) noexcept = default;
auto compose_spectrogram_t::operator=(compose_spectrogram_t&&) noexcept -> compose_spectrogram_t& = default;

auto compose_spectrogram_t::append(std::span<const float, 2> stereo) -> std::optional<column_t> {
    for (std::size_t channel = 0; channel < history_.size(); ++channel)
        history_[channel][write_] = std::isfinite(stereo[channel]) ? stereo[channel] : 0.0f;
    write_ = (write_ + 1) % history_frames;
    ++frames_seen_;
    // The history [frames_seen - N, frames_seen) is centred on frames_seen - N/2.
    if (frames_seen_ < history_frames / 2 || frames_seen_ - history_frames / 2 != next_center_) return std::nullopt;
    column_t column{.center_frame = next_center_};
    compute(column);
    next_center_ += hop_;
    return column;
}

void compose_spectrogram_t::transform(resolution_t& resolution) {
    const auto frames = resolution.window.size();
    // write_ is the oldest frame of the history; a shorter window takes its centred middle.
    const auto skip = write_ + (history_frames - frames) / 2;
    std::ranges::fill(resolution.power, 0.0f);
    auto& scratch = resolution.scratch;
    for (const auto& channel : history_) {
        for (std::size_t i = 0; i < frames; ++i)
            scratch[i] = channel[(skip + i) % history_frames] * resolution.window[i];
        resolution.fft.exec(scratch.data(), 1.0f, true);
        // Halfcomplex order: DC, then (re, im) pairs, then Nyquist.
        resolution.power.front() += scratch.front() * scratch.front();
        for (std::size_t bin = 1; bin < frames / 2; ++bin)
            resolution.power[bin] += scratch[2 * bin - 1] * scratch[2 * bin - 1] + scratch[2 * bin] * scratch[2 * bin];
        resolution.power.back() += scratch.back() * scratch.back();
    }
}

void compose_spectrogram_t::compute(column_t& column) {
    for (auto& resolution : resolutions_) transform(*resolution);
    for (std::size_t band = 0; band < bands_.size(); ++band) {
        const auto& entry = bands_[band];
        const auto& resolution = *resolutions_[entry.resolution];
        const auto& power = resolution.power;
        const auto value = entry.first < entry.last
            ? *std::max_element(power.begin() + static_cast<std::ptrdiff_t>(entry.first),
                                power.begin() + static_cast<std::ptrdiff_t>(entry.last))
            : power[entry.below] + (power[entry.below + 1] - power[entry.below]) * entry.weight;
        // The channels' powers were summed: halve for their average.
        const auto db = 10.0 * std::log10(std::max(1e-30, value / (2.0 * resolution.full_scale_power)));
        column.levels[band] = ui::compose_spectrum_level_t::from_db(db);
    }
}

} // namespace wormedit::sys
