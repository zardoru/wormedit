#include "sdl_preview_output_fixture.h"
#include "sys/audio/project_audio_sources.h"

#include <wormedit/audio/source_registry.h>

#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_timer.h>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <ranges>
#include <span>
#include <string>
#include <utility>
#include <vector>

using namespace wormedit::test::sdl_preview;

namespace {
struct seek_gap_capture_t {
    std::atomic<std::uint64_t> first_audible{};
    static void SDLCALL callback(void* userdata, const SDL_AudioSpec*, float* data, int bytes) {
        auto& capture = *static_cast<seek_gap_capture_t*>(userdata);
        const auto samples = std::span{data, static_cast<std::size_t>(bytes) / sizeof(float)};
        if (std::ranges::any_of(samples, [](float value) { return std::abs(value) > 0.01F; })) {
            std::uint64_t empty{};
            capture.first_audible.compare_exchange_strong(empty, SDL_GetTicksNS());
        }
    }
};

struct seek_gap_fixture_t {
    wormedit::sys::project_audio_sources_t project_sources;
    wormedit::audio::decoded_source_registry_t& sources = project_sources.registry();
    wormedit::audio::decoded_block_cache_t cache;
    wormedit::audio::transport_t transport{cache};
    wormedit::audio::preview_transport_bridge_t bridge{transport};
    wormedit::audio::preview_session_t session{sources, transport, bridge};
    wormedit::sys::sdl_preview_output_t output{session};
    wormedit::preview_schedule_t schedule{.sample_rate = wormedit::audio::output_sample_rate};
    wormedit::audio::preview_object_source_binding_t binding;
    seek_gap_capture_t capture;

    explicit seek_gap_fixture_t(const std::filesystem::path& path = {}) {
        const auto source = path.empty()
            ? sources.create_generated_source({.source = {"seek-gap", "v1"},
                .interleaved_stereo = std::vector<float>(44100 * 4, 0.5F)})
            : sources.create_source({.asset = wormedit::asset_id_t{1}, .path = path,
                .source = {"seek-gap-ogg", "v1"}});
        expect_pitch(static_cast<bool>(source));
        binding = {.object = wormedit::object_id_t{1},
                   .voices = {{.source = source->source,
                               .frame_count = source->output_frame_count}}};
        schedule.bgm = {{.sample_frame = 0, .object = wormedit::object_id_t{1},
                         .resource = wormedit::resource_id_t{1}}};
        expect_pitch(output.open());
        expect_pitch(SDL_SetAudioPostmixCallback(output.audio_device_id(), capture.callback, &capture));
        expect_pitch(static_cast<bool>(output.start(schedule, std::span{&binding, 1})));
    }
    ~seek_gap_fixture_t() {
        static_cast<void>(SDL_SetAudioPostmixCallback(output.audio_device_id(), nullptr, nullptr));
    }

    auto warm_seek_gap(std::uint64_t frame) -> std::pair<double, double> {
        const auto begin = SDL_GetTicksNS();
        expect_pitch(static_cast<bool>(output.seek(frame)));
        const auto returned = SDL_GetTicksNS();
        capture.first_audible.store(0);
        while (capture.first_audible.load() == 0 && SDL_GetTicksNS() - begin < 100'000'000)
            SDL_Delay(1);
        const auto audible = capture.first_audible.load();
        expect_pitch(audible != 0);
        return {static_cast<double>(returned - begin) / 1e6,
                static_cast<double>(audible - begin) / 1e6};
    }
};

void verify_warm_seek_measurement(const std::filesystem::path& path = {}) {
    expect_pitch(SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy"));
    expect_pitch(SDL_InitSubSystem(SDL_INIT_AUDIO));
    const preview_audio_subsystem_t audio_subsystem;
    seek_gap_fixture_t fixture{path};
    const auto* requested_frame = std::getenv("WORMEDIT_SEEK_START_FRAME");
    const auto first_frame = requested_frame ? std::stoull(requested_frame) : 100ULL;
    static_cast<void>(fixture.warm_seek_gap(first_frame));
    const wormedit::audio::audio_block_key_t warm_key{fixture.binding.voices.front().source,
                                           first_frame / wormedit::audio::maximum_read_frames};
    const auto deadline = SDL_GetTicks() + 500;
    while (!fixture.cache.has_block(warm_key) && SDL_GetTicks() < deadline)
        SDL_Delay(1);
    expect_pitch(fixture.cache.has_block(warm_key));
    std::vector<double> latency, gaps;
    for (unsigned iteration = 0; iteration < 30; ++iteration) {
        const auto [returned, audible] = fixture.warm_seek_gap(first_frame + iteration * 10);
        latency.push_back(returned);
        gaps.push_back(audible);
    }
    std::ranges::sort(latency);
    std::ranges::sort(gaps);
    WARN("SDL dummy warm source=" << path << " seek latency p50=" << latency[15]
         << "ms p99=" << latency.back() << "ms; audible gap p50=" << gaps[15]
         << "ms maximum=" << gaps.back() << "ms");
    expect_pitch(gaps.back() < 50.0);
}
} // namespace

TEST_CASE("SDL warm asynchronous seeks resume audible output within fifty milliseconds",
          "[integration][audio][sdl][preview][async-seek]") {
    verify_warm_seek_measurement();
}

TEST_CASE("SDL warm compressed-source seeks resume audible output within fifty milliseconds",
          "[integration][audio][sdl][preview][async-seek][ogg-seek]") {
    const auto* original = std::getenv("WORMEDIT_SEEK_OGG_PATH");
    verify_warm_seek_measurement(original ? std::filesystem::path{original}
                                        : fixture_path("polyphonic-chord.ogg"));
}
