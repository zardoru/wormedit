#include "sdl_preview_output_fixture.h"

#include <wormedit/audio/source_registry.h>

#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_timer.h>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <limits>
#include <span>
#include <thread>
#include <vector>

using namespace wormedit::test::sdl_preview;

namespace {
void exercise_background_refill() {
    using namespace wormedit;
    using namespace wormedit::audio;
    decoded_source_registry_t sources;
    const auto registered = sources.create_generated_source({
        .source = {"generated:worker440Hz", "refill-test-v1"},
        .interleaved_stereo = generated_sine(44100 * 2)});
    expect_pitch(static_cast<bool>(registered));
    decoded_block_cache_t cache;
    transport_t transport{cache};
    preview_transport_bridge_t bridge{transport};
    preview_session_t session{sources, transport, bridge};
    sys::sdl_preview_output_t output{session};
    expect_pitch(output.open());
    device_capture_t capture{output.audio_device_id()};
    preview_schedule_t schedule{.sample_rate = output_sample_rate};
    schedule.playable = {{.sample_frame = 0, .object = object_id_t{1}, .resource = resource_id_t{1}}};
    const preview_object_source_binding_t binding{.object = object_id_t{1},
        .voices = {{.source = registered->source, .frame_count = 44100 * 2}}};
    expect_pitch(static_cast<bool>(output.start(schedule, std::span{&binding, 1})));
    // Stop at the asserted 30,000-frame bound without servicing from the frame thread.
    const auto deadline = SDL_GetTicks() + 2000;
    while (capture.count.load(std::memory_order_acquire) < 30000 && SDL_GetTicks() < deadline)
        SDL_Delay(2);
    capture.detach();
    const auto count = capture.count.load();
    expect_pitch(count >= 30000);
    const auto samples = std::span(capture.samples).first(count).last(4096);
    const auto maximum = *std::ranges::max_element(samples, {}, [](float value) { return std::abs(value); });
    expect_pitch(std::abs(maximum) > 0.9);
    const auto service = output.service();
    expect_pitch(service && !service->status.has_failure());
    expect_pitch(service->telemetry.silenced_voices == 0);
    static_cast<void>(output.stop());
    std::array<float, 256> silence;
    silence.fill(1.0F);
    const auto rendered = session.render_frames(silence);
    expect_pitch(rendered.status.is_in_phase(session_render_phase_t::stopped));
    expect_pitch(std::ranges::all_of(silence, [](float value) { return value == 0.0F; }));
}

void check_preview_seek_refill(wormedit::sys::sdl_preview_output_t& output, std::uint64_t seek) {
    using namespace wormedit::audio;
    const auto sought = output.seek((seek % 4) * 4096);
    INFO("seek iteration " << seek << " status " << (sought.error ? static_cast<int>(sought.error->code) : -1)
         << " message " << sought.message());
    const auto* detail = sought.session
        ? (*sought.session ? &sought.session->value().detail : &sought.session->error().detail)
        : nullptr;
    const auto session_status = sought.session
        ? (*sought.session ? -1 : static_cast<int>(sought.session->error().code))
        : -1;
    const auto bridge_status = detail && detail->bridge
        ? (*detail->bridge ? -1 : static_cast<int>(detail->bridge->error()))
        : -1;
    INFO("session status " << session_status);
    INFO("bridge status " << bridge_status);
    expect_pitch(static_cast<bool>(sought));
    SDL_Delay(2);
    const auto service = output.service();
    expect_pitch(!service || !service->status.has_failure());
}

void exercise_refill_generations() {
    using namespace wormedit;
    using namespace wormedit::audio;
    decoded_source_registry_t sources;
    const auto registered = sources.create_generated_source({
        .source = {"generated:seek440Hz", "refill-test-v1"},
        .interleaved_stereo = generated_sine(44100)});
    expect_pitch(static_cast<bool>(registered));
    decoded_block_cache_t cache;
    transport_t transport{cache};
    preview_transport_bridge_t bridge{transport};
    preview_session_t session{sources, transport, bridge};
    sys::sdl_preview_output_t output{session};
    expect_pitch(output.open());
    preview_schedule_t schedule{.sample_rate = output_sample_rate};
    schedule.music = preview_schedule_t::music_event_t{
        .resource = resource_id_t{1}, .frame_count = 44100};
    const preview_object_source_binding_t binding{
        .object = object_id_t{std::numeric_limits<std::uint64_t>::max()},
        .voices = {{.source = registered->source, .frame_count = 44100}}};
    expect_pitch(static_cast<bool>(output.start(schedule, std::span{&binding, 1})));
    for (std::uint64_t seek = 0; seek < 20; ++seek)
        check_preview_seek_refill(output, seek);
    static_cast<void>(output.stop());
    expect_pitch(!session.is_active() && !output.playing());
    SDL_Delay(20);
    expect_pitch(!output.service());
    expect_pitch(static_cast<bool>(output.start(schedule, std::span{&binding, 1})));
    SDL_Delay(20);
    const auto service = output.service();
    expect_pitch(!service || !service->status.has_failure());
    static_cast<void>(output.stop());
    output.close();
    expect_pitch(output.open());
    expect_pitch(static_cast<bool>(output.start(schedule, std::span{&binding, 1})));
    static_cast<void>(output.stop());
}

void exercise_pending_refill_failure() {
    using namespace wormedit;
    using namespace wormedit::audio;
    decoded_source_registry_t sources;
    const auto registered = sources.create_generated_source({
        .source = {"generated:failure440Hz", "refill-test-v1"},
        .interleaved_stereo = generated_sine(44100 * 2)});
    expect_pitch(static_cast<bool>(registered));
    decoded_block_cache_t cache;
    transport_t transport{cache};
    preview_transport_bridge_t bridge{transport};
    preview_session_t session{sources, transport, bridge};
    sys::sdl_preview_output_t output{session};
    expect_pitch(output.open());
    preview_schedule_t schedule{.sample_rate = output_sample_rate};
    schedule.playable = {{.sample_frame = 0, .object = object_id_t{1}, .resource = resource_id_t{1}}};
    const preview_object_source_binding_t binding{.object = object_id_t{1},
        .voices = {{.source = registered->source, .frame_count = 44100 * 2}}};
    expect_pitch(static_cast<bool>(output.start(schedule, std::span{&binding, 1})));
    expect_pitch(wait_for_silent_preview_frame(session, output));
    expect_pitch(sources.remove(registered->asset));
    // The missing next block drops the voice and completes the session; the
    // unread worker failure must survive that completion until the frame reads it.
    SDL_Delay(800);
    expect_pitch(!session.is_active());
    const auto failed = output.service();
    expect_pitch(failed && failed->status.has_failure() && failed->status.has_failure(wormedit::failure_code_t::pump_failed));
    expect_pitch(failed->pump && !failed->pump->status.is_in_phase(
        ::wormedit::audio::preview_session_pump_phase_t::ready) && failed->pump->status == wormedit::failure_code_t::decode_failed);
    static_cast<void>(output.stop());
}
} // namespace

