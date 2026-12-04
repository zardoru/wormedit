#pragma once

// Test-only adapters: tests build the whole workspace_action_t, while the transport and
// menu-command checks take only the requests they read.
#include "sys/audio/transport_player_actions.h"
#include "sys/commands/application_command_dispatch.h"
#include "ui/frontend/actions.h"

namespace wormedit::sys {

[[nodiscard]] inline auto dispatch_transport_player_action(
    const wormedit::ui::workspace_action_t& action, application_command_state_t& application_state,
    notification_sink_t notifications = notification_sink_t::muted()) -> std::optional<std::string> {
    return dispatch_transport_player_action(action.kind, action.transport, action.player_preview_settings,
                                            application_state, notifications);
}

inline auto compose_menu_command_is_current(const wormedit::ui::workspace_action_t& action,
    const document_history_t& history, const workspace_controller_t& workspace) -> bool {
    return compose_menu_command_is_current(action.compose, action.input.shortcuts, action.stamp, history,
                                           workspace);
}


} // namespace wormedit::sys
