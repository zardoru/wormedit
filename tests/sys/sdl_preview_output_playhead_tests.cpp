#include "sdl_preview_output_fixture.h"
#include "sdl_preview_output_playhead_fixture.h"

#include <wormedit/audio/source_registry.h>

#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_timer.h>
#include <catch2/catch_test_macros.hpp>

#include <atomic>
#include <cstdint>
#include <span>
#include <thread>

using namespace wormedit::test::sdl_preview;

namespace {
auto t276_observer_finishes_while_stream_locked(wormedit::sys::sdl_preview_output_t& output)
    -> bool {
    using access = wormedit::sys::sdl_preview_output_test_access_t;
    if (!access::lock_stream(output)) return false;
    std::atomic<bool> entered{};
    std::atomic<bool> finished{};
    std::atomic<std::uint64_t> frame{};
    std::thread observer([&] {
        entered.store(true, std::memory_order_release);
        frame.store(output.timeline_frame(), std::memory_order_relaxed);
        finished.store(true, std::memory_order_release);
    });
    const auto deadline = SDL_GetTicksNS() + 500'000'000ULL;
    while (!entered.load(std::memory_order_acquire) && SDL_GetTicksNS() < deadline)
        SDL_Delay(1);
    while (entered.load(std::memory_order_acquire) &&
           !finished.load(std::memory_order_acquire) && SDL_GetTicksNS() < deadline)
        SDL_Delay(1);
    const auto completed_while_locked = finished.load(std::memory_order_acquire);
    access::unlock_stream(output);
    observer.join();
    return completed_while_locked && frame.load(std::memory_order_relaxed) <=
        10U * wormedit::audio::output_sample_rate;
}

auto t276_seek_snapshot_matches(wormedit::sys::sdl_preview_output_t& output,
                                std::uint64_t frame) -> bool {
    using access = wormedit::sys::sdl_preview_output_test_access_t;
    const auto sought = output.seek(frame);
    if (!sought || !sought.session || !sought.session->has_value() || !access::lock_stream(output))
        return false;
    const auto state = access::snapshot(output);
    access::unlock_stream(output);
    return state.active && state.start_frame == frame && state.timeline_frame >= frame &&
        state.transport_generation == sought.session->value().token.generation;
}

auto t276_stop_snapshot_is_inactive_zero(wormedit::sys::sdl_preview_output_t& output,
                                         std::uint64_t previous_generation) -> bool {
    using access = wormedit::sys::sdl_preview_output_test_access_t;
    static_cast<void>(output.stop());
    if (!access::lock_stream(output)) return false;
    const auto state = access::snapshot(output);
    access::unlock_stream(output);
    return !state.active && state.timeline_frame == 0 && state.start_frame == 0 &&
        state.transport_generation == 0 && state.generation > previous_generation;
}

auto t276_start_snapshot_is_coherent(t276_output_fixture_t& fixture) -> bool {
    using access = wormedit::sys::sdl_preview_output_test_access_t;
    const auto started = fixture.output.start(fixture.schedule,
        std::span{&fixture.binding, 1}, {}, 0, fixture.source_frames);
    if (!started || !started.session || !started.session->has_value() ||
        !access::lock_stream(fixture.output)) return false;
    const auto state = access::snapshot(fixture.output);
    access::unlock_stream(fixture.output);
    return state.active && state.timeline_frame >= state.start_frame &&
        state.transport_generation == started.session->value().token.generation;
}

auto t276_mutate_seek_stop(t276_output_fixture_t& fixture, std::size_t iterations) -> bool {
    using access = wormedit::sys::sdl_preview_output_test_access_t;
    for (std::size_t index = 0; index < iterations; ++index) {
        const auto frame = static_cast<std::uint64_t>(index + 1U) * 2'048U;
        if (!t276_seek_snapshot_matches(fixture.output, frame)) return false;
        if (!access::lock_stream(fixture.output)) return false;
        const auto before_stop = access::snapshot(fixture.output);
        access::unlock_stream(fixture.output);
        if (!t276_stop_snapshot_is_inactive_zero(fixture.output, before_stop.generation) ||
            !t276_start_snapshot_is_coherent(fixture)) return false;
    }
    return true;
}

auto t276_coherent_state(const wormedit::audio::playhead_state_t& state) -> bool {
    if (state.generation == 0 || state.timeline_frame < state.start_frame) return false;
    if (state.active) return state.transport_generation != 0;
    return state.transport_generation != 0 ||
        (state.timeline_frame == 0 && state.start_frame == 0);
}

auto t276_nonregressing_state(const wormedit::audio::playhead_state_t& state,
                               std::uint64_t& generation) -> bool {
    if (state.generation < generation) return false;
    generation = state.generation;
    return t276_coherent_state(state);
}

auto t276_seek_stop_publications_remain_coherent(t276_output_fixture_t& fixture) -> bool {
    std::atomic<bool> reader_ready{};
    std::atomic<bool> stop_reader{};
    std::atomic<bool> reader_valid{true};
    std::atomic<std::size_t> reader_count{};
    std::thread reader([&] {
        reader_ready.store(true, std::memory_order_release);
        std::uint64_t generation{};
        while (!stop_reader.load(std::memory_order_acquire)) {
            if (!t276_nonregressing_state(wormedit::sys::sdl_preview_output_test_access_t::snapshot(
                    fixture.output), generation))
                reader_valid.store(false, std::memory_order_relaxed);
            reader_count.fetch_add(1, std::memory_order_relaxed);
        }
    });
    const auto deadline = SDL_GetTicksNS() + 1'000'000'000ULL;
    while (!reader_ready.load(std::memory_order_acquire) && SDL_GetTicksNS() < deadline)
        SDL_Delay(1);
    while (reader_count.load(std::memory_order_relaxed) < 32 && SDL_GetTicksNS() < deadline)
        SDL_Delay(1);
    const bool reader_started = reader_ready.load(std::memory_order_acquire) &&
        reader_count.load(std::memory_order_relaxed) >= 32;
    const auto writer_valid = reader_started && t276_mutate_seek_stop(fixture, 5);
    stop_reader.store(true, std::memory_order_release);
    reader.join();
    return writer_valid && reader_valid.load(std::memory_order_relaxed) &&
        reader_count.load(std::memory_order_relaxed) > 32;
}

auto t471_service_finishes_with_stream_lock_held(t276_output_fixture_t& fixture) -> bool {
    using access = wormedit::sys::sdl_preview_output_test_access_t;
    if (!fixture.output.playing() || !fixture.session.is_active() ||
        fixture.session.loop_region().has_value() ||
        !access::lock_stream(fixture.output)) return false;
    if (access::source_finished(fixture.output)) {
        access::unlock_stream(fixture.output);
        return false;
    }
    std::atomic<bool> entered{};
    std::atomic<bool> finished{};
    std::atomic<bool> valid{};
    std::thread service_thread([&] {
        entered.store(true, std::memory_order_release);
        static_cast<void>(fixture.output.service());
        const auto state = access::snapshot(fixture.output);
        valid.store(state.active && state.timeline_frame >= state.start_frame &&
            state.transport_generation != 0, std::memory_order_relaxed);
        finished.store(true, std::memory_order_release);
    });
    const auto deadline = SDL_GetTicksNS() + 500'000'000ULL;
    while (!entered.load(std::memory_order_acquire) && SDL_GetTicksNS() < deadline)
        SDL_Delay(1);
    while (entered.load(std::memory_order_acquire) &&
           !finished.load(std::memory_order_acquire) && SDL_GetTicksNS() < deadline)
        SDL_Delay(1);
    const auto completed_while_locked = finished.load(std::memory_order_acquire);
    access::unlock_stream(fixture.output);
    service_thread.join();
    return completed_while_locked && valid.load(std::memory_order_relaxed);
}
} // namespace

