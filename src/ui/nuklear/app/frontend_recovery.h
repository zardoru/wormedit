#pragma once

#include "ui/frontend/project.h"
#include "ui/frontend/workspace_types.h"
#include "ui/nuklear/app/frontend_frame.h"

namespace wormedit::ui {
struct recovery_request_t;

namespace nuklear::frontend {

auto render_recovery_panel(const wormedit::ui::workspace_view_t& view,
                                  recovery_request_t& request, WormUiWorkspaceActionKind& kind) -> float;
auto render_recovery_above_content(const wormedit::ui::workspace_view_t& view,
    recovery_request_t& request, WormUiWorkspaceActionKind& kind) -> float;

} // namespace nuklear::frontend
} // namespace wormedit::ui
