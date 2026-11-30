#pragma once

#include "ui/frontend/compose.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace wormedit::sys {

// One spectrogram column: each log-spaced band's level as a compose_spectrum_level_t code.
using compose_spectrum_t = std::array<std::uint8_t, ui::compose_spectrum_band_count>;

// Streams stereo frames and produces one log-band spectrum every `hop` frames from Hann windows
// centred on its own frame: a long window for the bands below 500 Hz, a short one above, so a
// spectrum is ready half a long window after its centre. The two channels' powers are averaged,
// so opposite-polarity channels never cancel.
class compose_spectrogram_t {
public:
    static constexpr std::size_t window_frames = 2'048;
    static constexpr std::size_t history_frames = 8'192;
    static constexpr double lowest_hz = 30.0;
    static constexpr double highest_hz = 16'000.0;

    struct column_t {
        std::uint64_t center_frame{};
        compose_spectrum_t levels{};
    };

    // `first_frame` is the absolute frame the first append() carries; the first window is
    // centred on `first_center`, later ones every `hop` frames.
    compose_spectrogram_t(std::uint32_t sample_rate, std::uint64_t first_frame,
                          std::uint64_t first_center, std::uint64_t hop);
    ~compose_spectrogram_t();
    compose_spectrogram_t(compose_spectrogram_t&&) noexcept;
    auto operator=(compose_spectrogram_t&&) noexcept -> compose_spectrogram_t&;

    // Feeds the next frame; returns the column whose window it completes, if any.
    auto append(std::span<const float, 2> stereo) -> std::optional<column_t>;
    // The centre of the next column not yet produced.
    [[nodiscard]] auto next_center() const noexcept -> std::uint64_t { return next_center_; }

private:
    struct band_t;
    struct resolution_t;
    void transform(resolution_t& resolution);
    void compute(column_t& column);

    std::vector<std::unique_ptr<resolution_t>> resolutions_;
    std::vector<band_t> bands_;
    std::array<std::vector<float>, 2> history_;
    std::size_t write_{};
    std::uint64_t frames_seen_{};
    std::uint64_t next_center_{};
    std::uint64_t hop_{};
};

} // namespace wormedit::sys
