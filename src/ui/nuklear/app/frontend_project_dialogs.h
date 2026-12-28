#pragma once

#include "ui/frontend/project.h"
#include "ui/frontend/workspace_types.h"
#include "ui/nuklear/app/frontend_frame.h"

#include <string_view>

namespace wormedit::ui::nuklear::frontend {

bool has_bms_encoding_dialog();
auto is_new_project_wizard_open() -> bool;
void sync_pending_audio_project(const wormedit::ui::workspace_view_t& view);
bool project_dialog_active();
// Saving suggests a filename made from `project_title`; opening ignores it.
void start_project_file_dialog(WormUiWorkspaceActionKind kind, std::string_view project_title = {});
void consume_project_file_dialog(wormedit::ui::workspace_action_t& action);
void render_close_confirmation(const wormedit::ui::close_confirmation_view_t& view,
    const wormedit::ui::file_job_view_t& saving, wormedit::ui::workspace_action_t& action, int width, int height);
void render_empty_project_content(const wormedit::ui::workspace_view_t& view,
                                         wormedit::ui::workspace_action_t& action, float height);
void render_project_modals(const WorkspaceRenderContext& frame);
void consume_pending_file_action(const wormedit::ui::workspace_view_t* view,
                                          wormedit::ui::workspace_action_t& action);
void reset_project_dialogs();

} // namespace wormedit::ui::nuklear::frontend
