#include "sys/app/frame_cadence.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <numbers>

using namespace wormedit::sys;

namespace {
void expect(bool condition, const char* what) {
    if (condition) return;
    std::fprintf(stderr, "frame_cadence: %s\n", what);
    std::exit(1);
}
constexpr std::uint64_t start_ns = 1'000'000'000;

struct steps_t {
    double shortest{1e18}, longest{};
    double drift{}; // Of the last frame from when it was expected.
};

// Runs ten seconds of frames that wake up to `jitter_ns` off an even `interval_ns`, and reports
// the steps between display times once the first second has passed.
auto run(double interval_ns, double jitter_ns, std::uint64_t refresh_period_ns) -> steps_t {
    frame_cadence_t cadence;
    steps_t steps;
    std::uint64_t previous{};
    const auto frames = static_cast<int>(1e10 / interval_ns);
    for (int frame = 0; frame < frames; ++frame) {
        const auto even = static_cast<double>(start_ns) + frame * interval_ns;
        const auto expected = static_cast<std::uint64_t>(even + jitter_ns * std::sin(frame * std::numbers::e));
        const auto shown = cadence.presentation_ns(expected, refresh_period_ns);
        if (frame * interval_ns > 1e9) {
            const auto step = static_cast<double>(shown - previous);
            steps.shortest = std::min(steps.shortest, step);
            steps.longest = std::max(steps.longest, step);
        }
        previous = shown;
        steps.drift = static_cast<double>(shown) - even;
    }
    return steps;
}

void expect_even(const steps_t& steps, double interval_ns, const char* what) {
    expect(steps.shortest > interval_ns * 0.985 && steps.longest < interval_ns * 1.015, what);
    expect(std::abs(steps.drift) < interval_ns * 0.1, what);
}

// Sixty even frames, one `late` refreshes late, sixty more: no step after it may stand out.
void expect_recovery(int late, const char* what) {
    frame_cadence_t cadence;
    constexpr std::uint64_t refresh = 16'666'667;
    auto expected = start_ns;
    auto previous = expected;
    for (int frame = 0; frame < 120; ++frame) {
        const auto shown = cadence.presentation_ns(expected, refresh);
        const auto step = static_cast<double>(shown - previous);
        if (frame > 60) expect(step > refresh * 0.94 && step < refresh * 1.06, what);
        previous = shown;
        expected += refresh * static_cast<std::uint64_t>(frame == 59 ? 1 + late : 1);
    }
}
// A slow frame that the next ones catch up with from the display's queue, as on Linux at 144 Hz.
void expect_even_after_a_caught_up_frame() {
    frame_cadence_t cadence;
    constexpr double refresh = 6'951'000;
    auto expected = static_cast<double>(start_ns);
    auto previous = start_ns;
    for (int frame = 0; frame < 400; ++frame) {
        const auto shown = cadence.presentation_ns(static_cast<std::uint64_t>(expected), static_cast<std::uint64_t>(refresh));
        const auto step = static_cast<double>(shown - previous);
        if (frame > 60) expect(std::abs(step - refresh) < refresh * 0.06, "frames that catch up do not slow the picture");
        previous = shown;
        const auto since = frame % 100;
        expected += since == 0 ? refresh + 14e6 : since <= 7 ? refresh - 2e6 : refresh;
    }
}
// Frames that keep taking one, one and two refreshes, as when the display is a little too fast.
void expect_no_jumps_among_missed_refreshes() {
    frame_cadence_t cadence;
    constexpr std::uint64_t refresh = 8'333'333;
    auto expected = start_ns;
    auto previous = expected;
    for (int frame = 0; frame < 3000; ++frame) {
        const auto shown = cadence.presentation_ns(expected, refresh);
        const auto step = static_cast<double>(shown - previous);
        const auto drift = std::abs(static_cast<double>(shown) - static_cast<double>(expected));
        if (frame > 60) {
            expect(step > refresh * 1.2 && step < refresh * 1.5, "regularly missed refreshes give even steps");
            expect(drift < refresh, "and the picture keeps up with them");
        }
        previous = shown;
        expected += refresh * (frame % 3 == 2 ? 2 : 1);
    }
}
} // namespace

int main() {
    constexpr double at_60 = 1e9 / 60, at_144 = 1e9 / 144;
    expect_even(run(at_60, 1e6, static_cast<std::uint64_t>(at_60)), at_60, "even at 60 Hz with 1 ms of jitter");
    expect_even(run(at_144, 5e5, static_cast<std::uint64_t>(at_144)), at_144, "even at 144 Hz");
    expect_even(run(at_60 * 2, 1e6, static_cast<std::uint64_t>(at_60)), at_60 * 2, "even at every second refresh");
    expect_recovery(1, "a dropped frame does not disturb the ones after it");
    expect_recovery(2, "nor do two");
    expect_recovery(4, "nor a long hitch");
    expect_no_jumps_among_missed_refreshes();
    expect_even_after_a_caught_up_frame();
    expect_even(run(1e9 / 100, 0, static_cast<std::uint64_t>(at_144)), 1e9 / 100, "even with a variable refresh rate");
    expect_even(run(at_60, 5e5, 0), at_60, "even with an unknown refresh rate");
    // A display that really runs a little faster than it says is followed.
    expect_even(run(at_60 * 0.999, 0, static_cast<std::uint64_t>(at_60)), at_60 * 0.999, "follows the real rate");

    frame_cadence_t cadence;
    constexpr auto refresh = static_cast<std::uint64_t>(at_60);
    expect(cadence.presentation_ns(start_ns, refresh) == start_ns, "the first frame is taken as it is");
    constexpr auto resumed = start_ns + 700'000'000;
    expect(cadence.presentation_ns(resumed, refresh) == resumed, "a sleeping loop starts over");
    const auto late = cadence.presentation_ns(resumed + 5 * refresh, refresh);
    expect(late == resumed + 5 * refresh, "a long hitch is caught up at once");
    std::puts("frame_cadence: ok");
}
