#pragma once

#include <optional>

namespace wormedit {
struct document_history_t;
struct editor_interaction_state_t;
class notification_sink_t;
struct workspace_controller_t;
namespace ui { struct compare_request_t; }
namespace sys {

void dispatch_compare_diagnostic_jump(const ui::compare_request_t& request,
    document_history_t& history, workspace_controller_t& workspace,
    std::optional<editor_interaction_state_t>& interaction, const notification_sink_t& notifications);

} // namespace sys
} // namespace wormedit
