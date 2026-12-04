#include "sys/audio/scrub_controller.h"
#include "sys/audio/sdl_preview_output.h"
#include "sys/audio/sdl_scrub_output.h"

#include <wormedit/audio/source_registry.h>

#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_timer.h>
#include <catch2/catch_test_macros.hpp>

#include <array>
#include <optional>

namespace {

struct preview_audio_subsystem_t {
    preview_audio_subsystem_t() {
        REQUIRE(SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy"));
        REQUIRE(SDL_InitSubSystem(SDL_INIT_AUDIO));
    }
    ~preview_audio_subsystem_t() { SDL_QuitSubSystem(SDL_INIT_AUDIO); }
};

// A dummy-device preview of a silent one-minute schedule: its object has no source, so the
// clock runs on silence.
struct restart_mute_output_t {
    preview_audio_subsystem_t audio;
    wormedit::audio::decoded_source_registry_t sources;
    wormedit::audio::decoded_block_cache_t cache;
    wormedit::audio::transport_t transport{cache};
    wormedit::audio::preview_transport_bridge_t bridge{transport};
    wormedit::audio::preview_session_t session{sources, transport, bridge};
    wormedit::sys::sdl_preview_output_t output{session};
    wormedit::preview_schedule_t schedule{.sample_rate = wormedit::audio::output_sample_rate};

    restart_mute_output_t() {
        schedule.playable = {{.sample_frame = 0,
                              .object = wormedit::object_id_t{1},
                              .resource = wormedit::resource_id_t{1}}};
        REQUIRE(output.open());
    }
    ~restart_mute_output_t() {
        static_cast<void>(output.stop());
        output.close();
    }
    [[nodiscard]] auto start(std::uint64_t end_frame = wormedit::audio::output_sample_rate * 60U)
        -> bool {
        return static_cast<bool>(output.start(schedule, {}, {}, 0, end_frame));
    }
    // Services the output, as each frame does, until it stops or two seconds pass.
    [[nodiscard]] auto play_out() -> bool {
        const auto deadline = SDL_GetTicks() + 2'000;
        while (output.playing() && SDL_GetTicks() < deadline) {
            static_cast<void>(output.service());
            SDL_Delay(2);
        }
        return !output.playing();
    }
};

} // namespace

TEST_CASE("a restart mute request applies inside the next start or seek",
          "[integration][audio][sdl][preview]") {
    restart_mute_output_t fixture;
    fixture.output.mute_at_next_restart(true);
    REQUIRE(fixture.start());
    CHECK(fixture.output.muted());

    fixture.output.mute_at_next_restart(false);
    REQUIRE(fixture.output.seek(1'000));
    CHECK_FALSE(fixture.output.muted());
}

TEST_CASE("a restart mute request is used once and can be withdrawn",
          "[integration][audio][sdl][preview]") {
    restart_mute_output_t fixture;
    fixture.output.mute_at_next_restart(false);
    REQUIRE(fixture.start());
    fixture.output.set_muted(true);
    REQUIRE(fixture.output.seek(1'000));
    CHECK(fixture.output.muted());

    fixture.output.mute_at_next_restart(false);
    fixture.output.mute_at_next_restart(std::nullopt);
    REQUIRE(fixture.output.seek(2'000));
    CHECK(fixture.output.muted());
}

TEST_CASE("a preview that plays out its source reports it until stopped",
          "[integration][audio][sdl][preview]") {
    restart_mute_output_t fixture;
    // A tenth of a second, so it plays out quickly.
    REQUIRE(fixture.start(wormedit::audio::output_sample_rate / 10));
    CHECK_FALSE(fixture.output.ran_to_end());
    REQUIRE(fixture.play_out());
    CHECK(fixture.output.ran_to_end());
    static_cast<void>(fixture.output.stop());
    CHECK_FALSE(fixture.output.ran_to_end());
}

TEST_CASE("a new start clears a preview's report that it played out",
          "[integration][audio][sdl][preview]") {
    restart_mute_output_t fixture;
    REQUIRE(fixture.start(wormedit::audio::output_sample_rate / 10));
    REQUIRE(fixture.play_out());
    REQUIRE(fixture.start());
    CHECK_FALSE(fixture.output.ran_to_end());
}

namespace {

// The scrub controller over dummy outputs, with one silent segment of song to scrub.
struct scrub_hold_fixture_t {
    restart_mute_output_t preview;
    wormedit::sys::sdl_scrub_output_t scrub{preview.sources};
    wormedit::sys::scrub_controller_t controller{scrub, preview.output};
    std::array<wormedit::audio::scrub_segment_t, 1> segments{{{
        .source = {"fixture:missing", "scrub-hold"},
        .frame_count = wormedit::audio::output_sample_rate * 60U}}};

    scrub_hold_fixture_t() { REQUIRE(scrub.open()); }
    ~scrub_hold_fixture_t() { scrub.close(); }

    // One frame as service_scrub_audio sends it while a scroll holds the playhead at frame 1000
    // and two fingers rest on the pad.
    void frame(double now_seconds, bool scrolled, bool playing, bool ran_out) {
        controller.update({.now_seconds = now_seconds,
                           .scrolled = scrolled,
                           .playing = playing,
                           .playhead_held = true,
                           .preview_ran_out = ran_out,
                           .timeline_frame = 1'000,
                           .fingers = 2,
                           .segments = segments});
    }
};

} // namespace

TEST_CASE("resting fingers keep holding playback on the frame a held preview runs out",
          "[integration][audio][sdl][preview]") {
    scrub_hold_fixture_t fixture;
    fixture.frame(0.0, true, true, false);
    REQUIRE(fixture.controller.holds_playback());
    // Past scrub's idle time with no scroll: the record is held by the resting fingers. This frame
    // the muted preview has played out, before hold_scrolled_playhead restarts it.
    fixture.frame(0.3, false, false, true);
    CHECK(fixture.controller.holds_playback());
    CHECK(fixture.preview.output.muted());
}

TEST_CASE("a preview stopped some other way ends the scrub gesture",
          "[integration][audio][sdl][preview]") {
    scrub_hold_fixture_t fixture;
    fixture.frame(0.0, true, true, false);
    REQUIRE(fixture.controller.holds_playback());
    fixture.frame(0.3, false, false, false);
    CHECK_FALSE(fixture.controller.holds_playback());
    CHECK_FALSE(fixture.preview.output.muted());
}