TEST_CASE("SDL output playhead readers finish while the audio stream lock is held",
          "[integration][audio][sdl][preview][playhead]") {
    REQUIRE(SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy"));
    REQUIRE(SDL_InitSubSystem(SDL_INIT_AUDIO));
    const preview_audio_subsystem_t audio_subsystem;
    t276_output_fixture_t fixture;
    REQUIRE(fixture.ready);
    expect_pitch(t276_observer_finishes_while_stream_locked(fixture.output));
}

TEST_CASE("SDL output playhead stays coherent across concurrent seek and Stop generations",
          "[integration][audio][sdl][preview][playhead][generation]") {
    REQUIRE(SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy"));
    REQUIRE(SDL_InitSubSystem(SDL_INIT_AUDIO));
    const preview_audio_subsystem_t audio_subsystem;
    t276_output_fixture_t fixture;
    REQUIRE(fixture.ready);
    expect_pitch(t276_seek_stop_publications_remain_coherent(fixture));
}

namespace {
auto t276_rejects_invalidated_live_clock(bool direct_session_stop) -> bool {
    using access = wormedit::sys::sdl_preview_output_test_access_t;
    t276_output_fixture_t fixture;
    if (!fixture.ready || !access::lock_stream(fixture.output)) return false;
    if (direct_session_stop) static_cast<void>(fixture.session.stop());
    else static_cast<void>(fixture.transport.start());
    const auto state = access::snapshot(fixture.output);
    const auto frame = fixture.output.timeline_frame();
    access::unlock_stream(fixture.output);
    return !state.active && state.timeline_frame == 0 && frame == 0;
}

auto t276_completed_pitch_tail_retains_clock() -> bool {
    using access = wormedit::sys::sdl_preview_output_test_access_t;
    t276_output_fixture_t fixture;
    if (!fixture.ready) return false;
    fixture.binding.voices.front().frame_count = 2'048;
    if (!fixture.output.set_keep_pitch(true) || !fixture.output.set_playback_rate({1, 2}) ||
        !fixture.output.start(fixture.schedule, std::span{&fixture.binding, 1}, {}, 0, 2'048))
        return false;
    const auto deadline = SDL_GetTicks() + 500;
    auto state = access::snapshot(fixture.output);
    while ((!state.source_finished || state.timeline_frame == 0) && SDL_GetTicks() < deadline) {
        SDL_Delay(1);
        state = access::snapshot(fixture.output);
    }
    const bool valid_tail = state.source_finished && state.transport_generation != 0 &&
                            state.timeline_frame > 0 && fixture.output.playing() && !fixture.session.is_active() &&
                            fixture.session.playhead().generation - state.generation == 1;
    static_cast<void>(fixture.session.stop());
    const auto cancelled = access::snapshot(fixture.output);
    return valid_tail && !cancelled.active && cancelled.timeline_frame == 0;
}
} // namespace

TEST_CASE("SDL cached playhead rejects external replacement and direct session Stop",
          "[integration][audio][sdl][preview][playhead]") {
    expect_pitch(SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy"));
    expect_pitch(SDL_InitSubSystem(SDL_INIT_AUDIO));
    const preview_audio_subsystem_t audio_subsystem;
    expect_pitch(t276_rejects_invalidated_live_clock(false));
    expect_pitch(t276_rejects_invalidated_live_clock(true));
}

TEST_CASE("SDL cached playhead preserves a completed keep-pitch source tail",
          "[integration][audio][sdl][preview][playhead][tail]") {
    expect_pitch(SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy"));
    expect_pitch(SDL_InitSubSystem(SDL_INIT_AUDIO));
    const preview_audio_subsystem_t audio_subsystem;
    expect_pitch(t276_completed_pitch_tail_retains_clock());
}

TEST_CASE("SDL service and playhead complete while an active non-EOF stream is locked",
          "[integration][audio][sdl][preview][keep-pitch][service-lock]") {
    REQUIRE(SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy"));
    REQUIRE(SDL_InitSubSystem(SDL_INIT_AUDIO));
    const preview_audio_subsystem_t audio_subsystem;
    t276_output_fixture_t fixture;
    REQUIRE(fixture.ready);
    expect_pitch(t471_service_finishes_with_stream_lock_held(fixture));
}
