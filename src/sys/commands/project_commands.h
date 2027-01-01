#pragma once

#include <wormedit/core/result.h>

#include <optional>

namespace wormedit::sys {
enum class application_command_kind_t;
struct command_dispatch_inputs_t;
struct project_identity_t;

// The registered commands that open, save and close the project, show its folder, and create a
// project or chart. Returns nothing when the command is not one of them.
auto invoke_project_command(application_command_kind_t command, const command_dispatch_inputs_t& inputs,
                            const project_identity_t& project) -> std::optional<dispatch_outcome_t>;

} // namespace wormedit::sys
