#pragma once
#include <span>
#include <string>
#include <wormedit/core/command.h>
#include <wormedit/core/notifications.h>
#include <wormedit/core/workspace.h>

namespace wormedit::sys {

[[nodiscard]] auto
import_bga_files(document_history_t& history, workspace_controller_t& workspace, chart_id_t chart,
                 std::span<const std::string> paths,
                 notification_sink_t notifications = notification_sink_t::muted()) -> std::string;
} // namespace wormedit::sys
