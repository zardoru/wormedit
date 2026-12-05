#include "sys/updates/update_checker.h"

#include <wormedit/core/atomic_file_storage.h>

#include <array>
#include <fstream>

namespace wormedit::sys {
namespace {

auto read_last_check(const std::filesystem::path& path) -> std::int64_t {
    if (path.empty()) return 0;
    std::ifstream input(path);
    std::array<char, 64> text;
    input.read(text.data(), static_cast<std::streamsize>(text.size()));
    return parse_update_check_state({text.data(), static_cast<std::size_t>(input.gcount())});
}

void write_last_check(const std::filesystem::path& path, std::int64_t now) {
    if (path.empty()) return;
    // Best effort: a failed write only means the next launch asks again.
    (void)create_file_atomic(path, serialize_update_check_state(now), 64);
}

} // namespace

update_checker_t::update_checker_t(task_scheduler_t& scheduler, update_checker_options_t options)
    : options_(std::move(options)),
      job_(scheduler, 1, "Update check could not start.", "An update check is already running.",
           "Update check returned no result.") {}

auto update_checker_t::start(bool manual, std::int64_t now_unix_seconds) -> bool {
    if (!options_.fetch || is_busy()) return false;
    const auto started = job_.request([&] {
        return request_t{.current_version = options_.current_version, .manifest_url = options_.manifest_url,
            .state_path = options_.state_path, .fetch = options_.fetch, .manual = manual,
            .now_unix_seconds = now_unix_seconds};
    }, manual, check);
    if (!started) report({.phase = update_status_t::phase_t::failed, .error = started.error().message}, manual);
    return started.has_value();
}

auto update_checker_t::check(const request_t& request, std::stop_token stop) -> job_t::work_outcome_t {
    using phase_t = update_status_t::phase_t;
    if (!request.manual) {
        if (!is_update_check_due(read_last_check(request.state_path), request.now_unix_seconds))
            return std::optional<update_status_t>{};
        // A failed fetch still counts as a daily attempt. Manual checks leave the throttle alone.
        if (!stop.stop_requested()) write_last_check(request.state_path, request.now_unix_seconds);
    }
    if (stop.stop_requested())
        return std::unexpected(error_t<failure_code_t>{failure_code_t::cancelled, "Update check cancelled."});
    const auto body = request.fetch(request.manifest_url, stop);
    if (!body) return update_status_t{.phase = phase_t::failed, .error = body.error()};
    const auto entry = parse_update_manifest(*body, update_channel_t::stable);
    if (!entry) return update_status_t{.phase = phase_t::failed, .error = entry.error()};

    switch (evaluate_update(request.current_version, *entry)) {
    case update_decision_t::available:
        return update_status_t{.phase = phase_t::available, .latest = *entry};
    case update_decision_t::up_to_date:
        return update_status_t{.phase = phase_t::up_to_date};
    case update_decision_t::unsupported_build:
        return update_status_t{.phase = phase_t::up_to_date, .error = "This build is not checked for updates."};
    }
    return std::unexpected(error_t<failure_code_t>{failure_code_t::task_failed, "Unknown update decision."});
}

void update_checker_t::poll() {
    collect(job_.poll());
}

void update_checker_t::wait() {
    collect(job_.wait());
}

void update_checker_t::collect(const std::optional<job_t::completion_t>& completed) {
    if (!completed) return;
    if (!*completed) {
        const auto& error = completed->error();
        status_ = {.phase = update_status_t::phase_t::failed, .error = error.cause.message};
        report(status_, error.identity);
        return;
    }
    const auto& value = completed->value();
    if (const auto& status = *value.payload) {
        status_ = *status;
        report(status_, value.identity);
    }
}

void update_checker_t::report(const update_status_t& status, bool manual) const {
    using phase_t = update_status_t::phase_t;
    if (status.phase == phase_t::available) {
        notification_post_t post{.severity = notification_severity_t::info,
                                 .source = notification_source_t::system,
                                 .message = "WormEdit " + status.latest.version + " is available."};
        post.detail = "Download: " + status.latest.url;
        if (!status.latest.notes_url.empty()) post.detail += "\nRelease notes: " + status.latest.notes_url;
        options_.notifications.post(post);
    } else if (manual && status.phase == phase_t::up_to_date) {
        options_.notifications.post(notification_severity_t::info, notification_source_t::system,
                                    status.error.empty() ? "WormEdit is up to date."
                                                         : "Updates are not checked for this build.");
    } else if (manual && status.phase == phase_t::failed) {
        options_.notifications.post(notification_severity_t::warning, notification_source_t::system,
                                    "Could not check for updates. " + status.error);
    }
}

} // namespace wormedit::sys
