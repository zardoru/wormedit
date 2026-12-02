#include "ui/nuklear/compose/compose_state.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cmath>
#include <limits>
#include <source_location>

namespace {
void expect_inline(bool condition, std::source_location where = std::source_location::current()) {
    INFO("inline check caller line " << where.line());
    CHECK(condition);
}
} // namespace

TEST_CASE("Pinch ratios preserve begin anchor and end-frame updates", "[frontend][pinch]") {
    using phase = worm_ui_nuklear_pinch_phase_t;
    worm_ui_nuklear_pinch_gesture_t gesture;
    worm_ui_nuklear_pinch_input(gesture, phase::update, 1.2, 1, 2, 7, 9);
    expect_inline(gesture.count == 0);
    worm_ui_nuklear_pinch_input(gesture, phase::begin, 0, 120, 240, 7, 9);
    worm_ui_nuklear_pinch_input(gesture, phase::update, 1.01, 800, 900, 7, 9);
    worm_ui_nuklear_pinch_input(gesture, phase::update, 0.99, 900, 800, 7, 9);
    worm_ui_nuklear_pinch_input(gesture, phase::end, 0, 0, 0, 7, 9);
    expect_inline(!gesture.active && gesture.count == 2);
    expect_inline(gesture.pending[0].factor == 1.01);
    expect_inline(gesture.pending[1].factor == 0.99);
    expect_inline(gesture.pending[0].mouse_x == 120 && gesture.pending[1].mouse_y == 240);
    gesture.count = 0; // Frame drain preserves lifecycle, not a synthetic new BEGIN.
    worm_ui_nuklear_pinch_input(gesture, phase::update, 2, 0, 0, 7, 9);
    expect_inline(gesture.count == 0);
}

TEST_CASE("Pinch invalid ratios and context changes cancel retained input; overflow folds into the last update", "[frontend][pinch]") {
    using phase = worm_ui_nuklear_pinch_phase_t;
    const auto invalid = GENERATE(0.0, -1.0, std::numeric_limits<double>::infinity(),
        std::numeric_limits<double>::quiet_NaN());
    worm_ui_nuklear_pinch_gesture_t gesture;
    worm_ui_nuklear_pinch_input(gesture, phase::begin, 0, 10, 20, 7, 9);
    worm_ui_nuklear_pinch_input(gesture, phase::update, invalid, 0, 0, 7, 9);
    expect_inline(!gesture.active && gesture.count == 0);
    worm_ui_nuklear_pinch_input(gesture, phase::begin, 0, 10, 20, 7, 9);
    worm_ui_nuklear_pinch_input(gesture, phase::update, 1.1, 0, 0, 7, 10);
    expect_inline(!gesture.active && gesture.count == 0);
    worm_ui_nuklear_pinch_input(gesture, phase::begin, 0, 10, 20, 7, 9);
    for (std::size_t i = 0; i < gesture.pending.size(); ++i)
        worm_ui_nuklear_pinch_input(gesture, phase::update, 1.1, 0, 0, 7, 9);
    expect_inline(gesture.count == gesture.pending.size());
    // A consumer that fell behind keeps the gesture: the overflow folds into the last update.
    worm_ui_nuklear_pinch_input(gesture, phase::update, 1.1, 0, 0, 7, 9);
    expect_inline(gesture.active && gesture.count == gesture.pending.size());
    expect_inline(std::abs(gesture.pending.back().factor - 1.21) < 1e-12);
    expect_inline(gesture.pending.back().mouse_x == 10 && gesture.pending.back().mouse_y == 20);
    worm_ui_nuklear_pinch_input(gesture, phase::update, 1e200, 0, 0, 7, 9);
    worm_ui_nuklear_pinch_input(gesture, phase::update, 1e200, 0, 0, 7, 9);
    expect_inline(!gesture.active && gesture.count == 0);
    // A second pinch that begins while the queue is still full has another anchor: it is not folded.
    worm_ui_nuklear_pinch_input(gesture, phase::begin, 0, 10, 20, 7, 9);
    for (std::size_t i = 0; i < gesture.pending.size(); ++i)
        worm_ui_nuklear_pinch_input(gesture, phase::update, 1.1, 0, 0, 7, 9);
    worm_ui_nuklear_pinch_input(gesture, phase::end, 0, 0, 0, 7, 9);
    worm_ui_nuklear_pinch_input(gesture, phase::begin, 0, 210, 290, 7, 9);
    worm_ui_nuklear_pinch_input(gesture, phase::update, 1.1, 0, 0, 7, 9);
    // The first gesture's queue compacts to one update to make room; the new anchor is queued.
    expect_inline(gesture.active && gesture.count == 2);
    expect_inline(std::abs(gesture.pending[0].factor - std::pow(1.1, gesture.pending.size())) < 1e-9);
    expect_inline(gesture.pending[0].mouse_x == 10 && gesture.pending[1].mouse_x == 210 &&
                  gesture.pending[1].mouse_y == 290 && gesture.pending[1].factor == 1.1);
    worm_ui_nuklear_pinch_input(gesture, phase::begin, 0, 10, 20, 7, 9);
    worm_ui_nuklear_pinch_input(gesture, phase::update, 1.1, 0, 0, 7, 9);
    worm_ui_nuklear_pinch_input(gesture, phase::cancel, 0, 0, 0, 7, 9);
    expect_inline(!gesture.active && gesture.count == 0);
}
