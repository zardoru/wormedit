#include "sys/project/workspace_selection_actions.h"

#include "ui/frontend/session_requests.h"

#include <wormedit/core/notifications.h>
#include <wormedit/core/workspace.h>

#include <algorithm>

namespace wormedit::sys {
namespace {

void post_workspace_selection_feedback(const notification_sink_t& notifications,
    const dispatch_outcome_t& result, std::string_view accepted, std::string_view rejected) {
    if (result.is_accepted(diagnostic_acceptance_policy_t::require_empty)) {
        notifications.post_feedback(notification_severity_t::hint, notification_source_t::input, accepted);
    } else if (!result.diagnostics.empty()) {
        const auto& diagnostic = result.diagnostics.front();
        notifications.post_feedback(to_notification_severity(diagnostic.severity),
                                    notification_source_t::input, diagnostic.message);
    } else {
        notifications.post_feedback(notification_severity_t::warning, notification_source_t::input, rejected);
    }
}

void dispatch_comparison_selection(chart_id_t selected, const song_document_t& document,
    workspace_controller_t& workspace, const notification_sink_t& notifications) {
    const auto first = workspace.selected_chart.value_or(selected);
    auto second = selected;
    if (first == second) {
        const auto other = std::ranges::find_if(document.charts,
            [first](const chart_document_t& chart) { return chart.id != first; });
        if (other == document.charts.end()) {
            notifications.post_feedback(notification_severity_t::hint, notification_source_t::input,
                                        "Add another difficulty to compare.");
            return;
        }
        second = other->id;
    }
    const auto applied = apply_workspace_action(
        workspace, document, workspace_set_comparison_charts_action_t{{first, second}});
    post_workspace_selection_feedback(notifications, applied,
        "Comparison difficulty selected.", "Comparison selection rejected.");
}

} // namespace

auto dispatch_sound_resource_selection(WormUiWorkspaceActionKind kind,
    const ui::asset_selection_request_t& selection, const song_document_t& document,
    workspace_controller_t& workspace, const notification_sink_t& notifications) -> bool {
    if (kind != WORM_UI_WORKSPACE_ACTION_SELECT_SOUND_RESOURCE &&
        kind != WORM_UI_WORKSPACE_ACTION_SELECT_AUDIO_ASSET) return false;
    auto asset = selection.audio_asset_id;
    if (selection.audio_resource_id.value != 0) {
        const auto resource = std::ranges::find(document.resources,
            selection.audio_resource_id, &resource_entry_t::id);
        if (resource == document.resources.end() ||
            (kind == WORM_UI_WORKSPACE_ACTION_SELECT_AUDIO_ASSET && resource->asset != asset)) {
            notifications.post_feedback(notification_severity_t::warning, notification_source_t::input,
                                        "The selected sound changed; select it again.");
            return true;
        }
        asset = resource->asset;
    } else if (kind == WORM_UI_WORKSPACE_ACTION_SELECT_SOUND_RESOURCE) {
        notifications.post_feedback(notification_severity_t::warning, notification_source_t::input,
                                    "No sound resource was selected.");
        return true;
    }
    if (!asset) {
        notifications.post_feedback(notification_severity_t::warning, notification_source_t::input,
                                    "Sound resource selected; no audio asset is available.");
        return true;
    }
    const auto applied = apply_workspace_action(workspace, document,
        workspace_select_asset_action_t{.asset = asset, .slot = workspace_asset_slot_t::audio_slices});
    post_workspace_selection_feedback(notifications, applied,
        "Audio asset selected; waveform analysis scheduled.", "Audio asset selection rejected.");
    return true;
}

auto dispatch_workspace_selection_action(WormUiWorkspaceActionKind kind,
    const ui::asset_selection_request_t& selection, workspace_tab_t tab, chart_id_t comparison_chart,
    const song_document_t& document, workspace_controller_t& workspace,
    const notification_sink_t& notifications) -> bool {
    if (dispatch_sound_resource_selection(kind, selection, document, workspace, notifications)) return true;
    switch (kind) {
    case WORM_UI_WORKSPACE_ACTION_SELECT_VISUAL_ASSET: {
        const auto applied = apply_workspace_action(workspace, document,
            workspace_select_asset_action_t{.asset = selection.visual_asset_id,
                                            .slot = workspace_asset_slot_t::visual});
        post_workspace_selection_feedback(notifications, applied,
            "Image asset selected.", "Image asset selection rejected.");
        return true;
    }
    case WORM_UI_WORKSPACE_ACTION_SWITCH_TAB: {
        const auto applied = apply_workspace_action(workspace, document, workspace_switch_tab_action_t{tab});
        post_workspace_selection_feedback(notifications, applied,
            "Workspace tab changed", "Workspace action rejected");
        return true;
    }
    case WORM_UI_WORKSPACE_ACTION_COMPARE_SELECT_CHART:
        dispatch_comparison_selection(comparison_chart, document, workspace, notifications);
        return true;
    default:
        return false;
    }
}

} // namespace wormedit::sys
