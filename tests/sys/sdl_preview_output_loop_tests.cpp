#include "sdl_preview_output_fixture.h"
#include "sdl_preview_output_playhead_fixture.h"

#include <wormedit/audio/source_registry.h>

#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_timer.h>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>
#include <thread>
#include <vector>

using namespace wormedit::test::sdl_preview;

namespace {
auto exercise_sdl_loop_restart(std::size_t rate_index = wormedit::audio::playback_rates.size() - 1,
                               bool keep_pitch = false) -> bool {
    using namespace wormedit;
    using namespace wormedit::audio;
    constexpr std::uint64_t loop_begin = 1'024;
    // One frame beyond 1,024 avoids aliasing the sampled unity-rate loop clock.
    constexpr std::uint64_t loop_end = loop_begin + 1'025;
    decoded_source_registry_t sources;
    const auto registered = sources.create_generated_source({
        .source = {"generated:sdl-loop", "sdl-loop-v1"},
        .interleaved_stereo = generated_sine(loop_end),
    });
    if (!registered) return false;
    decoded_block_cache_t cache;
    transport_t transport{cache};
    preview_transport_bridge_t bridge{transport};
    preview_session_t session{sources, transport, bridge};
    sys::sdl_preview_output_t output{session};
    if (!output.open()) return false;
    if (!output.set_playback_rate(playback_rates[rate_index]) || !output.set_keep_pitch(keep_pitch)) return false;
    preview_schedule_t schedule{.sample_rate = output_sample_rate};
    schedule.music = preview_schedule_t::music_event_t{
        .resource = resource_id_t{1}, .frame_count = loop_end};
    const preview_object_source_binding_t binding{
        .object = object_id_t{std::numeric_limits<std::uint64_t>::max()},
        .voices = {{.source = registered->source, .frame_count = loop_end}},
    };
    const preview_loop_region_t loop{loop_begin, loop_end};
    if (!output.set_loop_region(loop) || !output.start(schedule, std::span{&binding, 1})) {
        output.close();
        return false;
    }
    const bool start_clock_aligned = output.timeline_frame() == loop_begin;
    const auto initial_token = bridge.session_token();
    const auto generation = session.playhead().generation;
    const auto deadline = SDL_GetTicks() + 2'000;
    auto previous = output.timeline_frame();
    bool wrapped{}, bounded = true;
    while (!wrapped && SDL_GetTicks() < deadline) {
        const auto frame = output.timeline_frame();
        bounded = bounded && frame >= loop_begin && frame < loop_end;
        wrapped = frame < previous;
        previous = frame;
        SDL_Delay(1); // No control service is needed to prepare a wrap.
    }
    const auto token = bridge.session_token();
    const auto serviced = output.service();
    const bool repeated = start_clock_aligned && bounded && wrapped && token && initial_token &&
        token->generation > initial_token->generation && session.playhead().generation == generation &&
        (!serviced || !serviced->status.has_failure()) && output.playing() &&
        session.loop_region() == std::optional<preview_loop_region_t>{loop};
    static_cast<void>(output.stop());
    std::array<float, 32> stopped{};
    stopped.fill(1.0F);
    const auto silence = session.render_frames(stopped);
    const bool hard_stop = silence.status.is_in_phase(session_render_phase_t::stopped) &&
        std::ranges::all_of(stopped, [](float sample) { return sample == 0.0F; });
    output.close();
    return repeated && hard_stop;
}

auto wait_for_session_frame(wormedit::audio::preview_session_t& session,
                            std::uint64_t frame, std::uint64_t deadline) -> bool {
    while (session.timeline_frame() < frame && SDL_GetTicks() < deadline) SDL_Delay(1);
    return session.timeline_frame() == frame;
}

auto service_until_after_frame(wormedit::sys::sdl_preview_output_t& output,
                               wormedit::audio::preview_session_t& session,
                               std::uint64_t frame, std::uint64_t deadline) -> bool {
    while (SDL_GetTicks() < deadline) {
        const auto serviced = output.service();
        if (serviced && serviced->status.has_failure()) return false;
        if (session.timeline_frame() > frame && output.playing()) return true;
        SDL_Delay(1);
    }
    return false;
}

auto exercise_sdl_silent_tail_loop() -> bool {
    using namespace wormedit;
    using namespace wormedit::audio;
    constexpr std::uint64_t loop_begin = 1'024;
    constexpr std::uint64_t source_end = 2'048;
    constexpr std::uint64_t loop_end = 5'120;
    decoded_source_registry_t sources;
    const auto registered = sources.create_generated_source({
        .source = {"generated:sdl-loop-silent-tail", "sdl-loop-silent-tail-v1"},
        .interleaved_stereo = generated_sine(source_end),
    });
    if (!registered) return false;
    decoded_block_cache_t cache;
    transport_t transport{cache};
    preview_transport_bridge_t bridge{transport};
    preview_session_t session{sources, transport, bridge};
    sys::sdl_preview_output_t output{session};
    if (!output.open()) return false;
    preview_schedule_t schedule{.sample_rate = output_sample_rate};
    schedule.music = preview_schedule_t::music_event_t{
        .resource = resource_id_t{1}, .frame_count = source_end};
    const preview_object_source_binding_t binding{
        .object = object_id_t{std::numeric_limits<std::uint64_t>::max()},
        .voices = {{.source = registered->source, .frame_count = source_end}},
    };
    const preview_loop_region_t loop{loop_begin, loop_end};
    if (!output.set_loop_region(loop) || !output.start(schedule, std::span{&binding, 1})) {
        output.close();
        return false;
    }
    const auto initial = bridge.session_token();
    const auto deadline = SDL_GetTicks() + 2'000;
    auto previous = output.timeline_frame();
    bool wrapped{};
    while (!wrapped && SDL_GetTicks() < deadline) {
        const auto frame = output.timeline_frame();
        wrapped = frame < previous;
        previous = frame;
        SDL_Delay(1);
    }
    const auto token = bridge.session_token();
    const bool looped = wrapped && session.is_active() && output.playing() && token && initial &&
        token->generation > initial->generation;
    static_cast<void>(output.stop());
    output.close();
    return looped;
}

auto exercise_sdl_loop_disable_at_boundary() -> bool {
    using namespace wormedit;
    using namespace wormedit::audio;
    constexpr std::uint64_t loop_begin = 1'024;
    constexpr std::uint64_t loop_end = 5'120;
    constexpr std::uint64_t source_end = loop_end + output_sample_rate;
    decoded_source_registry_t sources;
    const auto registered = sources.create_generated_source({
        .source = {"generated:sdl-loop-disable", "sdl-loop-disable-v1"},
        .interleaved_stereo = generated_sine(source_end),
    });
    if (!registered) return false;
    decoded_block_cache_t cache;
    transport_t transport{cache};
    preview_transport_bridge_t bridge{transport};
    preview_session_t session{sources, transport, bridge};
    sys::sdl_preview_output_t output{session};
    if (!output.open()) return false;
    preview_schedule_t schedule{.sample_rate = output_sample_rate};
    schedule.music = preview_schedule_t::music_event_t{
        .resource = resource_id_t{1}, .frame_count = source_end};
    const preview_object_source_binding_t binding{
        .object = object_id_t{std::numeric_limits<std::uint64_t>::max()},
        .voices = {{.source = registered->source, .frame_count = source_end}},
    };
    if (!output.set_loop_region(preview_loop_region_t{loop_begin, loop_end}) ||
        !output.start(schedule, std::span{&binding, 1})) {
        output.close();
        return false;
    }
    const auto deadline = SDL_GetTicks() + 2'000;
    while (output.timeline_frame() < loop_end - 1024 && SDL_GetTicks() < deadline) SDL_Delay(1);
    const auto at_boundary = output.timeline_frame() >= loop_end - 1024;
    const bool disabled = output.set_loop_region(std::nullopt);
    const auto continued = service_until_after_frame(output, session, loop_end, deadline);
    INFO("boundary=" << at_boundary << " disabled=" << disabled << " continued=" << continued
         << " session=" << session.timeline_frame() << " output=" << output.timeline_frame()
         << " playing=" << output.playing());
    CHECK(at_boundary);
    CHECK(disabled);
    CHECK(continued);
    static_cast<void>(output.stop());
    output.close();
    return at_boundary && disabled && continued;
}
} // namespace

