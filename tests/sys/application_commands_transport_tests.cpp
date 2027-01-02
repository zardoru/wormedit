// Transport commands, minimap seeking and their notifications.

#include "application_commands_area_fixture.h"
#include "session_window_overloads.h"
#include "sys/app/application_command_state.h"
#include "sys/audio/transport_player_actions.h"
#include "sys/commands/application_commands.h"
#include "sys/compose/input/compose_minimap_navigation.h"
#include "ui/frontend/session_requests.h"

#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/core/notifications.h>
#include <wormedit/formats/native_project.h>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <string>

using namespace wormedit::sys;
using namespace wormedit::application_commands_test;

TEST_CASE("Transport rates accept exact preferences and reject boundaries", "[unit][sys][commands]") {
    application_command_state_t state;
    wormedit::rational_t requested{1, 1};
    int calls = 0;
    test_transport_t transport{state};
    transport.change_rate = [&](wormedit::rational_t rate) {
        requested = rate;
        ++calls;
        return true;
    };
    CHECK_FALSE(step_transport_rate(state, true));
    CHECK(calls == 0);
    for (std::size_t index = 8; index > 0; --index) {
        REQUIRE(step_transport_rate(state, false));
        CHECK(state.preferences.transport_rate_index == index - 1);
        CHECK(requested == wormedit::audio::playback_rates[index - 1]);
    }
    CHECK_FALSE(step_transport_rate(state, false));
    CHECK(calls == 8);
    CHECK_FALSE(set_transport_rate(state, 9));
    transport.change_rate = [](wormedit::rational_t) { return false; };
    CHECK_FALSE(step_transport_rate(state, true));
    CHECK(state.preferences.transport_rate_index == 0);
    CHECK_FALSE(state.preferences.transport_keep_pitch_available);
    CHECK_FALSE(state.preferences.transport_keep_pitch);
    REQUIRE(parse_application_command("transport.rate_slower"));
    REQUIRE(parse_application_command("transport.rate_faster"));
    CHECK(parse_application_command("transport.rate_slower")->kind == application_command_kind_t::transport_rate_slower);
    CHECK(parse_application_command("transport.rate_faster")->kind == application_command_kind_t::transport_rate_faster);
}

TEST_CASE("Minimap transport gestures preserve playing paused and stopped policies", "[unit][sys][commands]") {
    application_command_state_t state;
    bool playing = true, paused = false;
    std::uint64_t resume = 0;
    int seeks = 0, stops = 0;
    test_transport_t transport{state};
    transport.read_playing = [&] { return playing; };
    transport.paused = [&] { return paused; };
    transport.seek_frame = [&](std::uint64_t frame) {
        ++seeks;
        resume = frame;
        return compose_action_outcome_t::from("seek", wormedit::notification_severity_t::hint,
                                              wormedit::notification_source_t::input);
    };
    transport.hard_stop = [&] { ++stops; paused = false; resume = 0; };
    CHECK(navigate_compose_minimap_transport(state, 100, false, false) == "seek");
    CHECK(seeks == 1);
    CHECK(resume == 100);
    CHECK(navigate_compose_minimap_transport(state, 200, true, false).empty());
    CHECK(seeks == 1);
    playing = false; paused = true;
    CHECK(navigate_compose_minimap_transport(state, 200, false, false).empty());
    CHECK(stops == 1);
    CHECK_FALSE(paused);
    CHECK(resume == 0);
    paused = true;
    CHECK(navigate_compose_minimap_transport(state, 300, false, true) == "seek");
    CHECK(paused);
    CHECK(resume == 300);
    state.preferences.minimap_click_moves_paused_playhead = true;
    CHECK(navigate_compose_minimap_transport(state, 400, false, false) == "seek");
    CHECK(resume == 400);
    CHECK(navigate_compose_minimap_transport(state, 500, false, true).empty());
    CHECK(stops == 2);
    const int before = seeks;
    CHECK(navigate_compose_minimap_transport(state, 600, false, false).empty());
    CHECK(seeks == before);
    playing = true;
    transport.seek_frame = [](std::uint64_t) {
        return compose_action_outcome_t::from("seek failed", wormedit::notification_severity_t::hint,
                                              wormedit::notification_source_t::input);
    };
    CHECK(navigate_compose_minimap_transport(state, 600, false, false) == "seek failed");
    CHECK(playing);
}

