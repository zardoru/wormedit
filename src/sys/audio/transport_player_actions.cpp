#include "sys/audio/transport_player_actions.h"

#include "sys/app/application_command_state.h"
#include "sys/app/transport_commands.h"
#include "ui/frontend/session_requests.h"

#include <wormedit/audio/playback_rate.h>
#include <wormedit/core/player_preview.h>
#include <wormedit/core/preferences.h>

#include <algorithm>
#include <cmath>

namespace wormedit::sys {
namespace {

auto publish_transport_feedback(const notification_sink_t& notifications,
                                notification_severity_t severity, std::string message,
                                notification_source_t source = notification_source_t::audio)
    -> std::string {
    notifications.post_feedback(severity, source, message);
    return message;
}

auto toggle_metronome_status(application_command_state_t& state,
                             const notification_sink_t& notifications) -> std::string {
    if (!toggle_transport_metronome(state))
        return publish_transport_feedback(notifications, notification_severity_t::warning, "Metronome is unavailable.");
    return publish_transport_feedback(notifications, notification_severity_t::success,
        state.metronome_settings().enabled ? "Metronome enabled." : "Metronome disabled.");
}

} // namespace

auto set_transport_rate(application_command_state_t& state, std::size_t index) -> bool {
    if (index >= audio::playback_rates.size() ||
        !state.transport().set_playback_rate(audio::playback_rates[index]))
        return false;
    state.preferences.transport_rate_index = index;
    return true;
}

auto set_transport_rate(application_command_state_t& state, audio::playback_rate_id_t id) -> bool {
    // The core catalog asserts that dense enum ids are its storage keys.
    return set_transport_rate(state, static_cast<std::size_t>(id));
}

void initialize_preferred_transport(const program_preferences_t& preferences,
    application_command_state_t& state, const audio_preferences_t* previous) {
    if (!previous || previous->playback_rate != preferences.audio.playback_rate) {
        const auto& rates = audio::playback_rates;
        const auto found = std::find(rates.begin(), rates.end(), preferences.audio.playback_rate);
        if (found != rates.end())
            (void)set_transport_rate(state, static_cast<std::size_t>(found - rates.begin()));
    }
    if ((!previous || previous->keep_pitch != preferences.audio.keep_pitch) &&
        state.transport().set_keep_pitch(preferences.audio.keep_pitch))
        state.preferences.transport_keep_pitch = preferences.audio.keep_pitch;
}

auto step_transport_rate(application_command_state_t& state, bool faster) -> bool {
    if (state.preferences.transport_rate_index >= audio::playback_rates.size() ||
        (faster && state.preferences.transport_rate_index == audio::playback_rates.size() - 1) ||
        (!faster && state.preferences.transport_rate_index == 0)) return false;
    return set_transport_rate(state, faster ? state.preferences.transport_rate_index + 1
                                           : state.preferences.transport_rate_index - 1);
}

auto step_transport_rate_status(application_command_state_t& state, bool faster)
    -> std::optional<const char*> {
    const bool boundary = (faster && state.preferences.transport_rate_index == audio::playback_rates.size() - 1) ||
                          (!faster && state.preferences.transport_rate_index == 0);
    if (!boundary && !step_transport_rate(state, faster)) return std::nullopt;
    return boundary ? "Playback rate unchanged." : "Playback rate changed.";
}

auto play_stop_transport(application_command_state_t& state)
    -> std::optional<std::string> {
    if (!state.has_transport()) return std::nullopt;
    if (state.transport().is_preview_playing()) {
        state.transport().stop();
        return "Audio preview stopped.";
    }
    return state.transport().play_pause();
}

auto dispatch_transport_player_action(WormUiWorkspaceActionKind kind,
    const wormedit::ui::transport_request_t& transport, const wormedit::player_preview_settings_t& player_preview_settings,
                                      application_command_state_t& application_state,
                                      notification_sink_t notifications)
    -> std::optional<std::string> {
    switch (kind) {
    case WORM_UI_WORKSPACE_ACTION_TRANSPORT_TOGGLE_METRONOME:
        return toggle_metronome_status(application_state, notifications);
    case WORM_UI_WORKSPACE_ACTION_TRANSPORT_SET_RATE:
        if (set_transport_rate(application_state, transport.rate_id))
            return publish_transport_feedback(notifications, notification_severity_t::success, "Playback rate changed.");
        return publish_transport_feedback(notifications, notification_severity_t::warning, "Playback rate unchanged.");
    case WORM_UI_WORKSPACE_ACTION_TRANSPORT_SET_KEEP_PITCH:
        if (!application_state.preferences.transport_keep_pitch_available ||
            !application_state.transport().set_keep_pitch(transport.keep_pitch))
            return publish_transport_feedback(notifications, notification_severity_t::warning, "Keep pitch is unavailable.");
        application_state.preferences.transport_keep_pitch = transport.keep_pitch;
        return publish_transport_feedback(notifications, notification_severity_t::success,
            transport.keep_pitch ? "Keep pitch enabled." : "Keep pitch disabled.");
    case WORM_UI_WORKSPACE_ACTION_TRANSPORT_PLAY_PAUSE:
        if (application_state.has_transport()) return application_state.transport().play_pause();
        return publish_transport_feedback(notifications, notification_severity_t::warning, "Chart preview is unavailable.");
    case WORM_UI_WORKSPACE_ACTION_TRANSPORT_STOP:
        if (application_state.has_transport()) {
            application_state.transport().stop();
            return publish_transport_feedback(notifications, notification_severity_t::hint, "Audio preview stopped.");
        }
        return publish_transport_feedback(notifications, notification_severity_t::warning, "Audio preview is unavailable.");
    case WORM_UI_WORKSPACE_ACTION_TRANSPORT_SEEK:
        application_state.invalidate_playing_seek_records();
        if (application_state.has_transport()) {
            auto outcome = finish_compose_action(
                notifications,
                application_state.transport().seek(transport.seek_frame));
            return std::move(outcome.message);
        }
        return publish_transport_feedback(notifications, notification_severity_t::warning, "Chart preview seek is unavailable.");
    case WORM_UI_WORKSPACE_ACTION_TOGGLE_PLAYER_PREVIEW:
        application_state.project.compose_view.player_preview_visible = !application_state.project.compose_view.player_preview_visible;
        return publish_transport_feedback(notifications, notification_severity_t::info,
            application_state.project.compose_view.player_preview_visible ? "Player preview shown." : "Player preview hidden.");
    case WORM_UI_WORKSPACE_ACTION_SET_PLAYER_PREVIEW_SETTINGS:
        if (player_preview_settings.skin > wormedit::player_preview_skin_t::squared ||
            player_preview_settings.layout > wormedit::player_preview_layout_t::focus ||
            player_preview_settings.content > wormedit::player_preview_content_t::bga_only ||
            player_preview_settings.bga_side > wormedit::player_preview_bga_side_t::right ||
            player_preview_settings.color_view > wormedit::player_preview_color_view_t::snap ||
            !std::isfinite(player_preview_settings.zoom)) {
            return publish_transport_feedback(notifications, notification_severity_t::warning, "Unknown player-preview setting ignored.");
        }
        // The scroll direction is resolved per chart each frame, never stored.
        application_state.project.compose_view.player_preview_settings = player_preview_settings;
        application_state.project.compose_view.player_preview_settings.downscroll = false;
        application_state.project.compose_view.player_preview_settings.zoom =
            wormedit::player_preview_settings_t::clamp_zoom(player_preview_settings.zoom);
        return publish_transport_feedback(notifications, notification_severity_t::success, "Player-preview settings changed.");
    default:
        return std::nullopt;
    }
}

} // namespace wormedit::sys
