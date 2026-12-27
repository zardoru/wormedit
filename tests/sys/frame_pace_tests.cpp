#include "sys/app/frame_pace.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>

using namespace wormedit::sys;

namespace {
void expect(bool condition, const char* what) {
    if (condition) return;
    std::fprintf(stderr, "frame_pace: %s\n", what);
    std::exit(1);
}
constexpr std::uint64_t at_60 = 16'666'667, at_120 = 8'333'333, at_144 = 6'944'444, at_240 = 4'166'667;

// A display that gets every third frame one refresh late, unless frames are held for longer.
struct display_t {
    std::uint64_t refresh_ns{};
    bool is_too_fast{true};
    frame_pace_t pace{};
    std::uint64_t now_ns{1'000'000'000};
    std::uint32_t refreshes{1};
    std::uint32_t changes{};
    int frame{};

    void play(double seconds) {
        const auto end = now_ns + static_cast<std::uint64_t>(seconds * 1e9);
        while (now_ns < end) {
            const auto shown = pace.refreshes_per_frame(now_ns, refresh_ns);
            changes += shown != refreshes;
            refreshes = shown;
            const bool late = is_too_fast && refreshes == 1 && ++frame % 3 == 0;
            now_ns += refresh_ns * (refreshes + (late ? 1 : 0));
        }
    }
};

void expect_even_displays_keep_their_rate() {
    for (const auto refresh : {at_60, at_120, at_144, at_240}) {
        display_t display{.refresh_ns = refresh, .is_too_fast = false};
        display.play(30);
        expect(display.changes == 0, "frames that arrive on time are not held");
    }
}
void expect_missed_refreshes_are_held() {
    for (const auto refresh : {at_120, at_144, at_240}) {
        display_t display{.refresh_ns = refresh};
        display.play(1);
        expect(display.refreshes == 2, "frames that keep missing refreshes are held");
        display.now_ns += 5'000'000'000;
        display.play(0.1);
        expect(display.refreshes == 2, "a pause does not start over");
    }
    display_t slow{.refresh_ns = at_60};
    slow.play(5);
    expect(slow.changes == 0, "a 60 Hz display is never held to 30");
}
void expect_retries_to_become_rare() {
    display_t display{.refresh_ns = at_120};
    display.play(300);
    // Held once and tried again after 10, 20, 40, 80 and 120 seconds, twice a change each.
    expect(display.changes >= 7 && display.changes <= 11, "the full rate is tried less and less often");
    display.is_too_fast = false;
    display.play(125);
    expect(display.refreshes == 1, "and kept once it works");
}
void expect_steady_half_rate_is_left_alone() {
    frame_pace_t pace;
    std::uint64_t now = 1'000'000'000;
    for (int frame = 0; frame < 600; ++frame, now += 2 * at_120)
        expect(pace.refreshes_per_frame(now, at_120) == 1, "a system that already shows every second refresh");
    expect(pace.refreshes_per_frame(now, 0) == 1, "an unknown display");
}
} // namespace

int main() {
    expect_even_displays_keep_their_rate();
    expect_missed_refreshes_are_held();
    expect_retries_to_become_rare();
    expect_steady_half_rate_is_left_alone();
    expect(minimum_presentation_ns(1, at_120) == 0, "no limit at the full rate");
    expect(minimum_presentation_ns(2, 8'000'000) == 12'000'000, "between one refresh and two");
    std::puts("frame_pace: ok");
}
