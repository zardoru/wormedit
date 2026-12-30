#include "sys/audio/audio_transport_frame.h"
#include <wormedit/audio/audition_bridge.h>
#include <catch2/catch_test_macros.hpp>
#include <array>
#include <algorithm>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_timer.h>

using namespace wormedit;
using namespace wormedit::sys;
namespace {
void verify_audio_notification(bool value) { REQUIRE(value); }
auto drained(notification_center_t& center) -> std::vector<notification_entry_t> {
    center.drain_inbox(std::chrono::seconds{1});
    return center.snapshot(notification_capacity);
}
void check_audio_error(const notification_entry_t& entry, std::string_view text) {
    verify_audio_notification(entry.severity == notification_severity_t::error);
    verify_audio_notification(entry.source == notification_source_t::audio);
    verify_audio_notification(entry.message == text);
}
}

TEST_CASE("SDL reports retain failed start receipts and compact service failures",
          "[audio][notifications][audio-notifications]") {
    sdl_session_start_result_t<int> unavailable;
    verify_audio_notification(!unavailable);
    verify_audio_notification(unavailable.has_failure(wormedit::failure_code_t::unavailable));
    verify_audio_notification(unavailable.message().empty());
    sdl_session_start_result_t<int> rejected{
        .error = wormedit::error_t{wormedit::failure_code_t::session_failed, "session rejected"}, .session = 17};
    verify_audio_notification(!rejected);
    verify_audio_notification(rejected.session == 17);
    verify_audio_notification(rejected.message() == "session rejected");
    const sdl_session_start_result_t<int> started{.error = std::nullopt, .session = 23};
    verify_audio_notification(static_cast<bool>(started));
    verify_audio_notification(started.message().empty());
    const sdl_session_service_result_t<int> ready{.pump = 29};
    verify_audio_notification(!ready.status.has_failure());
    const sdl_session_service_result_t<int> failed{.status = wormedit::failure_code_t::pump_failed,
                                                  .pump = 31};
    verify_audio_notification(failed.status.has_failure());
    verify_audio_notification(failed.status.has_failure(wormedit::failure_code_t::pump_failed));
    verify_audio_notification(failed.pump == 31);
}

TEST_CASE("Audio service producer preserves fallbacks before the terminal device failure",
          "[audio][notifications][audio-notifications]") {
    notification_center_t center{[] { return notification_time_t{}; }};
    notification_sink_t sink{center};
    const sdl_preview_service_result_t result{
        .status = wormedit::failure_code_t::device_failed,
        .telemetry = {.rate_unavailable = true, .silenced_voices = 3, .silenced_music_voices = 1}};
    post_preview_service_notifications(result, sink);
    const auto rows = drained(center);
    verify_audio_notification(rows.size() == 3);
    check_audio_error(rows[0], "Chart preview stopped: the audio device failed.");
    verify_audio_notification(rows[1].severity == notification_severity_t::warning);
    verify_audio_notification(rows[1].message == "Sounds skipped because they did not load in time: 3, including the music.");
    verify_audio_notification(rows[2].severity == notification_severity_t::warning);
    verify_audio_notification(rows[2].message == "The new playback speed or pitch setting could not be used; the preview keeps the old one.");
}

TEST_CASE("Audio underruns dedupe while ready service results stay quiet",
          "[audio][notifications][audio-notifications]") {
    notification_center_t center{[] { return notification_time_t{}; }};
    notification_sink_t sink{center};
    post_audition_service_notifications({}, sink);
    post_preview_service_notifications({}, sink);
    verify_audio_notification(drained(center).empty());
    const sdl_audition_service_result_t underrun{.status = wormedit::failure_code_t::render_failed};
    post_audition_service_notifications(underrun, sink);
    post_audition_service_notifications(underrun, sink);
    const auto rows = drained(center);
    verify_audio_notification(rows.size() == 1);
    verify_audio_notification(rows.front().count == 2);
    check_audio_error(rows.front(), "Audio preview stopped: the sound did not load in time.");
}