TEST_CASE("SDL loop wraps autonomously at the source tail and Stop clears it",
          "[integration][audio][sdl][preview][loop]") {
    REQUIRE(SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy"));
    REQUIRE(SDL_SetHint(SDL_HINT_AUDIO_FREQUENCY, "44100"));
    REQUIRE(SDL_InitSubSystem(SDL_INIT_AUDIO));
    const preview_audio_subsystem_t audio_subsystem;
    CHECK(exercise_sdl_loop_restart());
}

TEST_CASE("SDL selection loops restart at every rate with either pitch mode",
          "[integration][audio][sdl][preview][loop][loop-rates]") {
    // Slow: all nine rates and both pitch modes must wrap a real SDL device.
    REQUIRE(SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy"));
    REQUIRE(SDL_SetHint(SDL_HINT_AUDIO_FREQUENCY, "44100"));
    REQUIRE(SDL_InitSubSystem(SDL_INIT_AUDIO));
    const preview_audio_subsystem_t audio_subsystem;
    for (bool keep_pitch : {false, true}) {
        for (std::size_t rate = 0; rate < wormedit::audio::playback_rates.size(); ++rate) {
            CAPTURE(keep_pitch, rate);
            CHECK(exercise_sdl_loop_restart(rate, keep_pitch));
        }
    }
}

TEST_CASE("SDL loop can be disabled during a queued wrap and continue the chart",
          "[integration][audio][sdl][preview][loop]") {
    REQUIRE(SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy"));
    REQUIRE(SDL_SetHint(SDL_HINT_AUDIO_FREQUENCY, "44100"));
    REQUIRE(SDL_InitSubSystem(SDL_INIT_AUDIO));
    const preview_audio_subsystem_t audio_subsystem;
    CHECK(exercise_sdl_loop_disable_at_boundary());
}

TEST_CASE("SDL loop timeline reaches its end after chart audio has become silent",
          "[integration][audio][sdl][preview][loop]") {
    REQUIRE(SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy"));
    REQUIRE(SDL_SetHint(SDL_HINT_AUDIO_FREQUENCY, "44100"));
    REQUIRE(SDL_InitSubSystem(SDL_INIT_AUDIO));
    const preview_audio_subsystem_t audio_subsystem;
    CHECK(exercise_sdl_silent_tail_loop());
}

namespace {
auto capture_loop_silence(std::size_t rate_index, bool preserve_pitch, std::uint64_t length)
    -> std::size_t {
    using namespace wormedit;
    using namespace wormedit::audio;
    if (!SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy") || !SDL_InitSubSystem(SDL_INIT_AUDIO)) return 999'999;
    const preview_audio_subsystem_t audio_subsystem;
    decoded_source_registry_t sources;
    const auto source = sources.create_generated_source({
        .source = {"t559-loop-continuity", "constant-v1"},
        .interleaved_stereo = std::vector<float>(8192 * 2, 0.25F)});
    if (!source) return 999'999;
    decoded_block_cache_t cache;
    transport_t transport{cache};
    preview_transport_bridge_t bridge{transport};
    preview_session_t session{sources, transport, bridge};
    sys::sdl_preview_output_t output{session};
    if (!output.open()) return 999'999;
    SDL_AudioSpec device_spec{};
    if (!SDL_GetAudioDeviceFormat(output.audio_device_id(), &device_spec, nullptr)) return 999'999;
    device_capture_t capture{output.audio_device_id()};
    preview_schedule_t schedule{.sample_rate = output_sample_rate};
    schedule.music = preview_schedule_t::music_event_t{.resource = resource_id_t{1}, .frame_count = 8192};
    const preview_object_source_binding_t binding{
        .object = object_id_t{std::numeric_limits<std::uint64_t>::max()},
        .voices = {{.source = source->source, .frame_count = 8192}}};
    if (!output.set_playback_rate(playback_rates[rate_index]) || !output.set_keep_pitch(preserve_pitch) ||
        !output.set_loop_region(preview_loop_region_t{1024, 1024 + length}) ||
        !output.start(schedule, std::span{&binding, 1})) return 999'999;
    // After a callback of warmup, inspect at least two full loops (also at 0.1x).
    constexpr std::size_t warmup_frames = 4096;
    const auto loop_output_frames = output_frames_for(length, playback_rates[rate_index]).value();
    const auto loop_device_frames = (loop_output_frames * static_cast<std::uint64_t>(device_spec.freq) +
        output_sample_rate - 1) / output_sample_rate;
    const auto checked_frames = std::max<std::size_t>(4096, 2 * loop_device_frames);
    const auto required_frames = warmup_frames + checked_frames;
    const auto deadline = SDL_GetTicks() + 2000;
    while (capture.count.load(std::memory_order_acquire) < required_frames && SDL_GetTicks() < deadline)
        SDL_Delay(2); // Deliberately never service the frontend across the wraps.
    capture.detach();
    const auto count = capture.count.load(std::memory_order_acquire);
    static_cast<void>(output.stop());
    output.close();
    if (count < required_frames) return 999'999;
    std::size_t run{}, longest{};
    for (const auto sample : std::span(capture.samples).subspan(warmup_frames, checked_frames)) {
        run = std::abs(sample) < 0.01F ? run + 1 : 0;
        longest = std::max(longest, run);
    }
    return longest;
}
} // namespace

TEST_CASE("Loop PCM stays continuous without frontend service at every rate and pitch mode", "[integration][audio][sdl][loop-continuity][T559]") {
    // Slow: all nine rates and both pitch modes need two autonomous audible wraps.
    for (std::size_t rate = 0; rate < wormedit::audio::playback_rates.size(); ++rate) {
        for (const bool preserve : {false, true}) {
            CAPTURE(rate, preserve);
            const auto silence = capture_loop_silence(rate, preserve, 128);
            INFO("Longest unintended silent run: " << silence << " device frames");
            CHECK(silence <= 2);
        }
    }
}

namespace {
auto loop_clock_stays_owned() -> bool {
    using namespace wormedit::sys;
    t276_output_fixture_t fixture;
    if (!fixture.ready || !fixture.output.set_loop_region(wormedit::audio::preview_loop_region_t{1024, 1152}) ||
        !fixture.output.seek(1024)) return false;
    const auto generation = fixture.session.playhead().generation;
    const auto deadline = SDL_GetTicksNS() + 300'000'000ULL;
    while (SDL_GetTicksNS() < deadline) {
        const auto state = sdl_preview_output_test_access_t::snapshot(fixture.output);
        if (!state.active || state.timeline_frame < 1024 || state.timeline_frame >= 1152 ||
            state.generation != generation) return false;
        std::this_thread::yield();
    }
    return true;
}
} // namespace

TEST_CASE("Loop prefetch never retires the audible play generation during an internal wrap", "[integration][audio][sdl][loop-clock][T559]") {
    REQUIRE(SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy"));
    REQUIRE(SDL_InitSubSystem(SDL_INIT_AUDIO));
    const preview_audio_subsystem_t audio_subsystem;
    CHECK(loop_clock_stays_owned());
}

namespace {
auto stale_loop_work_preserves_replacement() -> bool {
    using namespace wormedit;
    using namespace wormedit::audio;
    using access = sys::sdl_preview_output_test_access_t;
    t276_output_fixture_t fixture;
    if (!fixture.ready || !fixture.output.set_loop_region(preview_loop_region_t{1024, 1152}) ||
        !fixture.output.seek(1024) || !access::lock_stream(fixture.output)) return false;
    const auto old = fixture.session.playhead().generation;
    const auto replaced = fixture.session.seek_session(1040);
    std::array<float, 32> samples;
    samples.fill(1.0F);
    const auto rendered = fixture.session.render_frames(samples, old);
    static_cast<void>(fixture.session.stop(old));
    const auto wrapped = fixture.session.restart_session_loop(old);
    const auto hidden = access::snapshot(fixture.output);
    const bool protected_session = replaced && !wrapped && fixture.session.is_active() &&
        fixture.session.playhead().generation != old && !hidden.active && hidden.timeline_frame == 0 &&
        rendered.status.has_failure(wormedit::failure_code_t::stale_generation) &&
        std::ranges::all_of(samples, [](float sample) { return sample == 0; });
    access::unlock_stream(fixture.output);
    SDL_Delay(30);
    return protected_session && fixture.session.is_active() && fixture.output.timeline_frame() == 0;
}
} // namespace

TEST_CASE("Stale loop render restart and Stop cannot mutate a replacement generation", "[integration][audio][sdl][loop-generation][T559]") {
    REQUIRE(SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy"));
    REQUIRE(SDL_InitSubSystem(SDL_INIT_AUDIO));
    const preview_audio_subsystem_t audio_subsystem;
    CHECK(stale_loop_work_preserves_replacement());
}

TEST_CASE("One-frame and callback-sized loops remain continuous with either pitch mode", "[integration][audio][sdl][loop-continuity][T559]") {
    // Slow: both one-frame and callback-sized loops need two audible wraps in each pitch mode.
    for (const auto length : {1U, 4096U}) {
        for (const bool preserve : {false, true}) {
            CAPTURE(length, preserve);
            CHECK(capture_loop_silence(wormedit::audio::playback_rates.size() - 1, preserve, length) <= 2);
        }
    }
}