TEST_CASE("SDL refill worker advances through prime windows without frame service and hard Stop stays silent",
          "[integration][audio][sdl][preview][refill]") {
    REQUIRE(SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy"));
    REQUIRE(SDL_SetHint(SDL_HINT_AUDIO_FREQUENCY, "44100"));
    REQUIRE(SDL_InitSubSystem(SDL_INIT_AUDIO));
    const preview_audio_subsystem_t audio_subsystem;
    exercise_background_refill();
}

TEST_CASE("SDL refill worker discards obsolete seek Stop and reopen generations",
          "[integration][audio][sdl][preview][refill]") {
    REQUIRE(SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy"));
    REQUIRE(SDL_SetHint(SDL_HINT_AUDIO_FREQUENCY, "44100"));
    REQUIRE(SDL_InitSubSystem(SDL_INIT_AUDIO));
    const preview_audio_subsystem_t audio_subsystem;
    exercise_refill_generations();
}

TEST_CASE("SDL refill failure remains readable after its session has completed",
          "[integration][audio][sdl][preview][refill][failure]") {
    REQUIRE(SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy"));
    REQUIRE(SDL_SetHint(SDL_HINT_AUDIO_FREQUENCY, "44100"));
    REQUIRE(SDL_InitSubSystem(SDL_INIT_AUDIO));
    const preview_audio_subsystem_t audio_subsystem;
    exercise_pending_refill_failure();
}

namespace {
auto preview_stress_step(wormedit::sys::sdl_preview_output_t& output,
    wormedit::audio::preview_session_t& session, const wormedit::preview_schedule_t& schedule,
    const wormedit::audio::preview_object_source_binding_t& binding, unsigned iteration) -> bool {
    switch (iteration % 4) {
    case 0:
        return static_cast<bool>(output.start(schedule, std::span{&binding, 1}));
    case 1:
        return static_cast<bool>(output.seek((iteration * 127U) % binding.voices.front().frame_count));
    case 2: {
        const auto rates = wormedit::audio::playback_rates;
        const auto changed = output.set_playback_rate(rates[(iteration / 4) % rates.size()]) &&
                             output.set_keep_pitch((iteration / 8) % 2 != 0);
        SDL_Delay(2); // Allow real callbacks to overlap subsequent control operations.
        return changed;
    }
    default: {
        static_cast<void>(output.stop());
        std::array<float, 64> samples;
        samples.fill(1.0F);
        static_cast<void>(session.render_frames(samples));
        return !session.is_active() && std::ranges::all_of(samples, [](float value) { return value == 0.0F; });
    }
    }
}

auto preview_lock_order_stress() -> bool {
    using namespace wormedit;
    using namespace wormedit::audio;
    decoded_source_registry_t sources;
    const auto registered = sources.create_source({
        .asset = asset_id_t{1}, .path = fixture_path("polyphonic-chord.ogg"),
        .source = {"fixture:polyphonic-chord.ogg", "lock-order-stress"}});
    if (!registered || registered->output_frame_count == 0) return false;
    decoded_block_cache_t cache;
    transport_t transport{cache};
    preview_transport_bridge_t bridge{transport};
    preview_session_t session{sources, transport, bridge};
    wormedit::sys::sdl_preview_output_t output{session};
    if (!output.open()) return false;
    preview_schedule_t schedule{.sample_rate = output_sample_rate};
    schedule.playable = {{.sample_frame = 0, .object = object_id_t{1}, .resource = resource_id_t{1}}};
    const preview_object_source_binding_t binding{
        .object = object_id_t{1}, .voices = {{.source = registered->source,
            .frame_count = registered->output_frame_count}}};
    if (!output.start(schedule, std::span{&binding, 1}) ||
        !wait_for_silent_preview_frame(session, output)) return false;
    // Four operations per cycle, nine rates and four pitch phases cover the full pattern.
    constexpr auto transition_count = 4 * 4 * playback_rates.size();
    for (unsigned iteration = 0; iteration < transition_count; ++iteration)
        if (!preview_stress_step(output, session, schedule, binding, iteration)) return false;
    return true;
}
} // namespace

TEST_CASE("SDL preview completes every concurrent seek start Stop and rate transition",
          "[integration][audio][sdl][preview][lock-order]") {
    REQUIRE(SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy"));
    REQUIRE(SDL_InitSubSystem(SDL_INIT_AUDIO));
    const preview_audio_subsystem_t audio_subsystem;
    CHECK(preview_lock_order_stress());
}

namespace {
auto exercise_preview_worker_closes(wormedit::sys::sdl_preview_output_t& output,
                                    wormedit::audio::preview_session_t& session,
                                    const wormedit::preview_schedule_t& schedule,
                                    const wormedit::audio::preview_object_source_binding_t& binding) -> bool {
    // Repeat both initial-idle and post-Stop closure after reopening.
    for (unsigned iteration = 0; iteration < 2; ++iteration) {
        if (!output.open()) return false;
        output.close(); // Worker may be entering its initial idle wait.
        if (!output.open() || !output.start(schedule, std::span{&binding, 1})) return false;
        static_cast<void>(output.stop());
        output.close(); // Worker may be entering its wait after Stop.
        if (output.available() || session.is_active()) return false;
    }
    return true;
}
} // namespace

TEST_CASE("SDL preview repeatedly closes idle and stopped refill workers",
          "[integration][audio][sdl][preview][lock-order]") {
    using namespace wormedit;
    using namespace wormedit::audio;
    REQUIRE(SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy"));
    REQUIRE(SDL_InitSubSystem(SDL_INIT_AUDIO));
    const preview_audio_subsystem_t audio_subsystem;
    decoded_source_registry_t sources;
    const auto registered = sources.create_generated_source({
        .source = {"generated:shutdown", "shutdown-v1"},
        .interleaved_stereo = generated_sine(11025)});
    REQUIRE(registered);
    decoded_block_cache_t cache;
    transport_t transport{cache};
    preview_transport_bridge_t bridge{transport};
    preview_session_t session{sources, transport, bridge};
    sys::sdl_preview_output_t output{session};
    preview_schedule_t schedule{.sample_rate = output_sample_rate};
    schedule.playable = {{.sample_frame = 0, .object = object_id_t{1}, .resource = resource_id_t{1}}};
    const preview_object_source_binding_t binding{
        .object = object_id_t{1},
        .voices = {{.source = registered->source, .frame_count = 11025}}};
    CHECK(exercise_preview_worker_closes(output, session, schedule, binding));
}
