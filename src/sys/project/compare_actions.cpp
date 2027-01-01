#include "sys/project/compare_actions.h"

#include "ui/frontend/session_requests.h"

#include <wormedit/core/chart_editor.h>
#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/core/notifications.h>
#include <wormedit/core/rational.h>
#include <wormedit/core/timing.h>
#include <wormedit/core/workspace.h>

namespace wormedit::sys {
namespace {

auto compare_jump_interaction(const document_history_t& history, const chart_document_t& chart,
    local_position_t position, const std::optional<editor_interaction_state_t>& previous)
    -> std::optional<editor_interaction_state_t> {
    if (previous && previous->chart == chart.id) return previous;
    const auto& measures = history.indices(chart.id)->measures;
    const auto* layout = measures ? layout_at(chart, *measures, position) : nullptr;
    if (!layout || layout->lanes.empty()) return std::nullopt;
    const auto setup = editor_interaction_state_t::from(history, chart.id, layout->lanes.front().id, position,
        previous ? std::span<const std::uint64_t>{previous->supported_snap_denominators}
                 : std::span<const std::uint64_t>{default_snap_denominators},
        previous ? previous->active_snap_denominator : 16,
        previous ? previous->viewport_height_pixels : 1.0);
    return setup.state;
}

auto has_compare_jump_target(const chart_document_t& chart, local_position_t position) -> bool {
    const auto* measure = chart.find_measure(position.measure);
    if (!measure) return false;
    const auto capacity = measure_capacity_t::from(chart.divisions_per_standard_measure, measure->definition);
    return capacity && position.row < capacity->row_capacity;
}

auto open_compare_jump_workspace(workspace_controller_t& workspace, const song_document_t& document,
                                 chart_id_t chart) -> bool {
    auto next = workspace;
    constexpr auto strict = diagnostic_acceptance_policy_t::require_empty;
    if (!apply_workspace_action(next, document, workspace_select_chart_action_t{chart}).is_accepted(strict) ||
        !apply_workspace_action(next, document,
            workspace_switch_tab_action_t{workspace_tab_t::compose}).is_accepted(strict))
        return false;
    workspace = std::move(next);
    return true;
}

} // namespace

void dispatch_compare_diagnostic_jump(const ui::compare_request_t& request,
    document_history_t& history, workspace_controller_t& workspace,
    std::optional<editor_interaction_state_t>& interaction, const notification_sink_t& notifications) {
    constexpr auto source = notification_source_t::input;
    constexpr auto warning = notification_severity_t::warning;
    constexpr auto open_failed = "The validation target cannot be opened in Compose.";
    const auto* chart = history.read_chart(request.diagnostic_chart);
    const local_position_t position{request.diagnostic_measure, request.diagnostic_row};
    if (!chart || !has_compare_jump_target(*chart, position)) {
        notifications.post_feedback(warning, source, "The validation target is no longer available.");
        return;
    }
    auto candidate = compare_jump_interaction(history, *chart, position, interaction);
    if (!candidate) {
        notifications.post_feedback(warning, source, open_failed);
        return;
    }
    const auto jumped = dispatch_editor_action(history, *candidate,
        jump_edit_cursor_action_t{position, history.document.revision});
    if (!jumped.accepted) {
        if (jumped.diagnostics.empty()) {
            notifications.post_feedback(warning, source, "Could not move to validation diagnostic.");
        } else {
            const auto& diagnostic = jumped.diagnostics.front();
            notifications.post_feedback(to_notification_severity(diagnostic.severity), source, diagnostic.message);
        }
        return;
    }
    if (!open_compare_jump_workspace(workspace, history.document, request.diagnostic_chart)) {
        notifications.post_feedback(warning, source, open_failed);
        return;
    }
    interaction = std::move(candidate);
    notifications.post_feedback(notification_severity_t::hint, source, "Moved to validation diagnostic.");
}

} // namespace wormedit::sys
