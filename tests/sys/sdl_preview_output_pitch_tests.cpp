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
#include <vector>

using namespace wormedit::test::sdl_preview;

namespace {
auto captured_frequency(std::span<const float> samples, int rate) -> double {
    std::vector<double> periods;
    std::optional<double> previous;
    for (std::size_t frame = 1; frame < samples.size(); ++frame) {
        if (samples[frame - 1] <= 0.0F && samples[frame] > 0.0F) {
            const auto at = static_cast<double>(frame - 1) - samples[frame - 1] /
                static_cast<double>(samples[frame] - samples[frame - 1]);
            if (previous) periods.push_back(at - *previous);
            previous = at;
        }
    }
    if (periods.empty()) return 0.0;
    std::sort(periods.begin(), periods.end());
    return rate / periods[periods.size() / 2];
}

void exercise_failed_drain_seek(wormedit::sys::sdl_preview_output_t& output,
                               wormedit::audio::preview_object_source_binding_t& binding) {
    const auto previous = output.timeline_frame();
    const auto duration = binding.voices.front().frame_count;
    binding.voices.front().frame_count = 0;
    const auto sought = output.seek(0);
    expect_pitch(!sought);
    expect_pitch(sought.has_failure(wormedit::failure_code_t::session_failed));
    expect_pitch(sought.session.has_value());
    expect_pitch(!sought.session->has_value());
    expect_pitch(output.playing());
    expect_pitch(output.timeline_frame() >= previous);
    binding.voices.front().frame_count = duration;
}

auto pitch_restart_budget_ms(wormedit::rational_t rate, std::uint64_t source_frames) -> std::uint64_t {
    // Each of two runs includes the source, a WSOLA lookahead, and one maximum
    // 4096-source-frame callback block. The latter matches sdl_preview_output's
    // bounded block and conservatively covers queued device work at slow rates.
    const wormedit::audio::time_stretch_t stretcher{wormedit::audio::output_sample_rate};
    const auto output_frames = wormedit::audio::output_frames_for(
        source_frames + stretcher.lookahead_frames() + 4096, rate).value();
    // One second additionally bounds device startup/control scheduling overhead.
    return (2 * output_frames * 1000 + wormedit::audio::output_sample_rate - 1) /
           wormedit::audio::output_sample_rate + 1000;
}

void exercise_pitch_output(wormedit::rational_t rate) {
    using namespace wormedit;
    using namespace wormedit::audio;
    // The first frame beyond lookahead exercises real pitch synthesis plus a partial EOF.
    const time_stretch_t stretcher{output_sample_rate};
    const auto source_frames = stretcher.lookahead_frames() + 1;
    decoded_source_registry_t sources;
    const auto registered = sources.create_generated_source({
        .source = {"generated:440Hz", "pitch-test-v1"}, .interleaved_stereo = generated_sine(source_frames)});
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
    preview_object_source_binding_t binding{.object = object_id_t{1},
        .voices = {{.source = registered->source, .frame_count = source_frames}}};
    expect_pitch(output.set_playback_rate(rate));
    expect_pitch(output.set_keep_pitch(true));
    expect_pitch(static_cast<bool>(output.start(schedule, std::span{&binding, 1})));
    const auto deadline = SDL_GetTicks() + pitch_restart_budget_ms(rate, source_frames);
    bool saw_drain{}, restarted{};
    while (output.playing() && SDL_GetTicks() < deadline) {
        const auto service = output.service();
        expect_pitch(!service || !service->status.has_failure());
        if (!session.is_active() && output.playing()) {
            saw_drain = true;
            if (!restarted) {
                exercise_failed_drain_seek(output, binding);
                expect_pitch(static_cast<bool>(output.seek(0)));
                restarted = true;
            }
        }
        SDL_Delay(2);
    }
    capture.detach();
    expect_pitch(saw_drain && restarted);
    expect_pitch(!output.playing());
    expect_pitch(output.keep_pitch());
    expect_pitch(output.playback_rate() == rate);
    expect_pitch(std::abs(captured_frequency(std::span(capture.samples).first(capture.count.load()), capture.rate.load()) - 440.0) <= 2.0);
    static_cast<void>(output.stop());
    expect_pitch(output.source_latency_frames() == 0);
}
} // namespace

