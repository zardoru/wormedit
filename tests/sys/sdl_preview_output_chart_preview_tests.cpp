#include "project_audio_sources_fixture.h"
#include "sdl_preview_output_fixture.h"
#include "sdl_preview_output_playhead_fixture.h"
#include "sys/audio/chart_preview_state.h"

#include <wormedit/audio/source_registry.h>

#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_timer.h>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <ranges>
#include <span>
#include <vector>

using namespace wormedit::test::sdl_preview;

namespace {
auto chart_music_preview_ignores_waveform_selection() -> bool {
    using namespace wormedit;
    song_document_t document{
        .id = song_id_t{8},
        .revision = 4,
        .audio_assets = {{.id = asset_id_t{5}, .source_path = "keysound-c4.ogg"},
                         {.id = asset_id_t{6}, .source_path = "keysound-g4.ogg"}},
        .resources = {{.id = resource_id_t{7}, .name = "song music", .asset = asset_id_t{5},
                       .roles = {resource_role_t::music}}},
        .charts = {{.id = chart_id_t{9},
                    .divisions_per_standard_measure = 960,
                    .measures = {{.id = measure_id_t{10},
                                  .definition = {{1, 1}, meter_t{4, 4}}}},
                    .bpms = {{.id = object_id_t{11},
                              .position = {measure_id_t{10}, 0},
                              .beats_per_minute = {120, 1}}}}}};
    wormedit::sys::project_audio_sources_t project_sources;
    wormedit::audio::decoded_source_registry_t& sources = project_sources.registry();
    const auto registered_music = sources.create_source(
        {.asset = asset_id_t{5},
         .path = std::filesystem::path{WORMEDIT_FIXTURE_DIR} / "audio/keysound-c4.ogg",
         .source = {"fixture:document-music", "music-v1"}});
    const auto registered_inspection = sources.create_source(
        {.asset = asset_id_t{6},
         .path = std::filesystem::path{WORMEDIT_FIXTURE_DIR} / "audio/keysound-g4.ogg",
         .source = {"fixture:waveform-inspection", "waveform-v1"}});
    sys::runtime::chart_preview_t preview;
    const auto error = preview.compile_if_needed(document.charts.front(), document, retained_sources_for(document, project_sources));
    workspace_controller_t workspace;
    workspace.selected_chart = chart_id_t{9};
    workspace.transport.audio_asset = asset_id_t{6};
    return registered_music && registered_inspection && !error && preview.compiled.value().schedule &&
           preview.compiled.value().schedule->music && preview.compiled.value().schedule->music->resource == resource_id_t{7} &&
           preview.music_asset() == asset_id_t{5} && preview.matches_selection(document, workspace);
}
} // namespace

TEST_CASE("chart music preview follows the document music resource, not waveform selection",
          "[integration][sys][chart-preview][music]") {
    CHECK(chart_music_preview_ignores_waveform_selection());
}

TEST_CASE("count-in setting recompiles preview pulses without resetting paused music position",
          "[integration][sys][chart-preview][timing-settings]") {
    using namespace wormedit;
    song_document_t document{.id = {1}, .revision = 2,
        .charts = {{.id = {1}, .beat_zero_audio_offset_seconds = {4, 1},
            .measures = {{.id = {1}}},
            .bpms = {{.id = {2}, .position = {{1}, 0}, .beats_per_minute = {120, 1}}}}}};
    wormedit::sys::project_audio_sources_t project_sources;
    sys::runtime::chart_preview_t preview;
    expect_pitch(!preview.compile_if_needed(document.charts.front(), document, retained_sources_for(document, project_sources)));
    expect_pitch(preview.compiled.is_bound_to(wormedit::sys::runtime::chart_preview_t::source_key_t{{1}, 2, std::nullopt, preview.count_in_measures(), false}));
    preview.pause_at(3000);
    sys::metronome_t metronome;
    project_sources.metronome = &metronome;
    preview.metronome = &metronome;
    expect_pitch(metronome.set_count_in(2));
    expect_pitch(!metronome.set_count_in(5));
    expect_pitch(!preview.compiled.is_bound_to(wormedit::sys::runtime::chart_preview_t::source_key_t{{1}, 2, std::nullopt, preview.count_in_measures(), false}));
    expect_pitch(!preview.compile_if_needed(document.charts.front(), document, retained_sources_for(document, project_sources)));
    expect_pitch(preview.compiled.is_bound_to(wormedit::sys::runtime::chart_preview_t::source_key_t{{1}, 2, std::nullopt, preview.count_in_measures(), false}));
    expect_pitch(preview.resume_frame == 3000);
    expect_pitch(preview.paused);
    expect_pitch(preview.compiled.value().schedule.has_value());
    expect_pitch(std::ranges::count_if(preview.compiled.value().schedule->metronome,
        [](const auto& click) { return click.pulse < 0; }) == 8);
    expect_pitch(document.revision == 2);
}

