#pragma once

#include "sys/audio/sdl_preview_output.h"
#include "sys/audio/sdl_scrub_output.h"

#include <wormedit/audio/scrub_reader.h>
#include <wormedit/core/scrub_tracker.h>

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace wormedit::sys {

struct scrub_frame_input_t {
    double now_seconds{};
    // "Scrub audio while scrolling" preference, and the song being ready to scrub.
    bool enabled{true};
    // Continuous scroll input (touchpad, inertia) arrived this frame.
    bool scrolled{};
    // The chart preview was playing.
    bool playing{};
    // A scroll holds the playhead (hold_scrolled_playhead): the song stays silent until the hold
    // has sought back to the held row, with or without scrub audio.
    bool playhead_held{};
    // The preview stopped by playing out its source (sdl_preview_output_t::ran_to_end). Under a
    // held scroll the hold restarts it this frame, so the gesture keeps going as if it played.
    bool preview_ran_out{};
    // Where the scroll has dragged the view or playhead, as a playback timeline frame.
    std::optional<std::uint64_t> timeline_frame;
    // Fingers resting on the pad; empty when the platform does not report them.
    std::optional<int> fingers;
    // The song on the playback timeline.
    std::span<const audio::scrub_segment_t> segments;
};

// Drives the scrub output from the per-frame scroll position: the tracker turns that into needle
// speed, the output plays it, and while the chart preview is playing the song is muted until a
// short moment after the gesture ends, and while a scroll holds the playhead.
class scrub_controller_t {
  public:
    scrub_controller_t(sdl_scrub_output_t& scrub, sdl_preview_output_t& preview)
        : scrub_(scrub), preview_(preview) {}

    void update(const scrub_frame_input_t& input);
    [[nodiscard]] auto active() const noexcept -> bool {
        return tracker_.phase() != scrub_phase_t::idle;
    }
    // Scrub has interrupted playback: a gesture is live or still waiting before playback resumes.
    [[nodiscard]] auto holds_playback() const noexcept -> bool {
        return active() || tracker_.is_resume_pending();
    }
    // A gesture, its fade-out or the wait before playback resumes still needs frames to finish.
    [[nodiscard]] auto busy() const noexcept -> bool {
        return holds_playback() || scrub_.active();
    }

  private:
    void cancel();

    sdl_scrub_output_t& scrub_;
    sdl_preview_output_t& preview_;
    scrub_tracker_t tracker_;
};

} // namespace wormedit::sys