TEST_CASE("SDL keep-pitch output preserves sine and supports seeks during EOF drain",
          "[integration][audio][sdl][preview][keep-pitch]") {
    REQUIRE(SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy"));
    REQUIRE(SDL_SetHint(SDL_HINT_AUDIO_FREQUENCY, "44100"));
    REQUIRE(SDL_InitSubSystem(SDL_INIT_AUDIO));
    const preview_audio_subsystem_t audio_subsystem;
    exercise_pitch_output({1, 2});
    exercise_pitch_output({1, 10});
}

namespace {
auto maximum_step(std::span<const float> samples) -> double {
    double maximum{};
    for (std::size_t frame = 1; frame < samples.size(); ++frame)
        maximum = std::max(maximum, std::abs(static_cast<double>(samples[frame] - samples[frame - 1])));
    return maximum;
}

void wait_pitch_mode(wormedit::sys::sdl_preview_output_t& output, bool preserve,
                     wormedit::rational_t rate) {
    const auto deadline = SDL_GetTicks() + 2000;
    while ((output.keep_pitch() != preserve || output.playback_rate() != rate) &&
           output.playing() && SDL_GetTicks() < deadline) {
        const auto service = output.service();
        expect_pitch(!service || !service->status.has_failure());
        SDL_Delay(2);
    }
    expect_pitch(output.keep_pitch() == preserve && output.playback_rate() == rate);
}

void exercise_mode_transition() {
    using namespace wormedit;
    using namespace wormedit::audio;
    decoded_source_registry_t sources;
    const auto registered = sources.create_generated_source({
        .source = {"generated:transition440Hz", "pitch-test-v1"}, .interleaved_stereo = generated_sine(22050)});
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
        .voices = {{.source = registered->source, .frame_count = 22050}}};
    expect_pitch(output.set_playback_rate({1, 10}));
    expect_pitch(output.set_keep_pitch(true));
    expect_pitch(static_cast<bool>(output.start(schedule, std::span{&binding, 1})));
    wait_capture_frames(capture, output, 4410);
    expect_pitch(output.set_keep_pitch(false));
    wait_pitch_mode(output, false, {1, 10});
    wait_capture_frames(capture, output, capture.count.load() + 4410);
    expect_pitch(!output.keep_pitch());
    expect_pitch(output.set_playback_rate({1, 2}));
    expect_pitch(output.set_keep_pitch(true));
    wait_pitch_mode(output, true, {1, 2});
    wait_capture_frames(capture, output, capture.count.load() + 4410);
    expect_pitch(output.keep_pitch());
    expect_pitch(output.playback_rate() == rational_t{1, 2});
    capture.detach();
    const auto step = maximum_step(std::span(capture.samples).first(capture.count.load()));
    INFO("maximum mode-transition sample step " << step);
    expect_pitch(step <= 0.1);
    expect_pitch(output.playing());
    static_cast<void>(output.stop());
    expect_pitch(!output.playing());
    expect_pitch(output.timeline_frame() == 0);
    expect_pitch(output.source_latency_frames() == 0);
}
} // namespace

