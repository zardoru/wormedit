#include "sys/app/project_session.h"

#include <wormedit/persistence/startup_session.h>

#include <algorithm>
#include <chrono>
#include <utility>

namespace wormedit::sys {

project_session_t::project_session_t(notification_sink_t& notifications, task_scheduler_options_t scheduler_options)
    : notifications_(notifications),
      autosave_scheduler_(1, 1, std::move(scheduler_options)),
      autosave_loop_(native_project_autosave_loop_t::clock_t::now(), autosave_scheduler_, {}, 0,
                    std::chrono::minutes{5}, std::chrono::seconds{30}, notifications) {}

auto project_session_t::bind_startup(native_project_startup_result_t& startup,
                                     const std::filesystem::path& primary_path) -> bool {
    auto binding = project_session_binding_t::from(std::move(startup.document),
        {.kind = startup.loaded_primary ? project_session_kind_t::loaded : project_session_kind_t::none,
         .active_project_path = startup.loaded_primary ? primary_path : std::filesystem::path{},
         .asset_base = startup.loaded_primary
             ? std::filesystem::absolute(primary_path).parent_path() : std::filesystem::path{},
         .scanned_primary_version = startup.primary_version});
    if (!binding.value || !install_workspace(*binding.value, std::move(startup.recovery_scan))) return false;
    project_identity = std::move(binding.value->identity);
    recovery_scan_configured = startup.recovery_scan_configured;
    return true;
}

auto project_session_t::replace(song_document_t document, project_identity_t identity,
                                 project_chart_runtime_t& charts,
                                 native_project_recovery_scan_outcome_t scan) -> replace_result_t {
    auto replacement = project_session_binding_t::from(std::move(document), std::move(identity));
    if (!replacement.value) return replace_result_t::binding_failed;
    auto& binding = *replacement.value;
    if (!install_workspace(binding, std::move(scan))) return replace_result_t::autosave_busy;
    begin_replacement(std::move(binding.identity), charts);
    return replace_result_t::installed;
}

auto project_session_t::dispatch_recovery(WormUiWorkspaceActionKind kind, const ui::recovery_request_t& request,
                                          project_chart_runtime_t& charts) -> bool {
    if (is_autosave_busy()) {
        notifications_.post(notification_severity_t::warning, notification_source_t::recovery,
                            "Wait for the current autosave to finish before recovering a session.");
        return false;
    }
    std::optional<project_identity_t> recovered;
    (void)dispatch_recovery_ui_action(kind, request, recovery_controller, history, workspace,
                                     project_identity, autosave_loop_, recovered, notifications_);
    if (!recovered) return false;
    begin_replacement(std::move(*recovered), charts);
    return true;
}

auto project_session_t::install_workspace(project_session_binding_t& binding,
                                          native_project_recovery_scan_outcome_t scan) -> bool {
    const auto sequence = native_project_recovery_session_sequence(scan, binding.history.document.id);
    if (!autosave_loop_.reset_session(native_project_autosave_loop_t::clock_t::now(),
                                      binding.identity.scanned_primary_version, sequence))
        return false;

    // Keep an unresolved backup available for the recovery actions that reference it.
    // A separate checkpoint in the journal family is discoverable on the next open.
    protected_primary_.clear();
    alternate_backup_.clear();
    const auto backup = std::ranges::find(scan.value.candidates,
        native_project_recovery_candidate_kind_t::adjacent_backup, &native_project_recovery_candidate_t::kind);
    if (binding.identity.has_native_path() && backup != scan.value.candidates.end() &&
        backup->status != native_project_recovery_candidate_status_t::missing &&
        backup->comparison != native_project_recovery_comparison_t::older_revision &&
        backup->comparison != native_project_recovery_comparison_t::equal_revision) {
        protected_primary_ = binding.identity.active_project_path;
        alternate_backup_ = native_project_journal_position_t::from(backup->path).path;
        alternate_backup_ += ".checkpoint";
    }
    recovery_scan_configured = !scan.value.candidates.empty();
    (void)recovery_controller.replace_scan(std::move(scan));
    history = std::move(binding.history);
    workspace = std::move(binding.workspace);
    return true;
}

void project_session_t::begin_replacement(project_identity_t identity, project_chart_runtime_t& charts) {
    transition.reset_session();
    begin_project_session(project_identity, charts, std::move(identity));
}

auto project_session_t::autosave_target(const std::filesystem::path& recovery_path) const
    -> native_project_autosave_target_t {
    auto target = native_project_autosave_target_t::from(history.document.id, project_identity.has_native_path(),
                                                        project_identity.active_project_path, recovery_path);
    if (!alternate_backup_.empty() && target.intended_project_path == protected_primary_)
        target.backup_path = alternate_backup_;
    target.asset_base = project_identity.asset_base;
    return target;
}

void project_session_t::finish_save(const std::filesystem::path& destination,
                                    native_project_document_version_t version,
                                    const native_project_storage_outcome_t& storage) {
    if (!storage.value || !storage.ok() || history.document.id != version.project_id) return;
    // A relative startup path can become absolute on the first explicit save.
    std::error_code error;
    if (!protected_primary_.empty() && std::filesystem::equivalent(destination, protected_primary_, error))
        protected_primary_ = destination;
    history.mark_saved_at(version.revision);
    project_identity.mark_saved_to_native(destination, version);
    autosave_loop_.finish_explicit_save(version, history, autosave_target({}), storage);
}

void project_session_t::bind_journal(const std::filesystem::path& recovery_path) {
    if (project_identity.is_loaded()) autosave_loop_.observe(history, autosave_target(recovery_path));
}

void project_session_t::tick_autosave(const std::filesystem::path& recovery_path) {
    if (!project_identity.is_loaded()) return;
    const auto target = autosave_target(recovery_path);
    autosave_loop_.observe(history, target);
    const auto result = autosave_loop_.tick(history.document, is_document_dirty(history),
                                         native_project_autosave_loop_t::clock_t::now(), target);
    if (result && result->value.status == native_project_autosave_status_t::published)
        notifications_.post(notification_severity_t::success, notification_source_t::recovery,
                            "Autosaved revision " + std::to_string(result->value.revision) + ".");
}

} // namespace wormedit::sys
