#pragma once

namespace wormedit::ui {
struct file_jobs_action_t;
struct file_jobs_view_t;

namespace nuklear::frontend {

bool file_jobs_own_pointer(const file_jobs_view_t& jobs);
void render_file_jobs(const file_jobs_view_t& jobs, file_jobs_action_t& action, int height);

} // namespace nuklear::frontend
} // namespace wormedit::ui
