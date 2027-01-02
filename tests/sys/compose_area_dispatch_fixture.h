#pragma once
#include "sys/app/application_command_state.h"
#include "ui/frontend/actions.h"

#include "sys/compose/actions/compose_action_context.h"
#include "sys/compose/actions/compose_action_routes.h"
#include "sys/compose/actions/compose_area_actions.h"

namespace wormedit::sys {
// Standalone area tests retain their boundary; production borrows the existing dispatch context.
inline auto
dispatch_compose_area_action(const ui::compose_window_t& action, document_history_t& history,
                             editor_interaction_state_t& state,
                             notification_sink_t notifications = notification_sink_t::muted(),
                             bool timing_locked = false) -> std::optional<std::string> {
    const auto kind = action.compose.kind;
    const auto* route = compose_action_detail::compose_action_route_t::find(
        kind, compose_action_detail::compose_area_routes);
    if (!action.compose.area.clear_requested && !route)
        return std::nullopt;
    if (compose_area_timing_edit(kind) &&
        history.document.id != action.stamp.project_id) {
        auto message = stale_action_message("Area conversion");
        notifications.post_feedback(notification_severity_t::warning, notification_source_t::edit,
                                    message);
        return message;
    }
    if (state.chart != action.stamp.chart_id ||
        history.document.revision != action.stamp.document_revision) {
        auto message = stale_action_message("Area action");
        notifications.post_feedback(notification_severity_t::warning, notification_source_t::edit,
                                    message);
        return message;
    }
    workspace_controller_t workspace;
    workspace.song = history.document.id;
    workspace.selected_chart = state.chart;
    workspace.active_tab = workspace_tab_t::compose;
    application_command_state_t commands;
    commands.project.timing_recipe.timing_locked = timing_locked;
    std::optional<editor_interaction_state_t> retained;
    const compose_action_inputs_t environment{
        {history, workspace, notifications}, {commands, retained}, {}};
    compose_action_detail::compose_action_context_t context{
        environment, action, state, 0.0, false, editor_field_scroll_direction_t::up, notifications};
    if (auto blocked = compose_action_detail::process_compose_area_boundary(context))
        return compose_action_detail::finish_compose_action(context, std::move(*blocked));
    if (!route)
        return std::nullopt;
    return compose_action_detail::finish_compose_action(context, route->operation(context));
}

inline auto dispatch_compose_area_action(const ui::workspace_action_t& action, document_history_t& history,
                                         editor_interaction_state_t& state,
                                         notification_sink_t notifications = notification_sink_t::muted(),
                                         bool timing_locked = false) -> std::optional<std::string> {
    return dispatch_compose_area_action(ui::compose_window_of(action), history, state, notifications, timing_locked);
}
} // namespace wormedit::sys
