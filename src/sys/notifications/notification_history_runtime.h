#pragma once

#include "ui/frontend/options_notification_actions.h"
#include <wormedit/core/notifications.h>
#include <wormedit/core/command.h>
#include <wormedit/core/keyed_cache.h>
#include <wormedit/core/interaction_state.h>
#include <wormedit/core/workspace.h>

#include <array>
#include <optional>
#include <string_view>

namespace wormedit::sys {
struct document_edit_inputs_t;

// The clock notification ages and expiries are measured on.
auto notification_frame_time() -> notification_time_t;

struct notification_history_target_t {
    WormUiNotificationTargetAvailability availability{WORM_UI_NOTIFICATION_NO_TARGET};
    chart_id_t chart;
    local_position_t position;
};

auto resolve_notification_target(const song_document_t& document,
                                 const notification_target_t& target)
    -> notification_history_target_t;

auto find_notification(const notification_center_t& center, notification_id_t id)
    -> const notification_entry_t*;
auto notification_copy_payload(const notification_center_t& center, notification_id_t id)
    -> std::optional<std::string_view>;

// Frame-thread storage and borrowed strings survive through UI drawing and
// action dispatch. Apply center mutations before the next inbox drain.
struct notification_history_runtime_t {
    bool visible{};
    using target_entries_t = std::array<
        keyed_cache_t<notification_id_t, WormUiNotificationTargetAvailability>,
        notification_capacity>;
    keyed_cache_t<document_session_binding_t,
                  target_entries_t> target_cache;
    auto apply(const wormedit::ui::notification_action_t& action, notification_center_t& center) -> bool;
};

auto go_to_notification(const notification_center_t& center, notification_id_t id,
                        document_history_t& history, workspace_controller_t& workspace,
                        std::optional<editor_interaction_state_t>& interaction)
    -> std::optional<std::string_view>;

// Applies what the user asked for in the notification panel and reports the result.
void apply_notification_action(const wormedit::ui::notification_action_t& action,
                               notification_history_runtime_t& runtime, notification_center_t& center,
                               const document_edit_inputs_t& document,
                               std::optional<editor_interaction_state_t>& interaction);
} // namespace wormedit::sys