TEST_CASE("Minimap mapping converts rates offsets snaps and chart endpoints without document edits", "[unit][sys][commands]") {
    AreaFixture fixture;
    auto& chart = fixture.history.document.charts.front();
    chart.beat_zero_audio_offset_seconds = {1, 1};
    const auto timing = wormedit::timing_index_t::from(chart);
    const auto measures = wormedit::measure_index_t::from(chart);
    REQUIRE(timing.value);
    REQUIRE(measures.has_value());
    const auto before = wormedit::write_native_project(fixture.history.document).value;
    const auto early = compose_minimap_target(0, 48001, 48000, 44100, *timing.value,
        measures.value(), {4});
    REQUIRE(early);
    CHECK(early->frame == 0);
    CHECK(early->snapped_row == 0);
    const auto at_zero = compose_minimap_target(1, 48001, 48000, 44100, *timing.value,
        measures.value(), {4});
    REQUIRE(at_zero);
    CHECK(at_zero->frame == 44100);
    CHECK(at_zero->snapped_row == 0);
    const auto target = compose_minimap_target(1, 72001, 48000, 44100, *timing.value,
        measures.value(), {4});
    REQUIRE(target);
    CHECK(target->frame == 66150);
    CHECK(target->snapped_row == 240);
    REQUIRE(move_compose_minimap_cursor(fixture.history, fixture.state, measures.value(), *timing.value, *target));
    CHECK((fixture.state.cursor == wormedit::local_position_t{wormedit::measure_id_t{1}, 240}));
    CHECK(wormedit::write_native_project(fixture.history.document).value == before);
    const auto clamped = compose_minimap_target(1, 72001, 48000, 44100, *timing.value,
        measures.value(), {4}, 44100);
    REQUIRE(clamped);
    CHECK(clamped->frame == 44100);
    CHECK(clamped->snapped_row == 0);
    CHECK_FALSE(compose_minimap_target(1.1, 72001, 48000, 44100, *timing.value,
        measures.value(), {4}));
}

TEST_CASE("Minimap exact starts expire when the fractional cursor changes", "[unit][sys][commands]") {
    AreaFixture fixture;
    application_command_state_t application;
    application.project.transport.minimap_start_frame = application_command_state_t::minimap_start_frame_t{
        fixture.state.chart, fixture.history.document.revision, fixture.state.cursor, 44'100,
        fixture.state.cursor_subrow};
    REQUIRE(compose_minimap_start_frame(application, fixture.history, &fixture.state));
    wormedit::set_cursor_subrow(fixture.state, fixture.state.cursor_subrow + 0.125);
    CHECK_FALSE(compose_minimap_start_frame(application, fixture.history, &fixture.state));
}

TEST_CASE("Minimap audio-tail starts are bound to chart revision and cursor", "[unit][sys][commands]") {
    AreaFixture fixture;
    application_command_state_t application;
    test_transport_t transport{application};
    const auto timing = wormedit::timing_index_t::from(fixture.history.document.charts.front());
    const auto measures = wormedit::measure_index_t::from(fixture.history.document.charts.front());
    REQUIRE(timing.value);
    const auto target = compose_minimap_target(1, 441001, 44100, 44100, *timing.value,
        measures.value(), {4});
    REQUIRE(target);
    REQUIRE(target->absolute_row == timing.value->total_rows);
    SECTION("stopped and canceled pause retain the exact frame") {
        bool paused = true;
        transport.paused = [&] { return paused; };
        transport.hard_stop = [&] { paused = false; };
        (void)navigate_compose_minimap_transport(application, target->frame, false, false);
        REQUIRE_FALSE(paused);
        retain_compose_minimap_start(application, fixture.history, fixture.state, *target, *timing.value);
        CHECK(compose_minimap_start_frame(application, fixture.history, &fixture.state) == target->frame);
    }
    SECTION("normal cursor movement discards the binding") {
        retain_compose_minimap_start(application, fixture.history, fixture.state, *target, *timing.value);
        fixture.state.cursor.row = 240;
        CHECK_FALSE(compose_minimap_start_frame(application, fixture.history, &fixture.state));
        fixture.state.cursor.row = 0;
        CHECK_FALSE(compose_minimap_start_frame(application, fixture.history, &fixture.state));
    }
    SECTION("revision changes discard the binding") {
        retain_compose_minimap_start(application, fixture.history, fixture.state, *target, *timing.value);
        ++fixture.history.document.revision;
        CHECK_FALSE(compose_minimap_start_frame(application, fixture.history, &fixture.state));
    }
    SECTION("chart changes discard the binding") {
        retain_compose_minimap_start(application, fixture.history, fixture.state, *target, *timing.value);
        fixture.state.chart = wormedit::chart_id_t{8};
        CHECK_FALSE(compose_minimap_start_frame(application, fixture.history, &fixture.state));
    }
    SECTION("playing and paused exact seeks require no next-start binding") {
        transport.playing = true;
        retain_compose_minimap_start(application, fixture.history, fixture.state, *target, *timing.value);
        CHECK_FALSE(application.project.transport.minimap_start_frame);
        transport.playing = false;
        transport.paused = [] { return true; };
        retain_compose_minimap_start(application, fixture.history, fixture.state, *target, *timing.value);
        CHECK_FALSE(application.project.transport.minimap_start_frame);
    }
    SECTION("in-range clicks use their active snapped cursor") {
        const auto in_range = compose_minimap_target(0.1, 441001, 44100, 44100, *timing.value,
        measures.value(), {4});
        REQUIRE(in_range);
        retain_compose_minimap_start(application, fixture.history, fixture.state, *in_range, *timing.value);
        CHECK_FALSE(application.project.transport.minimap_start_frame);
    }
}

