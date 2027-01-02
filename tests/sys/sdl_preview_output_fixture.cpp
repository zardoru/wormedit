#include "sdl_preview_output_fixture.h"

#include <SDL3/SDL_init.h>
#include <SDL3/SDL_timer.h>
#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <string>

namespace wormedit::test::sdl_preview {

void expect_pitch(bool value, std::source_location where) {
    INFO("assertion at source line " << where.line());
    REQUIRE(value);
}

preview_audio_subsystem_t::~preview_audio_subsystem_t() {
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
}

auto fixture_path(std::string_view name) -> std::filesystem::path {
    return std::filesystem::path(WORMEDIT_FIXTURE_DIR) / "audio" / std::string(name);
}

auto generated_sine(std::size_t frames) -> std::vector<float> {
    std::vector<float> samples(frames * 2);
    for (std::size_t frame = 0; frame < frames; ++frame) {
        const auto value = static_cast<float>(std::sin(frame * 2.0 * 3.141592653589793 * 440.0 / 44100.0));
        samples[frame * 2] = samples[frame * 2 + 1] = value;
    }
    return samples;
}

auto wait_for_silent_preview_frame(wormedit::audio::preview_session_t& session,
                                   wormedit::sys::sdl_preview_output_t& output) -> bool {
    const auto deadline = SDL_GetTicks() + 2'000;
    while (session.timeline_frame() == 0 && session.is_active() && SDL_GetTicks() < deadline) {
        const auto service = output.service();
        if (service && service->status.has_failure())
            return false;
        SDL_Delay(2);
    }
    return session.is_active() && session.timeline_frame() > 0;
}

void wait_capture_frames(device_capture_t& capture, wormedit::sys::sdl_preview_output_t& output,
                         std::size_t frames) {
    const auto deadline = SDL_GetTicks() + 2000;
    while (capture.count.load() < frames && output.playing() && SDL_GetTicks() < deadline) {
        const auto service = output.service();
        expect_pitch(!service || !service->status.has_failure());
        SDL_Delay(2);
    }
    expect_pitch(capture.count.load() >= frames);
}

} // namespace wormedit::test::sdl_preview
