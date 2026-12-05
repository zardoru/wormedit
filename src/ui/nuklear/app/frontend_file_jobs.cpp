#include "ui/nuklear/app/frontend_file_jobs.h"
#include "wormedit/nuklear_config.h"
#include "ui/nuklear/app/frontend_modal_input.h"
#include "ui/nuklear/app/frontend_platform.h"
#include "ui/frontend/file_jobs.h"
#include "ui/nuklear/chrome/chrome.h"

#include <algorithm>

namespace frontend = wormedit::ui::nuklear::frontend;
using namespace frontend;

namespace {

using wormedit::ui::file_jobs_action_t;
using wormedit::ui::file_jobs_view_t;
using wormedit::ui::file_job_view_t;

struct file_job_window_t {
    const char* title;
    file_job_view_t file_jobs_view_t::*job;
    bool file_jobs_action_t::*cancel;
};

constexpr file_job_window_t job_windows[] = {
    {"Opening file", &file_jobs_view_t::opening, &file_jobs_action_t::cancel_open},
    {"Exporting output", &file_jobs_view_t::exporting, &file_jobs_action_t::cancel_export},
    {"Previewing output", &file_jobs_view_t::preview, &file_jobs_action_t::cancel_preview},
};

auto file_job_bounds(float y, int height) -> struct nk_rect {
    return nk_rect(30, std::min(y, static_cast<float>(height) - 180), 460, 170);
}

} // namespace

bool frontend::file_jobs_own_pointer(const file_jobs_view_t& jobs) {
    int width{}, height{};
    if (!frontend_window_size(&width, &height)) return false;
    float y = 90;
    for (const auto& window : job_windows) {
        if (!(jobs.*window.job).active) continue;
        if (modeless_window_owns_pointer(window.title, file_job_bounds(y, height))) return true;
        y += 180;
    }
    return false;
}

static void render_file_job(const wormedit::ui::file_job_view_t& job, const char* title,
                            bool& cancel, struct nk_rect bounds) {
    if (nk_begin(ui_context(), title, bounds,
                 NK_WINDOW_BORDER | NK_WINDOW_TITLE | NK_WINDOW_MOVABLE | NK_WINDOW_NO_SCROLLBAR)) {
        nk_layout_row_dynamic(ui_context(), wormedit::ui::metrics::control_compact, 1);
        nk_label(ui_context(), job.cancelling ? "Cancelling…" : job.label.data(), NK_TEXT_LEFT);
        auto completed = static_cast<nk_size>(job.completed);
        nk_progress(ui_context(), &completed, static_cast<nk_size>(std::max<std::size_t>(1, job.total)), NK_FIXED);
        nk_layout_row_dynamic(ui_context(), wormedit::ui::metrics::row_text, 1);
        if (job.total)
            nk_labelf(ui_context(), NK_TEXT_LEFT, "%zu / %zu", job.completed, job.total);
        else
            nk_label(ui_context(), "Preparing…", NK_TEXT_LEFT);
        nk_layout_row_dynamic(ui_context(), wormedit::ui::metrics::control_default, 1);
        if (job.cancelling) nk_widget_disable_begin(ui_context());
        if (wormedit::ui::chrome::button_label(ui_context(), "Cancel")) cancel = true;
        if (job.cancelling) nk_widget_disable_end(ui_context());
    }
    nk_end(ui_context());
}

void frontend::render_file_jobs(const file_jobs_view_t& jobs, file_jobs_action_t& action, int height) {
    float y = 90;
    for (const auto& window : job_windows) {
        const auto& job = jobs.*window.job;
        if (!job.active) continue;
        render_file_job(job, window.title, action.*window.cancel, file_job_bounds(y, height));
        y += 180;
    }
}
