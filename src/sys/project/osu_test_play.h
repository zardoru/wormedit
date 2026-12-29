#pragma once

#include "sys/project/osu_program.h"
#include "sys/project/osu_test_archive.h"
#include "ui/frontend/file_jobs.h"
#include <wormedit/core/async_job.h>
#include <wormedit/core/document_command_types.h>
#include <wormedit/core/notifications.h>

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace wormedit::sys {

namespace runtime {

// Builds the archive in the background and opens it on the thread that polls.
class osu_test_play_t {
  public:
    using open_function_t =
        std::function<result_t<void, std::string>(const std::filesystem::path& archive, const std::string& osu_path)>;

    osu_test_play_t(task_scheduler_t& scheduler, notification_sink_t notifications,
                    open_function_t open = open_in_osu);

    // Says why when it does not start.
    auto start(const song_document_t& document, std::optional<chart_id_t> chart,
               const std::filesystem::path& asset_base, std::string osu_path) -> bool;
    // False when osu! did not open, so that the user has to give its path.
    [[nodiscard]] auto poll() -> bool;
    void cancel();

    [[nodiscard]] auto is_busy() const noexcept -> bool { return job_.is_busy(); }
    [[nodiscard]] auto view() const -> ui::file_job_view_t;

  private:
    using job_t = async_job_t<osu_test_archive_request_t, osu_test_archive_t, document_stamp_t>;
    [[nodiscard]] static auto build(const osu_test_archive_request_t& request, std::stop_token stop)
        -> job_t::work_outcome_t;

    notification_sink_t notifications_;
    open_function_t open_;
    job_t job_;
    std::shared_ptr<job_progress_t> progress_;
    std::string osu_path_;
};

} // namespace runtime
} // namespace wormedit::sys