TEST_CASE("Audio producer source and bounded failures preserve explicit error metadata",
          "[audio][notifications][audio-notifications]") {
    notification_center_t center{[] { return notification_time_t{}; }};
    notification_sink_t sink{center};
    sdl_audition_service_result_t audition{.status = wormedit::failure_code_t::pump_failed,
        .pump = audio::audition_pump_effect_t{
            .status = wormedit::failure_code_t::unavailable}};
    post_audition_service_notifications(audition, sink);
    auto rows = drained(center);
    check_audio_error(rows[0], "Audio preview stopped: the sound's file could not be opened.");
    sdl_preview_service_result_t preview{.status = wormedit::failure_code_t::pump_failed,
        .pump = audio::preview_session_pump_effect_t{
            .status = wormedit::failure_code_t::decode_failed,
            .decode = audio::preview_pump_effect_t{
                .status = wormedit::failure_code_t::unavailable}}};
    post_preview_service_notifications(preview, sink);
    rows = drained(center);
    check_audio_error(rows[0], "Chart preview stopped: the file of a sound could not be opened.");
    preview.pump->decode->status = wormedit::failure_code_t::capacity_exceeded;
    post_preview_service_notifications(preview, sink);
    rows = drained(center);
    check_audio_error(rows[0], "Chart preview stopped: too many sounds play at once here.");
    preview.pump.reset();
    post_preview_service_notifications(preview, sink);
    rows = drained(center);
    check_audio_error(rows[0], "Chart preview stopped: a sound could not be read.");
    preview.status = wormedit::failure_code_t::render_failed;
    post_preview_service_notifications(preview, sink);
    rows = drained(center);
    check_audio_error(rows[0], "Chart preview stopped: the sounds could not be mixed.");
}

TEST_CASE("Idle audio service and consumed selection interruption never repost",
          "[audio][notifications][audio-notifications]") {
    audio::decoded_source_registry_t sources;
    audio::decoded_block_cache_t blocks;
    audio::transport_t transport{blocks};
    audio::audition_transport_bridge_t audition_bridge{transport};
    audio::audition_session_t audition_session{sources, transport, audition_bridge};
    audio::preview_transport_bridge_t preview_bridge{transport};
    audio::preview_session_t preview_session{sources, transport, preview_bridge};
    sdl_audition_output_t audition{audition_session};
    sdl_preview_output_t preview{preview_session};
    notification_center_t center{[] { return notification_time_t{}; }};
    notification_sink_t sink{center};
    song_document_t document;
    workspace_controller_t workspace;
    runtime::chart_preview_t state;
    std::optional<double> playhead;
    service_audio_transport_frame(document, workspace, state, preview_session,
                                  audition, preview, playhead, sink);
    verify_audio_notification(drained(center).empty());
    static_cast<void>(state.compiled.get_or_build(
        runtime::chart_preview_t::source_key_t{chart_id_t{42}, 0, std::nullopt, 0, false}, [](auto&) {}));
    state.paused = true;
    state.resume_frame = 300;
    sink.post(notification_severity_t::success, notification_source_t::edit, "Applied edit.");
    service_audio_transport_frame(document, workspace, state, preview_session,
                                  audition, preview, playhead, sink);
    auto rows = drained(center);
    verify_audio_notification(rows.size() == 2);
    verify_audio_notification(rows[0].severity == notification_severity_t::hint);
    verify_audio_notification(center.current_line()->message == "Applied edit.");
    verify_audio_notification(!state.chart() && !state.paused && state.resume_frame == 0);
    verify_audio_notification(!playhead);
    service_audio_transport_frame(document, workspace, state, preview_session,
                                  audition, preview, playhead, sink);
    verify_audio_notification(drained(center).size() == 2);
}

TEST_CASE("Preview audio tail retains the final editable playhead row", "[audio][playhead-tail]") {
    timing_index_t timing{.divisions_per_standard_measure = 960, .total_rows = 1920};
    timing.rows = {{.absolute_row = 0, .before_delays_seconds = {0, 1},
                   .event_seconds = {0, 1}, .after_stops_seconds = {0, 1}, .effective_bpm = {120, 1}},
                  {.absolute_row = 1920, .before_delays_seconds = {4, 1},
                   .event_seconds = {4, 1}, .after_stops_seconds = {4, 1}, .effective_bpm = {120, 1}}};
    timing.segments = {{.begin_row = 0, .end_row = 1920, .begin_seconds = {0, 1},
                        .end_seconds = {4, 1}, .effective_bpm = {120, 1}}};
    CHECK(timing.row_at_frame(audio::output_sample_rate * 2, audio::output_sample_rate, chart_end_policy_t::clamp_to_last_row) == 960.0);
    CHECK(timing.row_at_frame(audio::output_sample_rate * 4, audio::output_sample_rate, chart_end_policy_t::clamp_to_last_row) == 1919.0);
    CHECK(timing.row_at_frame(audio::output_sample_rate * 4 + 1, audio::output_sample_rate, chart_end_policy_t::clamp_to_last_row) == 1919.0);
    CHECK(timing.row_at_frame(audio::output_sample_rate * 30, audio::output_sample_rate, chart_end_policy_t::clamp_to_last_row) == 1919.0);
    timing.rows.back().after_stops_seconds = {4, 0};
    CHECK_FALSE(timing.row_at_frame(audio::output_sample_rate * 30, audio::output_sample_rate, chart_end_policy_t::clamp_to_last_row));
    CHECK_FALSE(timing_index_t{}.row_at_frame(audio::output_sample_rate, audio::output_sample_rate, chart_end_policy_t::clamp_to_last_row));
}

