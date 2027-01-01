#pragma once

#include "sys/app/project_transition.h"
#include "sys/project/recovery_notification_feedback.h"

#include <wormedit/persistence/autosave_loop.h>

namespace wormedit {
struct native_project_startup_result_t;
}

namespace wormedit::sys {

struct project_session_t {
    explicit project_session_t(notification_sink_t& notifications, task_scheduler_options_t scheduler_options);

    document_history_t history{};
    workspace_controller_t workspace{};
    project_identity_t project_identity{};
    project_transition_t transition{};

    native_project_recovery_controller_t recovery_controller{};
    recovery_scan_notification_publisher_t recovery_scan_feedback{};
    bool recovery_scan_configured{};

    enum class replace_result_t { installed, binding_failed, autosave_busy };

    auto bind_startup(native_project_startup_result_t& startup, const std::filesystem::path& primary_path) -> bool;
    auto replace(song_document_t document, project_identity_t identity, project_chart_runtime_t& charts,
                 native_project_recovery_scan_outcome_t scan = {}) -> replace_result_t;
    auto dispatch_recovery(WormUiWorkspaceActionKind kind, const ui::recovery_request_t& request,
                           project_chart_runtime_t& charts) -> bool;
    void finish_save(const std::filesystem::path& destination, native_project_document_version_t version,
                     const native_project_storage_outcome_t& storage);
    void bind_journal(const std::filesystem::path& recovery_path);
    void tick_autosave(const std::filesystem::path& recovery_path);
    [[nodiscard]] auto is_autosave_busy() const -> bool { return autosave_loop_.is_busy(); }
    auto autosave_loop() -> native_project_autosave_loop_t& { return autosave_loop_; }
    auto autosave_scheduler() -> task_scheduler_t& { return autosave_scheduler_; }

private:
    notification_sink_t& notifications_;
    task_scheduler_t autosave_scheduler_;
    native_project_autosave_loop_t autosave_loop_;

    [[nodiscard]] auto autosave_target(const std::filesystem::path& recovery_path) const
        -> native_project_autosave_target_t;
    auto install_workspace(project_session_binding_t& binding, native_project_recovery_scan_outcome_t scan)
        -> bool;
    std::filesystem::path protected_primary_;
    std::filesystem::path alternate_backup_;
    void begin_replacement(project_identity_t identity, project_chart_runtime_t& charts);
};

} // namespace wormedit::sys
