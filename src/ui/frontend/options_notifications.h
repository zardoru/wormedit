#pragma once
#include "workspace_types.h"
#include "options_notification_actions.h"
#include <wormedit/core/vocabulary.h>
#include <array>
#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include <utility>

namespace wormedit {
struct song_document_t;
class notification_center_t;
namespace sys {
struct notification_history_runtime_t;
}
} // namespace wormedit


namespace wormedit::ui {
// What the shell shows about releases and the first-run questions. All text is owned by the
// application for the frame.
struct updates_view_t {
    // The first-run step to ask now ("" when none); the frontend picks its presentation by id.
    std::string_view first_run_step;
    bool check_available{}; // This build can reach the network at all.
    bool checking{};
    bool update_available{};
    std::string_view latest_version;
    std::string_view download_url;
    std::string_view notes_url;
};
} // namespace wormedit::ui

namespace wormedit::ui {
struct notification_toast_view_t {
    std::uint64_t id{};
    wormedit::notification_severity_t severity{};
    std::string_view message;
    std::uint32_t repeat_count{};
    auto operator==(const notification_toast_view_t&) const -> bool = default;
};
} // namespace wormedit::ui



namespace wormedit::ui {
struct notification_history_row_view_t {
    std::uint64_t id{};
    wormedit::notification_severity_t severity{};
    wormedit::notification_source_t source{};
    std::string_view message, detail;
    std::uint32_t repeat_count{};
    std::uint64_t age_seconds{};
    bool read{};
    WormUiNotificationTargetAvailability target{};
    auto operator==(const notification_history_row_view_t&) const -> bool = default;
};
} // namespace wormedit::ui

namespace wormedit::ui {
struct notification_history_view_t {
    bool visible{};
    std::vector<notification_history_row_view_t> rows;

    void reset() {
        visible = false;
        rows.clear();
    }
    void refill(wormedit::sys::notification_history_runtime_t&, const wormedit::notification_center_t&,
                const wormedit::song_document_t&, std::chrono::nanoseconds now,
                std::uint64_t document_generation = 0);
    [[nodiscard]] static auto from(wormedit::sys::notification_history_runtime_t&,
                const wormedit::notification_center_t&, const wormedit::song_document_t&,
                std::chrono::nanoseconds now, std::uint64_t document_generation = 0)
                -> notification_history_view_t;
};
} // namespace wormedit::ui

namespace wormedit::ui {
struct notification_view_t {
    static constexpr std::size_t maximum_visible_toasts = 3;
    bool edit_gesture_active{}, history_available{};
    notification_history_view_t history;
    std::string_view current_text;
    wormedit::notification_severity_t current_severity{};
    std::size_t unread_warnings{}, unread_errors{};
    std::vector<notification_toast_view_t> toasts;

    void reset() {
        auto retained_history = std::move(history);
        auto retained_toasts = std::move(toasts);
        *this = {};
        history = std::move(retained_history);
        toasts = std::move(retained_toasts);
        history.reset();
        toasts.clear();
    }
    void refill(const wormedit::notification_center_t&, std::chrono::nanoseconds now);
    [[nodiscard]] static auto from(const wormedit::notification_center_t&,
                std::chrono::nanoseconds now) -> notification_view_t;
};
} // namespace wormedit::ui
