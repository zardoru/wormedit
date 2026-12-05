#include "session_window_overloads.h"
#include "sys/compose/input/compose_playhead_skip.h"
#include "sys/audio/preview_cursor_frame.h"

#include <wormedit/core/row_step.h>

#include <wormedit/audio/decoder.h>

#include <catch2/catch_test_macros.hpp>
#include <source_location>

#include <array>
#include <chrono>
#include <functional>
#include <cmath>
#include <string>
#include <vector>

using namespace wormedit;
using namespace wormedit::sys;

namespace {

// Two measures of 960 rows, so snap 4 is a 240-row step.
auto two_measures() -> measure_index_t {
    measure_index_t index;
    index.entries.push_back({.id = measure_id_t{1}, .absolute_begin_row = 0, .row_capacity = 960});
    index.entries.push_back(
        {.id = measure_id_t{2}, .absolute_begin_row = 960, .row_capacity = 960});
    index.total_rows = 1920;
    return index;
}

auto skip(double row, playhead_skip_unit_t unit, double amount) -> std::optional<std::uint64_t> {
    return playhead_skip_target_row(two_measures(), row, unit, amount, 960, 4);
}

} // namespace

TEST_CASE("snap skips go strictly past the playhead", "[sys][playhead-skip]") {
    CHECK(skip(100.0, playhead_skip_unit_t::snap, 1) == 240);
    CHECK(skip(100.0, playhead_skip_unit_t::snap, -1) == 0);
    CHECK(skip(240.0, playhead_skip_unit_t::snap, 1) == 480);
    CHECK(skip(240.0, playhead_skip_unit_t::snap, -1) == 0);
    CHECK(skip(300.0, playhead_skip_unit_t::snap, -1) == 240);
}

TEST_CASE("playhead skips clamp to the chart", "[sys][playhead-skip]") {
    CHECK(skip(1900.0, playhead_skip_unit_t::snap, 1) == 1919);
    CHECK(skip(10.0, playhead_skip_unit_t::rows, -50) == 0);
}

TEST_CASE("measure skips keep the playhead offset", "[sys][playhead-skip]") {
    CHECK(skip(100.0, playhead_skip_unit_t::measure, 1) == 1060);
    CHECK(skip(1060.0, playhead_skip_unit_t::measure, -1) == 100);
    CHECK(skip(1060.0, playhead_skip_unit_t::measure, 1) == 1060);
}

TEST_CASE("invalid snaps and rows are rejected", "[sys][playhead-skip]") {
    CHECK_FALSE(playhead_skip_target_row(two_measures(), 0.0, playhead_skip_unit_t::snap, 1, 960, 7));
    CHECK_FALSE(playhead_skip_target_row(two_measures(), std::nan(""), playhead_skip_unit_t::rows, 1,
                                         960, 4));
}

namespace {

auto skip_chart() -> chart_document_t {
    return {.id = chart_id_t{2},
            .divisions_per_standard_measure = 960,
            .measures = {{.id = measure_id_t{1}}, {.id = measure_id_t{2}}},
            .bpms = {{.id = object_id_t{22},
                      .position = {measure_id_t{1}, 0},
                      .beats_per_minute = {240, 1}}}};
}

} // namespace

TEST_CASE("repeated playing skips within 300 ms continue from the last target",
          "[sys][playhead-skip]") {
    const auto chart = skip_chart();
    song_document_t document;
    document.charts.push_back(chart);
    const auto history = document_history_t::from(std::move(document));
    application_command_state_t application;
    auto now = std::chrono::steady_clock::time_point{} + std::chrono::seconds{5};
    application.bookmarks.fixed_clock = &now;
    std::vector<std::uint64_t> seeks;
    test_transport_t transport{application};
    transport.seek_frame = [&](std::uint64_t frame) {
        seeks.push_back(frame);
        return compose_action_outcome_t::from(std::string{}, notification_severity_t::hint,
                                              notification_source_t::input);
    };
    constexpr auto quarter = audio::output_sample_rate / 4;
    const auto notch = [&](double amount) {
        // The audio clock has not caught up: the live playhead stays at row 10.
        application.project.transport.preview_playhead_absolute_row = 10.0;
        REQUIRE(skip_playing_playhead(history, application, history.document.charts.front(), 4, playhead_skip_unit_t::snap, amount)
                    .accepted);
    };
    for (int count = 0; count < 3; ++count) {
        notch(1.0);
        now += std::chrono::milliseconds{50};
    }
    CHECK(seeks == std::vector<std::uint64_t>{quarter, 2 * quarter, 3 * quarter});

    // A direction reversal starts from the live playhead.
    notch(-1.0);
    CHECK(seeks.back() == 0);

    // After the window the live playhead is the origin again.
    seeks.clear();
    notch(1.0);
    now += std::chrono::milliseconds{400};
    notch(1.0);
    CHECK(seeks == std::vector<std::uint64_t>{quarter, quarter});
}

