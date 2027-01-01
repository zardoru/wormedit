#include "sys/audio/audio_offset_actions.h"
#include "sys/app/application_edit_inputs.h"
#include "ui/frontend/session_requests.h"

#include <catch2/catch_test_macros.hpp>

#include <utility>

using namespace wormedit;
using namespace wormedit::sys;

namespace {

struct offset_fixture_t {
    document_history_t history = document_history_t::from({
        .id = song_id_t{1},
        .revision = 9,
        .charts = {{.id = chart_id_t{2},
                    .beat_zero_audio_offset_seconds = {1, 2},
                    .measures = {{.id = measure_id_t{3}}},
                    .bpms = {{.id = object_id_t{4}, .position = {measure_id_t{3}, 0},
                              .beats_per_minute = {120, 1}}}}},
    });
    workspace_controller_t workspace;
    notification_center_t center;
    notification_sink_t notifications{center};
    std::optional<audio_offset_gesture_t> gesture;
    ui::audio_offset_drag_request_t request{
        .chart_id = chart_id_t{2}, .document_revision = 9, .sample_rate = 48'000};
    std::uint32_t waveform_rate{48'000};

    offset_fixture_t() {
        auto bound = workspace_controller_t::from(history);
        REQUIRE(bound.value);
        workspace = std::move(*bound.value);
        workspace.active_tab = workspace_tab_t::compose;
        workspace.selected_chart = request.chart_id;
    }

    void dispatch(WormUiAudioOffsetDragAction action, std::int64_t delta = 0) {
        request.action = action;
        request.delta_frames = delta;
        dispatch_audio_offset_drag_action(request, {history, workspace, notifications}, gesture, false, waveform_rate);
    }

    auto offset() const -> signed_rational_t {
        return history.document.charts.front().beat_zero_audio_offset_seconds;
    }

    void check_preview(std::int64_t delta) const {
        REQUIRE(gesture);
        CHECK(gesture->tab == workspace_tab_t::compose);
        CHECK(gesture->proposal.payload.delta_frames == delta);
        CHECK(offset() == signed_rational_t{1, 2});
        CHECK(history.undo.empty());
    }

    void check_feedback(notification_severity_t severity, std::string_view message) {
        center.drain_inbox({});
        const auto posts = center.snapshot(1);
        REQUIRE(posts.size() == 1);
        CHECK(posts.front().source == notification_source_t::edit);
        CHECK(posts.front().severity == severity);
        CHECK(posts.front().message == message);
    }
};

} // namespace

TEST_CASE("Audio offset drag previews multiple deltas and commits one Undo step", "[sys][audio-offset-actions]") {
    offset_fixture_t fixture;
    fixture.dispatch(WORM_UI_AUDIO_OFFSET_DRAG_BEGIN);
    fixture.check_preview(0);
    fixture.dispatch(WORM_UI_AUDIO_OFFSET_DRAG_UPDATE, 2'400);
    fixture.check_preview(2'400);

    fixture.dispatch(WORM_UI_AUDIO_OFFSET_DRAG_COMMIT, 4'800);
    CHECK_FALSE(fixture.gesture);
    CHECK(fixture.offset() == signed_rational_t{3, 5});
    REQUIRE(fixture.history.undo.size() == 1);
    fixture.check_feedback(notification_severity_t::success, "Audio offset updated from waveform drag.");
    REQUIRE(undo_document_command(fixture.history));
    CHECK(fixture.offset() == signed_rational_t{1, 2});
}

TEST_CASE("Audio offset drag cancels with the binding failure message", "[sys][audio-offset-actions]") {
    offset_fixture_t fixture;
    fixture.dispatch(WORM_UI_AUDIO_OFFSET_DRAG_BEGIN);
    REQUIRE(fixture.gesture);

    std::string message;
    SECTION("a different supported tab") {
        fixture.workspace.active_tab = workspace_tab_t::metadata;
        message = "Audio offset drag has no matching captured transaction.";
    }
    SECTION("a different revision") {
        ++fixture.history.document.revision;
        message = stale_action_message("Audio offset drag");
    }
    SECTION("a different waveform sample rate") {
        fixture.waveform_rate = 44'100;
        message = "Audio offset drag expired after its chart or waveform changed.";
    }

    fixture.dispatch(WORM_UI_AUDIO_OFFSET_DRAG_COMMIT, 4'800);
    CHECK_FALSE(fixture.gesture);
    CHECK(fixture.offset() == signed_rational_t{1, 2});
    CHECK(fixture.history.undo.empty());
    fixture.check_feedback(notification_severity_t::warning, message);
}

TEST_CASE("Audio offset nudge refuses to replace an active drag", "[sys][audio-offset-actions]") {
    offset_fixture_t fixture;
    fixture.dispatch(WORM_UI_AUDIO_OFFSET_DRAG_BEGIN);
    fixture.dispatch(WORM_UI_AUDIO_OFFSET_DRAG_UPDATE, 2'400);
    fixture.dispatch(WORM_UI_AUDIO_OFFSET_NUDGE, 4'800);
    fixture.check_preview(2'400);
    fixture.check_feedback(notification_severity_t::warning, "Finish or cancel the active audio offset drag before nudging.");
}

TEST_CASE("An unchanged audio offset commit reports the outcome without adding Undo", "[sys][audio-offset-actions]") {
    offset_fixture_t fixture;
    fixture.dispatch(WORM_UI_AUDIO_OFFSET_DRAG_BEGIN);
    fixture.dispatch(WORM_UI_AUDIO_OFFSET_DRAG_UPDATE, 2'400);
    fixture.dispatch(WORM_UI_AUDIO_OFFSET_DRAG_COMMIT);
    CHECK_FALSE(fixture.gesture);
    CHECK(fixture.offset() == signed_rational_t{1, 2});
    CHECK(fixture.history.undo.empty());
    fixture.check_feedback(notification_severity_t::info, "Audio offset was unchanged.");
}

TEST_CASE("Cancelling without an audio offset drag leaves the status line alone", "[sys][audio-offset-actions]") {
    offset_fixture_t fixture;
    fixture.dispatch(WORM_UI_AUDIO_OFFSET_DRAG_CANCEL);
    fixture.center.drain_inbox({});
    CHECK_FALSE(fixture.center.current_line());
}

TEST_CASE("Cancelling an active audio offset drag shows a hint without an Undo step", "[sys][audio-offset-actions]") {
    offset_fixture_t fixture;
    fixture.dispatch(WORM_UI_AUDIO_OFFSET_DRAG_BEGIN);
    REQUIRE(fixture.gesture);
    fixture.dispatch(WORM_UI_AUDIO_OFFSET_DRAG_CANCEL);
    CHECK_FALSE(fixture.gesture);
    fixture.center.drain_inbox({});
    const auto* line = fixture.center.current_line();
    REQUIRE(line);
    CHECK(line->severity == notification_severity_t::hint);
    CHECK(line->message == "Audio offset drag cancelled.");
    CHECK(fixture.history.undo.empty());
}
