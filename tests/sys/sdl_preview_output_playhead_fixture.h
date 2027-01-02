#pragma once

#include "sys/audio/project_audio_sources.h"
#include "sys/audio/sdl_preview_output.h"

#include <wormedit/audio/source_registry.h>

#include <SDL3/SDL_audio.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace wormedit::sys {
// The friend sdl_preview_output_t names; this is its only definition.
struct sdl_preview_output_test_access_t {
    static void publish_presentation_report(sdl_preview_output_t& output,
                                             const audio::playhead_state_t& report) {
        output.output_playhead_.publish(report);
        output.output_playing_.store(report.active, std::memory_order_release);
        output.output_playhead_cleared_.store(false, std::memory_order_release);
    }
    static auto lock_stream(sdl_preview_output_t& output) -> bool {
        return output.stream_ != nullptr && SDL_LockAudioStream(output.stream_);
    }
    static void unlock_stream(sdl_preview_output_t& output) {
        if (output.stream_ != nullptr) SDL_UnlockAudioStream(output.stream_);
    }
    static auto snapshot(const sdl_preview_output_t& output) -> audio::playhead_state_t {
        return output.read_output_playhead();
    }
    static auto source_finished(const sdl_preview_output_t& output) -> bool {
        return output.source_finished_;
    }
    static auto buffered_source_frames(const sdl_preview_output_t& output) -> std::uint64_t {
        return output.buffered_source_frames_.load(std::memory_order_acquire);
    }
    static auto rendered_source_frame(const sdl_preview_output_t& output) -> std::uint64_t {
        return output.rendered_source_frame_.load(std::memory_order_acquire);
    }
    static auto render_block(sdl_preview_output_t& output, std::size_t frames)
        -> std::vector<float> {
        const auto produced = output.render_block(frames);
        return {output.scratch_.begin(), output.scratch_.begin() +
            static_cast<std::ptrdiff_t>(produced * audio::output_channel_count)};
    }
};
} // namespace wormedit::sys

namespace wormedit::test::sdl_preview {

// Starts a ten-second constant source; `ready` is false when the device or session did not start.
struct t276_output_fixture_t {
    wormedit::sys::project_audio_sources_t project_sources;
    wormedit::audio::decoded_source_registry_t& sources = project_sources.registry();
    wormedit::audio::decoded_block_cache_t cache;
    wormedit::audio::transport_t transport{cache};
    wormedit::audio::preview_transport_bridge_t bridge{transport};
    wormedit::audio::preview_session_t session{sources, transport, bridge};
    wormedit::sys::sdl_preview_output_t output{session};
    wormedit::preview_schedule_t schedule{.sample_rate = wormedit::audio::output_sample_rate};
    wormedit::audio::preview_object_source_binding_t binding;
    std::uint64_t source_frames{10U * wormedit::audio::output_sample_rate};
    bool ready{};

    t276_output_fixture_t() {
        const auto source = sources.create_generated_source({
            .source = {"t276-generated", "playhead-generation-v1"},
            .interleaved_stereo = std::vector<float>(source_frames * 2U, 0.25F)});
        if (!source || !output.open()) return;
        binding = {.object = wormedit::object_id_t{1},
                   .voices = {{.source = source->source,
                               .frame_count = source->output_frame_count}}};
        schedule.bgm = {{.sample_frame = 0, .object = wormedit::object_id_t{1},
                         .resource = wormedit::resource_id_t{1}}};
        ready = static_cast<bool>(output.start(schedule, std::span{&binding, 1}, {}, 0,
                                                source_frames));
    }

    ~t276_output_fixture_t() {
        static_cast<void>(output.stop());
        output.close();
    }
};

} // namespace wormedit::test::sdl_preview
