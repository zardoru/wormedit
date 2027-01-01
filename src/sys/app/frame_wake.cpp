#include "sys/app/frame_wake.h"

#include "sys/app/frame_pacing.h"
#include "sys/app/frontend_event_batch.h"
#include "sys/notifications/notification_history_runtime.h"
#include "ui/frontend/runtime.h"

#include <wormedit/core/notifications.h>
#include <wormedit/core/viewport_input.h>

#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <cstdint>

namespace wormedit::sys {
namespace {

constexpr int input_settle_frame_count = 3;

auto is_keyboard_key_held() -> bool {
    int count = 0;
    const bool* keys = SDL_GetKeyboardState(&count);
    if (!keys) return false;
    // Lock keys can read as down while merely toggled on; they are not a held input.
    const auto is_lock = [](int code) {
        return code == SDL_SCANCODE_CAPSLOCK || code == SDL_SCANCODE_NUMLOCKCLEAR ||
               code == SDL_SCANCODE_SCROLLLOCK;
    };
    for (int code = 0; code < count; ++code)
        if (keys[code] && !is_lock(code)) return true;
    return false;
}

// The status line and warning toasts expire by themselves; wake when they do.
auto notification_expiry_demand(const notification_center_t& notifications, std::uint64_t now_ns)
    -> frame_demand_t {
    const auto expiry = notifications.next_expiry();
    if (!expiry) return frame_demand_t::none();
    const auto remaining = std::max(*expiry - notification_frame_time(), notification_time_t::zero());
    return frame_demand_t::at(now_ns + static_cast<std::uint64_t>(remaining.count()), "notification expiry");
}

// Jobs that report progress or hold a busy UI redraw at a low cadence; their
// completion also wakes the loop through the scheduler hook.
auto background_job_demand(bool is_running, std::uint64_t now_ns) -> frame_demand_t {
    return is_running ? frame_demand_t::after(now_ns, low_cadence_period_ns, "background job")
                      : frame_demand_t::none();
}

// A focused text field needs one frame per caret phase change, and nothing otherwise.
auto caret_blink_demand(const caret_blink_t& blink, std::uint64_t now_ns) -> frame_demand_t {
    return worm_ui_frontend_text_caret_active()
        ? frame_demand_t::at(blink.next_change_ns(now_ns), "caret blink")
        : frame_demand_t::none();
}

} // namespace

void frame_wake_t::update_caret_phase(const frontend_event_batch_t& events) {
    const auto now_ns = SDL_GetTicksNS();
    if (events.has_caret_input()) caret_blink_.restart(now_ns);
    worm_ui_frontend_set_caret_visible(caret_blink_.is_visible(now_ns));
}

auto frame_wake_t::next_demand(const frontend_event_batch_t& events, frame_demand_t playback,
                               const viewport_input_controller_t& viewport,
                               const notification_center_t& notifications,
                               bool is_background_job_running) -> frame_demand_t {
    if (events.events_admitted() > 0) input_settle_frames_ = input_settle_frame_count;
    if (events.has_pending()) return frame_demand_t::every_frame("retained input event");
    if (input_settle_frames_ > 0) {
        --input_settle_frames_;
        return frame_demand_t::every_frame("input settle");
    }
    if (SDL_GetMouseState(nullptr, nullptr) != 0) return frame_demand_t::every_frame("pointer button held");
    if (is_keyboard_key_held()) return frame_demand_t::every_frame("key held");
    if (playback.continuous) return playback;
    if (viewport.is_autoscroll_active() || viewport.is_momentum_active() || viewport.is_trackpad_active())
        return frame_demand_t::every_frame("viewport scroll");
    if (worm_ui_frontend_take_scroll_settle()) return frame_demand_t::every_frame("scroll settle");
    const auto now_ns = SDL_GetTicksNS();
    return merge_all({playback, notification_expiry_demand(notifications, now_ns),
                      background_job_demand(is_background_job_running, now_ns),
                      caret_blink_demand(caret_blink_, now_ns)});
}

} // namespace wormedit::sys
