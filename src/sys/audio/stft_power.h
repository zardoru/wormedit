#pragma once

#include <pocketfft_hdronly.h>

#include <array>
#include <cstddef>
#include <span>
#include <vector>

namespace wormedit::sys {

// The Hann-windowed power spectrum of the stereo frames centred in a ring of history, with the
// two channels' powers summed so opposite-polarity channels never cancel.
class stft_power_t {
public:
    stft_power_t(std::size_t frames, double sample_rate);

    // `history` holds one ring per channel, all `ring_frames` long, whose oldest frame is at
    // `oldest`; the transform reads the `frames` centred in it.
    void transform(std::span<const std::vector<float>, 2> history, std::size_t oldest);

    [[nodiscard]] auto power() const noexcept -> std::span<const float> { return power_; }
    [[nodiscard]] auto frames() const noexcept -> std::size_t { return window_.size(); }
    [[nodiscard]] auto bin_hz() const noexcept -> double { return bin_hz_; }
    // A full-scale sine under the window peaks at (N/4)^2 power in one channel: that reads as 0 dB.
    [[nodiscard]] auto full_scale_power() const noexcept -> double { return full_scale_power_; }

private:
    pocketfft::detail::pocketfft_r<float> fft_;
    std::vector<float> window_, scratch_, power_;
    double bin_hz_{};
    double full_scale_power_{};
};

} // namespace wormedit::sys
