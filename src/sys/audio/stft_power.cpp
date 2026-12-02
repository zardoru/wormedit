#include "sys/audio/stft_power.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace wormedit::sys {

stft_power_t::stft_power_t(std::size_t frames, double sample_rate)
    : fft_(frames), window_(frames), scratch_(frames), power_(frames / 2 + 1),
      bin_hz_(sample_rate / static_cast<double>(frames)),
      full_scale_power_((frames / 4.0) * (frames / 4.0)) {
    for (std::size_t i = 0; i < frames; ++i)
        window_[i] = static_cast<float>(0.5 - 0.5 * std::cos(2 * std::numbers::pi * static_cast<double>(i) / frames));
}

void stft_power_t::transform(std::span<const std::vector<float>, 2> history, std::size_t oldest) {
    const auto frames = window_.size();
    const auto ring = history.front().size();
    const auto skip = oldest + (ring - frames) / 2;
    std::ranges::fill(power_, 0.0f);
    for (const auto& channel : history) {
        for (std::size_t i = 0; i < frames; ++i)
            scratch_[i] = channel[(skip + i) % ring] * window_[i];
        fft_.exec(scratch_.data(), 1.0f, true);
        // Halfcomplex order: DC, then (re, im) pairs, then Nyquist.
        power_.front() += scratch_.front() * scratch_.front();
        for (std::size_t bin = 1; bin < frames / 2; ++bin)
            power_[bin] += scratch_[2 * bin - 1] * scratch_[2 * bin - 1] + scratch_[2 * bin] * scratch_[2 * bin];
        power_.back() += scratch_.back() * scratch_.back();
    }
}

} // namespace wormedit::sys
