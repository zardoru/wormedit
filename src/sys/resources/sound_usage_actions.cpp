#include "sys/app/application_edit_inputs.h"
#include "sys/project/workspace_navigation.h"
#include "ui/frontend/metadata_audio.h"
#include "ui/frontend/request_stamp.h"
#include "ui/frontend/sound_requests.h"
#include "sys/request_stamp_check.h"
#include "sys/resources/sound_usage_actions.h"

#include <wormedit/core/chart_editor.h>
#include <wormedit/core/interaction_dispatch.h>

#include <algorithm>
#include <utility>

namespace wormedit::sys {
namespace {

auto row_matches(const wormedit::ui::sound_usage_locate_request_t& usage, const sound_usage_row_t& row) -> bool {
    const auto& position = row.position;
    return usage.chart_id.value == row.chart.value &&
           usage.kind == row.kind &&
           usage.scope == row.scope &&
           usage.object_id.value == row.object.value &&
           usage.channel_id.value == row.channel.value &&
           usage.clip_id.value == row.clip.value &&
           usage.referenced_resource_id.value == row.referenced_resource.value &&
           usage.referenced_asset_id.value == row.referenced_asset.value &&
           usage.position_valid == position.has_value() &&
           usage.measure_id.value == (position ? position->measure.value : 0) &&
           usage.row == (position ? position->row : 0);
}

auto rejection(std::string message) -> sound_usage_action_result_t {
    return {.accepted = false, .message = std::move(message)};
}

} // namespace

auto dispatch_sound_usage_action(const wormedit::ui::request_stamp_t& stamp,
                                 const wormedit::ui::sound_usage_locate_request_t& usage_request,
                                 const wormedit::ui::sound_usage_request_t& request,
                                 document_history_t& history, workspace_controller_t& workspace,
                                 std::optional<editor_interaction_state_t>& interaction)
    -> sound_usage_action_result_t {
    if (workspace.active_tab != workspace_tab_t::audio_slices || !request.find_uses_open ||
        request.selected_project_id != history.document.id ||
        request.selected_resource_id != usage_request.resource_id ||
        !request_stamp_document_current(stamp, history.document))
        return rejection("Sound usage results changed; refresh Find uses.");

    const auto usage =
        sound_usage_view_t::from(history.document, usage_request.resource_id);
    if (!usage.valid || usage.asset.value != usage_request.asset_id.value)
        return rejection("The selected sound is no longer available.");
    const auto found =
        std::ranges::find_if(usage.rows, [&](const auto& row) { return row_matches(usage_request, row); });
    if (found == usage.rows.end())
        return rejection("The sound usage is no longer available.");

    if (!found->position) {
        auto next_workspace = workspace;
        if (!apply_workspace_action(next_workspace, history.document,
                                    workspace_select_chart_action_t{found->chart})
                 .is_accepted(diagnostic_acceptance_policy_t::require_empty))
            return rejection("The sound usage chart cannot be opened.");
        if (!apply_workspace_action(
                next_workspace, history.document,
                workspace_select_asset_action_t{.asset = usage.asset,
                                                .slot = wormedit::workspace_asset_slot_t::audio_slices})
                 .is_accepted(diagnostic_acceptance_policy_t::require_empty))
            return rejection("The sound source is no longer available.");
        workspace = std::move(next_workspace);
        return {.accepted = true,
                .message = "Sound channel source selected.",
                .source_selection =
                    sound_usage_source_selection_t{usage.song.value, usage.resource.value,
                                                   found->channel.value, found->clip.value}};
    }

    auto navigation = workspace_navigation_t::from(history, workspace, interaction,
                                                   found->chart, *found->position);
    if (!navigation) return rejection("The sound usage cannot be opened in Compose.");
    std::move(*navigation).apply(workspace, interaction);
    return {.accepted = true, .message = "Moved to sound usage."};
}

void dispatch_sound_usage_jump(const ui::request_stamp_t& stamp,
    const ui::sound_usage_locate_request_t& usage, const ui::sound_usage_request_t& request,
    const document_edit_inputs_t& document, std::optional<editor_interaction_state_t>& interaction,
    void (*select_source)(std::uint64_t project, std::uint64_t resource, std::uint64_t channel, std::uint64_t clip)) {
    const auto result = dispatch_sound_usage_action(stamp, usage, request, document.history,
                                                    document.workspace, interaction);
    if (result.source_selection) {
        const auto& source = *result.source_selection;
        select_source(source.project_id, source.resource_id, source.channel_id, source.clip_id);
    }
    document.notifications.post_feedback(
        result.accepted ? notification_severity_t::hint : notification_severity_t::warning,
        notification_source_t::input, result.message);
}

} // namespace wormedit::sys