TEST_CASE("Minimap view scrolling preserves floor snap and authored BMS tail cursor", "[unit][sys][commands]") {
    AreaFixture fixture;
    auto& chart = fixture.history.document.charts.front();
    SECTION("off-grid row floors instead of nearest rounding") {
        const auto timing = wormedit::timing_index_t::from(chart);
        const auto measures = wormedit::measure_index_t::from(chart);
        REQUIRE(timing.value);
        REQUIRE(measures.has_value());
        compose_minimap_target_t target{36750, 400, 240};
        REQUIRE(move_compose_minimap_cursor(fixture.history, fixture.state,
            measures.value(), *timing.value, target));
        CHECK(fixture.state.cursor.row == 240);
        CHECK_FALSE(fixture.state.virtual_bms_cursor_row);
    }
    SECTION("audio tail retains an authored cursor on BMS") {
        chart.source_family = wormedit::format_family_t::bms;
        const auto timing = wormedit::timing_index_t::from(chart);
        const auto measures = wormedit::measure_index_t::from(chart);
        REQUIRE(timing.value);
        REQUIRE(measures.has_value());
        const auto target = compose_minimap_target(1, 441001, 44100, 44100, *timing.value,
        measures.value(), {4});
        REQUIRE(target);
        REQUIRE(move_compose_minimap_cursor(fixture.history, fixture.state,
            measures.value(), *timing.value, *target));
        CHECK_FALSE(fixture.state.virtual_bms_cursor_row);
        CHECK((fixture.state.cursor == wormedit::local_position_t{wormedit::measure_id_t{2}, 720}));
        application_command_state_t application;
        retain_compose_minimap_start(application, fixture.history, fixture.state, *target, *timing.value);
        CHECK(compose_minimap_start_frame(application, fixture.history, &fixture.state) == 441000);
    }
}

namespace {
void expect_keep_pitch(bool value) { CHECK(value); }

} // namespace

TEST_CASE("Keep pitch dispatch accepts backend preferences without changing documents", "[unit][sys][commands][keep-pitch]") {
    application_command_state_t state;
    constexpr auto set_keep_pitch = WORM_UI_WORKSPACE_ACTION_TRANSPORT_SET_KEEP_PITCH;
    wormedit::ui::transport_request_t request{};
    request.keep_pitch = true;
    expect_keep_pitch(dispatch_transport_player_action(set_keep_pitch, request, {}, state) == "Keep pitch is unavailable.");
    state.preferences.transport_keep_pitch_available = true;
    bool requested{};
    test_transport_t transport{state};
    transport.change_keep_pitch = [&](bool value) { requested = value; return true; };
    expect_keep_pitch(dispatch_transport_player_action(set_keep_pitch, request, {}, state) == "Keep pitch enabled.");
    expect_keep_pitch(requested);
    expect_keep_pitch(state.preferences.transport_keep_pitch);
    transport.change_keep_pitch = [](bool) { return false; };
    request.keep_pitch = false;
    expect_keep_pitch(dispatch_transport_player_action(set_keep_pitch, request, {}, state) == "Keep pitch is unavailable.");
    expect_keep_pitch(state.preferences.transport_keep_pitch);
}

namespace {
void expect_play_stop(bool value) { CHECK(value); }

} // namespace

TEST_CASE("Plain Space transport starts or hard stops without pausing", "[unit][sys][commands]") {
    application_command_state_t state;
    bool playing{};
    bool paused{};
    int starts{};
    int stops{};
    test_transport_t transport{state};
    transport.read_playing = [&] { return playing; };
    transport.play = [&] {
        if (playing) paused = true;
        else { ++starts; playing = true; paused = false; }
        return std::string{"started"};
    };
    transport.hard_stop = [&] { ++stops; playing = false; paused = false; };
    expect_play_stop(play_stop_transport(state) == "started");
    expect_play_stop(starts == 1);
    expect_play_stop(play_stop_transport(state) == "Audio preview stopped.");
    expect_play_stop(stops == 1);
    expect_play_stop(!playing);
    expect_play_stop(!paused);
    paused = true;
    expect_play_stop(play_stop_transport(state) == "started");
    expect_play_stop(starts == 2);
    expect_play_stop(!paused);
    state.bind_transport(nullptr);
    expect_play_stop(!play_stop_transport(state));
    expect_play_stop(playing);
}

