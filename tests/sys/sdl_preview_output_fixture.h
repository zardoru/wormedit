#pragma once

#include "sys/audio/sdl_preview_output.h"

#include <SDL3/SDL_audio.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <filesystem>
#include <source_location>
#include <string_view>
#include <vector>

// Shared by every sdl_preview_output_*_tests.cpp, all of which drive SDL's dummy audio driver.
namespace wormedit::test::sdl_preview {

void expect_pitch(bool value, std::source_location where = std::source_location::current());

// Releases the audio subsystem the test initialized.
struct preview_audio_subsystem_t {
    ~preview_audio_subsystem_t();
};

auto fixture_path(std::string_view name) -> std::filesystem::path;

// Records the first channel the device plays, after all mixing.
struct device_capture_t {
    SDL_AudioDeviceID device;
    std::vector<float> samples = std::vector<float>(44100 * 5);
    std::atomic<std::size_t> count{};
    std::atomic<int> rate{};
    explicit device_capture_t(SDL_AudioDeviceID id) : device(id) {
        expect_pitch(SDL_SetAudioPostmixCallback(device, callback, this));
    }
    ~device_capture_t() { static_cast<void>(SDL_SetAudioPostmixCallback(device, nullptr, nullptr)); }
    static void SDLCALL callback(void* userdata, const SDL_AudioSpec* spec, float* data, int bytes) {
        auto& capture = *static_cast<device_capture_t*>(userdata);
        const auto offset = capture.count.load(std::memory_order_relaxed);
        const auto frames = std::min(static_cast<std::size_t>(bytes) / sizeof(float) /
                                     static_cast<std::size_t>(spec->channels), capture.samples.size() - offset);
        for (std::size_t frame = 0; frame < frames; ++frame)
            capture.samples[offset + frame] = data[frame * static_cast<std::size_t>(spec->channels)];
        capture.rate.store(spec->freq, std::memory_order_relaxed);
        capture.count.store(offset + frames, std::memory_order_release);
    }
    void detach() { expect_pitch(SDL_SetAudioPostmixCallback(device, nullptr, nullptr)); }
};

auto generated_sine(std::size_t frames) -> std::vector<float>;
auto wait_for_silent_preview_frame(wormedit::audio::preview_session_t& session,
                                   wormedit::sys::sdl_preview_output_t& output) -> bool;
void wait_capture_frames(device_capture_t& capture, wormedit::sys::sdl_preview_output_t& output,
                         std::size_t frames);

} // namespace wormedit::test::sdl_preview
