#include "interaction_test_fixture.h"

using namespace wormedit;
using namespace wormedit::interaction_test;

namespace {
auto step(document_history_t& history, editor_interaction_state_t& state,
          interaction_direction_t direction) -> std::uint64_t {
    REQUIRE(dispatch_editor_action(history, state, cycle_edit_snap_action_t{direction}));
    return state.active_snap_denominator;
}
} // namespace

TEST_CASE("Snap steps go by value, not preference order", "[unit][core][interaction][snap]") {
    auto history = document_history_t::from(make_song());
    auto state = make_state(history); // preferences list 1/4, 1/8, 1/6, in that order
    REQUIRE(state.active_snap_denominator == 4);
    CHECK(step(history, state, interaction_direction_t::forward) == 6);
    CHECK(step(history, state, interaction_direction_t::forward) == 8);
    CHECK(step(history, state, interaction_direction_t::backward) == 6);
    CHECK(step(history, state, interaction_direction_t::backward) == 4);
}

TEST_CASE("Snap steps stop at the finest and coarsest grids", "[unit][core][interaction][snap]") {
    auto history = document_history_t::from(make_song());
    auto state = make_state(history);
    CHECK(step(history, state, interaction_direction_t::backward) == 4); // no wrap to the finest
    (void)step(history, state, interaction_direction_t::forward);
    (void)step(history, state, interaction_direction_t::forward);
    CHECK(step(history, state, interaction_direction_t::forward) == 8); // no wrap to the coarsest
}