TEST_CASE("bookmark insertion can advance only the matching compiled preview revision",
          "[integration][sys][chart-preview][bookmarks]") {
    wormedit::sys::runtime::chart_preview_t preview;
    static_cast<void>(preview.compiled.get_or_build(
        wormedit::sys::runtime::chart_preview_t::source_key_t{wormedit::chart_id_t{9}, 12, std::nullopt, 0, false},
        [](auto& data) { data.schedule.emplace(); data.timing.emplace(); }));

    CHECK(preview.preserve_bookmark_revision(wormedit::chart_id_t{9}, 12, 13));
    CHECK(preview.revision() == 13);
    CHECK_FALSE(preview.preserve_bookmark_revision(wormedit::chart_id_t{9}, 12, 13));
    CHECK_FALSE(preview.preserve_bookmark_revision(wormedit::chart_id_t{8}, 13, 14));
    CHECK_FALSE(preview.preserve_bookmark_revision(wormedit::chart_id_t{9}, 13, 15));
    CHECK(preview.revision() == 13);
}

namespace {
auto fractional_preview_start(double subrow, std::optional<std::uint64_t> exact_start = std::nullopt)
    -> std::uint64_t {
    using namespace wormedit;
    song_document_t document{.id = song_id_t{1}, .revision = 1,
        .charts = {{.id = chart_id_t{1}, .divisions_per_standard_measure = 960,
            .measures = {{.id = measure_id_t{1}}},
            .bpms = {{.id = object_id_t{1}, .position = {measure_id_t{1}, 0},
                      .beats_per_minute = {120, 1}}}}}};
    wormedit::sys::project_audio_sources_t project_sources;
    wormedit::audio::decoded_source_registry_t& sources = project_sources.registry();
    audio::decoded_block_cache_t cache;
    audio::transport_t transport{cache};
    audio::preview_transport_bridge_t preview_bridge{transport};
    audio::audition_transport_bridge_t audition_bridge{transport};
    audio::preview_session_t session{sources, transport, preview_bridge};
    audio::audition_session_t audition{sources, transport, audition_bridge};
    sys::sdl_preview_output_t output{session};
    sys::sdl_audition_output_t audition_output{audition};
    expect_pitch(bool(output.open()));
    sys::runtime::chart_preview_t preview;
    (void)preview.play_pause(&document.charts.front(), document, retained_sources_for(document, project_sources), audition_output,
        session, output, local_position_t{measure_id_t{1}, 480}, false, exact_start, subrow);
    expect_pitch(output.playing());
    expect_pitch(preview.feedback.accepted &&
                 preview.feedback.severity == notification_severity_t::success);
    const auto start = preview.resume_frame;
    preview.stop(audition_output, output);
    output.close();
    return start;
}

auto chart_preview_end_includes_music_tail() -> bool {
    using namespace wormedit;
    using namespace wormedit::audio;
    song_document_t document{
        .id = song_id_t{1},
        .revision = 1,
        .audio_assets = {{.id = asset_id_t{2}, .source_path = "generated:music-tail"}},
        .resources = {{.id = resource_id_t{3}, .name = "music", .asset = asset_id_t{2},
                       .roles = {resource_role_t::music}}},
        .charts = {{.id = chart_id_t{4},
                    .divisions_per_standard_measure = 960,
                    .measures = {{.id = measure_id_t{5},
                                  .definition = {{1, 1}, meter_t{4, 4}}}},
                    .bpms = {{.id = object_id_t{6},
                              .position = {measure_id_t{5}, 0},
                              .beats_per_minute = {120, 1}}}}}};
    sys::project_audio_sources_t project_sources;
    auto& sources = project_sources.registry();
    const auto registered = sources.create_source({
        .asset = asset_id_t{2},
        .path = fixture_path("sliced-seek-source.ogg"),
        .source = {"fixture:music-tail", "chart-preview-tail-v1"},
    });
    if (!registered) return false;
    const auto music_frames = registered->output_frame_count;
    if (music_frames <= output_sample_rate * 2U) return false;

    sys::runtime::chart_preview_t preview;
    if (preview.compile_if_needed(document.charts.front(), document, retained_sources_for(document, project_sources)) ||
        !preview.compiled.value().schedule || !preview.compiled.value().schedule->music)
        return false;
    return preview.compiled.value().schedule->music->frame_count == music_frames && preview.compiled.value().end_frame == music_frames;
}
} // namespace

