#pragma once

#include "ui/frontend/workspace_types.h"

namespace wormedit {
class notification_sink_t;
struct song_document_t;
struct workspace_controller_t;
namespace ui { struct asset_selection_request_t; }
namespace sys {

[[nodiscard]] auto dispatch_sound_resource_selection(WormUiWorkspaceActionKind kind,
    const ui::asset_selection_request_t& selection, const song_document_t& document,
    workspace_controller_t& workspace, const notification_sink_t& notifications) -> bool;

[[nodiscard]] auto dispatch_workspace_selection_action(WormUiWorkspaceActionKind kind,
    const ui::asset_selection_request_t& selection, workspace_tab_t tab, chart_id_t comparison_chart,
    const song_document_t& document, workspace_controller_t& workspace,
    const notification_sink_t& notifications) -> bool;

} // namespace sys
} // namespace wormedit
