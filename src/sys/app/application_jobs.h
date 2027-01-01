#pragma once

#include "sys/app/project_file_job.h"
#include "sys/app/thread_priority.h"
#include "sys/audio/rendered_audio_export.h"
#include "sys/metadata/metadata_asset_runtime.h"
#include "sys/project/osu_test_play.h"
#include "sys/project/project_open.h"
#include "sys/resources/resource_job_state.h"

namespace wormedit::sys {

// File operations that participate in project replacement and save checks. Members construct in this order and shut down in reverse,
// so each scheduler stays above the jobs that run on it.
struct application_jobs_t {
    enum class file_job_scope_t { resource_operations, project_save };
    using file_job_t = project_file_job_t<application_jobs_t>;

    notification_sink_t& notifications;
    // Allow one update fetch alongside resource work on platforms that can run both.
    task_scheduler_t resource_copy_scheduler{2, 5, background_scheduler_options()};
    runtime::resource_copy_t resource_copy_runtime{resource_copy_scheduler, notifications};
    runtime::rendered_audio_export_t rendered_audio_runtime{resource_copy_scheduler, notifications};
    runtime::osu_test_play_t osu_test_play_runtime{resource_copy_scheduler, notifications};
    runtime::metadata_asset_t metadata_asset_runtime{notifications};
    runtime::output_group_export_t export_runtime{notifications};
    task_scheduler_t project_open_scheduler{1, 1, background_scheduler_options()};
    project_open_runtime_t project_open_runtime{project_open_scheduler};
    [[nodiscard]] auto active_file_job() const -> file_job_t {
        using slot_t = file_job_t::slot_t;
        auto exporting = file_job_t::from<&application_jobs_t::rendered_audio_runtime,
            &application_jobs_t::export_runtime, &application_jobs_t::osu_test_play_runtime>(*this, slot_t::exporting);
        if (exporting.progress.active) return exporting;
        if (resource_copy_runtime.is_project_save_busy())
            return {.progress = {.active = true, .label = "Saving project…"},
                    .slot = slot_t::saving};
        if (resource_copy_runtime.is_busy() || metadata_asset_runtime.import_pending())
            return {.progress = {.active = true}};
        return file_job_t::from<&application_jobs_t::project_open_runtime>(*this, slot_t::opening);
    }

    [[nodiscard]] auto is_file_job_busy(
        file_job_scope_t scope = file_job_scope_t::resource_operations) const -> bool {
        const auto active = active_file_job();
        // Session replacement may supersede an open. Save must wait for it.
        return active.progress.active &&
            (active.slot != file_job_t::slot_t::opening || scope == file_job_scope_t::project_save);
    }
};

} // namespace wormedit::sys
