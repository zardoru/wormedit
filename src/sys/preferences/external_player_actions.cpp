#include "sys/preferences/external_player.h"

#include "sys/preferences/options_runtime.h"
#include "ui/frontend/session_requests.h"
#include <SDL3/SDL_filesystem.h>

#include <algorithm>

namespace wormedit::sys {
namespace {

auto resolve_player_source(const std::filesystem::path& source_path, const chart_document_t* chart,
                           const std::filesystem::path& asset_base) -> std::filesystem::path {
    if (!source_path.empty() || !chart || asset_base.empty()) return source_path;
    // Native projects retain the authoritative resource directory, but no imported basename.
    const auto popn = std::ranges::any_of(chart->lane_layouts, [](const lane_layout_segment_t& segment) {
        return segment.layout.profile_id.starts_with("pms-");
    });
    return asset_base / (popn ? "chart.pms" : "chart.bms");
}

} // namespace

void external_player_t::launch_configured(external_player_action_t action, const song_document_t& document,
    const chart_document_t* chart, const editor_interaction_state_t* cursor, const std::filesystem::path& asset_base,
    const std::filesystem::path& source_path, const program_preferences_t& preferences, options_runtime_t& options,
    const notification_sink_t& notifications) {
    const auto& configured = preferences.players;
    if (configured.selected >= configured.players.size() || configured.players[configured.selected].path.empty()) {
        open_options_category(options, preferences, WORM_UI_OPTIONS_PLAYERS);
        return notifications.post_feedback(notification_severity_t::warning, notification_source_t::audio,
                                           "Choose a player in Options → External players.");
    }
    if (action != external_player_action_t::stop && (!chart || chart->source_family != format_family_t::bms))
        return notifications.post_feedback(notification_severity_t::warning, notification_source_t::audio,
                                           "External preview requires a selected BMS chart.");
    std::uint64_t measure{};
    if (action == external_player_action_t::play_here) {
        const auto source_measure = external_source_measure(*chart, cursor);
        if (!source_measure)
            return notifications.post_feedback(notification_severity_t::hint, notification_source_t::audio,
                                               "Place the Compose cursor before playing externally from here.");
        measure = *source_measure;
    }
    const auto source = resolve_player_source(source_path, chart, asset_base);
    const char* application_path = SDL_GetBasePath();
    const auto result = launch(configured.players[configured.selected], action, document,
                               chart ? chart->id : chart_id_t{}, source, measure,
                               application_path ? application_path : "");
    if (result.open_preferences)
        open_options_category(options, preferences, WORM_UI_OPTIONS_PLAYERS);
    const auto failure_severity = result.open_preferences ? notification_severity_t::warning
                                                          : notification_severity_t::error;
    notifications.post_feedback(result.is_success() ? notification_severity_t::success : failure_severity,
        notification_source_t::audio, result.is_success() ? "External player command launched." : result.error);
}

auto dispatch_external_player_action(options_runtime_t& options, const ui::external_player_action_t& action,
    const program_preferences_t& preferences, const std::function<void(external_player_action_t)>& launch) -> bool {
    using kind_t = ui::external_player_action_kind_t;
    if (action.kind == kind_t::open) {
        open_options_category(options, preferences, WORM_UI_OPTIONS_PLAYERS);
        return true;
    }
    if (!launch) return false;
    switch (action.kind) {
    case kind_t::play_start: launch(external_player_action_t::play_start); return true;
    case kind_t::play_here: launch(external_player_action_t::play_here); return true;
    case kind_t::stop: launch(external_player_action_t::stop); return true;
    case kind_t::none:
    case kind_t::open: break;
    }
    return false;
}

} // namespace wormedit::sys
