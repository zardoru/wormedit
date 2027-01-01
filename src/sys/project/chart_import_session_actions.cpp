#include "sys/project/chart_import_session.h"

#include "sys/app/application_edit_inputs.h"
#include "sys/compose/actions/compose_action_outcome.h"
#include "sys/preferences/preferences_runtime.h"

namespace wormedit::sys {
namespace {

void confirm_chart_import(chart_import_session_t& session, std::uint64_t revision,
    const std::filesystem::path& asset_base, const document_edit_inputs_t& document,
    program_preferences_runtime_t& preferences) {
    const auto source_path = session.path_text;
    const auto imported = chart_import_confirm(session, document.history, revision, asset_base);
    const auto& notifications = document.notifications;
    if (!imported.command.applied) {
        notifications.post(notification_severity_t::warning, notification_source_t::document, session.error);
        return;
    }
    remember_recent_file(preferences, source_path, notifications);
    auto outcome = compose_action_outcome_t::from(
        imported.payload.charts.size() == 1 ? "Chart imported." : "Charts imported.",
        notification_severity_t::success, notification_source_t::document, true);
    outcome.rebind_failure = "Charts imported, but workspace rebinding failed.";
    outcome.is_rebind_severity_diagnostic = false;
    (void)finish_compose_action(document, notifications, std::move(outcome));
}

} // namespace

auto chart_import_session_t::dispatch_chart_import_action(const ui::chart_import_action_t& request,
    bool picked, bool loaded, std::string_view path, const std::filesystem::path& asset_base,
    const document_edit_inputs_t& document, program_preferences_runtime_t& preferences) -> bool {
    if (!loaded || (request.kind == WORM_UI_CHART_IMPORT_NONE && !picked)) return false;
    if (request.kind == WORM_UI_CHART_IMPORT_BEGIN) {
        chart_import_begin(*this);
    } else if (request.kind == WORM_UI_CHART_IMPORT_CANCEL) {
        chart_import_cancel(*this);
    } else if (request.kind == WORM_UI_CHART_IMPORT_LOAD || picked) {
        chart_import_begin(*this);
        chart_import_load(*this, std::filesystem::path{path}, document.history.document, asset_base,
                          &preferences.preferences.default_lane_keys);
    } else if (request.kind == WORM_UI_CHART_IMPORT_TOGGLE) {
        chart_import_toggle(*this, chart_id_t{request.chart_id}, document.history.document, asset_base);
    } else if (request.kind == WORM_UI_CHART_IMPORT_CONFIRM) {
        confirm_chart_import(*this, request.document_revision, asset_base, document, preferences);
    }
    return true;
}

} // namespace wormedit::sys
