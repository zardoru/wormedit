#pragma once
#include "ui/frontend/project.h"
#include "ui/frontend/session_requests.h"
#include <wormedit/persistence/autosave_loop.h>
#include <wormedit/persistence/recovery_controller.h>
#include <wormedit/core/workspace.h>
#include <wormedit/core/notifications.h>

#include <optional>

namespace wormedit::sys {
struct project_identity_t;
auto dispatch_recovery_ui_action(WormUiWorkspaceActionKind kind, const wormedit::ui::recovery_request_t& recovery,
    native_project_recovery_controller_t& controller, document_history_t& history,
    workspace_controller_t& workspace,
    const project_identity_t& current, native_project_autosave_loop_t& autosave_loop,
    std::optional<project_identity_t>& recovered, const notification_sink_t& notifications) -> std::string;
class recovery_scan_notification_publisher_t {
    std::optional<std::uint64_t> generation_;
public:
    auto publish(const native_project_recovery_controller_view_t& view,
                 const notification_sink_t& notifications) -> void;
};
}
