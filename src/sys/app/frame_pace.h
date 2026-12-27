#pragma once

#include <cstdint>

namespace wormedit::sys {

// How many refreshes of the display each frame of moving content may take. A display that is a little
// too fast gets some frames a refresh late, and motion then stutters at any frame rate. A lower even
// rate looks smoother, so frames that keep missing refreshes are held to every second one. The full
// rate is tried again now and then, less often each time it fails.
class frame_pace_t {
  public:
    // Call once per frame while content moves.
    [[nodiscard]] auto refreshes_per_frame(std::uint64_t frame_start_ns, std::uint64_t refresh_period_ns) noexcept
        -> std::uint32_t;

  private:
    void judge(bool is_uneven, std::uint64_t now_ns, std::uint64_t refresh_period_ns) noexcept;

    std::uint64_t previous_start_ns_{}, held_since_ns_{}, retry_after_ns_{};
    std::uint32_t refreshes_{1}, frames_{}, late_frames_{};
    bool is_trial_{};
};

// The shortest time to show a frame for, or 0 for no limit. It is half a refresh short of the refreshes
// given. A display with a fixed rate rounds it up to them, and rounding cannot cost another one. A
// display that adapts its rate shows frames for just this long: a 120 Hz MacBook an even 80 a second.
[[nodiscard]] auto minimum_presentation_ns(std::uint32_t refreshes, std::uint64_t refresh_period_ns) noexcept
    -> std::uint64_t;

} // namespace wormedit::sys