namespace {
void check_beat_skip(bool value) { CHECK(value); }
}

TEST_CASE("beat skips ignore editing snap including unsupported denominators", "[sys][playhead-skip]") {
    for (const auto snap : {0u, 4u, 7u, 16u, 192u}) {
        check_beat_skip(playhead_skip_target_row(two_measures(), 240, playhead_skip_unit_t::beat, 1, 960, snap) == 480);
        check_beat_skip(playhead_skip_target_row(two_measures(), 300, playhead_skip_unit_t::beat, -1, 960, snap) == 240);
        check_beat_skip(playhead_skip_target_row(two_measures(), 950, playhead_skip_unit_t::beat, 1, 960, snap) == 960);
    }
    check_beat_skip(playhead_skip_target_row(two_measures(), 1900, playhead_skip_unit_t::beat, 1, 960, 16) == 1919);
    check_beat_skip(playhead_skip_target_row(two_measures(), 0, playhead_skip_unit_t::beat, -1, 960, 16) == 0);
    check_beat_skip(!playhead_skip_target_row(two_measures(), 0, playhead_skip_unit_t::beat, 1, 0, 16));
    check_beat_skip(playhead_skip_target_row(two_measures(), 0, playhead_skip_unit_t::beat, 1, 5, 16) == 1);
    check_beat_skip(playhead_skip_target_row(two_measures(), 1, playhead_skip_unit_t::beat, 1, 5, 16) == 2);
    check_beat_skip(playhead_skip_target_row(two_measures(), 1, playhead_skip_unit_t::beat, -1, 1, 16) == 0);
}

TEST_CASE("page skips enforce two beats per step across tiny measures", "[sys][playhead-skip]") {
    auto measures = two_measures();
    measures.entries = {
        {.id = measure_id_t{1}, .absolute_begin_row = 0, .row_capacity = 960},
        {.id = measure_id_t{2}, .absolute_begin_row = 960, .row_capacity = 1},
        {.id = measure_id_t{3}, .absolute_begin_row = 961, .row_capacity = 1},
        {.id = measure_id_t{4}, .absolute_begin_row = 962, .row_capacity = 960},
    };
    measures.total_rows = 1922;
    const auto target = [&](double row, double amount) {
        return playhead_skip_target_row(measures, row, playhead_skip_unit_t::page, amount, 960, 4);
    };
    CHECK(target(959, 1) == 1439);
    CHECK(target(1439, -1) == 959);
    CHECK(target(959, 2) == 1919);
    CHECK(target(1919, 1) == 1921);
    CHECK(target(10, -2) == 0);
    CHECK(skip(100, playhead_skip_unit_t::page, 1) == 1060);
}

TEST_CASE("Playing snap and beat skips restart at shortened measure heads",
          "[sys][playhead-skip]") {
    measure_index_t index;
    index.entries = {{.id = measure_id_t{1}, .absolute_begin_row = 0, .row_capacity = 320},
                     {.id = measure_id_t{2}, .absolute_begin_row = 320, .row_capacity = 1},
                     {.id = measure_id_t{3}, .absolute_begin_row = 321, .row_capacity = 960}};
    index.total_rows = 1281;
    for (const auto unit : {playhead_skip_unit_t::snap, playhead_skip_unit_t::beat}) {
        check_beat_skip(playhead_skip_target_row(index, 240, unit, 1, 960, 4) == 320);
        check_beat_skip(playhead_skip_target_row(index, 240, unit, 2, 960, 4) == 321);
        check_beat_skip(playhead_skip_target_row(index, 240, unit, 3, 960, 4) == 561);
        check_beat_skip(playhead_skip_target_row(index, 561, unit, -3, 960, 4) == 240);
        check_beat_skip(playhead_skip_target_row(index, 330, unit, -1, 960, 4) == 321);
        check_beat_skip(playhead_skip_target_row(index, 321, unit, -1, 960, 4) == 320);
        check_beat_skip(playhead_skip_target_row(index, 330, unit, 1e30, 960, 4) == 1280);
        check_beat_skip(playhead_skip_target_row(index, 330, unit, -1e30, 960, 4) == 0);
    }
}

