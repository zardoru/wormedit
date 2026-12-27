#pragma once

#include <wormedit/audio/playhead_snapshot.h>

#include <cstdint>

namespace wormedit::sys {

// What one presented frame showed of a playing chart, and the clocks it was derived from.
struct frame_motion_sample_t {
    std::uint64_t frame_start_ns{};
    std::uint64_t expected_presentation_ns{};
    std::uint64_t presented_ns{};
    // Whether this frame was drawn, and whether the display took a picture at its end. A frame
    // that found no free swapchain image leaves its picture for a later one to present.
    bool drawn{};
    bool presented{};
    audio::playhead_state_t report;
    std::uint64_t playhead_frame{};
    double playhead_row{};
    double viewport_scroll_pixels{};
};

// WORMEDIT_FRAME_MOTION_LOG names a CSV file that receives one line per frame while a chart
// plays, for judging how evenly the picture moves on a real display.
[[nodiscard]] auto is_frame_motion_logged() -> bool;
void log_frame_motion(const frame_motion_sample_t& sample);

} // namespace wormedit::sys
