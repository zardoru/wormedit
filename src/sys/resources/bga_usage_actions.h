#pragma once
#include <wormedit/core/chart_editor.h>
#include <wormedit/core/interaction_state.h>
#include <wormedit/core/workspace.h>
#include <optional>
#include <string>

namespace wormedit::ui {
struct bga_dock_request_t;
struct bga_usage_activation_t;
}
namespace wormedit::sys {
struct document_edit_inputs_t;

// A failure message leaves the workspace and interaction untouched.
[[nodiscard]] auto dispatch_bga_usage_action(const ui::bga_usage_activation_t& use,
    const ui::bga_dock_request_t& request, document_history_t& history,
    workspace_controller_t& workspace, std::optional<editor_interaction_state_t>& interaction)
    -> std::optional<std::string>;

void dispatch_bga_usage_jump(const ui::bga_usage_activation_t& use, const ui::bga_dock_request_t& request,
    const document_edit_inputs_t& document, std::optional<editor_interaction_state_t>& interaction);
} // namespace wormedit::sys
