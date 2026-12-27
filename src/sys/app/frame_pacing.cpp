#include "sys/app/frame_pacing.h"

#include <algorithm>

namespace wormedit::sys {

auto frame_pacing_remainder_ns(std::uint64_t frame_start_ns, std::uint64_t now_ns,
                               bool inactive_window, std::uint64_t refresh_period_ns) noexcept -> std::uint64_t {
    if (now_ns < frame_start_ns) return 0;
    const auto active = refresh_period_ns == 0 ? active_frame_period_ns
        : std::min(active_frame_period_ns, refresh_period_ns * 3 / 4);
    const auto period = inactive_window ? inactive_frame_period_ns : active;
    const auto elapsed = now_ns - frame_start_ns;
    return elapsed >= period ? 0 : period - elapsed;
}

} // namespace wormedit::sys
