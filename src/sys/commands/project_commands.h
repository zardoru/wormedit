#pragma once

#include <wormedit/core/id.h>
#include <wormedit/core/result.h>

#include <optional>
#include <string>

namespace wormedit {
struct document_history_t;
struct editor_interaction_state_t;
struct workspace_controller_t;
namespace sys {
enum class application_command_kind_t;
struct command_dispatch_inputs_t;
struct project_identity_t;

// The registered commands that open, save and close the project, show its folder, and create a
// project or chart. Returns nothing when the command is not one of them.
auto invoke_project_command(application_command_kind_t command, const command_dispatch_inputs_t& inputs,
                            const project_identity_t& project) -> std::optional<dispatch_outcome_t>;

// Selects a chart and opens it in Compose. Returns why it could not, or an empty string.
auto open_project_chart(document_history_t& history, workspace_controller_t& workspace,
                        std::optional<editor_interaction_state_t>& interaction, chart_id_t chart) -> std::string;

} // namespace sys
} // namespace wormedit