TEST_CASE("Preview cursor retains a supplied geometry failure", "[sys][playhead-skip]") {
    const auto chart = skip_chart();
    const result_t<measure_index_t, diagnostic_list_t> failed{std::unexpected(diagnostic_list_t{})};
    const auto result = preview_cursor_frame(chart, timing_index_t{},
        {chart.measures.front().id, 0}, 0.0, &failed);
    REQUIRE(std::holds_alternative<std::string>(result));
    CHECK(std::get<std::string>(result) == "Chart cursor has invalid measure geometry.");
}

void check_cut_skip(bool value, std::source_location where = std::source_location::current()) {
    INFO("check at line " << where.line()); CHECK(value);
}
void require_cut_skip(bool value, std::source_location where = std::source_location::current()) {
    INFO("check at line " << where.line()); REQUIRE(value);
}

TEST_CASE("playing skips never land in a cut and count only visible steps", "[sys][playhead-skip][cut]") {
    const auto chart = skip_chart();
    const auto timing = timing_index_t::from(chart);
    require_cut_skip(static_cast<bool>(timing.value));
    // At 240 BPM a beat (240 rows) is 250 ms: 208..729 ms hides rows 200..700.
    const std::array cut{export_cut_t{.id = object_id_t{1}, .begin_milliseconds = 208, .end_milliseconds = 729}};
    const auto timeline = export_cut_timeline_t::from(cut);
    require_cut_skip(timeline.ok());
    const auto axis = export_cut_axis_t::from(*timing.value, timeline.value);
    require_cut_skip(axis.ok());
    const auto& hidden = axis.value;
    require_cut_skip(hidden.contains_row(480));
    const auto forward = playhead_skip_target_row(two_measures(), 100.0, playhead_skip_unit_t::beat, 1, 960, 4, &hidden);
    require_cut_skip(static_cast<bool>(forward));
    check_cut_skip(!(hidden.contains_row(*forward)));
    check_cut_skip(*forward > 100);
    const auto backward = playhead_skip_target_row(two_measures(), 900.0, playhead_skip_unit_t::beat, -1, 960, 4, &hidden);
    require_cut_skip(static_cast<bool>(backward));
    check_cut_skip(!(hidden.contains_row(*backward)));
    check_cut_skip(*backward < 900);
    const auto two = playhead_skip_target_row(two_measures(), 100.0, playhead_skip_unit_t::snap, 2, 960, 4, &hidden);
    require_cut_skip(static_cast<bool>(two));
    check_cut_skip(*two > *forward);
    check_cut_skip(!(hidden.contains_row(*two)));
}

TEST_CASE("the playing stepper and the parked cursor share one resolver", "[sys][playhead-skip][cut]") {
    const auto chart = skip_chart();
    const auto measures = two_measures();
    const row_step_t snap{.resolution = row_step_resolution_t::snap,
                          .grid = {4, quantization_space_t::standard_measure}};
    for (const auto row : {0.0L, 100.0L, 240.0L, 959.0L, 960.0L, 1900.0L})
        for (const auto forward : {true, false})
            CHECK(adjacent_step_row(chart, measures, row, snap, 1920, forward) ==
                  adjacent_snap_canvas_row(chart, measures, row, snap.grid, 1920, forward));
    // Beat mode ignores the snap grid; snap mode follows it.
    CHECK(step_visible_rows(chart, measures, nullptr, {.resolution = row_step_resolution_t::beat,
              .grid = {16, quantization_space_t::standard_measure}}, 1920, 100, true) == 240);
    CHECK(step_visible_rows(chart, measures, nullptr, {.grid = {16, quantization_space_t::standard_measure}},
              1920, 100, true) == 120);
    // An unusable grid is rejected instead of stepping.
    CHECK_FALSE(step_visible_rows(chart, measures, nullptr, {.grid = {7, quantization_space_t::standard_measure}},
              1920, 100, true));
}

