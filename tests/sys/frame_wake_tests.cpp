#include "sys/app/frame_wake.h"
#include "sys/app/frame_pacing.h"
#include "sys/app/frontend_event_batch.h"
#include "sys/notifications/notification_history_runtime.h"
#include "ui/frontend/runtime.h"
#include "ui/nuklear/render/scroll_motion.h"

#include <wormedit/core/notifications.h>
#include <wormedit/core/viewport_input.h>

#include <SDL3/SDL_timer.h>

#include <catch2/catch_test_macros.hpp>

using namespace wormedit;
using namespace wormedit::sys;

namespace {

struct still_editor_t {
    frame_wake_t wake;
    frontend_event_batch_t events;
    viewport_input_controller_t viewport;
    notification_center_t notifications;

    // One frame that received `event`, or nothing.
    auto frame(const SDL_Event* event = nullptr, frame_demand_t playback = frame_demand_t::none(),
               bool is_background_job_running = false) -> frame_demand_t {
        events.begin();
        if (event) (void)events.admit(*event);
        return wake.next_demand(events, playback, viewport, notifications, is_background_job_running);
    }
};

auto pointer_motion() -> SDL_Event {
    SDL_Event event{};
    event.type = SDL_EVENT_MOUSE_MOTION;
    return event;
}

// A field drawn in motion, which leaves one settling frame to draw.
void draw_scrolling_field() {
    ui::nuklear::scroll_motion_t motion;
    for (const double position : {0.0, 5.0, 6.0})
        (void)motion.update({.subject = 1, .scale = 1.0, .position = position});
}

} // namespace

TEST_CASE("An untouched editor lets the frame loop sleep", "[sys][frame-wake]") {
    still_editor_t editor;
    CHECK(editor.frame().is_none());
}

TEST_CASE("Input keeps frames coming until the interface settles", "[sys][frame-wake]") {
    still_editor_t editor;
    const auto event = pointer_motion();
    CHECK(editor.frame(&event).continuous);
    CHECK(editor.frame().continuous);
    // New input starts the count again.
    CHECK(editor.frame(&event).continuous);
    CHECK(editor.frame().continuous);
    CHECK(editor.frame().continuous);
    CHECK(editor.frame().is_none());
}

TEST_CASE("Sound that plays keeps its own reason for every frame", "[sys][frame-wake]") {
    still_editor_t editor;
    const auto playback = frame_demand_t::every_frame("audio playback");
    CHECK(editor.frame(nullptr, playback) == playback);
    CHECK(editor.frame().is_none());
}

TEST_CASE("Playback does not use up the frame that redraws a field at rest", "[sys][frame-wake]") {
    still_editor_t editor;
    draw_scrolling_field();
    // Playback already draws the next frame, so the settling frame is still owed afterwards.
    CHECK(editor.frame(nullptr, frame_demand_t::every_frame("audio playback")).reason == "audio playback");
    CHECK(editor.frame().reason == "scroll settle");
    CHECK(editor.frame().is_none());
}

TEST_CASE("A running job and an expiring message wake the loop at their times", "[sys][frame-wake]") {
    still_editor_t editor;
    const auto job = editor.frame(nullptr, frame_demand_t::none(), true);
    CHECK_FALSE(job.continuous);
    CHECK(job.reason == "background job");

    editor.notifications.post(notification_severity_t::success, notification_source_t::document, "Saved");
    editor.notifications.drain_inbox(notification_frame_time());
    const auto message = editor.frame();
    CHECK_FALSE(message.continuous);
    CHECK(message.reason == "notification expiry");
    // The job asks again sooner than the message expires.
    CHECK(editor.frame(nullptr, frame_demand_t::none(), true).reason == "background job");
}

TEST_CASE("A running job and an expiring message let the loop sleep first", "[sys][frame-wake]") {
    still_editor_t editor;
    const auto before = SDL_GetTicksNS();
    const auto job = editor.frame(nullptr, frame_demand_t::none(), true);
    REQUIRE(job.deadline_ns);
    CHECK(*job.deadline_ns >= before + low_cadence_period_ns);

    editor.notifications.post(notification_severity_t::success, notification_source_t::document, "Saved");
    editor.notifications.drain_inbox(notification_frame_time());
    const auto message = editor.frame();
    REQUIRE(message.deadline_ns);
    CHECK(*message.deadline_ns > *job.deadline_ns);
}
