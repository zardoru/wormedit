#pragma once
#include <cstddef>
#include <cstdint>

namespace wormedit::ui {
inline constexpr std::size_t audio_waveform_column_limit = 4096;
// Sample points, one per frame, can outnumber the pixels slightly before the view switches back.
inline constexpr std::size_t audio_waveform_row_limit = 2 * audio_waveform_column_limit;
// How many equal stretches of a sound its overview shows.
inline constexpr std::uint32_t audio_overview_peak_count = 512;
} // namespace wormedit::ui
