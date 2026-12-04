#include "sys/audio/sdl_preview_output.h"

#include <wormedit/audio/source_registry.h>

#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>
#include <catch2/catch_test_macros.hpp>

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
    [[nodiscard]] auto start() -> bool {
        return static_cast<bool>(
            output.start(schedule, {}, {}, 0, wormedit::audio::output_sample_rate * 60U));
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
