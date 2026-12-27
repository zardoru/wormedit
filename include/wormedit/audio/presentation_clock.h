#pragma once

#include <wormedit/audio/playhead_snapshot.h>

namespace wormedit::audio {

// Where the song is at a display time, for one frame-thread consumer of the output's reports.
//
// Devices ask for audio in blocks, so a report can be early or late by most of a block. The
// clock therefore keeps its own steady line through the reports and bends it towards them by
// at most a few percent of speed, too little to see, instead of jumping to each report. It
// starts over when the output seeks, changes rate or resumes after running dry.
class presentation_clock_t {
  public:
    [[nodiscard]] auto frame(const playhead_state_t& report,
                             std::uint64_t presentation_ns,
                             std::uint32_t sample_rate) noexcept -> std::uint64_t;
    void reset() noexcept { *this = {}; }

  private:
    void restart(const playhead_state_t& report) noexcept;
    void observe(const playhead_state_t& report, double frames_per_ns) noexcept;
    void advance(std::uint64_t presentation_ns, double frames_per_ns) noexcept;
    [[nodiscard]] auto position_at(std::uint64_t time_ns, double frames_per_ns) const noexcept -> double;

    playhead_state_t previous_{};
    // The line: `line_frame_` is heard at `line_time_ns_`. `correction_` is what the reports
    // still ask it to move by.
    double line_frame_{};
    std::uint64_t line_time_ns_{};
    double correction_{};
    std::uint64_t reports_{};
    std::uint64_t shown_frame_{};
};

} // namespace wormedit::audio
