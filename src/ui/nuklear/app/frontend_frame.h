#pragma once

namespace wormedit::ui {
struct workspace_view_t;
struct workspace_action_t;
struct notification_view_t;
struct close_confirmation_view_t;
struct file_job_view_t;
struct compose_view_t;

namespace nuklear::frontend {
struct WorkspaceRenderContext {
    workspace_view_t& view;
    workspace_action_t& action;
    int width;
    int height;
};

} // namespace nuklear::frontend
} // namespace wormedit::ui
