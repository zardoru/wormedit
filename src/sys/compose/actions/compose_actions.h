#pragma once

#include "sys/app/application_edit_inputs.h"

#include "sys/compose/actions/compose_action_outcome.h"
#include "sys/compose/input/compose_input.h"
#include "sys/metadata/metadata_asset_runtime.h"
#include "sys/metadata/metadata_drop_state.h"
#include "sys/resources/resource_job_state.h"

#include <filesystem>
#include <optional>
#include <string>

namespace wormedit::sys {
auto select_compose_tool(document_history_t& history, application_command_state_t& application,
                         editor_interaction_state_t* state, paint_tool_t tool) -> compose_action_outcome_t;

auto apply_compose_hitsound(document_history_t& history, editor_interaction_state_t& state,
                            hitsound_change_t change, bool arm_only = false) -> compose_action_outcome_t;
auto toggle_hitsound_volume_normalization(document_history_t& history, const editor_interaction_state_t& state)
    -> compose_action_outcome_t;

auto dispatch_compose_view_action(const wormedit::ui::compose_window_t& action,
                                  const compose_action_inputs_t& environment,
                                  wormedit::editor_interaction_state_t& state,
                                  double viewport_height, bool external_file_job_busy) -> std::string;

auto dispatch_compose_workspace_action(const wormedit::ui::compose_window_t& action,
                                       const compose_action_inputs_t& environment,
                                       double viewport_height, bool external_file_job_busy) -> bool;

} // namespace wormedit::sys
