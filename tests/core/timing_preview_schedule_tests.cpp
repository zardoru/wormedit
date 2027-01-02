#include "../support/stale_action_assertions.h"
#include "timing_test_fixture.h"
#include <wormedit/core/timing.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <source_location>
#include <span>
#include <string>
#include <utility>
#include <vector>

using namespace wormedit;
using namespace wormedit::timing_test;

TEST_CASE("preview schedule keeps separate sorted queues and stable simultaneous order",
          "[unit][core][timing][preview]") {
    auto chart = base_chart();
    chart.beat_zero_audio_offset_seconds = {};
    chart.bgm_source_lanes = {
        {.id = object_id_t{40}, .name = "late", .source_order = 2},
        {.id = object_id_t{41}, .name = "early", .source_order = 1},
    };
    chart.measures[0].notes = {
        {.id = object_id_t{50},
         .position = {measure_id_t{1}, 240},
         .lane = lane_id_t{1},
         .sound = resource_id_t{5},
         .provenance = {.source_order = 4}},
        {.id = object_id_t{51},
         .position = {measure_id_t{1}, 240},
         .lane = lane_id_t{2},
         .sound = resource_id_t{6},
         .provenance = {.source_order = 3}},
    };
    chart.measures[0].bgm_events = {
        {.id = object_id_t{60},
         .position = {measure_id_t{1}, 240},
         .source_lane = object_id_t{40},
         .sound = resource_id_t{7},
         .provenance = {.source_order = 1}},
        {.id = object_id_t{61},
         .position = {measure_id_t{1}, 240},
         .source_lane = object_id_t{41},
         .sound = resource_id_t{8},
         .provenance = {.source_order = 9}},
    };
    chart.bga_events = {
        {.id = object_id_t{70},
         .position = {measure_id_t{1}, 240},
         .resource = resource_id_t{9},
         .kind = visual_event_kind_t::layer,
         .provenance = {.source_order = 1}},
        {.id = object_id_t{71},
         .position = {measure_id_t{1}, 240},
         .resource = resource_id_t{10},
         .kind = visual_event_kind_t::background,
         .provenance = {.source_order = 9}},
    };

    const auto timing = timing_index_t::from(chart);
    REQUIRE(timing.value);
    const auto built = build_preview_schedule(chart, *timing.value, {.sample_rate = 48'000});
    REQUIRE(built);
    const auto& schedule = *built.schedule;
    REQUIRE(schedule.playable.size() == 2);
    REQUIRE(schedule.bgm.size() == 2);
    REQUIRE(schedule.bga.size() == 2);
    CHECK(schedule.playable[0].object == object_id_t{51});
    CHECK(schedule.playable[1].object == object_id_t{50});
    CHECK(schedule.bgm[0].object == object_id_t{61});
    CHECK(schedule.bgm[1].object == object_id_t{60});
    CHECK(schedule.bga[0].object == object_id_t{71});
    CHECK(schedule.bga[1].object == object_id_t{70});
    CHECK(schedule.playable[0].sample_frame == 24'000);
    REQUIRE(schedule.metronome.size() == 7);
    CHECK(schedule.metronome[0].accent == metronome_accent_t::measure);
    CHECK(schedule.metronome[4].accent == metronome_accent_t::measure);
}

TEST_CASE("metronome count-in extrapolates exact signed times from row zero",
          "[unit][core][timing][preview][count-in]") {
    auto chart = base_chart();
    chart.beat_zero_audio_offset_seconds = {2, 1};
    chart.pauses.push_back({.id = object_id_t{20},
                            .position = {measure_id_t{1}, 0},
                            .kind = pause_kind_t::delay,
                            .duration = {500, 1},
                            .source_unit = pause_unit_t::milliseconds});
    const auto timing = timing_index_t::from(chart);
    REQUIRE(timing.value);

    const auto built =
        build_preview_schedule(chart, *timing.value, {.sample_rate = 48'000, .count_in_pulses = 4});
    REQUIRE(built);
    const auto& clicks = built.schedule->metronome;
    REQUIRE(clicks.size() == 11);
    CHECK(clicks[0].sample_frame == 24'000);
    CHECK(clicks[0].pulse == -4);
    CHECK(clicks[0].accent == metronome_accent_t::measure);
    CHECK(clicks[1].sample_frame == 48'000);
    CHECK(clicks[1].pulse == -3);
    CHECK(clicks[1].accent == metronome_accent_t::regular);
    CHECK(clicks[3].sample_frame == 96'000);
    CHECK(clicks[3].pulse == -1);
    CHECK(clicks[4].sample_frame == 120'000);
    CHECK(clicks[4].pulse == 0);
    CHECK(clicks[4].accent == metronome_accent_t::measure);
}

namespace {

auto music_source_tracks_frames_for_signed_offsets() -> bool {
    for (const auto offset : {signed_rational_t{-2, 1}, signed_rational_t{},
                              signed_rational_t{2, 1}}) {
        auto chart = base_chart();
        chart.beat_zero_audio_offset_seconds = offset;
        const auto timing = timing_index_t::from(chart);
        if (!timing.value) return false;
        const auto beat_zero = timing.value->seconds_at(0);
        if (!beat_zero || *beat_zero.seconds != offset) return false;
        const auto music = preview_schedule_t::music_event_t::from(resource_id_t{7}, 200'000);
        if (!music) return false;
        for (const auto frame : {0ULL, 1ULL, 88'200ULL, 150'000ULL})
            if (preview_music_source_frame_at(*music, frame) != frame) return false;
    }
    return true;
}

auto beat_zero_note_frame_matches_music_source_time() -> bool {
    auto chart = base_chart();
    chart.beat_zero_audio_offset_seconds = {2, 1};
    chart.measures[0].notes = {{.id = object_id_t{50},
                                .position = {measure_id_t{1}, 0},
                                .lane = lane_id_t{1},
                                .sound = resource_id_t{5}}};
    const auto timing = timing_index_t::from(chart);
    if (!timing.value) return false;
    const auto beat_zero_time = timing.value->seconds_at(0);
    if (!beat_zero_time || *beat_zero_time.seconds != signed_rational_t{2, 1}) return false;
    const auto note_schedule = build_preview_schedule(
        chart, *timing.value, {.sample_rate = 44'100, .include_metronome = false});
    if (!note_schedule || note_schedule.schedule->playable.size() != 1) return false;
    const auto music = preview_schedule_t::music_event_t::from(resource_id_t{7}, 200'000);
    if (!music) return false;
    const auto audio_time = sample_frame_at(*beat_zero_time.seconds, 44'100);
    return audio_time &&
           note_schedule.schedule->playable.front().sample_frame == *audio_time.frame &&
           preview_music_source_frame_at(*music,
                                         note_schedule.schedule->playable.front().sample_frame) ==
               *audio_time.frame;
}

} // namespace

TEST_CASE("preview music source follows timeline across offsets and beat zero aligns by index",
          "[unit][core][timing][preview][music]") {
    CHECK((music_source_tracks_frames_for_signed_offsets() &&
           beat_zero_note_frame_matches_music_source_time()));
}

TEST_CASE("preview schedule materializes BMSON same-pulse discontinuity order",
          "[unit][core][timing][preview][discontinuity][bmson]") {
    auto chart = base_chart();
    chart.source_family = format_family_t::bmson;
    chart.beat_zero_audio_offset_seconds = {};
    chart.bpms.push_back({.id = object_id_t{12},
                          .position = {measure_id_t{1}, 240},
                          .beats_per_minute = {60, 1},
                          .provenance = {.source_order = 90}});
    chart.pauses.push_back({.id = object_id_t{22},
                            .position = {measure_id_t{1}, 240},
                            .kind = pause_kind_t::stop,
                            .duration = {1, 4},
                            .source_unit = pause_unit_t::seconds,
                            .provenance = {.source_order = 100}});
    chart.measures.front().notes.push_back({.id = object_id_t{52},
                                            .position = {measure_id_t{1}, 240},
                                            .lane = lane_id_t{1},
                                            .sound = resource_id_t{7},
                                            .provenance = {.source_order = 20}});
    chart.bga_events.push_back({.id = object_id_t{72},
                                .position = {measure_id_t{1}, 240},
                                .resource = resource_id_t{9},
                                .provenance = {.source_order = 10}});

    const auto timing = timing_index_t::from(chart);
    REQUIRE(timing.value);
    CHECK(timing.value->discontinuity_profile == timing_discontinuity_profile_t::bmson_1_0);
    const auto built = build_preview_schedule(
        chart, *timing.value, {.sample_rate = 48'000, .include_metronome = false});
    REQUIRE(built);
    CHECK(built.schedule->discontinuity_profile == timing_discontinuity_profile_t::bmson_1_0);

    std::vector<preview_discontinuity_kind_t> at_pulse;
    for (const auto& event : built.schedule->discontinuities) {
        if (event.sample_frame == 24'000) {
            at_pulse.push_back(event.kind);
        }
    }
    REQUIRE(at_pulse.size() == 4);
    CHECK(at_pulse[0] == preview_discontinuity_kind_t::bga);
    CHECK(at_pulse[1] == preview_discontinuity_kind_t::playable);
    CHECK(at_pulse[2] == preview_discontinuity_kind_t::bpm);
    CHECK(at_pulse[3] == preview_discontinuity_kind_t::stop);

    const auto capped = build_preview_schedule(
        chart, *timing.value,
        {.sample_rate = 48'000,
         .maximum_discontinuity_events = 3,
         .include_metronome = false});
    REQUIRE_FALSE(capped);
    CHECK(capped.diagnostics.back().code == timing_error_code_t::capacity_exceeded);
}

TEST_CASE("visual count-in extrapolates from row-zero arrival without weakening strict queries",
          "[unit][core][timing][preview][count-in][scroll]") {
    auto chart = base_chart();
    chart.beat_zero_audio_offset_seconds = {2, 1};
    chart.pauses.push_back({.id = object_id_t{20},
                            .position = {measure_id_t{1}, 0},
                            .kind = pause_kind_t::delay,
                            .duration = {1, 2},
                            .source_unit = pause_unit_t::seconds});
    const auto timing = timing_index_t::from(chart);
    REQUIRE(timing.value);
    const auto scroll = build_scroll_speed_index(chart, *timing.value);
    REQUIRE(scroll);

    const auto strict = timing.value->row_at({3, 2});
    REQUIRE_FALSE(strict);
    const auto preview = timing.value->row_at({3, 2}, {.extrapolate_before_chart = true});
    REQUIRE(preview);
    CHECK(preview.absolute_row == signed_rational_t{-240, 1});

    const auto strict_scroll =
        scroll_speed_at(*scroll.index, *timing.value, *preview.absolute_row);
    REQUIRE_FALSE(strict_scroll);
    const auto preview_scroll = scroll_speed_at(*scroll.index, *timing.value,
                                                *preview.absolute_row,
                                                timing_boundary_side_t::event, true);
    REQUIRE(preview_scroll);
    CHECK(preview_scroll.state->displacement_beats == signed_rational_t{-1, 1});
    CHECK(preview_scroll.state->render_displacement_beats == -1.0);
}

TEST_CASE("preview schedule canonicalizes fused linked notes without merging ordinary polyphony",
          "[unit][core][timing][preview][bmson][layers]") {
    auto chart = base_chart();
    chart.measures.front().notes = {
        {.id = object_id_t{50},
         .position = {measure_id_t{1}, 240},
         .lane = lane_id_t{1},
         .sound = resource_id_t{5},
         .sound_channel_event = object_id_t{500}},
        {.id = object_id_t{51},
         .position = {measure_id_t{1}, 240},
         .lane = lane_id_t{1},
         .sound = resource_id_t{6},
         .sound_channel_event = object_id_t{501}},
        {.id = object_id_t{52},
         .position = {measure_id_t{1}, 240},
         .lane = lane_id_t{1},
         .sound = resource_id_t{7}},
    };
    const auto timing = timing_index_t::from(chart);
    REQUIRE(timing.value);

    const auto built = build_preview_schedule(chart, *timing.value,
                                              {.sample_rate = 48'000, .include_metronome = false});
    REQUIRE(built);
    REQUIRE(built.schedule->playable.size() == 2);
    CHECK(built.schedule->playable[0].object == object_id_t{50});
    CHECK(built.schedule->playable[1].object == object_id_t{52});
    CHECK(built.schedule->playable[0].sample_frame == built.schedule->playable[1].sample_frame);
}

TEST_CASE("count-in accents retain compound meter grouping across negative pulses",
          "[unit][core][timing][preview][count-in][meter]") {
    auto chart = base_chart();
    chart.measures[0].definition = {{3, 4}, meter_t{6, 8}};
    chart.beat_zero_audio_offset_seconds = {3, 1};
    const auto timing = timing_index_t::from(chart);
    REQUIRE(timing.value);

    const auto built =
        build_preview_schedule(chart, *timing.value, {.sample_rate = 48'000, .count_in_pulses = 6});
    REQUIRE(built);
    const auto& clicks = built.schedule->metronome;
    REQUIRE(clicks.size() >= 7);
    CHECK(clicks[0].sample_frame == 72'000);
    CHECK(clicks[0].pulse == -6);
    CHECK(clicks[0].accent == metronome_accent_t::measure);
    CHECK(clicks[3].pulse == -3);
    CHECK(clicks[3].accent == metronome_accent_t::group);
    CHECK(clicks[6].pulse == 0);
    CHECK(clicks[6].accent == metronome_accent_t::measure);
}

TEST_CASE("count-in follows row-zero event time while chart clicks honor pauses and warps",
          "[unit][core][timing][preview][count-in][discontinuity]") {
    auto chart = base_chart();
    chart.beat_zero_audio_offset_seconds = {2, 1};
    chart.pauses = {
        {.id = object_id_t{20},
         .position = {measure_id_t{1}, 0},
         .kind = pause_kind_t::delay,
         .duration = {500, 1},
         .source_unit = pause_unit_t::milliseconds},
        {.id = object_id_t{21},
         .position = {measure_id_t{1}, 240},
         .kind = pause_kind_t::delay,
         .duration = {250, 1},
         .source_unit = pause_unit_t::milliseconds},
        {.id = object_id_t{22},
         .position = {measure_id_t{1}, 240},
         .kind = pause_kind_t::stop,
         .duration = {1, 1},
         .source_unit = pause_unit_t::seconds},
    };
    chart.warps.push_back(
        {.id = object_id_t{23}, .span = {{measure_id_t{1}, 480}, {measure_id_t{1}, 720}}});
    const auto timing = timing_index_t::from(chart);
    REQUIRE(timing.value);

    const auto built =
        build_preview_schedule(chart, *timing.value, {.sample_rate = 48'000, .count_in_pulses = 4});
    REQUIRE(built);
    const auto& clicks = built.schedule->metronome;
    const auto row_zero = std::ranges::find_if(clicks, [](const auto& click) {
        return click.measure == measure_id_t{1} && click.pulse == 0;
    });
    const auto after_delay = std::ranges::find_if(clicks, [](const auto& click) {
        return click.measure == measure_id_t{1} && click.pulse == 1;
    });
    const auto warp_exit = std::ranges::find_if(clicks, [](const auto& click) {
        return click.measure == measure_id_t{1} && click.pulse == 3;
    });
    REQUIRE(row_zero != clicks.end());
    REQUIRE(after_delay != clicks.end());
    REQUIRE(warp_exit != clicks.end());
    CHECK(row_zero->sample_frame == 120'000);    // Offset 2s plus the row-zero delay.
    CHECK(after_delay->sample_frame == 156'000); // Event side includes delay, before stop.
    CHECK(warp_exit->sample_frame == 228'000);   // Stop elapses; the warp interior stays silent.
    CHECK(std::ranges::none_of(clicks, [](const auto& click) {
        return click.measure == measure_id_t{1} && click.pulse == 2;
    }));
}

TEST_CASE("negative count-in times are diagnosed without wrapping into large frames",
          "[unit][core][timing][preview][count-in][offset]") {
    auto chart = base_chart();
    chart.beat_zero_audio_offset_seconds = {-1, 1};
    const auto timing = timing_index_t::from(chart);
    REQUIRE(timing.value);

    const auto built = build_preview_schedule(chart, *timing.value,
                                              {.sample_rate = 48'000, .count_in_pulses = 128});
    REQUIRE(built);
    CHECK(std::ranges::none_of(built.schedule->metronome,
                               [](const auto& click) { return click.pulse < 0; }));
    CHECK(std::ranges::all_of(built.schedule->metronome,
                              [](const auto& click) { return click.sample_frame < 1'000'000; }));
    CHECK(std::ranges::any_of(built.diagnostics, [](const auto& diagnostic) {
        return diagnostic.code == timing_error_code_t::negative_sample_frame &&
               diagnostic.severity == diagnostic_severity_t::warning;
    }));
    CHECK(std::ranges::count_if(built.diagnostics, [](const auto& diagnostic) {
              return diagnostic.message.find("count-in pulses") != std::string::npos;
          }) == 1);
}

TEST_CASE("count-in construction obeys the metronome queue cap atomically",
          "[unit][core][timing][preview][count-in][bounds]") {
    auto chart = base_chart();
    chart.beat_zero_audio_offset_seconds = {2, 1};
    const auto timing = timing_index_t::from(chart);
    REQUIRE(timing.value);

    const auto built = build_preview_schedule(
        chart, *timing.value,
        {.sample_rate = 48'000, .maximum_metronome_events = 10, .count_in_pulses = 4});
    REQUIRE_FALSE(built);
    CHECK_FALSE(built.schedule.has_value());
    CHECK(built.diagnostics.back().code == timing_error_code_t::capacity_exceeded);
}

TEST_CASE("unmetered partial measures keep quarter-note clicks without blocking preview",
          "[unit][core][timing][preview][partial-measure]") {
    auto chart = base_chart();
    chart.measures[0].definition = {{721, 960}, std::nullopt};
    const auto timing = timing_index_t::from(chart);
    REQUIRE(timing.value);
    const auto built = build_preview_schedule(chart, *timing.value, {.sample_rate = 48'000});
    REQUIRE(built);
    REQUIRE(built.diagnostics.empty());
    const auto& clicks = built.schedule->metronome;
    REQUIRE(clicks.size() == 7);
    CHECK(clicks[1].sample_frame == 72'000);
    CHECK(clicks[3].sample_frame == 120'000);
}

TEST_CASE("partial unmetered count-in retains quarter-note spacing",
          "[unit][core][timing][preview][partial-measure]") {
    auto chart = base_chart();
    chart.measures[0].definition = {{721, 960}, std::nullopt};
    chart.beat_zero_audio_offset_seconds = {4, 1};
    const auto timing = timing_index_t::from(chart);
    REQUIRE(timing.value);
    const auto built = build_preview_schedule(chart, *timing.value,
        {.sample_rate = 48'000, .count_in_pulses = 4});
    REQUIRE(built);
    REQUIRE(built.schedule->metronome.size() == 11);
    CHECK(built.schedule->metronome[0].sample_frame == 96'000);
    CHECK(built.schedule->metronome[3].sample_frame == 168'000);
}

TEST_CASE("one-row unmetered measures have a single metronome onset",
          "[unit][core][timing][preview][partial-measure]") {
    auto chart = base_chart();
    chart.measures[0].definition = {{1, 960}, std::nullopt};
    const auto timing = timing_index_t::from(chart);
    REQUIRE(timing.value);
    const auto built = build_preview_schedule(chart, *timing.value, {.sample_rate = 48'000});
    REQUIRE(built);
    REQUIRE(built.schedule->metronome.size() == 4);
    CHECK(built.schedule->metronome.front().sample_frame == 48'000);
}

TEST_CASE("preview queue seek is binary-searchable and advancement is allocation free",
          "[unit][core][timing][preview][queue]") {
    const std::array<preview_audio_event_t, 4> events{{
        {.sample_frame = 10},
        {.sample_frame = 20},
        {.sample_frame = 20},
        {.sample_frame = 30},
    }};
    preview_queue_head_t head;
    seek_preview_queue(std::span<const preview_audio_event_t>{events}, head, 20);
    CHECK(head.index == 1);
    const auto first =
        advance_preview_queue(std::span<const preview_audio_event_t>{events}, head, 21);
    REQUIRE(first.size() == 2);
    CHECK(first[0].sample_frame == 20);
    CHECK(head.index == 3);
    const auto second =
        advance_preview_queue(std::span<const preview_audio_event_t>{events}, head, 40);
    REQUIRE(second.size() == 1);
    CHECK(second[0].sample_frame == 30);
}

TEST_CASE("Preview schedules reject stale geometry and source fingerprints distinctly from capacities",
          "[unit][core][timing][stale-preview]") {
    const auto geometry_changed = GENERATE(false, true);
    const auto chart = base_chart();
    const auto built = timing_index_t::from(chart);
    REQUIRE(built.value.has_value());
    auto timing = *built.value;
    if (geometry_changed) ++timing.total_rows;
    else ++timing.source_fingerprint;
    const auto result = build_preview_schedule(chart, timing, {.include_metronome = false});
    REQUIRE_FALSE(result);
    REQUIRE_FALSE(result.diagnostics.empty());
    test::check_stale_action_message(result.diagnostics.front().message, "Preview timing index");
}

TEST_CASE("timing and preview capacities reject atomically", "[unit][core][timing][bounds]") {
    auto chart = base_chart();
    const auto timing_too_small = timing_index_t::from(chart, {.maximum_boundaries = 1});
    REQUIRE_FALSE(timing_too_small.value);
    CHECK(timing_too_small.diagnostics.back().code == timing_error_code_t::capacity_exceeded);
    const auto events_too_small =
        timing_index_t::from(chart, {.maximum_boundaries = 100, .maximum_timing_events = 1});
    REQUIRE_FALSE(events_too_small.value);
    CHECK(events_too_small.diagnostics.back().code == timing_error_code_t::capacity_exceeded);

    const auto timing = timing_index_t::from(chart);
    REQUIRE(timing.value);
    chart.measures[0].notes.push_back({.id = object_id_t{80},
                                       .position = {measure_id_t{1}, 0},
                                       .lane = lane_id_t{1},
                                       .sound = resource_id_t{1}});
    const auto schedule = build_preview_schedule(
        chart, *timing.value, {.maximum_playable_events = 0, .include_metronome = false});
    REQUIRE_FALSE(schedule);
    CHECK_FALSE(schedule.schedule.has_value());
    CHECK(schedule.diagnostics.back().code == timing_error_code_t::capacity_exceeded);

    auto changed = chart;
    changed.bpms[0].beats_per_minute = {90, 1};
    const auto stale = build_preview_schedule(changed, *timing.value, {.include_metronome = false});
    REQUIRE_FALSE(stale);
    CHECK(stale.diagnostics.back().code == timing_error_code_t::invalid_document);
}

TEST_CASE("fifty-thousand-note preview compilation stays within the interaction safety ceiling",
          "[unit][core][timing][preview][stress]") {
    chart_document_t chart{
        .id = chart_id_t{1},
        .divisions_per_standard_measure = 960,
    };
    chart.measures.reserve(1'000);
    auto next_note = std::uint64_t{10'000};
    for (std::uint64_t measure = 0; measure < 1'000; ++measure) {
        measure_chunk_t chunk{.id = measure_id_t{measure + 1}};
        chunk.notes.reserve(50);
        for (std::uint64_t note = 0; note < 50; ++note) {
            chunk.notes.push_back({.id = object_id_t{next_note++},
                                   .position = {chunk.id, note * 19},
                                   .lane = lane_id_t{note % 8 + 1},
                                   .sound = resource_id_t{1}});
        }
        chart.measures.push_back(std::move(chunk));
    }
    chart.bpms.push_back(
        {.id = object_id_t{1}, .position = {measure_id_t{1}, 0}, .beats_per_minute = {120, 1}});
    const auto timing = timing_index_t::from(chart);
    REQUIRE(timing.value);

    const auto started = std::chrono::steady_clock::now();
    const auto schedule = build_preview_schedule(
        chart, *timing.value, {.maximum_playable_events = 50'000, .include_metronome = false});
    const auto elapsed = std::chrono::steady_clock::now() - started;
    REQUIRE(schedule);
    REQUIRE(schedule.schedule->playable.size() == 50'000);
    CHECK(std::ranges::is_sorted(schedule.schedule->playable, [](const auto& left,
                                                                 const auto& right) {
        return left.sample_frame < right.sample_frame ||
               (left.sample_frame == right.sample_frame && left.object.value < right.object.value);
    }));
    const auto milliseconds =
        std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count();
    INFO("50k preview compilation took " << milliseconds << " ms");
    if (milliseconds > 125) {
        WARN("50k preview compilation exceeded the 125 ms target on this host");
    }
    CHECK(milliseconds < 500);
}

namespace {

void check_layer_tick(bool value, std::source_location at = std::source_location::current()) {
    INFO("Layer tick check at " << at.line());
    CHECK(value);
}

void require_layer_tick(bool value, std::source_location at = std::source_location::current()) {
    INFO("Layer tick requirement at " << at.line());
    REQUIRE(value);
}

auto layer_tick_chart() -> chart_document_t {
    auto chart = base_chart();
    chart.semantic_layers = {{.id = layer_id_t{7}, .name = "Lead"},
                             {.id = layer_id_t{9}, .name = "Rhythm"}};
    constexpr std::array kinds{note_kind_t::tap, note_kind_t::hold, note_kind_t::roll,
        note_kind_t::lift, note_kind_t::mine, note_kind_t::fake, note_kind_t::invisible};
    for (std::size_t i = 0; i < kinds.size(); ++i) {
        note_t note{.id = object_id_t{100+i}, .position = {measure_id_t{1}, (i % 4)*240},
                    .lane = lane_id_t{1}, .kind = kinds[i], .semantic_layers = {layer_id_t{7}}};
        if (kinds[i] == note_kind_t::hold || kinds[i] == note_kind_t::roll)
            note.end = local_position_t{measure_id_t{2}, 0};
        chart.measures.front().notes.push_back(std::move(note));
    }
    chart.measures.back().notes = {{.id = object_id_t{200}, .position = {measure_id_t{2}, 240},
        .lane = lane_id_t{1}, .semantic_layers = {layer_id_t{7}, layer_id_t{9}}}};
    chart.measures.front().bgm_events = {{.id = object_id_t{201}, .position = {measure_id_t{1}, 480},
        .source_lane = object_id_t{500}, .semantic_layers = {layer_id_t{9}}}};
    return chart;
}

} // namespace

TEST_CASE("Layer assist positions include soundless heads and BGM through shared exact timing",
          "[unit][timing][layer-assist]") {
    const auto chart = layer_tick_chart();
    const auto timing = timing_index_t::from(chart);
    require_layer_tick(static_cast<bool>(timing.value));
    const auto ordinary = build_preview_schedule(chart, *timing.value, {.sample_rate = 48000});
    require_layer_tick(static_cast<bool>(ordinary));
    check_layer_tick(ordinary.schedule->layer_ticks.empty());
    const auto ticks = build_preview_schedule(chart, *timing.value,
        {.sample_rate = 48000, .count_in_pulses = 4, .include_layer_ticks = true});
    require_layer_tick(static_cast<bool>(ticks));
    require_layer_tick(ticks.schedule->layer_ticks.size() == 6);
    check_layer_tick(ticks.schedule->playable.empty() && ticks.schedule->bgm.empty());
    check_layer_tick(ticks.schedule->layer_ticks.front().sample_frame == 48000);
    check_layer_tick(ticks.schedule->layer_ticks[4].sample_frame == 96000);
    check_layer_tick(ticks.schedule->layer_ticks.back().sample_frame == 192000);
    check_layer_tick(ticks.schedule->layer_ticks.back().layers.size() == 2);
}

TEST_CASE("Layer assist construction rejects its own bounded capacity without truncation",
          "[unit][timing][layer-assist]") {
    const auto chart = layer_tick_chart();
    const auto timing = timing_index_t::from(chart);
    require_layer_tick(static_cast<bool>(timing.value));
    const auto ticks = build_preview_schedule(chart, *timing.value,
        {.include_layer_ticks = true, .maximum_layer_tick_events = 2});
    check_layer_tick(!ticks);
    check_layer_tick(!ticks.schedule.has_value());
}
