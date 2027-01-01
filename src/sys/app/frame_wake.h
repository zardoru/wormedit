#pragma once

#include "sys/app/caret_blink.h"
#include "sys/app/frame_demand.h"

namespace wormedit {
class notification_center_t;
class viewport_input_controller_t;
} // namespace wormedit

namespace wormedit::sys {
class frontend_event_batch_t;

// Decides when the next frame starts, from the input and the state this frame left behind.
// Anything that changes on screen without input, a job, a wake or one of these demands is
// caught late by the idle limit in frame_pacing.h, so a missed source is slow, not frozen.
class frame_wake_t {
  public:
    // Keyboard or click input restarts the caret visible; then the frontend is styled for
    // the phase the caret is in now. Runs after events and before the UI is composed.
    void update_caret_phase(const frontend_event_batch_t& events);

    // Call once per frame, after the UI is composed. `playback` is what the sound outputs need.
    [[nodiscard]] auto next_demand(const frontend_event_batch_t& events, frame_demand_t playback,
                                   const viewport_input_controller_t& viewport,
                                   const notification_center_t& notifications,
                                   bool is_background_job_running) -> frame_demand_t;

  private:
    // Nuklear settles in the frames after an input event (popups open, hover resolves).
    int input_settle_frames_{};
    caret_blink_t caret_blink_{};
};

} // namespace wormedit::sys
