#include "session_window_overloads.h"

#include <catch2/catch_test_macros.hpp>

using namespace wormedit;
using namespace wormedit::sys;

namespace {
void expect_keep_pitch(bool value) { CHECK(value); }
}

TEST_CASE("Applying saved transport fields preserves unrelated session playback settings",
          "[sys][commands][options][transport-preferences]") {
    application_command_state_t state;
    auto preferences = program_preferences_t::with_defaults();
    auto previous = preferences.audio;
    int rate_calls{}, pitch_calls{};
    test_transport_t transport{state};
    transport.change_rate = [&](rational_t) { ++rate_calls; return true; };
    transport.change_keep_pitch = [&](bool) { ++pitch_calls; return true; };
    initialize_preferred_transport(preferences, state, &previous);
    expect_keep_pitch(rate_calls == 0 && pitch_calls == 0);
    preferences.audio.metronome_volume = 20;
    initialize_preferred_transport(preferences, state, &previous);
    expect_keep_pitch(rate_calls == 0 && pitch_calls == 0);
    preferences.audio.keep_pitch = true;
    initialize_preferred_transport(preferences, state, &previous);
    expect_keep_pitch(rate_calls == 0 && pitch_calls == 1);
    expect_keep_pitch(state.preferences.transport_keep_pitch);
    previous = preferences.audio;
    state.preferences.transport_keep_pitch = false;
    preferences.audio.playback_rate = {1, 2};
    initialize_preferred_transport(preferences, state, &previous);
    expect_keep_pitch(rate_calls == 1 && pitch_calls == 1);
    expect_keep_pitch(!state.preferences.transport_keep_pitch);
}
