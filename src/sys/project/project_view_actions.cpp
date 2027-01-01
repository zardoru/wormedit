#include "sys/project/project_view.h"

#include "sys/app/application_command_state.h"
#include "sys/app/application_edit_inputs.h"
#include "sys/compose/actions/compose_action_outcome.h"
#include "sys/compose/views/compose_view.h"
#include "sys/project/workspace_navigation.h"
#include "ui/frontend/project.h"

namespace wormedit::sys {

auto project_chart_runtime_t::dispatch_project_settings_action(const ui::project_settings_action_t& action,
    const document_edit_inputs_t& document) const -> bool {
    if (!action.requested) return false;
    if (action.session_generation != session_generation) {
        document.notifications.post(notification_severity_t::warning, notification_source_t::document,
                                    stale_action_message("Project settings"));
        return true;
    }
    auto outcome = compose_action_outcome_t::from(
        apply_project_settings_ui_action(document.history, action),
        {.success = "Project settings updated.", .unchanged = "Project settings unchanged.",
         .rebind_failure = "Project settings changed, but workspace rebinding failed.",
         .source = notification_source_t::document});
    (void)finish_compose_action(document, document.notifications, std::move(outcome));
    return true;
}

auto project_chart_runtime_t::dispatch_project_chart_action(const ui::project_chart_action_t& action,
    const ui::project_output_group_action_t& group, bool handled, bool loaded,
    const document_edit_inputs_t& document, const compose_editor_inputs_t& editor,
    task_scheduler_t& scheduler, const std::filesystem::path& asset_base,
    const default_lane_keys_t& defaults) -> bool {
    if (handled) return true;
    const bool group_action = group.kind != WORM_UI_PROJECT_OUTPUT_GROUP_NONE;
    if (!loaded || (!group_action && action.kind == WORM_UI_PROJECT_CHART_NONE)) return false;
    auto& interaction = editor.retained;
    auto& application = editor.commands;
    const auto& notifications = document.notifications;
    if (group_action && (application.project.clipboard.paste_session ||
                         (interaction && interaction->is_pending()))) {
        notifications.post(notification_severity_t::warning, notification_source_t::document,
                           "Finish or cancel the editor gesture before changing output groups.");
        return true;
    }
    auto& history = document.history;
    auto& workspace = document.workspace;
    const auto previous_chart = workspace.selected_chart;
    auto result = group_action
        ? apply_project_output_group_ui_action(*this, history, group, scheduler, asset_base)
        : apply_project_chart_ui_action(*this, history, action, previous_chart, &defaults);
    auto outcome = compose_action_outcome_t::from(std::move(result.status), result.severity,
                                                  notification_source_t::document, result.applied);
    outcome.rebind_failure = "Project changed, but workspace rebinding failed.";
    const auto finished = finish_compose_action(document, notifications, std::move(outcome));
    if (result.applied && !finished.accepted) return true;
    if (result.open_chart) {
        application.transport().stop();
        const auto error = open_project_chart(history, workspace, interaction, *result.open_chart);
        if (!error.empty())
            notifications.post(notification_severity_t::error, notification_source_t::document, error);
    } else if (previous_chart != workspace.selected_chart) {
        application.transport().stop();
        interaction.reset();
    }
    return true;
}

void remember_created_chart_snap(application_command_state_t& state, bool handled,
    const ui::project_chart_action_t& action, std::optional<chart_id_t> previous,
    std::optional<chart_id_t> selected, const project_settings_t& settings) {
    if (handled && action.kind == WORM_UI_PROJECT_CHART_NEW && selected && selected != previous)
        remember_snap_denominator(state, *selected, settings.snap_for(state.preferences.editor_preferences.default_snap).value);
}

} // namespace wormedit::sys
