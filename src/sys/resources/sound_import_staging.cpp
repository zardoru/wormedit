#include "sys/resources/sound_import_staging.h"
#include "sys/app/application_edit_inputs.h"
#include "sys/compose/actions/compose_bga_actions.h"
#include "sys/compose/actions/compose_sound_actions.h"
#include "sys/project/workspace_selection_actions.h"
#include "sys/request_stamp_check.h"
#include "ui/frontend/compose.h"
#include "ui/frontend/compose_window.h"
#include "ui/frontend/runtime.h"
#include "ui/frontend/sound_requests.h"
#include <algorithm>

namespace wormedit::sys {
namespace {

auto stage_automatic_sound_import(const song_document_t& document, chart_id_t chart,
                                  std::span<const std::string> paths, wormedit::ui::sound_import_kind_t fixed_kind = wormedit::ui::sound_import_kind_t::generic)
    -> compose_action_outcome_t {
    const auto* target = document.read_chart(chart);
    if (!target) return compose_action_outcome_t::blocked(
        "Select a difficulty before adding sounds.", notification_source_t::import_);
    auto prepared = prepare_keysound_import(document, chart, paths, fixed_kind);
    if (prepared.entries.empty()) return compose_action_outcome_t::from(prepared.message,
        prepared.skipped_unreadable ? notification_severity_t::warning : notification_severity_t::info,
        notification_source_t::import_);
    std::vector<wormedit::ui::sound_import_item_t> items;
    std::vector<std::string> source_paths;
    source_paths.reserve(prepared.entries.size());
    for (const auto& entry : prepared.entries)
        source_paths.push_back(entry.asset.source_path.generic_string());
    for (std::size_t index = 0; index < prepared.entries.size(); ++index) {
        const auto& entry = prepared.entries[index];
        items.push_back({source_paths[index].c_str(), entry.asset.name.c_str(),
                         entry.kind, fixed_kind != wormedit::ui::sound_import_kind_t::generic});
    }
    std::vector<wormedit::ui::sound_import_group_t> groups;
    for (const auto& group : document.sound_groups)
        groups.push_back({group.name.c_str(), group.id, {}});
    const bool has_bgm = !target->sound_channels.empty() ||
        std::ranges::any_of(target->measures, [](const measure_chunk_t& measure) {
            return !measure.bgm_events.empty();
        });
    const auto staged = worm_ui_frontend_stage_sound_import(document.id.value, chart.value,
        document.revision, items.data(), items.size(), groups.data(), groups.size(), has_bgm,
        prepared.message.c_str());
    return compose_action_outcome_t::from(staged ? "Review the sounds before importing."
        : "The sound import could not be staged.",
        staged ? notification_severity_t::hint : notification_severity_t::warning,
        notification_source_t::import_, false, staged);
}

auto stage_dropped_sound_slots(const song_document_t& document, chart_id_t chart,
                               std::uint16_t first_slot, std::span<const std::string> paths,
                               const chart_document_t* selected_chart)
    -> compose_action_outcome_t {
    if (paths.size() != 1) return stage_sound_slot_batch(document, chart, first_slot, paths, selected_chart);
    const auto prepared = prepare_sound_slot_batch(document, chart, first_slot, paths, selected_chart);
    if (!prepared.reason.empty() || prepared.items.size() != 1)
        return stage_sound_slot_batch(document, chart, first_slot, paths, selected_chart);
    const auto& item = prepared.items.front();
    const auto staged = worm_ui_frontend_stage_sound_slot_file_at(document.id.value,
        chart.value, document.revision, first_slot, item.occupied_resource_id, item.path.c_str());
    return compose_action_outcome_t::from(staged ? "Sound staged for the selected WAV slot."
        : "The WAV slots target is no longer active.",
        staged ? notification_severity_t::hint : notification_severity_t::warning,
        notification_source_t::import_, false, staged);
}

auto is_drop_target_current(const sound_drop_origin_t& origin, const document_edit_inputs_t& document,
                            bool slots_mode) -> bool {
    const auto& song = document.history.document;
    const auto& workspace = document.workspace;
    return workspace.selected_chart && origin.project_id == song.id.value &&
        origin.chart_id == workspace.selected_chart->value && origin.revision == song.revision &&
        origin.tab == workspace.active_tab &&
        (origin.target == resource_drop_target_t::bga || origin.slots_mode == slots_mode);
}

auto dispatch_reviewed_sound_slot_batch(const ui::compose_window_t& action,
    const document_edit_inputs_t& document, bool pending_gesture) -> bool {
    const bool request = action.compose.kind == WORM_UI_COMPOSE_ACTION_STAGE_SOUND_SLOT_BATCH;
    const bool confirm = action.compose.kind == WORM_UI_COMPOSE_ACTION_CONFIRM_SOUND_SLOT_BATCH;
    if (!request && !confirm) return false;
    ui::keysound_dock_request_t dock{};
    worm_ui_frontend_keysound_dock_request(&dock);
    auto& history = document.history;
    auto& workspace = document.workspace;
    const auto& notifications = document.notifications;
    if (confirm) {
        const auto before = history.document.revision;
        const auto feedback = confirm_reviewed_sound_import(action, history, workspace, notifications,
                                                            dock.slots_mode, pending_gesture);
        worm_ui_frontend_sound_slot_batch_result(history.document.revision != before, feedback.c_str());
        return true;
    }
    if (!dock.slots_mode || !workspace.selected_chart || workspace.active_tab != workspace_tab_t::compose ||
        !request_stamp_current(action.stamp, history.document, *workspace.selected_chart)) {
        notifications.post(notification_severity_t::warning, notification_source_t::import_,
                           "The WAV slots target changed. Choose the files again.");
        return true;
    }
    const auto chart = *workspace.selected_chart;
    (void)finish_compose_action(notifications,
        stage_sound_slot_batch(history.document, chart, action.compose.resource.sound_slot,
                               action.compose.resource.import_paths, history.read_chart(chart)));
    return true;
}

auto dispatch_reviewed_sound_import(const ui::compose_window_t& action,
    const document_edit_inputs_t& document, bool pending_gesture) -> bool {
    auto& history = document.history;
    auto& workspace = document.workspace;
    const auto& notifications = document.notifications;
    if (action.compose.kind == WORM_UI_COMPOSE_ACTION_CONFIRM_SOUND_IMPORT) {
        const auto before = history.document.revision;
        const auto feedback = confirm_reviewed_sound_import(action, history, workspace, notifications,
                                                            false, pending_gesture);
        worm_ui_frontend_sound_import_result(history.document.revision != before, feedback.c_str());
        return true;
    }
    if (action.compose.kind != WORM_UI_COMPOSE_ACTION_IMPORT_SOUND_FILES) return false;
    if (!workspace.selected_chart ||
        !request_stamp_current(action.stamp, history.document, *workspace.selected_chart)) {
        notifications.post(notification_severity_t::warning, notification_source_t::import_,
                           "The import target changed. Cancel and choose the files again.");
        return true;
    }
    std::vector<std::string> paths;
    for (const auto& path : action.compose.resource.import_paths)
        if (!path.empty()) paths.emplace_back(path);
    (void)finish_compose_action(notifications,
        stage_sound_import(history.document, workspace, paths, action.sound_import.kind,
                           history.read_chart(*workspace.selected_chart)));
    return true;
}

auto dispatch_audio_sound_audition(const ui::compose_window_t& action, WormUiWorkspaceActionKind kind,
    const ui::asset_selection_request_t& selection, const document_edit_inputs_t& document,
    application_command_state_t& application) -> bool {
    auto& history = document.history;
    auto& workspace = document.workspace;
    const auto& notifications = document.notifications;
    if (workspace.active_tab != workspace_tab_t::audio_slices ||
        action.compose.kind != WORM_UI_COMPOSE_ACTION_AUDITION_SOUND) return false;
    if (!workspace.selected_chart ||
        !request_stamp_current(action.stamp, history.document, *workspace.selected_chart)) {
        notifications.post(notification_severity_t::warning, notification_source_t::input,
                           "Sound audition ignored because its target changed.");
        return true;
    }
    (void)dispatch_sound_resource_selection(kind, selection, history.document, workspace, notifications);
    (void)dispatch_compose_sound_action(action, history, workspace, *workspace.selected_chart,
                                        application, notifications);
    return true;
}

} // namespace

auto stage_sound_slot_batch(const song_document_t& document, chart_id_t chart,
                            std::uint16_t first_slot, std::span<const std::string> paths,
                               const chart_document_t* selected_chart)
    -> compose_action_outcome_t {
    const auto prepared = prepare_sound_slot_batch(document, chart, first_slot, paths, selected_chart);
    if (prepared.items.empty() && !prepared.reason.empty())
        return compose_action_outcome_t::blocked(prepared.reason, notification_source_t::import_);
    std::vector<wormedit::ui::sound_slot_import_item_t> items;
    items.reserve(prepared.items.size());
    for (const auto& item : prepared.items)
        items.push_back({item.path.c_str(), item.name.c_str(), resource_id_t{item.occupied_resource_id},
                         item.occupied_name.c_str(), item.ambiguous});
    const auto staged = worm_ui_frontend_stage_sound_slot_batch(document.id.value,
        chart.value, document.revision, first_slot, items.data(), items.size(),
        prepared.reason.c_str());
    return compose_action_outcome_t::from(staged ? "Review the WAV slot assignments before importing."
        : "The WAV slots target is no longer active.",
        staged ? notification_severity_t::hint : notification_severity_t::warning,
        notification_source_t::import_, false, staged);
}

auto stage_sound_import(const song_document_t& document, const workspace_controller_t& workspace,
                        std::span<const std::string> paths, wormedit::ui::sound_import_kind_t fixed_kind,
                        const chart_document_t* selected_chart)
    -> compose_action_outcome_t {
    if (!workspace.selected_chart) return compose_action_outcome_t::blocked(
        "Select a difficulty before adding sounds.", notification_source_t::import_);
    wormedit::ui::keysound_dock_request_t dock{};
    worm_ui_frontend_keysound_dock_request(&dock);
    if (workspace.active_tab == workspace_tab_t::compose && dock.slots_mode && dock.selected_slot_explicit)
        return stage_sound_slot_batch(document, *workspace.selected_chart, dock.selected_slot, paths, selected_chart);
    return stage_automatic_sound_import(document, *workspace.selected_chart, paths, fixed_kind);
}

auto stage_dropped_sound_import(const song_document_t& document, const sound_drop_batch_t& batch,
                                const chart_document_t* selected_chart)
    -> compose_action_outcome_t {
    const auto& origin = batch.origin;
    const auto chart = chart_id_t{origin.chart_id};
    if (origin.slots_mode && origin.slot_explicit)
        return stage_dropped_sound_slots(document, chart, origin.first_slot, batch.paths, selected_chart);
    return stage_automatic_sound_import(document, chart, batch.paths);
}

auto dispatch_reviewed_sound_edit(const ui::compose_window_t& action,
    WormUiWorkspaceActionKind kind, const ui::asset_selection_request_t& selection,
    const document_edit_inputs_t& document, const compose_editor_inputs_t& editor) -> bool {
    const bool pending_gesture = editor.retained && editor.retained->is_pending();
    return dispatch_audio_sound_audition(action, kind, selection, document, editor.commands) ||
        dispatch_sound_properties_action(action, document.history, document.workspace, document.notifications) ||
        dispatch_reviewed_sound_slot_batch(action, document, pending_gesture) ||
        dispatch_reviewed_sound_import(action, document, pending_gesture);
}

void import_dropped_resources(bool session_loaded, const document_edit_inputs_t& document,
                              std::vector<sound_drop_batch_t>& batches) {
    if (batches.empty()) return;
    ui::keysound_dock_request_t dock{};
    worm_ui_frontend_keysound_dock_request(&dock);
    auto& history = document.history;
    auto& workspace = document.workspace;
    const auto& notifications = document.notifications;
    for (const auto& batch : batches) {
        if (!batch.is_success()) {
            notifications.post(notification_severity_t::warning, notification_source_t::import_, batch.reason);
            continue;
        }
        const bool slots_mode = workspace.active_tab == workspace_tab_t::compose && dock.slots_mode;
        if (!session_loaded || !is_drop_target_current(batch.origin, document, slots_mode)) {
            notifications.post(notification_severity_t::warning, notification_source_t::import_,
                               "The resource drop target changed; drop the files again.");
            continue;
        }
        if (batch.origin.target == resource_drop_target_t::bga) {
            (void)import_bga_files(history, workspace, *workspace.selected_chart, batch.paths, notifications);
        } else {
            (void)finish_compose_action(notifications,
                stage_dropped_sound_import(history.document, batch, history.read_chart(*workspace.selected_chart)));
        }
    }
    batches.clear();
}

} // namespace wormedit::sys