TEST_CASE("steps skip rows the caller cannot stand on, in the travel direction", "[sys][playhead-skip][cut]") {
    const auto chart = skip_chart();
    const auto measures = two_measures();
    // Row 720 stands for a kept row whose time is inside a cut: a seek there reads back past it.
    const std::function<bool(std::uint64_t)> unusable = [](std::uint64_t row) { return row == 720; };
    const row_step_t beat{.resolution = row_step_resolution_t::beat, .unusable = &unusable};
    CHECK(step_visible_rows(chart, measures, nullptr, beat, 1920, 960, false) == 480);
    CHECK(step_visible_rows(chart, measures, nullptr, beat, 1920, 480, true) == 960);
    // Without the predicate the same steps land on it.
    const row_step_t plain{.resolution = row_step_resolution_t::beat};
    CHECK(step_visible_rows(chart, measures, nullptr, plain, 1920, 960, false) == 720);
    CHECK(step_visible_rows(chart, measures, nullptr, plain, 1920, 480, true) == 720);
}

TEST_CASE("measure and page steps skip measures the cut hides entirely", "[sys][playhead-skip][cut]") {
    // 40 measures of 960 rows at 240 BPM: one measure is exactly one second.
    measure_index_t measures;
    chart_document_t chart{.id = chart_id_t{2}, .divisions_per_standard_measure = 960,
        .bpms = {{.id = object_id_t{22}, .position = {measure_id_t{1}, 0}, .beats_per_minute = {240, 1}}}};
    for (std::uint64_t i = 0; i < 40; ++i) {
        measures.entries.push_back({.id = measure_id_t{i + 1}, .absolute_begin_row = i * 960, .row_capacity = 960});
        chart.measures.push_back({.id = measure_id_t{i + 1}});
    }
    measures.total_rows = 40 * 960;
    const auto timing = timing_index_t::from(chart);
    require_cut_skip(static_cast<bool>(timing.value));
    // Measures 17..24 (seconds 16..24) are cut.
    const std::array cut{export_cut_t{.id = object_id_t{1}, .begin_milliseconds = 16000, .end_milliseconds = 24000}};
    const auto timeline = export_cut_timeline_t::from(cut);
    require_cut_skip(timeline.ok());
    const auto axis = export_cut_axis_t::from(*timing.value, timeline.value);
    require_cut_skip(axis.ok());
    const auto& hidden = axis.value;
    constexpr double measure_25 = 24.0 * 960;
    constexpr std::uint64_t measure_16 = 15ull * 960;
    for (const auto unit : {playhead_skip_unit_t::measure, playhead_skip_unit_t::page}) {
        check_cut_skip(playhead_skip_target_row(measures, measure_25, unit, -1, 960, 4, &hidden, &*timing.value) == measure_16);
        check_cut_skip(playhead_skip_target_row(measures, static_cast<double>(measure_16), unit, 1, 960, 4, &hidden, &*timing.value) ==
              static_cast<std::uint64_t>(measure_25));
    }
    // Without a cut the step is the neighbouring measure.
    check_cut_skip(playhead_skip_target_row(measures, measure_25, playhead_skip_unit_t::measure, -1, 960, 4) == 23ull * 960);
    // The post-cut measure number drops the hidden measures: M25 reads as 17.
    check_cut_skip(hidden_measures_before(measures, &hidden, 24) == 8);
    check_cut_skip(hidden_measures_before(measures, &hidden, 16) == 0);
    check_cut_skip(hidden_measures_before(measures, nullptr, 24) == 0);
}

namespace {

struct held_scroll_fixture_t {
    chart_document_t chart = skip_chart();
    document_history_t history = [this] {
        song_document_t document;
        document.charts.push_back(chart);
        return document_history_t::from(std::move(document));
    }();
    application_command_state_t application;
    test_transport_t transport{application};
    std::chrono::steady_clock::time_point now =
        std::chrono::steady_clock::time_point{} + std::chrono::seconds{5};
    std::vector<std::uint64_t> seeks;
    bool playing = true;
    bool seek_accepted = true;
    std::vector<std::uint64_t> restarts;
    // Every mute request, in order; empty entries withdraw the one before.
    std::vector<std::optional<bool>> mute_requests;
    editor_interaction_state_t state;

