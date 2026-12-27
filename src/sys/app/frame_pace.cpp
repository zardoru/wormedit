#include "sys/app/frame_pace.h"

#include <algorithm>

namespace wormedit::sys {
namespace {
constexpr std::uint64_t second_ns = 1'000'000'000;
// Content stopped in between, so the interval says nothing about the display.
constexpr std::uint64_t longest_interval_ns = 100'000'000;
// Fewer than about 60 frames a second look worse than uneven ones.
constexpr std::uint64_t longest_frame_ns = 17'500'000;
constexpr std::uint64_t first_retry_ns = 10 * second_ns, last_retry_ns = 120 * second_ns;
constexpr std::uint32_t judged_frames = 48;
// Frames that are nearly all late are even too: something else holds them already.
constexpr std::uint32_t fewest_late = judged_frames / 10, most_late = judged_frames - judged_frames / 10;
} // namespace

auto frame_pace_t::refreshes_per_frame(std::uint64_t frame_start_ns, std::uint64_t refresh_period_ns) noexcept
    -> std::uint32_t {
    const auto previous = previous_start_ns_;
    previous_start_ns_ = frame_start_ns;
    if (refresh_period_ns == 0) return refreshes_ = 1;
    if (previous == 0 || frame_start_ns <= previous || frame_start_ns - previous > longest_interval_ns) {
        frames_ = late_frames_ = 0;
        return refreshes_;
    }
    late_frames_ += 2 * (frame_start_ns - previous) > (2 * refreshes_ + 1) * refresh_period_ns;
    if (++frames_ < judged_frames) return refreshes_;
    judge(late_frames_ > fewest_late && late_frames_ < most_late, frame_start_ns, refresh_period_ns);
    frames_ = late_frames_ = 0;
    return refreshes_;
}

void frame_pace_t::judge(bool is_uneven, std::uint64_t now_ns, std::uint64_t refresh_period_ns) noexcept {
    if (is_uneven && (refreshes_ + 1) * refresh_period_ns <= longest_frame_ns) {
        ++refreshes_;
        retry_after_ns_ = is_trial_ ? std::min(2 * retry_after_ns_, last_retry_ns) : first_retry_ns;
        held_since_ns_ = now_ns;
        is_trial_ = false;
    } else if (refreshes_ > 1 && now_ns - held_since_ns_ >= retry_after_ns_) {
        refreshes_ = 1;
        is_trial_ = true;
    } else if (refreshes_ == 1) {
        is_trial_ = false;
    }
}

auto minimum_presentation_ns(std::uint32_t refreshes, std::uint64_t refresh_period_ns) noexcept -> std::uint64_t {
    return refreshes > 1 ? refreshes * refresh_period_ns - refresh_period_ns / 2 : 0;
}

} // namespace wormedit::sys