TEST_CASE("SDL pitch mode changes fade and mid-play Stop clears buffered clocks",
          "[integration][audio][sdl][preview][keep-pitch][transition]") {
    REQUIRE(SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy"));
    REQUIRE(SDL_SetHint(SDL_HINT_AUDIO_FREQUENCY, "44100"));
    REQUIRE(SDL_InitSubSystem(SDL_INIT_AUDIO));
    const preview_audio_subsystem_t audio_subsystem;
    exercise_mode_transition();
}

namespace {
auto t471_distinct_pcm(std::size_t frames) -> std::vector<float> {
    constexpr double pi = 3.14159265358979323846;
    std::vector<float> source(frames * 2U);
    for (std::size_t frame = 0; frame < frames; ++frame) {
        const auto time = static_cast<double>(frame) / 44100.0;
        source[frame * 2U] = static_cast<float>(0.45 * std::sin(2.0 * pi * 173.0 * time));
        source[frame * 2U + 1U] = static_cast<float>(0.35 * std::cos(2.0 * pi * 617.0 * time));
    }
    for (const auto frame : {std::size_t{127}, std::size_t{2048}, frames - 1U}) {
        source[frame * 2U] = 0.8F;
        source[frame * 2U + 1U] = -0.7F;
    }
    return source;
}

auto t471_install_distinct_source(t276_output_fixture_t& fixture,
                                  std::vector<float>& source_pcm) -> bool {
    static_cast<void>(fixture.output.stop());
    source_pcm = t471_distinct_pcm(fixture.source_frames);
    const auto registered = fixture.sources.create_generated_source({
        .source = {"t471-unity-source", "exact-pcm-v1"},
        .interleaved_stereo = source_pcm});
    if (!registered) return false;
    fixture.binding.voices = {{.source = registered->source,
        .frame_count = registered->output_frame_count}};
    return static_cast<bool>(fixture.output.start(fixture.schedule,
        std::span{&fixture.binding, 1}, {}, 0, fixture.source_frames));
}

auto t471_wait_for_output_block(t276_output_fixture_t& fixture) -> bool {
    const auto deadline = SDL_GetTicks() + 1'000;
    while (SDL_GetTicks() < deadline) {
        const auto frame = wormedit::sys::sdl_preview_output_test_access_t::rendered_source_frame(
            fixture.output);
        const auto first = frame / wormedit::audio::maximum_read_frames;
        const auto last = (frame + 1'024U) / wormedit::audio::maximum_read_frames;
        const auto& source = fixture.binding.voices.front().source;
        if (fixture.cache.has_block({source, first}) && fixture.cache.has_block({source, last}))
            return true;
        SDL_Delay(1);
    }
    return false;
}

auto t471_unity_render_block_is_exact_pcm(t276_output_fixture_t& fixture) -> bool {
    using access = wormedit::sys::sdl_preview_output_test_access_t;
    std::vector<float> source_pcm;
    if (!t471_install_distinct_source(fixture, source_pcm) ||
        !fixture.output.set_keep_pitch(true)) return false;
    wait_pitch_mode(fixture.output, true, {1, 1});
    if (!fixture.output.keep_pitch() || !t471_wait_for_output_block(fixture) ||
        fixture.output.playback_rate() != wormedit::rational_t{1, 1} ||
        !access::lock_stream(fixture.output)) return false;
    const auto before = access::rendered_source_frame(fixture.output);
    const auto before_buffer = access::buffered_source_frames(fixture.output);
    const auto samples = access::render_block(fixture.output, 1'024);
    const auto after = access::rendered_source_frame(fixture.output);
    const auto after_buffer = access::buffered_source_frames(fixture.output);
    access::unlock_stream(fixture.output);
    if (before + 1'024U > source_pcm.size() / 2U) return false;
    const auto exact = samples.size() == 2'048 && std::equal(samples.begin(), samples.end(),
        source_pcm.begin() + static_cast<std::ptrdiff_t>(before * 2U));
    return exact && before_buffer == 0 && after_buffer == 0 && after >= before &&
        after - before == 1'024U;
}

auto t471_unity_transition_keeps_pitch_and_stop_resets_clocks(t276_output_fixture_t& fixture)
    -> bool {
    if (!fixture.output.set_keep_pitch(true) || !fixture.output.set_playback_rate({1, 2}))
        return false;
    wait_pitch_mode(fixture.output, true, {1, 2});
    if (!fixture.output.set_playback_rate({1, 1})) return false;
    wait_pitch_mode(fixture.output, true, {1, 1});
    if (!fixture.output.keep_pitch() || fixture.output.playback_rate() != wormedit::rational_t{1, 1})
        return false;
    if (!fixture.output.set_playback_rate({1, 2})) return false;
    wait_pitch_mode(fixture.output, true, {1, 2});
    static_cast<void>(fixture.output.stop());
    return fixture.output.keep_pitch() && !fixture.output.playing() &&
        fixture.output.timeline_frame() == 0 && fixture.output.source_latency_frames() == 0;
}
} // namespace

TEST_CASE("SDL keep-pitch unity render block remains exact and reduced-rate transitions stop cleanly",
          "[integration][audio][sdl][preview][keep-pitch][unity]") {
    REQUIRE(SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy"));
    REQUIRE(SDL_InitSubSystem(SDL_INIT_AUDIO));
    REQUIRE(SDL_SetHint(SDL_HINT_AUDIO_FREQUENCY, "44100"));
    const preview_audio_subsystem_t audio_subsystem;
    t276_output_fixture_t fixture;
    REQUIRE(fixture.ready);
    expect_pitch(t471_unity_render_block_is_exact_pcm(fixture));
    expect_pitch(t471_unity_transition_keeps_pitch_and_stop_resets_clocks(fixture));
}

TEST_CASE("Refreshing live hitsound monitoring keeps loop playback rate and pitch mode",
          "[integration][audio][sdl][hitsound-monitoring]") {
    using namespace wormedit;
    expect_pitch(SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy"));
    expect_pitch(SDL_InitSubSystem(SDL_INIT_AUDIO));
    const preview_audio_subsystem_t audio_subsystem;
    t276_output_fixture_t fixture;
    expect_pitch(fixture.ready);
    fixture.binding.voices.front().is_hitsound = true;
    const audio::preview_loop_region_t loop{1'024, 44'100};
    expect_pitch(fixture.output.set_loop_region(loop));
    expect_pitch(fixture.output.set_playback_rate({1, 2}));
    expect_pitch(fixture.output.set_keep_pitch(true));
    expect_pitch(static_cast<bool>(fixture.output.start(fixture.schedule, std::span{&fixture.binding, 1})));
    // Mode requests are applied by the audio callback, not synchronously by start().
    wait_pitch_mode(fixture.output, true, {1, 2});
    fixture.session.set_hitsounds_enabled(false);
    expect_pitch(static_cast<bool>(fixture.output.seek(4'096)));
    expect_pitch(fixture.output.playing());
    expect_pitch(fixture.session.loop_region() == loop);
    expect_pitch(fixture.output.playback_rate() == rational_t{1, 2});
    expect_pitch(fixture.output.keep_pitch());
    expect_pitch(!fixture.session.is_hitsounds_enabled());
    fixture.session.set_hitsounds_enabled(true);
    expect_pitch(static_cast<bool>(fixture.output.seek(fixture.output.timeline_frame())));
    expect_pitch(fixture.output.playing());
    expect_pitch(fixture.session.loop_region() == loop);
    expect_pitch(fixture.output.playback_rate() == rational_t{1, 2});
}
