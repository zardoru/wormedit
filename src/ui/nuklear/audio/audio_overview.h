#pragma once

#include "wormedit/nuklear_config.h"

#include <cstdint>
#include <optional>
#include <span>

namespace wormedit::audio { struct waveform_viewport_t; }

namespace wormedit::ui {

inline constexpr float audio_overview_height = 48.0f;

// The whole sound in one row, with a frame around the part that the waveform shows. Dragging the frame
// by its grip scrolls the waveform; pressing beside it goes there. `peaks` are how loud equal stretches of
// the sound are, and `playing_frame` is where it plays.
void render_audio_overview(nk_context* context, std::span<const float> peaks, std::optional<std::uint64_t> playing_frame,
                           audio::waveform_viewport_t& viewport);

} // namespace wormedit::ui
