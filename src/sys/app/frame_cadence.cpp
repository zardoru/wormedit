#include "sys/app/frame_cadence.h"

#include <algorithm>
#include <cmath>

namespace wormedit::sys {
namespace {

// A longer gap means the loop slept, so the next frame starts a new sequence.
constexpr std::uint64_t longest_interval_ns = 100'000'000;
// The share of the measured interval and of the timing error each frame takes in. Small enough
// that jitter of a millisecond moves the picture by a twentieth of that.
constexpr double interval_weight = 0.05;
constexpr double error_weight = 0.05;
// The share of a step a correction may add or remove.
constexpr double maximum_bend = 0.05;

// One slow frame among steady ones says nothing about their rate.
auto median(std::array<double, 3> values) noexcept -> double {
    std::ranges::sort(values);
    return values[1];
}

} // namespace

void frame_cadence_t::restart(double interval_ns) noexcept {
    average_interval_ns_ = interval_ns;
    recent_intervals_ns_.fill(interval_ns);
}

// Whole refreshes when the frames keep to them, such as every second one under load. Frames
// that do not, as with a variable refresh rate, step by their own average.
auto frame_cadence_t::step_ns(double refresh_ns) const noexcept -> double {
    if (refresh_ns <= 0.0) return average_interval_ns_;
    const auto whole = std::max(1.0, std::round(average_interval_ns_ / refresh_ns)) * refresh_ns;
    return std::abs(average_interval_ns_ - whole) <= 0.1 * refresh_ns ? whole : average_interval_ns_;
}

auto frame_cadence_t::presentation_ns(std::uint64_t expected_ns, std::uint64_t refresh_period_ns) noexcept
    -> std::uint64_t {
    const auto refresh_ns = static_cast<double>(refresh_period_ns);
    const auto previous = previous_expected_ns_;
    previous_expected_ns_ = expected_ns;
    if (previous == 0 || expected_ns <= previous || expected_ns - previous > longest_interval_ns) {
        restart(refresh_ns);
        return previous_shown_ns_ = expected_ns;
    }
    const auto interval = static_cast<double>(expected_ns - previous);
    if (average_interval_ns_ <= 0.0) restart(interval);
    recent_intervals_ns_ = {recent_intervals_ns_[1], recent_intervals_ns_[2], interval};
    const auto usual = median(recent_intervals_ns_);
    average_interval_ns_ += (usual - average_interval_ns_) * interval_weight;
    const auto step = step_ns(refresh_ns);
    const auto error = static_cast<double>(expected_ns) - (static_cast<double>(previous_shown_ns_) + step);
    if (std::abs(error) > 3.0 * step) {
        // The frames have settled on another rate, or one of them took very long.
        average_interval_ns_ = usual;
        return previous_shown_ns_ = std::max(previous_shown_ns_, expected_ns);
    }
    const auto correction = std::clamp(error * error_weight, -maximum_bend * step, maximum_bend * step);
    return previous_shown_ns_ += static_cast<std::uint64_t>(std::llround(step + correction));
}

} // namespace wormedit::sys
