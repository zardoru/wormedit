#include "sys/app/project_lifecycle.h"

#ifdef __EMSCRIPTEN__
#include "common/file_dialog.h"
#endif
#include "core/text_util.h"
#include "sys/app/application_command_state.h"
#include "sys/app/application_defaults.h"
#include "sys/app/application_editor_views.h"
#include "sys/app/application_jobs.h"
#include "sys/app/project_session.h"
#include "sys/audio/audio_project_import.h"
#include "sys/commands/application_command_dispatch.h"
#include "sys/preferences/preferences_runtime.h"
#include "sys/project/project_import_feedback.h"
#include "sys/resources/catalog_view.h"
#include "ui/frontend/runtime.h"

#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/core/lane_profiles.h>

#include <algorithm>
#include <optional>
#include <system_error>
#include <utility>
#include <variant>

namespace wormedit::sys {

project_lifecycle_t::project_lifecycle_t(project_session_t& session, application_jobs_t& jobs,
                                         application_command_state_t& commands, editor_views_t& views,
                                         program_preferences_runtime_t& preferences,
                                         notification_sink_t& notifications, effects_t effects)
    : session_(session), jobs_(jobs), commands_(commands), views_(views), preferences_(preferences),
      notifications_(notifications), effects_(std::move(effects)) {}

void project_lifecycle_t::bind_recovery_storage(std::filesystem::path directory) {
    recovery_directory_ = std::move(directory);
    session_.bind_journal(recovery_directory_);
}

void project_lifecycle_t::remember_startup_file(const std::filesystem::path& path) {
    // Startup posts the accumulated preference warnings together.
    auto warning = remember_recent_file(preferences_, path);
    if (!warning.empty()) preferences_.warnings.push_back(std::move(warning));
}

void project_lifecycle_t::open_startup_chart(const std::filesystem::path& path) {
    if (path.empty()) return;
    open({.path = path.string()}, open_identity());
}

auto project_lifecycle_t::open_identity() const -> project_open_identity_t {
    return {.document = document_stamp_t::from(session_.history.document),
            .session_generation = views_.project_chart_runtime.session_generation};
}

auto project_lifecycle_t::close_confirmation() const -> ui::close_confirmation_view_t {
    return session_.transition.close_view(session_.project_identity.has_native_path(),
                                          session_.history.document.metadata.title);
}

auto project_lifecycle_t::can_offer_audio_project_drop() const -> bool {
    if (!session_.project_identity.is_loaded()) return true;
    const auto& history = session_.history;
    return session_.project_identity.is_fresh_blank_project() && history.undo.empty() && history.redo.empty() &&
           !is_document_dirty(history);
}

// Transitions

void project_lifecycle_t::request_transition(project_intent_t intent, bool confirm) {
    if (!std::holds_alternative<close_application_t>(intent) && refuse_replacement_while_busy())
        return;
    // A close request ends transient gestures; cancellation returns a usable editor.
    views_.compose_navigation_input.cancel();
    views_.compose_viewport_input.escape();
    if (views_.project.compose_interaction_state)
        (void)dispatch_editor_action(session_.history, *views_.project.compose_interaction_state,
                                     cancel_editor_gesture_action_t{});
    session_.transition.begin(std::move(intent), open_identity());
    if (!confirm || !session_.project_identity.is_loaded() || !is_document_dirty(session_.history))
        finish_transition(*session_.transition.decision());
}

auto project_lifecycle_t::refuse_replacement_while_busy() -> bool {
    if (!jobs_.is_file_job_busy())
        return false;
    notifications_.post(notification_severity_t::warning, notification_source_t::document,
                        "Wait for the current file operation before closing the project.");
    return true;
}

void project_lifecycle_t::finish_transition(project_transition_t::decision_t decision, bool keep_prompt) {
    if (jobs_.resource_copy_runtime.is_project_save_busy()) return;
    if (std::holds_alternative<close_application_t>(decision.intent)) {
        effects_.request_quit();
        session_.transition.cancel();
        return;
    }
    if (refuse_replacement_while_busy()) return;
    // The prompt can run alongside journal writes. Only replacing the session needs them finished.
    if (session_.is_autosave_busy()) {
        session_.transition.wait_for_autosave(std::move(decision), keep_prompt);
        return;
    }
    if (const auto* next = std::get_if<new_project_t>(&decision.intent)) {
        session_.transition.cancel();
        create_project(*next);
        return;
    }
    if (auto* next = std::get_if<open_project_t>(&decision.intent)) {
        session_.transition.cancel();
        open(std::move(*next), decision.origin);
        return;
    }
    if (replace(make_empty_session_document(create_session_project_id()), {}))
        notifications_.post(notification_severity_t::info, notification_source_t::document,
                            "No project loaded.");
}

auto project_lifecycle_t::dispatch_transition(WormUiWorkspaceActionKind kind,
                                              const ui::project_open_request_t& project_open,
                                              const ui::close_request_t& close, bool confirm_close) -> bool {
    switch (kind) {
    case WORM_UI_WORKSPACE_ACTION_QUIT:
        request_transition(close_application_t{}, confirm_close);
        return true;
    case WORM_UI_WORKSPACE_ACTION_CLOSE_PROJECT:
        request_transition(close_project_t{}, confirm_close);
        return true;
    case WORM_UI_WORKSPACE_ACTION_NEW_PROJECT:
        request_transition(new_project_t{.layout_id = project_open.layout_id,
                                         .audio_path = project_open.path}, true);
        return true;
    case WORM_UI_WORKSPACE_ACTION_OPEN_FILE:
        request_open({.path = project_open.path, .encoding = project_open.encoding_id,
                      .lane_profile_id = project_open.lane_profile_id});
        return true;
    default:
        return dispatch_close_decision(close, kind == WORM_UI_WORKSPACE_ACTION_SAVE_PROJECT
            ? std::optional{std::filesystem::path{project_open.path}} : std::nullopt);
    }
}

auto project_lifecycle_t::dispatch_close_decision(const ui::close_request_t& request,
                                                  const std::optional<std::filesystem::path>& save_path) -> bool {
    if (!session_.transition.decision()) return false;
    switch (session_.transition.respond(request, open_identity())) {
    case project_transition_t::response_t::review:
        notifications_.post(notification_severity_t::warning, notification_source_t::document,
                            "The project changed. Review it before confirming close.");
        return true;
    case project_transition_t::response_t::discard:
        finish_transition(*session_.transition.decision(), true);
        return true;
    case project_transition_t::response_t::ignored:
        return true;
    case project_transition_t::response_t::proceed:
        break;
    }
    if (save_path && session_.transition.is_choosing_save_path())
        save_before_transition(*save_path);
    return true; // Confirmation blocks authoring and shortcut dispatch.
}

auto project_lifecycle_t::dispatch_session_action(WormUiWorkspaceActionKind kind,
                                                  const ui::project_open_request_t& project_open) -> bool {
    if (kind == WORM_UI_WORKSPACE_ACTION_CANCEL_BMS_ENCODING) {
        if (session_.transition.import_options()) session_.transition.cancel();
        notifications_.post_transient_hint(notification_source_t::import_, "BMS import canceled.");
        return true;
    }
    if (kind == WORM_UI_WORKSPACE_ACTION_CANCEL_AUDIO_PROJECT) {
        session_.transition.audio_drop_path().clear();
        notifications_.post_transient_hint(notification_source_t::import_, "Audio import canceled.");
        return true;
    }
    if (kind == WORM_UI_WORKSPACE_ACTION_SAVE_PROJECT) {
        (void)save(project_open.path);
        return true;
    }
    return false;
}

auto project_lifecycle_t::dispatch_recovery(WormUiWorkspaceActionKind kind,
                                            const ui::recovery_request_t& recovery) -> bool {
    if (kind < WORM_UI_WORKSPACE_ACTION_RECOVERY_INSPECT || kind > WORM_UI_WORKSPACE_ACTION_RECOVERY_QUARANTINE)
        return false;
    if (session_.dispatch_recovery(kind, recovery, views_.project_chart_runtime))
        refresh_replaced_project();
    return true;
}

void project_lifecycle_t::dispatch_dropped_chart() {
    auto path = std::exchange(session_.transition.chart_drop_path(), {});
    if (path.empty()) return;
    if (path.size() > maximum_project_path_bytes) {
        notifications_.post(notification_severity_t::warning, notification_source_t::import_,
                            "The dropped chart or project path is too long.");
        return;
    }
    if (jobs_.project_open_runtime.is_busy() && !is_document_dirty(session_.history)) {
        notifications_.post(notification_severity_t::warning, notification_source_t::import_,
                            "Wait for the current file open.");
        return;
    }
    request_transition(open_project_t{.path = std::move(path)}, true);
}

void project_lifecycle_t::poll_file_jobs() {
    poll_save();
    poll_open();
}

void project_lifecycle_t::tick_autosave() {
    if (jobs_.project_open_runtime.is_busy()) return;
    session_.tick_autosave(recovery_directory_);
    if (session_.is_autosave_busy()) return;
    if (auto approved = session_.transition.resume_after_autosave(open_identity()))
        finish_transition(std::move(*approved));
}

// Saving

auto project_lifecycle_t::plan_save(std::filesystem::path destination) const
    -> result_t<std::filesystem::path, notification_post_t> {
    const auto refusal = [](notification_severity_t severity, std::string message) {
        return std::unexpected(notification_post_t{.severity = severity,
                                                   .source = notification_source_t::document,
                                                   .message = std::move(message)});
    };
    if (!session_.project_identity.is_loaded())
        return refusal(notification_severity_t::warning, "Create or open a project before saving.");
    if (jobs_.is_file_job_busy(application_jobs_t::file_job_scope_t::project_save))
        return refusal(notification_severity_t::warning, "Wait for the current file operation before saving.");
    if (destination.empty()) destination = session_.project_identity.active_project_path;
    if (destination.empty())
        return refusal(notification_severity_t::hint, "Choose a native project path to save.");
    const auto extension = text_util::lowercase_extension(destination);
    if (extension.empty())
        destination += ".wormedit";
    else if (extension != ".wormedit")
        return refusal(notification_severity_t::warning, "Choose a .wormedit project filename.");
    std::error_code path_error;
    destination = std::filesystem::absolute(destination, path_error);
    if (path_error)
        return refusal(notification_severity_t::error,
                       "Could not resolve the project destination: " + path_error.message());
    return destination;
}

auto project_lifecycle_t::save(std::filesystem::path destination) -> result_t<void, std::string> {
    auto planned = plan_save(std::move(destination));
    if (!planned) {
        auto& refused = planned.error();
        notifications_.post_feedback(refused.severity, refused.source, refused.message);
        return std::unexpected(std::move(refused.message));
    }
    session_.autosave_loop().flush_journal();
    auto started = jobs_.resource_copy_runtime.start_project_save(
        session_.history.document, session_.project_identity.asset_base, *planned);
    if (!started) {
        notifications_.post(notification_severity_t::error, notification_source_t::document,
                            started.error().message);
        return std::unexpected(std::move(started.error().message));
    }
    return {};
}

void project_lifecycle_t::save_before_transition(const std::filesystem::path& destination) {
    const auto stamp = document_stamp_t::from(session_.history.document);
    if (stamp.project != session_.transition.decision()->origin.document.project) {
        notifications_.post(notification_severity_t::warning, notification_source_t::document,
                            "The project changed while closing. Cancel and review the current project.");
        return;
    }
    if (auto started = save(destination)) session_.transition.save_started(stamp);
    else session_.transition.save_rejected(std::move(started.error()));
}

void project_lifecycle_t::poll_save() {
    const auto completed = jobs_.resource_copy_runtime.poll_project_save();
    if (!completed) return;
    const auto stamp = *completed ? completed->value().identity : completed->error().identity;
    std::string failure;
    if (!*completed) failure = completed->error().cause.message;
    else if (!completed->value().payload->storage.value)
        failure = completed->value().payload->status_message();
    if (!failure.empty()) {
        notifications_.post(notification_severity_t::error, notification_source_t::document, failure);
        session_.transition.save_failed(stamp, std::move(failure));
        return;
    }
    if (stamp.project != session_.history.document.id) return;
    finish_save(*completed->value().payload, stamp);
}

void project_lifecycle_t::finish_save(const project_save_report_t& report, document_stamp_t stamp) {
    report.publish_paths(session_.history, session_.project_identity.asset_base);
#ifdef __EMSCRIPTEN__
    platform::download_browser_project(report.destination.string().c_str());
#endif
    for (auto* frame : {&views_.workspace_frame, &views_.compare_first_frame, &views_.compare_second_frame})
        frame->metadata_projection_cache.invalidate_asset_paths();
    session_.finish_save(report.destination, {.project_id = stamp.project, .revision = stamp.revision},
                         report.storage);
    remember_recent_file(preferences_, report.destination, notifications_);
    effects_.reconcile_audio_sources();
    auto severity = report.copy_errors.empty() ? notification_severity_t::success
                                               : notification_severity_t::warning;
    if (!report.storage.diagnostics.empty())
        severity = std::max(severity, to_notification_severity(report.storage.diagnostics.front().severity));
    notifications_.post_feedback(severity, notification_source_t::document, report.status_message());
    if (const auto* decision = session_.transition.save_completed(stamp, is_document_dirty(session_.history)))
        finish_transition(*decision);
}

// Opening

void project_lifecycle_t::request_open(open_project_t intent) {
    if (auto retry = session_.transition.retry(intent, open_identity()))
        finish_transition(std::move(*retry));
    else
        request_transition(std::move(intent), true);
}

void project_lifecycle_t::open(open_project_t intent, project_open_identity_t origin) {
    if (intent.encoding != text_encoding_t::unknown && !is_bms_encoding_offered(intent.encoding)) {
        notifications_.post(notification_severity_t::warning, notification_source_t::import_,
                            "Choose a supported BMS text encoding.");
        return;
    }
    const auto encoding = intent.encoding == text_encoding_t::unknown
        ? std::optional<text_encoding_t>{} : std::optional{intent.encoding};
    const auto started = jobs_.project_open_runtime.start(intent.path, encoding, origin, project_open_runtime_t::open,
        intent.lane_profile_id.empty() ? std::nullopt : std::optional{intent.lane_profile_id});
    if (!started) {
        notifications_.post(notification_severity_t::warning, notification_source_t::import_,
                            started.error().message);
        return;
    }
    session_.transition.open_started(std::move(intent), origin);
}

void project_lifecycle_t::poll_open() {
    auto completion = jobs_.project_open_runtime.poll();
    if (!completion) return;
    const bool succeeded = completion->has_value();
    const auto& captured = succeeded ? (**completion).identity : completion->error().identity;
    const auto* opened = succeeded ? (**completion).payload->get() : nullptr;
    if (!session_.transition.complete_open(captured, open_identity(), opened)) {
        if (succeeded)
            notifications_.post(notification_severity_t::warning, notification_source_t::import_,
                                "Opening discarded because the current project changed.");
        return;
    }
    if (!succeeded) {
        const auto& error = completion->error();
        notifications_.post(error.cause.code == failure_code_t::cancelled
                                ? notification_severity_t::info : notification_severity_t::error,
                            notification_source_t::import_, error.cause.message);
        return;
    }
    auto& value = **completion;
    // Transfer the worker's detached document without copying it.
    finish_open(std::move(**value.payload));
}

void project_lifecycle_t::finish_open(project_open_result_t opened) {
    if (opened.is_success()) {
        publish_opened(std::move(opened));
        return;
    }
    // The import dialog asks for what is missing; nothing has failed yet.
    if (opened.needs_encoding_choice || opened.needs_profile_choice) return;
    notifications_.post(notification_severity_t::error, notification_source_t::import_, opened.error);
}

// UI-thread publication boundary: only current, uncancelled jobs reach here.
void project_lifecycle_t::publish_opened(project_open_result_t opened) {
    auto identity = opened.session_identity();
    if (!opened.native_project)
        opened.document->id = create_session_project_id();
    if (!replace(std::move(*opened.document), std::move(identity), std::move(opened.recovery_scan)))
        return;
    remember_recent_file(preferences_, opened.source_path, notifications_);
    const auto filename = opened.source_path.filename().string();
    if (opened.native_project)
        notifications_.post(notification_severity_t::success, notification_source_t::document,
                            "Project opened: " + filename);
    else
        notifications_.post(notification_severity_t::success, notification_source_t::import_,
                            "Chart imported from " + filename + ". Save it as a project.");
    if (!opened.warnings.empty())
        notifications_.post(project_import_warning(opened.warnings));
}

// Creating

void project_lifecycle_t::create_project(const new_project_t& request) {
    const auto* layout = find_new_project_layout(request.layout_id);
    if (!layout) {
        notifications_.post(notification_severity_t::warning, notification_source_t::document,
                            "Choose a supported chart layout.");
        return;
    }
    if (!request.audio_path.empty()) {
        create_audio_project(request.audio_path, layout->id);
        return;
    }
    auto document = make_initial_document(create_session_project_id(), layout->id);
    if (!document) {
        notifications_.post(notification_severity_t::error, notification_source_t::document,
                            "Could not create the selected chart layout.");
        return;
    }
    if (!replace(std::move(*document), {.kind = project_session_kind_t::blank})) return;
    begin_authoring_new_project();
    notifications_.post(notification_severity_t::success, notification_source_t::document,
                        "New " + std::string(layout->label) + " project created. Save it to keep your work.");
}

void project_lifecycle_t::create_audio_project(const std::filesystem::path& audio_path, std::string_view layout_id) {
    const auto audio = inspect_audio_for_project(audio_path);
    if (!audio.is_success()) {
        notifications_.post(notification_severity_t::error, notification_source_t::import_, audio.error);
        session_.transition.audio_drop_path().clear();
        return;
    }
    auto document = make_audio_project_document(create_session_project_id(), audio.source_path, audio.title,
                                                audio.artist, layout_id, audio.stream);
    if (!document) {
        notifications_.post(notification_severity_t::error, notification_source_t::import_,
                            "Could not create the selected audio chart layout.");
        return;
    }
    if (!replace(std::move(*document),
                 {.kind = project_session_kind_t::loaded, .asset_base = audio.source_path.parent_path()}))
        return;
    begin_authoring_new_project();
    const auto selected = apply_workspace_action(
        session_.workspace, session_.history.document,
        workspace_select_asset_action_t{.asset = session_.history.document.audio_assets.front().id,
                                        .slot = workspace_asset_slot_t::audio});
    if (selected.value && selected.diagnostics.empty())
        notifications_.post(notification_severity_t::success, notification_source_t::import_,
                            "Audio imported as a new " +
                                std::string(find_new_project_layout(layout_id)->label) + " project.");
    else
        notifications_.post(notification_severity_t::warning, notification_source_t::import_,
                            "Audio project created; select the music asset to preview it.");
}

void project_lifecycle_t::begin_authoring_new_project() {
    const auto& document = session_.history.document;
    const auto snap = document.settings.snap_for(commands_.preferences.editor_preferences.default_snap).value;
    for (const auto* chart : document.read_charts())
        remember_snap_denominator(commands_, chart->id, snap);
    session_.workspace.active_tab = workspace_tab_t::compose;
}

// Replacing

auto project_lifecycle_t::replace(song_document_t document, project_identity_t identity,
                                  native_project_recovery_scan_outcome_t scan) -> bool {
    if (identity.is_loaded() && !identity.has_native_path())
        preferences_.preferences.default_lane_keys.apply_to(document);
    switch (session_.replace(std::move(document), std::move(identity), views_.project_chart_runtime,
                             std::move(scan))) {
    case project_session_t::replace_result_t::installed:
        refresh_replaced_project();
        return true;
    case project_session_t::replace_result_t::binding_failed:
        notifications_.post(notification_severity_t::error, notification_source_t::document,
                            "The selected document could not be bound to a workspace.");
        return false;
    case project_session_t::replace_result_t::autosave_busy:
        notifications_.post(notification_severity_t::warning, notification_source_t::document,
                            "Wait for the current autosave to finish before changing projects.");
        return false;
    }
    return false;
}

void project_lifecycle_t::refresh_replaced_project() {
    jobs_.project_open_runtime.cancel();
    session_.bind_journal(recovery_directory_);
    worm_ui_frontend_begin_project_session();
    views_.begin_project_session();
    reset_application_project_edit_state(commands_);
    effects_.reconcile_audio_sources();
}

} // namespace wormedit::sys