    held_scroll_fixture_t() {
        application.bookmarks.fixed_clock = &now;
        transport.read_playing = [this] { return playing; };
        transport.seek_frame = [this](std::uint64_t frame) {
            seeks.push_back(frame);
            return compose_action_outcome_t::from(
                seek_accepted ? std::string{} : std::string{"Seek failed."},
                seek_accepted ? notification_severity_t::hint : notification_severity_t::warning,
                notification_source_t::audio, false, seek_accepted);
        };
        transport.play_at_frame = [this](std::uint64_t frame) {
            restarts.push_back(frame);
            playing = true;
            return compose_action_outcome_t::from(std::string{}, notification_severity_t::hint,
                                                  notification_source_t::audio);
        };
        transport.mute_next_restart = [this](std::optional<bool> muted) {
            mute_requests.push_back(muted);
        };
        state.chart = chart.id;
        // One pixel per row.
        state.pixels_per_standard_measure = 960.0;
        state.viewport_height_pixels = 600.0;
    }
    [[nodiscard]] auto hold(bool scrub_holding = false, bool ran_out = false)
        -> std::optional<compose_action_outcome_t> {
        return hold_scrolled_playhead(history, application, &history.document.charts.front(),
                                      {.scrub_holding = scrub_holding, .preview_ran_out = ran_out});
    }
    void scroll(double pixels) {
        REQUIRE(scroll_playing_playhead(history, application, history.document.charts.front(),
                                        state, pixels).accepted);
    }
    // The muted audio clock keeps running between seeks.
    void clock_reads(double row) {
        application.project.transport.preview_playhead_absolute_row = row;
    }
    [[nodiscard]] auto playhead() const -> double {
        return *application.project.transport.preview_playhead_absolute_row;
    }
};

// 240 BPM in 4/4 with 960 rows a measure: one row is 1/960 s, so every 16 rows is a whole frame count.
constexpr auto frame_of(std::uint64_t row) -> std::uint64_t {
    return row * audio::output_sample_rate / 960;
}

} // namespace

TEST_CASE("a playing scroll holds the playhead at the scrolled row while the gesture lasts",
          "[sys][playhead-skip][scroll-hold]") {
    held_scroll_fixture_t fixture;
    fixture.clock_reads(96.0);
    fixture.scroll(32.0);
    REQUIRE(fixture.seeks.size() == 1);
    CHECK(fixture.seeks.back() == frame_of(128));

    for (int frame = 0; frame < 3; ++frame) {
        fixture.now += std::chrono::milliseconds{16};
        fixture.clock_reads(150.0 + frame * 10.0);
        CHECK_FALSE(fixture.hold());
        CHECK(fixture.playhead() == 128.0 + 16.0 * frame);
        fixture.scroll(16.0);
    }
    // Every step continued from the held row, never from the running clock.
    CHECK(fixture.seeks == std::vector<std::uint64_t>{frame_of(128), frame_of(144),
                                                      frame_of(160), frame_of(176)});
}

TEST_CASE("scrub audio keeps a playing scroll held past the idle window",
          "[sys][playhead-skip][scroll-hold]") {
    held_scroll_fixture_t fixture;
    fixture.clock_reads(96.0);
    fixture.scroll(32.0);
    fixture.seeks.clear();
    fixture.now += std::chrono::milliseconds{400};
    fixture.clock_reads(500.0);
    CHECK_FALSE(fixture.hold(true));
    CHECK(fixture.playhead() == 128.0);
    CHECK(fixture.seeks.empty());
}

TEST_CASE("a held playing scroll resumes playback from the held row once the gesture ends",
          "[sys][playhead-skip][scroll-hold]") {
    held_scroll_fixture_t fixture;
    fixture.clock_reads(96.0);
    fixture.scroll(32.0);
    fixture.seeks.clear();
    fixture.now += std::chrono::milliseconds{400};
    fixture.clock_reads(500.0);
    // One seek back to the held row, and the clock owns the playhead again.
    const auto resumed = fixture.hold(false);
    CHECK((resumed && resumed->accepted));
    CHECK(fixture.seeks == std::vector<std::uint64_t>{frame_of(128)});
    // The seek itself unmutes, and the request is withdrawn afterwards.
    CHECK(fixture.mute_requests == std::vector<std::optional<bool>>{false, std::nullopt});
    fixture.clock_reads(140.0);
    CHECK_FALSE(fixture.hold());
    CHECK(fixture.playhead() == 140.0);
}