TEST_CASE("chart preview end includes decoded music after the visual chart endpoint",
          "[integration][sys][chart-preview][tail]") {
    CHECK(chart_preview_end_includes_music_tail());
}

TEST_CASE("Chart playback starts from fractional cursor rows and honors exact frame overrides",
          "[integration][audio][sdl][preview][fractional-preview]") {
    expect_pitch(SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy"));
    expect_pitch(SDL_InitSubSystem(SDL_INIT_AUDIO));
    const preview_audio_subsystem_t audio_subsystem;
    expect_pitch(fractional_preview_start(7.25) == 44'766);
    expect_pitch(fractional_preview_start(-7.25) == 43'434);
    expect_pitch(fractional_preview_start(7.25, 12'345) == 12'345);
}

namespace {
struct preview_feedback_fixture_t {
    wormedit::sys::project_audio_sources_t project_sources;
    wormedit::audio::decoded_source_registry_t& sources = project_sources.registry();
    wormedit::audio::decoded_block_cache_t cache;
    wormedit::audio::transport_t transport{cache};
    wormedit::audio::preview_transport_bridge_t preview_bridge{transport};
    wormedit::audio::audition_transport_bridge_t audition_bridge{transport};
    wormedit::audio::preview_session_t session{sources, transport, preview_bridge};
    wormedit::audio::audition_session_t audition{sources, transport, audition_bridge};
    wormedit::sys::sdl_preview_output_t output{session};
    wormedit::sys::sdl_audition_output_t audition_output{audition};
    wormedit::sys::runtime::chart_preview_t preview;
    wormedit::song_document_t document{.id = wormedit::song_id_t{1}, .revision = 1,
        .charts = {{.id = wormedit::chart_id_t{1}, .divisions_per_standard_measure = 960,
            .measures = {{.id = wormedit::measure_id_t{1}}},
            .bpms = {{.id = wormedit::object_id_t{1}, .position = {wormedit::measure_id_t{1}, 0},
                      .beats_per_minute = {120, 1}}}}}};
};

void expect_preview_feedback(const preview_feedback_fixture_t& fixture,
                             wormedit::notification_severity_t severity, bool accepted) {
    CHECK(fixture.preview.feedback.severity == severity);
    CHECK(fixture.preview.feedback.accepted == accepted);
}
} // namespace

TEST_CASE("chart preview result metadata separates user precondition from output failure",
          "[integration][sys][chart-preview][notifications]") {
    using namespace wormedit;
    preview_feedback_fixture_t fixture;
    fixture.preview.resume_frame = 123;
    CHECK(fixture.preview.play_pause(nullptr, fixture.document, retained_sources_for(fixture.document, fixture.project_sources),
        fixture.audition_output, fixture.session, fixture.output) == "Select a chart before starting preview.");
    expect_preview_feedback(fixture, notification_severity_t::warning, false);
    CHECK(fixture.preview.resume_frame == 123);
    const auto failed = fixture.preview.play_pause(&fixture.document.charts.front(), fixture.document,
        retained_sources_for(fixture.document, fixture.project_sources), fixture.audition_output, fixture.session, fixture.output);
    CHECK_FALSE(failed.empty());
    expect_preview_feedback(fixture, notification_severity_t::error, false);
}

TEST_CASE("chart preview rejected seek retains explicit metadata and current position",
          "[integration][sys][chart-preview][notifications]") {
    using namespace wormedit;
    preview_feedback_fixture_t fixture;
    workspace_controller_t workspace;
    fixture.preview.resume_frame = 123;
    CHECK(fixture.preview.seek_audio_milliseconds(200, fixture.document, workspace,
        fixture.audition_output, fixture.session, fixture.output) == "Chart preview seek is unavailable for the selected chart.");
    expect_preview_feedback(fixture, notification_severity_t::warning, false);
    CHECK(fixture.preview.resume_frame == 123);
}

TEST_CASE("chart preview starts and advances through unmetered partial measures",
          "[integration][sys][chart-preview][partial-measure]") {
    using namespace wormedit;
    REQUIRE(SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy"));
    REQUIRE(SDL_InitSubSystem(SDL_INIT_AUDIO));
    const preview_audio_subsystem_t audio_subsystem;
    preview_feedback_fixture_t fixture;
    fixture.document.charts.front().measures.front().definition = {{721, 960}, std::nullopt};
    fixture.document.charts.front().beat_zero_audio_offset_seconds = {-1, 4};
    REQUIRE(fixture.output.open());
    const auto started = fixture.preview.play_pause(&fixture.document.charts.front(),
        fixture.document, retained_sources_for(fixture.document, fixture.project_sources), fixture.audition_output, fixture.session,
        fixture.output, local_position_t{{1}, 0});
    expect_preview_feedback(fixture, notification_severity_t::success, true);
    CHECK(started == "Chart preview started at the cursor.");
    CHECK(wait_for_silent_preview_frame(fixture.session, fixture.output));
    fixture.preview.stop(fixture.audition_output, fixture.output);
    fixture.output.close();
}

TEST_CASE("chart preview reports a fatal diagnostic after preceding timing warnings",
          "[integration][sys][chart-preview][partial-measure]") {
    using namespace wormedit;
    preview_feedback_fixture_t fixture;
    auto& chart = fixture.document.charts.front();
    chart.beat_zero_audio_offset_seconds = {-1, 1};
    chart.divisions_per_standard_measure = 3;
    chart.measures.front().definition = {{1, 1}, meter_t{4, 4}};
    const auto failed = fixture.preview.compile_if_needed(chart, fixture.document, retained_sources_for(fixture.document, fixture.project_sources));
    REQUIRE(failed);
    CHECK(*failed == "measure meter cannot produce exact metronome pulse rows");
    expect_preview_feedback(fixture, notification_severity_t::error, false);
    CHECK_FALSE(fixture.preview.compiled.value().schedule);
}

TEST_CASE("Layer assist runtime filters stable memberships and deduplicates chords",
          "[unit][audio][layer-assist]") {
    using namespace wormedit;
    sys::runtime::chart_preview_t preview;
    static_cast<void>(preview.compiled.get_or_build(
        sys::runtime::chart_preview_t::source_key_t{chart_id_t{7}, 0, std::nullopt, 0, false}, [](auto&) {}));
    preview.layer_assist_chart = chart_id_t{7};
    preview.layer_assist_layers = {layer_id_t{11}, layer_id_t{12}};
    preview.compiled.value().schedule = preview_schedule_t{};
    preview.compiled.value().schedule->layer_ticks = {{20, {layer_id_t{11}}}, {10, {layer_id_t{11}, layer_id_t{12}}},
                                     {10, {layer_id_t{12}}}, {30, {layer_id_t{99}}}};
    CHECK(preview.layer_assist_frames() == std::vector<std::uint64_t>{10,20});
    preview.layer_assist_chart = chart_id_t{8};
    CHECK(preview.layer_assist_frames().empty());
}

TEST_CASE("SDL BGM lane mixing mutes and resumes a live stem without restarting playback",
          "[integration][audio][sdl][bgm-mix]") {
    using namespace wormedit;
    using namespace wormedit::audio;
    expect_pitch(SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy"));
    expect_pitch(SDL_InitSubSystem(SDL_INIT_AUDIO));
    const preview_audio_subsystem_t audio_subsystem;
    decoded_source_registry_t sources;
    const auto registered = sources.create_generated_source({
        .source = {"generated:lane-mix", "lane-mix-v1"},
        .interleaved_stereo = generated_sine(output_sample_rate * 2)});
    expect_pitch(static_cast<bool>(registered));
    decoded_block_cache_t blocks;
    transport_t transport{blocks};
    preview_transport_bridge_t bridge{transport};
    preview_session_t session{sources, transport, bridge};
    sys::sdl_preview_output_t output{session};
    expect_pitch(output.open());
    device_capture_t capture{output.audio_device_id()};
    preview_schedule_t schedule{.sample_rate = output_sample_rate};
    schedule.bgm = {{.sample_frame = 0, .object = object_id_t{1}, .resource = resource_id_t{1}}};
    const preview_object_source_binding_t binding{.object = object_id_t{1}, .voices = {{
        .source = registered->source, .frame_count = output_sample_rate * 2, .mix_group = 77}}};
    sys::runtime::chart_preview_t preview;
    const std::array<std::uint64_t, 1> muted{77};
    preview.set_bgm_mix(chart_id_t{1}, muted, session);
    expect_pitch(static_cast<bool>(output.start(schedule, std::span{&binding, 1})));
    const auto generation = session.playhead().generation;
    wait_capture_frames(capture, output, 4410);
    expect_pitch(std::ranges::all_of(std::span(capture.samples).first(4410),
        [](float value) { return value == 0; }));
    preview.set_bgm_mix(chart_id_t{1}, {}, session);
    // Drain two queued callback blocks before checking the full 4,410-sample window.
    auto end = capture.count.load() + 8192 + 4410;
    wait_capture_frames(capture, output, end);
    expect_pitch(std::ranges::any_of(std::span(capture.samples).subspan(end - 4410, 4410),
        [](float value) { return std::abs(value) > .001F; }));
    preview.set_bgm_mix(chart_id_t{1}, muted, session);
    end = capture.count.load() + 8192 + 4410;
    wait_capture_frames(capture, output, end);
    expect_pitch(std::ranges::all_of(std::span(capture.samples).subspan(end - 4410, 4410),
        [](float value) { return value == 0; }));
    expect_pitch(session.playhead().generation == generation);
    expect_pitch(output.playing());
    capture.detach();
    (void)output.stop();
    output.close();
}

namespace {
void check_revision_only_keeps_preview(preview_feedback_fixture_t& fixture) {
    fixture.preview.paused = true;
    fixture.preview.resume_frame = 123;
    ++fixture.document.revision;
    CHECK_FALSE(fixture.project_sources.reconcile_if_needed(fixture.document));
    CHECK(fixture.preview.paused);
    CHECK(fixture.preview.resume_frame == 123);
}

void check_binding_change_invalidates_preview(preview_feedback_fixture_t& fixture) {
    using namespace wormedit;
    fixture.document.audio_assets.push_back({.id = asset_id_t{55},
        .source_path = fixture_path("keysound-c4.ogg")});
    ++fixture.document.revision;
    REQUIRE(fixture.project_sources.reconcile_if_needed(fixture.document) == std::optional<std::size_t>{0});
    CHECK_FALSE(fixture.preview.paused);
    CHECK(fixture.preview.resume_frame == 0);
    CHECK(fixture.project_sources.registry().binding(asset_id_t{55}));
}
} // namespace

TEST_CASE("project source reconciliation invalidates preview only when bindings change",
          "[integration][sys][chart-preview][audio-sources]") {
    preview_feedback_fixture_t fixture;
    fixture.project_sources.audition_output = &fixture.audition_output;
    fixture.project_sources.preview_output = &fixture.output;
    fixture.project_sources.preview = &fixture.preview;
    REQUIRE(fixture.project_sources.reconcile(fixture.document, {}) == std::optional<std::size_t>{0});
    check_revision_only_keeps_preview(fixture);
    check_binding_change_invalidates_preview(fixture);
}

TEST_CASE("Failed preview recompilation preserves prior compiled products", "[integration][sys][chart-preview]") {
    using namespace wormedit;
    song_document_t document{.id = {1}, .revision = 2,
        .charts = {{.id = {1}, .measures = {{.id = {1}}},
            .bpms = {{.id = {2}, .position = {{1}, 0}, .beats_per_minute = {120, 1}}}}}};
    sys::project_audio_sources_t sources;
    sys::runtime::chart_preview_t preview;
    REQUIRE_FALSE(preview.compile_if_needed(document.charts.front(), document, sources));
    const auto key = *preview.compiled.key();
    const auto builds = preview.compiled.build_count();
    const auto* rows = preview.compiled.value().timing->rows.data();
    ++document.revision;
    document.charts.front().divisions_per_standard_measure = 0;
    REQUIRE(preview.compile_if_needed(document.charts.front(), document, sources));
    CHECK(preview.compiled.is_bound_to(key));
    CHECK(preview.compiled.build_count() == builds);
    CHECK(preview.compiled.value().timing->rows.data() == rows);
}

namespace {
auto initialize_presentation_audio() -> bool {
    return SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy") && SDL_InitSubSystem(SDL_INIT_AUDIO);
}

struct presentation_stream_guard_t {
    wormedit::sys::sdl_preview_output_t& output;
    bool locked;
    explicit presentation_stream_guard_t(wormedit::sys::sdl_preview_output_t& value)
        : output(value), locked(wormedit::sys::sdl_preview_output_test_access_t::lock_stream(output)) {}
    ~presentation_stream_guard_t() {
        if (locked) wormedit::sys::sdl_preview_output_test_access_t::unlock_stream(output);
    }
};

auto presentation_report(t276_output_fixture_t& fixture) -> wormedit::audio::playhead_state_t {
    const auto current = fixture.session.playhead();
    return {.active = true, .timeline_frame = 66'150, .generation = current.generation,
        .transport_generation = current.transport_generation,
        .report_time_ns = 1'000'000'000, .unwrapped_frame = 66'150,
        .rendered_frame = 100'000};
}

void install_presentation_cuts(wormedit::sys::runtime::chart_preview_t& preview) {
    using namespace wormedit;
    const std::array cuts{export_cut_t{.id = object_id_t{1},
        .begin_milliseconds = 1000, .end_milliseconds = 2000}};
    const auto timeline = export_cut_timeline_t::from(cuts);
    REQUIRE(timeline.diagnostics.empty());
    const auto frames = export_cut_frame_timeline_t::from(timeline.value, audio::output_sample_rate);
    REQUIRE(frames.diagnostics.empty());
    preview.compiled.value().cut_frames = frames.value;
}

void check_cut_presentation_projection(wormedit::sys::runtime::chart_preview_t& preview,
                                       t276_output_fixture_t& fixture) {
    CHECK(preview.presentation_frame == 67'032);
    CHECK(preview.display_frame(fixture.session) == 67'473);
    CHECK(preview.source_frame(preview.display_frame(fixture.session)) == 111'573);
    CHECK(fixture.output.timeline_frame() == 66'150);
}

void check_paused_presentation_projection(wormedit::sys::runtime::chart_preview_t& preview,
                                          t276_output_fixture_t& fixture,
                                          wormedit::audio::playhead_state_t& report) {
    preview.pause_shown(fixture.session); // At the presented frame, not the earlier report (66'150).
    CHECK((preview.resume_frame == 66'591 && preview.paused_display->shown_frame == 67'032));
    report.active = false;
    wormedit::sys::sdl_preview_output_test_access_t::publish_presentation_report(fixture.output, report);
    preview.pause_at(1234);
    preview.update_presentation_frame(1'040'000'000);
    CHECK_FALSE(preview.presentation_frame);
    CHECK(preview.display_frame(fixture.session) == 1234);
}
} // namespace

TEST_CASE("Chart presentation projection shares the audible estimate with display offset and cut inverse",
          "[audio][sdl][preview][presentation-clock]") {
    using namespace wormedit;
    REQUIRE(initialize_presentation_audio());
    preview_audio_subsystem_t subsystem;
    t276_output_fixture_t fixture;
    REQUIRE(fixture.ready);
    presentation_stream_guard_t guard{fixture.output};
    REQUIRE(guard.locked);
    const auto report = presentation_report(fixture);
    sys::sdl_preview_output_test_access_t::publish_presentation_report(fixture.output, report);
    sys::runtime::chart_preview_t preview;
    preview.output_observer = &fixture.output;
    preview.display_latency_ms = 10;
    install_presentation_cuts(preview);
    preview.update_presentation_frame(1'020'000'000);
    check_cut_presentation_projection(preview, fixture);
}

TEST_CASE("Chart presentation projection invalidates changed output evidence and leaves pause exact",
          "[audio][sdl][preview][presentation-clock]") {
    using namespace wormedit;
    REQUIRE(initialize_presentation_audio());
    preview_audio_subsystem_t subsystem;
    t276_output_fixture_t fixture;
    REQUIRE(fixture.ready);
    presentation_stream_guard_t guard{fixture.output};
    REQUIRE(guard.locked);
    auto report = presentation_report(fixture);
    sys::sdl_preview_output_test_access_t::publish_presentation_report(fixture.output, report);
    sys::runtime::chart_preview_t preview{.display_latency_ms = 10, .output_observer = &fixture.output};
    preview.update_presentation_frame(1'020'000'000);
    report.rate_index = static_cast<std::uint64_t>(audio::playback_rate_id_t::half);
    sys::sdl_preview_output_test_access_t::publish_presentation_report(fixture.output, report);
    CHECK(preview.display_frame(fixture.session) == 66'591);
    preview.update_presentation_frame(1'020'000'000);
    CHECK(preview.display_frame(fixture.session) == 67'032);
    check_paused_presentation_projection(preview, fixture, report);
}
