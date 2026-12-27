#include "sys/app/frame_cadence.h"

#include <algorithm>
#include <cmath>
#include <span>

namespace wormedit::sys {
namespace {

// A longer gap means the loop slept, so the next frame starts a new sequence.
constexpr std::uint64_t longest_interval_ns = 100'000'000;
// The share of the timing error each frame takes in. Small enough that jitter of a millisecond
// moves the picture by a twentieth of that. The interval is an average already.
constexpr double interval_weight = 0.2;
constexpr double error_weight = 0.05;
// How many intervals tell the rate at the start of a sequence.
constexpr std::size_t rate_known_after = 4;
// The share of a step a correction may add or remove.
constexpr double maximum_bend = 0.05;

// One slow frame among steady ones says nothing about their rate. Several do, as when every third
// one misses a refresh; leaving those out would put the picture further behind with each of them.
// The frames after a slow one may catch up with it, and then belong with it. `expected`, the rate so far, tells
// which it is, and stands in while there is only a slow one.
auto usual_interval(std::span<const double> intervals, double expected) noexcept -> double {
    double sum{}, longest{}, second{};
    for (const auto interval : intervals) {
        sum += interval;
        second = std::max(second, std::min(interval, longest));
        longest = std::max(longest, interval);
    }
    const auto count = static_cast<double>(intervals.size());
    if (intervals.size() == 1) return longest > 1.5 * expected ? expected : longest;
    const auto all = sum / count, others = (sum - longest) / (count - 1);
    return longest > 1.5 * second && std::abs(others - expected) < std::abs(all - expected) ? others : all;
}

} // namespace

void frame_cadence_t::restart(double interval_ns) noexcept {
    average_interval_ns_ = interval_ns;
    intervals_ = 0;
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
    recent_intervals_ns_[intervals_++ % recent_intervals_ns_.size()] = interval;
    const auto known = std::min(intervals_, recent_intervals_ns_.size());
    const auto usual = usual_interval(std::span{recent_intervals_ns_}.first(known), average_interval_ns_);
    // The first intervals count evenly, so a sequence settles quickly.
    average_interval_ns_ += (usual - average_interval_ns_) *
        std::max(interval_weight, 1.0 / static_cast<double>(intervals_));
    const auto step = step_ns(refresh_ns);
    const auto error = static_cast<double>(expected_ns) - (static_cast<double>(previous_shown_ns_) + step);
    if (intervals_ < rate_known_after || std::abs(error) > 3.0 * step) {
        // The rate is not known yet, or the frames have settled on another, or one took very long.
        average_interval_ns_ = usual;
        return previous_shown_ns_ = std::max(previous_shown_ns_, expected_ns);
    }
    const auto correction = std::clamp(error * error_weight, -maximum_bend * step, maximum_bend * step);
    return previous_shown_ns_ += static_cast<std::uint64_t>(std::llround(step + correction));
}

} // namespace wormedit::sys
