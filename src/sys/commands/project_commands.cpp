#include "sys/commands/project_commands.h"

#include "common/local_file_location.h"
#include "sys/app/application_command_state.h"
#include "sys/app/application_edit_inputs.h"
#include "sys/commands/application_command_dispatch.h"
#include "sys/commands/application_commands.h"
#include "sys/compose/actions/compose_action_outcome.h"
#include "sys/compose/views/compose_view.h"
#include "sys/project/project_open.h"
#include "ui/frontend/runtime.h"
#include "ui/frontend/workspace_types.h"

#include <wormedit/core/chart_editor.h>
#include <wormedit/core/notifications.h>
#include <wormedit/core/workspace.h>

#include <algorithm>
#include <array>
#include <utility>

namespace wormedit::sys {
namespace {

// The commands that only ask the frontend for a file dialog or a confirmation. Its answer comes
// back later as a workspace action, which project_lifecycle_t handles.
struct file_request_t {
    application_command_kind_t command{};
    WormUiWorkspaceActionKind action{};
    bool save_as{};
};
constexpr std::array file_requests{
    file_request_t{.command = application_command_kind_t::document_open, .action = WORM_UI_WORKSPACE_ACTION_OPEN_FILE},
    file_request_t{.command = application_command_kind_t::document_save_project,
                   .action = WORM_UI_WORKSPACE_ACTION_SAVE_PROJECT},
    file_request_t{.command = application_command_kind_t::document_save_as,
                   .action = WORM_UI_WORKSPACE_ACTION_SAVE_PROJECT, .save_as = true},
    file_request_t{.command = application_command_kind_t::document_close,
                   .action = WORM_UI_WORKSPACE_ACTION_CLOSE_PROJECT},
    file_request_t{.command = application_command_kind_t::app_quit, .action = WORM_UI_WORKSPACE_ACTION_QUIT},
};

auto request_file_action(const file_request_t& request, song_id_t project, notification_sink_t& notifications)
    -> dispatch_outcome_t {
    if (!worm_ui_frontend_request_file_action(request.action, project.value, request.save_as))
        return reject_application_command(notifications, "Finish the open dialog first.",
                                          notification_severity_t::warning, notification_source_t::document);
    return {.value = true};
}

auto request_new_project(notification_sink_t& notifications) -> dispatch_outcome_t {
    if (!worm_ui_frontend_request_new_project())
        return reject_application_command(notifications, "Finish the open project dialog first.",
                                          notification_severity_t::warning, notification_source_t::document);
    notifications.post_transient_hint(notification_source_t::document, "Choose the layout for the new project.");
    return {.value = true};
}

auto open_project_folder([[maybe_unused]] const project_identity_t& project, notification_sink_t& notifications)
    -> dispatch_outcome_t {
#ifdef __EMSCRIPTEN__
    return reject_application_command(notifications,
        "This browser workspace has no host folder. Use Download workspace to keep its files.",
        notification_severity_t::warning, notification_source_t::document);
#else
    if (!project.has_project_folder())
        return reject_application_command(notifications, "Save the project first to give it a folder.",
                                          notification_severity_t::warning, notification_source_t::document);
    const auto folder = local_file_location_t::from(project.asset_base, SDL_PATHTYPE_DIRECTORY);
    if (!folder)
        return reject_application_command(notifications,
                                          "Project folder is unavailable: " + project.asset_base.string(),
                                          notification_severity_t::error, notification_source_t::document);
    if (!folder->open())
        return reject_application_command(notifications,
                                          std::string{"Could not open project folder: "} + SDL_GetError(),
                                          notification_severity_t::error, notification_source_t::document);
    return {.value = true};
#endif
}

auto create_chart(const command_dispatch_inputs_t& inputs) -> dispatch_outcome_t {
    auto& history = inputs.document.history;
    auto& workspace = inputs.document.workspace;
    auto& notifications = inputs.document.notifications;
    auto& commands = inputs.editor.commands;
    const auto created = apply_add_chart_command(history, workspace.selected_chart.value_or(chart_id_t{}),
                                                 &commands.preferences.default_lane_keys);
    if (!created) {
        const auto& diagnostics = created.command.diagnostics;
        return reject_application_command(
            notifications, diagnostics.empty() ? "New chart could not be created." : diagnostics.front().message,
            diagnostics.empty() ? notification_severity_t::warning
                                : to_notification_severity(diagnostics.front().severity),
            notification_source_t::document);
    }
    auto outcome = compose_action_outcome_t::from({}, notification_severity_t::success,
                                                  notification_source_t::document, true);
    outcome.delivery = compose_feedback_delivery_t::none;
    outcome.rebind_failure = "New chart created, but workspace rebinding failed.";
    outcome.rebind_failure_policy = compose_rebind_failure_policy_t::message_only;
    outcome.rebind_feedback_policy = compose_rebind_feedback_policy_t::document_only;
    auto finished = finish_compose_action({history, workspace, notifications}, notifications, std::move(outcome));
    if (!finished.accepted)
        return {.diagnostics = {{.severity = diagnostic_severity_t::error,
                                 .code = diagnostic_code_t::unsupported_feature,
                                 .message = std::move(finished.message)}}};
    commands.transport().stop();
    const auto chart = *created.payload.chart;
    const auto error = open_project_chart(history, workspace, inputs.editor.retained, chart);
    if (!error.empty())
        return reject_application_command(notifications, error, notification_severity_t::error,
                                          notification_source_t::document);
    remember_snap_denominator(
        commands, chart,
        history.document.settings.snap_for(commands.preferences.editor_preferences.default_snap).value);
    notifications.post(notification_severity_t::success, notification_source_t::document, "New chart created.");
    return {.value = true};
}

} // namespace

auto open_project_chart(document_history_t& history, workspace_controller_t& workspace,
                        std::optional<editor_interaction_state_t>& interaction, chart_id_t chart) -> std::string {
    const auto selected =
        apply_workspace_action(workspace, history.document, workspace_select_chart_action_t{chart});
    if (!(selected.value && selected.diagnostics.empty()))
        return selected.diagnostics.empty() ? "Chart selection failed." : selected.diagnostics.front().message;
    const auto opened = apply_workspace_action(workspace, history.document,
                                               workspace_switch_tab_action_t{workspace_tab_t::compose});
    if (!(opened.value && opened.diagnostics.empty()))
        return opened.diagnostics.empty() ? "Compose could not be opened." : opened.diagnostics.front().message;
    interaction.reset();
    return {};
}

auto invoke_project_command(application_command_kind_t command, const command_dispatch_inputs_t& inputs,
                            const project_identity_t& project) -> std::optional<dispatch_outcome_t> {
    auto& notifications = inputs.document.notifications;
    if (command == application_command_kind_t::document_new_project) return request_new_project(notifications);
    if (command == application_command_kind_t::document_open_project_folder)
        return open_project_folder(project, notifications);
    if (command == application_command_kind_t::document_new_chart) return create_chart(inputs);
    const auto request = std::ranges::find(file_requests, command, &file_request_t::command);
    if (request == file_requests.end()) return std::nullopt;
    return request_file_action(*request, inputs.document.history.document.id, notifications);
}

} // namespace wormedit::sys
