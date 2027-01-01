#include "sys/audio/audio_offset_actions.h"

#include "sys/app/application_command_state.h"
#include "sys/app/application_edit_inputs.h"
#include "sys/compose/actions/compose_action_outcome.h"
#include "sys/compose/views/compose_view.h"
#include "sys/request_stamp_check.h"
#include "ui/frontend/session_requests.h"

#include <string_view>
#include <utility>

namespace wormedit::sys {
namespace {

void post_audio_offset_diagnostic(const notification_sink_t& notifications, const diagnostic_list_t& diagnostics,
                                  std::string_view fallback, notification_severity_t severity) {
    if (diagnostics.empty())
        notifications.post_feedback(severity, notification_source_t::edit, fallback);
    else
        notifications.post_feedback(to_notification_severity(diagnostics.front().severity),
                                    notification_source_t::edit, diagnostics.front().message);
}

void clear_audio_offset_drag(std::optional<audio_offset_gesture_t>& gesture, const notification_sink_t& notifications,
                             std::string_view message, notification_severity_t severity = notification_severity_t::warning) {
    gesture.reset();
    notifications.post_feedback(severity, notification_source_t::edit, message);
}

void finish_audio_offset_edit(const document_edit_inputs_t& document, const document_command_result_t& committed,
                              std::string_view message, compose_rebind_failure_policy_t rebind_failure_policy) {
    if (!committed.applied) {
        post_audio_offset_diagnostic(document.notifications, committed.diagnostics,
                                     "Audio offset was unchanged.", notification_severity_t::info);
        return;
    }
    auto outcome = compose_action_outcome_t::from(std::string{message}, notification_severity_t::success,
                                                  notification_source_t::edit, true);
    outcome.rebind_failure = "Audio offset changed, but workspace rebinding failed.";
    outcome.rebind_failure_policy = rebind_failure_policy;
    outcome.rebind_feedback_policy = compose_rebind_feedback_policy_t::action_only;
    (void)finish_compose_action(document, document.notifications, std::move(outcome));
}

void begin_audio_offset_drag(const ui::audio_offset_drag_request_t& action, const document_edit_inputs_t& document,
                             std::optional<audio_offset_gesture_t>& gesture, bool timing_locked) {
    auto begun = audio_offset_drag_t::propose(document.history.document, *document.workspace.selected_chart,
                                             action.sample_rate, timing_locked);
    if (begun.ok() && begun.value) {
        gesture = audio_offset_gesture_t{std::move(*begun.value), document.workspace.active_tab};
        document.notifications.post_feedback(notification_severity_t::hint, notification_source_t::edit,
                                             "Dragging waveform offset; release to apply.");
        return;
    }
    gesture.reset();
    post_audio_offset_diagnostic(document.notifications, begun.diagnostics,
                                 "Audio offset drag could not start.", notification_severity_t::warning);
}

void continue_audio_offset_drag(const ui::audio_offset_drag_request_t& action, const document_edit_inputs_t& document,
                                std::optional<audio_offset_gesture_t>& gesture, bool timing_locked) {
    auto& history = document.history;
    const auto& workspace = document.workspace;
    auto& notifications = document.notifications;
    if (!gesture || gesture->tab != workspace.active_tab ||
        !gesture->proposal.stamp.is_current(*workspace.selected_chart, action.document_revision) ||
        gesture->proposal.payload.sample_rate != action.sample_rate) {
        return clear_audio_offset_drag(gesture, notifications, "Audio offset drag has no matching captured transaction.");
    }
    auto updated = gesture->proposal.revise(history.document, {.is_timing_locked = timing_locked}, action.delta_frames);
    if (!updated.ok() || !updated.value) {
        gesture.reset();
        return post_audio_offset_diagnostic(notifications, updated.diagnostics,
                                            "Audio offset preview was rejected.", notification_severity_t::warning);
    }
    gesture->proposal = std::move(*updated.value);
    if (action.action == WORM_UI_AUDIO_OFFSET_DRAG_UPDATE)
        return notifications.post_feedback(notification_severity_t::hint, notification_source_t::edit,
                                            "Previewing exact waveform offset.");
    if (action.action != WORM_UI_AUDIO_OFFSET_DRAG_COMMIT)
        return clear_audio_offset_drag(gesture, notifications, "Invalid audio offset drag action.");

    const auto committed = apply_proposal(history, gesture->proposal, timing_locked);
    gesture.reset();
    finish_audio_offset_edit(document, committed, "Audio offset updated from waveform drag.",
                             compose_rebind_failure_policy_t::diagnostic_or_message);
}

void nudge_audio_offset_drag(const ui::audio_offset_drag_request_t& action, const document_edit_inputs_t& document,
                             const std::optional<audio_offset_gesture_t>& gesture, bool timing_locked) {
    auto& notifications = document.notifications;
    if (gesture)
        return notifications.post_feedback(notification_severity_t::warning, notification_source_t::edit,
                                            "Finish or cancel the active audio offset drag before nudging.");

    auto& history = document.history;
    const auto begun = audio_offset_drag_t::propose(history.document, *document.workspace.selected_chart,
                                                   action.sample_rate, timing_locked);
    if (!begun.ok() || !begun.value)
        return post_audio_offset_diagnostic(notifications, begun.diagnostics,
                                            "Audio offset nudge could not start.", notification_severity_t::warning);

    const auto updated = begun.value->revise(history.document, {.is_timing_locked = timing_locked}, action.delta_frames);
    if (!updated.ok() || !updated.value)
        return post_audio_offset_diagnostic(notifications, updated.diagnostics,
                                            "Audio offset nudge was rejected.", notification_severity_t::warning);

    const auto committed = apply_proposal(history, *updated.value, timing_locked);
    finish_audio_offset_edit(document, committed, "Audio offset nudged by an exact frame count.",
                             compose_rebind_failure_policy_t::message_only);
}

} // namespace

auto audio_offset_gesture_t::is_current(const song_document_t& document, std::optional<chart_id_t> chart,
                                        workspace_tab_t active_tab) const -> bool {
    return chart && tab == active_tab &&
           proposal.stamp.is_current(document, *chart, document_identity_policy_t::revision_only);
}

auto validate_audio_offset_drag_binding(const ui::audio_offset_drag_request_t& drag,
    const song_document_t& document, const workspace_controller_t& workspace,
    std::optional<std::uint32_t> selected_sample_rate) -> std::optional<std::string> {
    const auto supported_tab = workspace.active_tab == workspace_tab_t::audio_slices ||
                               workspace.active_tab == workspace_tab_t::metadata ||
                               workspace.active_tab == workspace_tab_t::compose;
    const auto inspects_other_sound = workspace.active_tab == workspace_tab_t::audio_slices &&
                                      workspace.audio_slices_asset != workspace.transport.audio_asset;
    if (!supported_tab || inspects_other_sound || !workspace.selected_chart || !selected_sample_rate ||
        *selected_sample_rate != drag.sample_rate)
        return "Audio offset drag expired after its chart or waveform changed.";
    const chart_stamp_t stamp{
        .document = {.project = document.id, .revision = drag.document_revision},
        .chart = drag.chart_id};
    if (!stamp.is_current(document, *workspace.selected_chart))
        return stale_action_message("Audio offset drag");
    return std::nullopt;
}

void dispatch_audio_offset_drag_action(const ui::audio_offset_drag_request_t& action,
    const document_edit_inputs_t& document, std::optional<audio_offset_gesture_t>& gesture,
    bool timing_locked, std::optional<std::uint32_t> selected_sample_rate) {
    if (action.action == WORM_UI_AUDIO_OFFSET_DRAG_CANCEL) {
        if (!gesture) return;
        return clear_audio_offset_drag(gesture, document.notifications, "Audio offset drag cancelled.",
                                       notification_severity_t::hint);
    }
    if (auto failure = validate_audio_offset_drag_binding(action, document.history.document, document.workspace,
                                                          selected_sample_rate))
        return clear_audio_offset_drag(gesture, document.notifications, *failure);
    if (action.action == WORM_UI_AUDIO_OFFSET_NUDGE)
        return nudge_audio_offset_drag(action, document, gesture, timing_locked);
    if (action.action == WORM_UI_AUDIO_OFFSET_DRAG_BEGIN)
        return begin_audio_offset_drag(action, document, gesture, timing_locked);
    continue_audio_offset_drag(action, document, gesture, timing_locked);
}

void drop_stale_audio_offset_gesture(std::optional<audio_offset_gesture_t>& gesture, const song_document_t& document,
                                    const workspace_controller_t& workspace, bool timing_locked) {
    if (gesture && (!gesture->is_current(document, workspace.selected_chart, workspace.active_tab) || timing_locked))
        gesture.reset();
}

auto toggle_compose_audio_offset_lock(const ui::request_stamp_t& request, const document_history_t& history,
    const workspace_controller_t& workspace, application_command_state_t& application, compose_scene_cache_t& cache,
    std::optional<audio_offset_gesture_t>& gesture) -> std::string {
    if (workspace.active_tab != workspace_tab_t::compose || !workspace.selected_chart)
        return "Audio offset lock ignored because the chart or document revision changed.";
    if (!request_stamp_current(request, history.document, *workspace.selected_chart))
        return stale_action_message("Audio offset lock");
    auto& locked = application.project.timing_recipe.audio_offset_locked;
    locked = !locked;
    if (locked) {
        gesture.reset();
        cache.timing.offset_fit_drag.reset();
        cache.timing.proposed_offset_timing_index = {};
    }
    return locked ? "Audio offset locked." : "Audio offset unlocked.";
}

void dispatch_audio_offset_lock_feedback(const ui::request_stamp_t& request, const document_edit_inputs_t& document,
    application_command_state_t& commands, compose_scene_cache_t& cache, std::optional<audio_offset_gesture_t>& gesture) {
    const auto was_locked = commands.project.timing_recipe.audio_offset_locked;
    const auto feedback = toggle_compose_audio_offset_lock(request, document.history, document.workspace,
                                                          commands, cache, gesture);
    document.notifications.post(was_locked != commands.project.timing_recipe.audio_offset_locked
                                    ? notification_severity_t::success : notification_severity_t::warning,
                                notification_source_t::edit, feedback);
}

} // namespace wormedit::sys
