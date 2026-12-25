#pragma once

#include <wormedit/audio/waveform_viewport.h>

#include <algorithm>
#include <cstdint>

namespace wormedit::ui {

// The strip on either side of a waveform. It is empty where the sound begins or ends, and has an
// arrow where the sound goes on.
inline constexpr float audio_waveform_edge_width = 14.0f;

// Which screen x a source frame has in a drawn waveform. `shift` is how far an alignment drag moved it.
struct audio_waveform_axis_t {
    float left{};
    audio::waveform_viewport_t viewport;
    float shift{};

    [[nodiscard]] auto x_of(std::uint64_t frame) const -> float {
        return left + shift + static_cast<float>(
            (static_cast<double>(frame) - static_cast<double>(viewport.begin_frame)) / viewport.frames_per_pixel);
    }
    [[nodiscard]] auto shifted(float pixels) const -> audio_waveform_axis_t {
        return {.left = left, .viewport = viewport, .shift = shift + pixels};
    }
    [[nodiscard]] auto frame_at(float x) const -> std::uint64_t {
        const auto frame = static_cast<double>(viewport.begin_frame) +
                           static_cast<double>(x - left - shift) * viewport.frames_per_pixel;
        return static_cast<std::uint64_t>(std::max(0.0, frame));
    }
};

} // namespace wormedit::ui
