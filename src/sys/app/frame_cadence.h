#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace wormedit::sys {

// Spaces the display times of successive frames evenly. The loop wakes a little early or late
// after each vertical sync, but the display shows its frames exactly one refresh apart; motion
// computed for the wake-up times would carry that jitter to the screen.
class frame_cadence_t {
  public:
    // When the frame expected at `expected_ns` will be shown. `refresh_period_ns` is the
    // display's, or 0 when unknown; then the frames' own average interval is the step.
    [[nodiscard]] auto presentation_ns(std::uint64_t expected_ns, std::uint64_t refresh_period_ns) noexcept
        -> std::uint64_t;

  private:
    void restart(double interval_ns) noexcept;
    [[nodiscard]] auto step_ns(double refresh_ns) const noexcept -> double;

    std::uint64_t previous_expected_ns_{};
    std::uint64_t previous_shown_ns_{};
    std::array<double, 16> recent_intervals_ns_{};
    std::size_t intervals_{}; // Since the sequence started.
    double average_interval_ns_{};
};

} // namespace wormedit::sys
