#include <wormedit/audio/presentation_clock.h>
#include <wormedit/audio/playback_rate.h>

#include <algorithm>
#include <cmath>

namespace wormedit::audio {
namespace {

constexpr double nanoseconds_per_millisecond = 1'000'000.0;
// Reports are averaged over about this long, which hides block jitter and still follows a
// device whose clock runs slightly fast or slow.
constexpr double averaging_time_ns = 2'000 * nanoseconds_per_millisecond;
// The share of normal speed a correction may add or remove.
constexpr double maximum_bend = 0.02;

auto is_same_clock(const playhead_state_t& before, const playhead_state_t& after) noexcept -> bool {
    return before.active && before.generation == after.generation &&
        before.start_frame == after.start_frame && before.rate_index == after.rate_index &&
        before.loop_end_frame == after.loop_end_frame &&
        (after.loop_end_frame > after.start_frame ||
         before.transport_generation == after.transport_generation);
}

// Nothing is waiting to be heard: the output is still starting, or it ran dry.
auto is_dry(const playhead_state_t& report) noexcept -> bool {
    return report.rendered_frame <= report.unwrapped_frame;
}

auto queued_frames(const playhead_state_t& report) noexcept -> double {
    return is_dry(report) ? 0.0 : static_cast<double>(report.rendered_frame - report.unwrapped_frame);
}

auto signed_ns(std::uint64_t from, std::uint64_t to) noexcept -> double {
    return to >= from ? static_cast<double>(to - from) : -static_cast<double>(from - to);
}

// The last frame the clock may show on the strength of `report`. A display time lies ahead of
// the audio, so it normally passes what is rendered so far; only a report that stays the last
// one for much longer than its block means the output stalled.
auto furthest_frame(const playhead_state_t& report, double frames_per_ns) noexcept -> double {
    if (report.source_finished || is_dry(report)) return static_cast<double>(report.rendered_frame);
    const auto millisecond = frames_per_ns * nanoseconds_per_millisecond;
    return static_cast<double>(report.unwrapped_frame) + 50 * millisecond +
        std::clamp(queued_frames(report), 50 * millisecond, 200 * millisecond);
}

} // namespace

void presentation_clock_t::restart(const playhead_state_t& report) noexcept {
    line_frame_ = static_cast<double>(report.unwrapped_frame);
    line_time_ns_ = report.report_time_ns;
    correction_ = 0.0;
    reports_ = 1;
}

auto presentation_clock_t::position_at(std::uint64_t time_ns, double frames_per_ns) const noexcept -> double {
    return line_frame_ + signed_ns(line_time_ns_, time_ns) * frames_per_ns;
}

void presentation_clock_t::observe(const playhead_state_t& report, double frames_per_ns) noexcept {
    const auto error = static_cast<double>(report.unwrapped_frame) -
        (position_at(report.report_time_ns, frames_per_ns) + correction_);
    const auto largest_jitter = std::max(100 * nanoseconds_per_millisecond * frames_per_ns,
                                         1.5 * queued_frames(report));
    if (is_dry(report) || std::abs(error) > largest_jitter) {
        restart(report);
        return;
    }
    // The first reports are averaged evenly, so the line settles quickly.
    ++reports_;
    const auto interval_ns = std::max(0.0, signed_ns(previous_.report_time_ns, report.report_time_ns));
    correction_ += error * std::min(1.0, std::max(1.0 / static_cast<double>(reports_),
                                                  interval_ns / averaging_time_ns));
}

void presentation_clock_t::advance(std::uint64_t presentation_ns, double frames_per_ns) noexcept {
    if (presentation_ns <= line_time_ns_) return;
    const auto distance = signed_ns(line_time_ns_, presentation_ns) * frames_per_ns;
    const auto bend = std::clamp(correction_, -maximum_bend * distance, maximum_bend * distance);
    line_frame_ += distance + bend;
    line_time_ns_ = presentation_ns;
    correction_ -= bend;
}

auto presentation_clock_t::frame(const playhead_state_t& report,
                                 std::uint64_t presentation_ns,
                                 std::uint32_t sample_rate) noexcept -> std::uint64_t {
    if (!report.active || report.report_time_ns == 0 || presentation_ns == 0 || sample_rate == 0) {
        reset();
        return report.timeline_frame;
    }
    const auto rate = playback_rate(report.rate_index).value_or(rational_t{1, 1});
    const auto frames_per_ns = static_cast<double>(sample_rate) * static_cast<double>(rate.numerator) /
        (1'000 * nanoseconds_per_millisecond * static_cast<double>(rate.denominator));
    if (!is_same_clock(previous_, report)) {
        restart(report);
        shown_frame_ = 0;
    } else if (report.report_time_ns != previous_.report_time_ns) {
        observe(report, frames_per_ns);
    }
    previous_ = report;
    advance(presentation_ns, frames_per_ns);
    const auto position = std::clamp(line_frame_, 0.0, furthest_frame(report, frames_per_ns));
    shown_frame_ = std::max(shown_frame_, static_cast<std::uint64_t>(position));
    if (report.loop_end_frame > report.start_frame && shown_frame_ >= report.start_frame)
        return report.start_frame + (shown_frame_ - report.start_frame) %
            (report.loop_end_frame - report.start_frame);
    return shown_frame_;
}

} // namespace wormedit::audio