TEST_CASE("without scrub audio a held playing scroll ends after the idle window",
          "[sys][playhead-skip][scroll-hold]") {
    held_scroll_fixture_t fixture;
    fixture.clock_reads(96.0);
    fixture.scroll(32.0);
    fixture.seeks.clear();
    fixture.now += playhead_hold_idle_window;
    CHECK_FALSE(fixture.hold());
    CHECK(fixture.seeks.empty());
    fixture.now += std::chrono::milliseconds{1};
    REQUIRE(fixture.hold());
    CHECK(fixture.seeks == std::vector<std::uint64_t>{frame_of(128)});
}

TEST_CASE("stopping playback or leaving the chart drops a held scroll without seeking",
          "[sys][playhead-skip][scroll-hold]") {
    held_scroll_fixture_t fixture;
    fixture.clock_reads(96.0);
    fixture.scroll(32.0);
    fixture.seeks.clear();
    fixture.playing = false;
    CHECK_FALSE(fixture.hold());
    CHECK_FALSE(fixture.application.project.transport.last_playhead_scroll);

    fixture.playing = true;
    fixture.scroll(32.0);
    fixture.seeks.clear();
    CHECK_FALSE(hold_scrolled_playhead(fixture.history, fixture.application, nullptr,
                                       {.scrub_holding = true}));
    CHECK_FALSE(fixture.application.project.transport.last_playhead_scroll);
    CHECK(fixture.seeks.empty());
}

TEST_CASE("a rejected release seek reports the failure and leaves the clock in charge",
          "[sys][playhead-skip][scroll-hold]") {
    held_scroll_fixture_t fixture;
    fixture.clock_reads(96.0);
    fixture.scroll(32.0);
    fixture.now += std::chrono::milliseconds{400};
    fixture.clock_reads(500.0);
    fixture.seek_accepted = false;
    const auto resumed = fixture.hold();
    CHECK((resumed && !resumed->accepted));
    CHECK(fixture.playhead() == 500.0);
    CHECK_FALSE(fixture.application.project.transport.last_playhead_scroll);
}

TEST_CASE("a rejected scroll seek starts no hold", "[sys][playhead-skip][scroll-hold]") {
    held_scroll_fixture_t fixture;
    fixture.clock_reads(96.0);
    fixture.seek_accepted = false;
    CHECK_FALSE(scroll_playing_playhead(fixture.history, fixture.application,
                                        fixture.history.document.charts.front(), fixture.state,
                                        32.0).accepted);
    CHECK(fixture.playhead() == 96.0);
    CHECK_FALSE(fixture.application.project.transport.last_playhead_scroll);
}

TEST_CASE("a preview that runs out under a live hold restarts silently at the held row",
          "[sys][playhead-skip][scroll-hold]") {
    held_scroll_fixture_t fixture;
    fixture.clock_reads(96.0);
    fixture.scroll(32.0);
    fixture.seeks.clear();
    fixture.playing = false;
    const auto restarted = fixture.hold(true, true);
    CHECK((restarted && restarted->accepted));
    CHECK(fixture.restarts == std::vector<std::uint64_t>{frame_of(128)});
    CHECK(fixture.mute_requests == std::vector<std::optional<bool>>{true, std::nullopt});
    // The gesture still holds the row.
    CHECK(fixture.application.project.transport.last_playhead_scroll);
    CHECK(fixture.playhead() == 128.0);
}

TEST_CASE("a preview that ran out before the gesture ended plays on from the held row",
          "[sys][playhead-skip][scroll-hold]") {
    held_scroll_fixture_t fixture;
    fixture.clock_reads(96.0);
    fixture.scroll(32.0);
    fixture.now += std::chrono::milliseconds{400};
    fixture.playing = false;
    const auto restarted = fixture.hold(false, true);
    CHECK((restarted && restarted->accepted));
    CHECK(fixture.restarts == std::vector<std::uint64_t>{frame_of(128)});
    CHECK(fixture.mute_requests == std::vector<std::optional<bool>>{false, std::nullopt});
    CHECK_FALSE(fixture.application.project.transport.last_playhead_scroll);
}
