#include "sys/project/recovery_notification_feedback.h"
#include "sys/project/project_open.h"
#include <algorithm>
#include <utility>
namespace wormedit::sys {
namespace {
auto post_recovery_feedback(const wormedit::notification_sink_t& notifications,
    wormedit::notification_severity_t severity, std::string message,
    wormedit::notification_source_t source = wormedit::notification_source_t::recovery) -> std::string {
    notifications.post(severity, source, message);
    return message;
}
auto recovery_diagnostic_severity(
    const wormedit::native_project_recovery_controller_dispatch_outcome_t& result,
    wormedit::notification_severity_t fallback) -> wormedit::notification_severity_t {
    const auto* diagnostics = &result.diagnostics;
    if (diagnostics->empty() && result.value.action_result) diagnostics = &result.value.action_result->diagnostics;
    if (diagnostics->empty()) return fallback;
    return wormedit::to_notification_severity(diagnostics->front().severity, fallback);
}
auto first_recovery_diagnostic(
    const wormedit::native_project_recovery_controller_dispatch_outcome_t& result) -> std::string {
    if (!result.diagnostics.empty()) {
        const auto& diagnostic = result.diagnostics.front();
        return diagnostic.path.empty()
                   ? diagnostic.message
                   : diagnostic.message + " (" + diagnostic.path.generic_string() + ")";
    }
    if (result.value.action_result && !result.value.action_result->diagnostics.empty()) {
        const auto& diagnostic = result.value.action_result->diagnostics.front();
        return diagnostic.path.empty()
                   ? diagnostic.message
                   : diagnostic.message + " (" + diagnostic.path.generic_string() + ")";
    }
    return {};
}

auto recovery_action_request(
    WormUiWorkspaceActionKind kind, const wormedit::ui::recovery_request_t& recovery,
    const wormedit::document_history_t& history,
    const std::optional<wormedit::native_project_document_version_t>& scanned_primary_version,
    const wormedit::native_project_recovery_action_target_t& target,
    std::string& error) -> wormedit::native_project_recovery_controller_action_t {
    using namespace wormedit;
    switch (kind) {
    case WORM_UI_WORKSPACE_ACTION_RECOVERY_INSPECT:
        return native_project_recovery_target_action_t{
            .target = target, .kind = wormedit::native_project_recovery_target_kind_t::inspect};
    case WORM_UI_WORKSPACE_ACTION_RECOVERY_RECOVER:
        if (!history.undo.empty() || !history.redo.empty()) {
            error = "The current workspace changed after recovery discovery; save or restart "
                    "before replacing it with a recovery candidate.";
            return native_project_recovery_target_action_t{
                .target = target, .kind = wormedit::native_project_recovery_target_kind_t::inspect};
        }
        return recover_native_project_recovery_action_t{
            .target = target,
            .expected_session = {
                .is_set = true,
                .version = scanned_primary_version
                    ? std::optional<native_project_document_version_t>{
                          native_project_document_version_t{.project_id = history.document.id,
                              // A clean history initializes a disk revision of zero to one.
                              // Keep the scan's disk identity for that initialization alone.
                              .revision = scanned_primary_version->revision == 0 &&
                                  history.document.revision == 1 && !is_document_dirty(history)
                                      ? 0 : history.document.revision}}
                    : std::nullopt,
            },
        };
    case WORM_UI_WORKSPACE_ACTION_RECOVERY_SAVE_AS: {
        const auto& destination = recovery.save_as_destination;
        if (destination.empty()) {
            error = "Choose a new project path before using Save as.";
            return native_project_recovery_target_action_t{
                .target = target, .kind = wormedit::native_project_recovery_target_kind_t::inspect};
        }
        if (destination.size() > maximum_recovery_destination_bytes ||
            destination.find('\0') != std::string::npos) {
            error = "The recovery destination is too long or contains a null byte.";
            return native_project_recovery_target_action_t{
                .target = target, .kind = wormedit::native_project_recovery_target_kind_t::inspect};
        }
        return save_as_native_project_recovery_action_t{
            .target = target, .destination = std::filesystem::path{destination}};
    }
    case WORM_UI_WORKSPACE_ACTION_RECOVERY_DISCARD:
        return native_project_recovery_target_action_t{
            .target = target, .kind = wormedit::native_project_recovery_target_kind_t::discard};
    case WORM_UI_WORKSPACE_ACTION_RECOVERY_QUARANTINE:
        return native_project_recovery_target_action_t{
            .target = target, .kind = wormedit::native_project_recovery_target_kind_t::quarantine};
    default:
        error = "Invalid recovery action.";
        return native_project_recovery_target_action_t{
            .target = target, .kind = wormedit::native_project_recovery_target_kind_t::inspect};
    }
}

auto load_recovered_document(
    const wormedit::native_project_recovery_action_outcome_t& result,
    const wormedit::ui::recovery_request_t& recovery, wormedit::native_project_recovery_controller_t& controller,
    wormedit::document_history_t& history, wormedit::workspace_controller_t& workspace,
    const project_identity_t& current, wormedit::native_project_autosave_loop_t& autosave_loop,
    std::optional<project_identity_t>& recovered, const wormedit::notification_sink_t& notifications)
    -> std::string {
    using namespace wormedit;
    if (!result.value.document)
        return post_recovery_feedback(notifications, notification_severity_t::error,
            "Recovery action completed without a replacement document.");
    // Recovery replaces the document of the project it was scanned for, so it binds through the
    // same path as opening that project: the project folder, audio availability and identity stay.
    auto identity = current;
    identity.kind = project_session_kind_t::loaded;
    identity.external_player_source_path.clear();
    auto replacement = project_session_binding_t::from(*result.value.document, std::move(identity), false);
    if (!replacement.value) {
        return post_recovery_feedback(notifications, notification_severity_t::error,
            "Recovered data validated, but the workspace could not be rebound; "
            "the current workspace was kept.", notification_source_t::document);
    }
    const auto& recovery_view = controller.view();
    std::optional<native_project_document_version_t> recovered_save_baseline;
    // Recovering an older branch must not reuse a sequence already observed for this project.
    auto recovered_sequence = history.document.id == result.value.document->id
        ? autosave_loop.session_sequence() : std::uint64_t{};
    if (recovery.row_index < recovery_view.rows.size()) {
        const auto& row = recovery_view.rows[recovery.row_index];
        if (row.last_explicit_save_revision) {
            recovered_save_baseline = native_project_document_version_t{
                .project_id = result.value.document->id,
                .revision = *row.last_explicit_save_revision};
        }
        if (row.recovery_session_sequence)
            recovered_sequence = std::max(recovered_sequence, *row.recovery_session_sequence);
    }
    if (!autosave_loop.reset_session(native_project_autosave_loop_t::clock_t::now(),
                                     recovered_save_baseline, recovered_sequence)) {
        return post_recovery_feedback(notifications, notification_severity_t::warning,
            "Wait for the current autosave to finish before recovering a session.");
    }
    history = std::move(replacement.value->history);
    workspace = std::move(replacement.value->workspace);
    recovered = std::move(replacement.value->identity);
    (void)controller.replace_scan({});
    return post_recovery_feedback(notifications, notification_severity_t::success,
        "Recovery loaded into the current session. Review it and save explicitly.");
}

} // namespace

auto dispatch_recovery_ui_action(
    WormUiWorkspaceActionKind kind, const wormedit::ui::recovery_request_t& recovery,
    wormedit::native_project_recovery_controller_t& controller,
    wormedit::document_history_t& history, wormedit::workspace_controller_t& workspace,
    const project_identity_t& current, wormedit::native_project_autosave_loop_t& autosave_loop,
    std::optional<project_identity_t>& recovered, const wormedit::notification_sink_t& notifications)
    -> std::string {
    using namespace wormedit;
    const native_project_recovery_action_target_t target{
        .scan_generation = recovery.scan_generation,
        .row_index = recovery.row_index,
        .candidate_index = recovery.candidate_index,
    };
    std::string request_error;
    const auto request = recovery_action_request(kind, recovery, history, current.scanned_primary_version,
                                                 target, request_error);
    if (!request_error.empty())
        return post_recovery_feedback(notifications, notification_severity_t::warning, request_error);
    const auto dispatched = controller.dispatch_action(request);
    const auto diagnostic = first_recovery_diagnostic(dispatched);
    if (!dispatched.value.accepted) {
        return post_recovery_feedback(notifications,
            recovery_diagnostic_severity(dispatched, notification_severity_t::warning),
            diagnostic.empty() ? "Recovery action was rejected." : diagnostic);
    }
    if (!dispatched.value.action_result) {
        return post_recovery_feedback(notifications,
            recovery_diagnostic_severity(dispatched, notification_severity_t::error),
            diagnostic.empty() ? "Recovery action did not produce a result." : diagnostic);
    }
    const auto& result = *dispatched.value.action_result;
    if (!result.ok() || !result.value.applied) {
        return post_recovery_feedback(notifications,
            recovery_diagnostic_severity(dispatched, notification_severity_t::error),
            diagnostic.empty() ? "Recovery action did not complete." : diagnostic);
    }

    switch (kind) {
    case WORM_UI_WORKSPACE_ACTION_RECOVERY_INSPECT:
        if (result.value.document) {
            return post_recovery_feedback(notifications, notification_severity_t::info,
                "Inspected recovery candidate read-only: " + result.value.document->metadata.title +
                " (revision " + std::to_string(result.value.document->revision) + ").");
        }
        return post_recovery_feedback(notifications, notification_severity_t::info, "Recovery candidate inspected read-only.");
    case WORM_UI_WORKSPACE_ACTION_RECOVERY_RECOVER:
        return load_recovered_document(result, recovery, controller, history, workspace, current,
                                       autosave_loop, recovered, notifications);
    case WORM_UI_WORKSPACE_ACTION_RECOVERY_SAVE_AS:
        return post_recovery_feedback(notifications, notification_severity_t::success, "Recovery candidate saved as a new project; the current workspace was unchanged.");
    case WORM_UI_WORKSPACE_ACTION_RECOVERY_DISCARD:
        return post_recovery_feedback(notifications, notification_severity_t::success, "Recovery artifact moved to its recoverable discarded location.");
    case WORM_UI_WORKSPACE_ACTION_RECOVERY_QUARANTINE:
        return post_recovery_feedback(notifications, notification_severity_t::success,
            result.value.quarantined_path
                ? "Recovery artifact quarantined at " + result.value.quarantined_path->generic_string()
                : "Recovery artifact quarantined.");
    default:
        return post_recovery_feedback(notifications, notification_severity_t::warning, "Invalid recovery action.");
    }
}

void recovery_scan_notification_publisher_t::publish(
    const native_project_recovery_controller_view_t& view, const notification_sink_t& notifications) {
    if (generation_ == view.scan_generation) return;
    generation_ = view.scan_generation;
    for (const auto& diagnostic : view.diagnostics) {
        const auto severity = to_notification_severity(diagnostic.severity);
        notifications.post(severity, notification_source_t::recovery,
            diagnostic.path.empty() ? diagnostic.message
                : diagnostic.message + " (" + diagnostic.path.generic_string() + ")");
    }
}
} // namespace wormedit::sys
