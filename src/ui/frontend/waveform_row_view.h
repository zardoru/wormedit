#pragma once
#include <array>

namespace wormedit::ui {
// One row of a waveform as every view draws it (Compose field, stems, Audio Slices, Metadata):
// the left and right channels' absolute peak and RMS, or a PCM sample point once zoomed past
// one frame per pixel. `y_pixels` runs along the time axis: down the Compose field, across the
// Audio Slices and Metadata waveforms.
struct waveform_row_view_t {
    double y_pixels{};
    std::array<float, 2> absolute_peak{};
    std::array<float, 2> rms{};
    bool sample_point{};
    std::array<float, 2> samples{};
    auto operator==(const waveform_row_view_t&) const -> bool = default;
};
} // namespace wormedit::ui
