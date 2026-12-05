#pragma once

#include "sys/updates/manifest_fetch.h"

#include <wormedit/core/async_job.h>
#include <wormedit/core/notifications.h>
#include <wormedit/core/update_check.h>

#include <filesystem>
#include <optional>
#include <string>

namespace wormedit::sys {

// Last collected update result, for the Help menu.
struct update_status_t {
    enum class phase_t { idle, up_to_date, available, failed } phase{phase_t::idle};
    update_manifest_entry_t latest; // Set when `available`.
    std::string error;              // Set when `failed`.
    auto operator==(const update_status_t&) const -> bool = default;
};

struct update_checker_options_t {
    std::string current_version;
    std::string manifest_url;
    std::filesystem::path state_path; // Throttle file; empty disables throttling.
    manifest_fetch_t fetch;
    notification_sink_t notifications{notification_sink_t::muted()};
};

// One check at a time. Automatic checks report available releases, and manual checks also
// report up-to-date builds and failures. Publication runs on the application thread.
class update_checker_t {
  public:
    explicit update_checker_t(task_scheduler_t& scheduler, update_checker_options_t options);

    // Reports admission. A worker may skip an automatic request based on the daily throttle.
    auto start(bool manual, std::int64_t now_unix_seconds) -> bool;
    [[nodiscard]] auto is_busy() const -> bool { return job_.is_busy(); }
    [[nodiscard]] auto status() const -> const update_status_t& { return status_; }
    void poll();
    // Waits and collects the running check; tests only.
    void wait();

  private:
    struct request_t {
        std::string current_version;
        std::string manifest_url;
        std::filesystem::path state_path;
        manifest_fetch_t fetch;
        bool manual{};
        std::int64_t now_unix_seconds{};
    };
    using job_t = async_job_t<request_t, std::optional<update_status_t>, bool>;
    [[nodiscard]] static auto check(const request_t& request, std::stop_token stop) -> job_t::work_outcome_t;
    void collect(const std::optional<job_t::completion_t>& completed);
    void report(const update_status_t& status, bool manual) const;

    update_checker_options_t options_;
    update_status_t status_;
    job_t job_;
};

} // namespace wormedit::sys