namespace {
void check_transport_notification(bool value) { CHECK(value); }

void require_transport_notification(bool value) { REQUIRE(value); }

} // namespace

TEST_CASE("transport UI producer posts typed rejection and accepted settings once", "[unit][sys][commands][notification]") {
    using namespace wormedit;
    notification_center_t center;
    notification_sink_t sink{center};
    application_command_state_t state;
    constexpr auto set_keep_pitch = WORM_UI_WORKSPACE_ACTION_TRANSPORT_SET_KEEP_PITCH;
    wormedit::ui::transport_request_t request{};
    const auto rejected = dispatch_transport_player_action(set_keep_pitch, request, {}, state, sink);
    check_transport_notification(rejected == "Keep pitch is unavailable.");
    check_transport_notification(!state.preferences.transport_keep_pitch);
    center.drain_inbox(notification_time_t{0});
    auto entries = center.snapshot(notification_capacity);
    require_transport_notification(entries.size() == 1);
    check_transport_notification(entries[0].severity == notification_severity_t::warning);
    check_transport_notification(entries[0].source == notification_source_t::audio);
    state.preferences.transport_keep_pitch_available = true;
    test_transport_t transport{state};
    transport.change_keep_pitch = [](bool) { return true; };
    request.keep_pitch = true;
    check_transport_notification(dispatch_transport_player_action(set_keep_pitch, request, {}, state, sink) == "Keep pitch enabled.");
    check_transport_notification(state.preferences.transport_keep_pitch);
    center.drain_inbox(notification_time_t{0});
    entries = center.snapshot(notification_capacity);
    require_transport_notification(entries.size() == 2);
    check_transport_notification(entries[0].severity == notification_severity_t::success);
    check_transport_notification(!dispatch_transport_player_action(WORM_UI_WORKSPACE_ACTION_NONE, {}, {}, state, sink));
    center.drain_inbox(notification_time_t{0});
    check_transport_notification(center.snapshot(notification_capacity).size() == 2);
}

TEST_CASE("transport UI playback callback owns notification publication", "[unit][sys][commands][notification]") {
    using namespace wormedit;
    notification_center_t center;
    notification_sink_t sink{center};
    application_command_state_t state;
    test_transport_t transport{state};
    transport.play = [&] {
        sink.post(notification_severity_t::error, notification_source_t::audio, "device failed");
        return std::string{"device failed"};
    };
    check_transport_notification(dispatch_transport_player_action(WORM_UI_WORKSPACE_ACTION_TRANSPORT_PLAY_PAUSE, {}, {}, state, sink) == "device failed");
    center.drain_inbox(notification_time_t{0});
    const auto entries = center.snapshot(notification_capacity);
    require_transport_notification(entries.size() == 1);
    check_transport_notification(entries[0].severity == notification_severity_t::error);
    check_transport_notification(entries[0].count == 1);
}

TEST_CASE("Toolbar stop is transient while genuine audio failure remains durable", "[commands][notification][transient]") {
    using namespace wormedit;
    notification_center_t center{[] { return notification_time_t{0}; }};
    notification_sink_t sink{center};
    application_command_state_t state;
    int stops{};
    test_transport_t transport{state};
    transport.hard_stop = [&] { ++stops; };
    check_command(dispatch_transport_player_action(WORM_UI_WORKSPACE_ACTION_TRANSPORT_STOP, {}, {}, state, sink) == "Audio preview stopped.");
    center.drain_inbox(notification_time_t{0});
    check_command(stops == 1 && center.size() == 0);
    require_command(center.current_line() != nullptr);
    check_command(center.current_line()->message == "Audio preview stopped.");
    state.bind_transport(nullptr);
    check_command(dispatch_transport_player_action(WORM_UI_WORKSPACE_ACTION_TRANSPORT_STOP, {}, {}, state, sink) == "Audio preview is unavailable.");
    center.drain_inbox(notification_time_t{0});
    const auto entries = center.snapshot(256);
    require_command(entries.size() == 1);
    check_command(entries[0].severity == notification_severity_t::warning);
    check_command(center.unread_counts().warnings == 1);
}
