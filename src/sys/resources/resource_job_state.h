#pragma once

#include <wormedit/core/async_job.h>
#include <wormedit/core/command.h>
#include <wormedit/core/notifications.h>
#include <wormedit/core/resource_file_copy.h>
#include <wormedit/core/workspace.h>

#include "sys/app/thread_priority.h"
#include "sys/project/output_group_export.h"
#include "sys/project/project_save_paths.h"
#include "ui/frontend/file_jobs.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace wormedit::sys {

struct resource_copy_identity_t {
    wormedit::asset_id_t asset;
    wormedit::document_stamp_t document;
    std::filesystem::path source_path;
    std::filesystem::path output_path;
    std::filesystem::path export_folder{default_project_asset_directory};
    bool export_copy{};
    auto operator==(const resource_copy_identity_t&) const -> bool = default;
};
struct resource_copy_request_t {
    resource_copy_identity_t target;
    std::filesystem::path project_directory;
    std::filesystem::path relative_directory{default_project_asset_directory};
    auto operator==(const resource_copy_request_t&) const -> bool = default;
};
using resource_copy_job_t =
    wormedit::async_job_t<resource_copy_request_t, wormedit::project_asset_copy_outcome_t,
                          resource_copy_identity_t>;
using project_save_job_t = async_job_t<project_save_request_t, project_save_report_t, document_stamp_t>;

namespace runtime {

struct output_export_confirmation_view_t {
    bool required{};
    std::uint64_t project_id{};
    std::uint64_t document_revision{};
    std::string_view message;
    std::string_view detail;
    // The charts that confirming may delete, one per line.
    std::string_view leftover_charts;
    auto operator==(const output_export_confirmation_view_t&) const -> bool = default;
};

struct resource_copy_t {
    explicit resource_copy_t(
        wormedit::task_scheduler_t& scheduler,
        wormedit::notification_sink_t notifications = wormedit::notification_sink_t::muted());

    [[nodiscard]] auto is_busy() const noexcept -> bool {
        return job_.is_busy() || save_job_.is_busy();
    }
    [[nodiscard]] auto is_project_save_busy() const noexcept -> bool { return save_job_.is_busy(); }

    auto start_project_save(const song_document_t& document,
                             const std::filesystem::path& source_base,
                             const std::filesystem::path& destination) -> async_job_start_outcome_t;
    [[nodiscard]] auto poll_project_save() -> std::optional<project_save_job_t::completion_t>;

    auto start(resource_copy_request_t request,
               resource_copy_job_t::work_function_t work = copy_file)
        -> wormedit::async_job_start_outcome_t;
    auto poll(wormedit::document_history_t& history,
              wormedit::workspace_controller_t& workspace) -> std::optional<std::string>;
    void cancel();

private:
  wormedit::notification_sink_t notifications_{wormedit::notification_sink_t::muted()};
  [[nodiscard]] static auto copy_file(const resource_copy_request_t& request, std::stop_token stop)
      -> resource_copy_job_t::work_outcome_t;
  resource_copy_job_t job_;
  project_save_job_t save_job_;
};

class output_group_export_t {
public:
    explicit output_group_export_t(
        wormedit::notification_sink_t notifications = wormedit::notification_sink_t::muted());
    ~output_group_export_t() noexcept;

    output_group_export_t(const output_group_export_t&) = delete;
    auto operator=(const output_group_export_t&) -> output_group_export_t& = delete;

    using work_function_t = output_group_export_task_result_t (*)(
        const output_group_export_request_t&, std::stop_token);
    using start_outcome_t = result_t<void, error_t<failure_code_t>>;

    [[nodiscard]] auto is_busy() const noexcept -> bool { return job_.is_busy(); }
    [[nodiscard]] auto view() const -> ui::file_job_view_t;
    [[nodiscard]] auto confirmation_view() const -> output_export_confirmation_view_t;
    [[nodiscard]] auto scheduler() noexcept -> task_scheduler_t& { return scheduler_; }
    auto start(const song_document_t& document, output_group_export_plan_t plan,
               std::filesystem::path asset_base,
               work_function_t work = run_output_group_export) -> start_outcome_t;
    auto poll(const document_history_t& history) -> std::optional<std::string>;
    auto confirm(const document_history_t& history, bool deletes_leftover_charts = false) -> start_outcome_t;
    void cancel_confirmation();
    void cancel();
    void shutdown();

private:
    struct submission_t {
        output_group_export_request_t request;
        work_function_t work{};
        // The scheduler can replace a successful outcome after publication. Only read
        // this domain receipt after the shell has collected the terminal task.
        std::optional<output_group_export_task_result_t> receipt;
    };
    using job_t = async_job_t<std::shared_ptr<submission_t>, std::monostate, document_stamp_t>;
    [[nodiscard]] static auto run(const std::shared_ptr<submission_t>& submission, std::stop_token stop)
        -> job_t::work_outcome_t;

    struct confirmation_t {
        output_group_export_request_t request;
        std::string message;
        std::string detail;
        std::vector<std::filesystem::path> leftover_charts;
        std::string leftover_text;
        work_function_t work{};
    };
    notification_sink_t notifications_;
    task_scheduler_t scheduler_{1, 1, background_scheduler_options()};
    job_t job_;
    std::shared_ptr<submission_t> pending_;
    std::optional<confirmation_t> confirmation_;
};

} // namespace runtime
} // namespace wormedit::sys