namespace {
auto deferred_seek_failure_preserves_position() -> bool {
    audio::decoded_source_registry_t sources;
    const auto source = sources.create_generated_source({
        .source = {"notification-seek", "v1"}, .interleaved_stereo = std::vector<float>(88'200, 0.5F)});
    if (!source) return false;
    audio::decoded_block_cache_t blocks;
    audio::transport_t transport{blocks};
    audio::preview_transport_bridge_t preview_bridge{transport};
    audio::preview_session_t session{sources, transport, preview_bridge};
    audio::audition_transport_bridge_t audition_bridge{transport};
    audio::audition_session_t audition_session{sources, transport, audition_bridge};
    sdl_audition_output_t audition{audition_session};
    sdl_preview_output_t output{session};
    if (!output.open()) return false;
    preview_schedule_t schedule{.sample_rate = audio::output_sample_rate};
    schedule.bgm = {{.sample_frame = 0, .object = object_id_t{1}, .resource = resource_id_t{1}}};
    const audio::preview_object_source_binding_t binding{
        .object = object_id_t{1}, .voices = {{.source = source->source, .frame_count = 44'100}}};
    if (!output.start(schedule, std::span{&binding, 1})) return false;
    sources.clear();
    if (!output.seek(1'234)) return false;
    notification_center_t center{[] { return notification_time_t{}; }};
    notification_sink_t sink{center};
    runtime::chart_preview_t state;
    song_document_t document;
    workspace_controller_t workspace;
    std::optional<double> playhead;
    const auto deadline = SDL_GetTicks() + 500;
    while (!state.paused && SDL_GetTicks() < deadline) {
        service_audio_transport_frame(document, workspace, state, session, audition, output,
                                      playhead, sink);
        SDL_Delay(1);
    }
    const auto rows = drained(center);
    return state.paused && state.resume_frame == 1'234 && !output.playing() &&
           rows.size() == 1 && rows.front().severity == notification_severity_t::error &&
           rows.front().message == "Chart preview stopped: the file of a sound could not be opened.";
}
}

TEST_CASE("Deferred chart seek decode failure notifies and retains the requested position",
          "[audio][notifications][audio-notifications][async-seek]") {
    verify_audio_notification(SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy"));
    verify_audio_notification(SDL_InitSubSystem(SDL_INIT_AUDIO));
    verify_audio_notification(deferred_seek_failure_preserves_position());
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
}

TEST_CASE("Preview mix identities follow BGM lanes and their explicitly owned linked stem notes",
          "[audio][bgm-mix]") {
    chart_document_t chart;
    chart.bgm_source_lanes = {{.id = object_id_t{10}},
        {.id = object_id_t{20}, .stem_channel = object_id_t{7}}};
    chart.sound_channels = {{.id = object_id_t{7}, .events = {{.id = object_id_t{70}}}}};
    chart.measures = {{.id = measure_id_t{1},
        .notes = {{.id = object_id_t{1}, .sound_channel_event = object_id_t{70}}, {.id = object_id_t{2}}},
        .bgm_events = {{.id = object_id_t{3}, .source_lane = object_id_t{10}},
            {.id = object_id_t{4}, .source_lane = object_id_t{20}}}}};
    std::vector<audio::preview_object_source_binding_t> bindings;
    for (std::uint64_t id = 1; id <= 5; ++id)
        bindings.push_back({.object = object_id_t{id}, .voices = {{}, {}}});
    runtime::assign_preview_bgm_mix_groups(chart, bindings);
    const std::array<std::uint64_t, 5> expected{20, 0, 10, 20, 0};
    for (std::size_t index = 0; index < bindings.size(); ++index)
        for (const auto& voice : bindings[index].voices)
            verify_audio_notification(voice.mix_group == expected[index]);
    std::ranges::reverse(chart.bgm_source_lanes);
    runtime::assign_preview_bgm_mix_groups(chart, bindings);
    verify_audio_notification(bindings.front().voices.front().mix_group == 20);
    chart.bgm_source_lanes.front().stem_channel.reset();
    runtime::assign_preview_bgm_mix_groups(chart, bindings);
    verify_audio_notification(bindings.front().voices.front().mix_group == 0);
}
