#pragma once
#include <cstddef>

namespace wormedit::ui {
inline constexpr std::size_t audio_waveform_column_limit = 4096;
// Sample points, one per frame, can outnumber the pixels slightly before the view switches back.
inline constexpr std::size_t audio_waveform_row_limit = 2 * audio_waveform_column_limit;
inline constexpr std::size_t audio_sound_row_limit = 512;
} // namespace wormedit::ui
