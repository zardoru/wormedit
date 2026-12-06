#pragma once

#include "ui/frontend/project.h"
#include "ui/frontend/workspace_types.h"

#include <wormedit/core/notifications.h>

#include <cstddef>
#include <optional>
#include <string>

namespace wormedit {
struct audio_preferences_t;
struct player_preview_settings_t;
struct program_preferences_t;
namespace audio { enum class playback_rate_id_t; }
namespace ui { struct transport_request_t; }

namespace sys {
struct application_command_state_t;

// Update the session preference only after the output accepts the exact rate.
auto set_transport_rate(application_command_state_t& state, std::size_t index) -> bool;
auto set_transport_rate(application_command_state_t& state, audio::playback_rate_id_t id) -> bool;

// Startup applies both defaults; Options applies only fields whose saved value changed.
void initialize_preferred_transport(const program_preferences_t& preferences,
    application_command_state_t& state, const audio_preferences_t* previous = nullptr);

auto step_transport_rate(application_command_state_t& state, bool faster) -> bool;

// Steps the rate one notch and returns the status text; nullopt when the output
// rejected the change. Already at the slowest or fastest rate is not an error.
auto step_transport_rate_status(application_command_state_t& state, bool faster)
    -> std::optional<const char*>;

// Plain Space uses hard Stop while playing, and starts/resumes only otherwise.
auto play_stop_transport(application_command_state_t& state) -> std::optional<std::string>;

// Returns a status when the action belongs to transport/player
// handling, and nullopt when the caller should try another action dispatcher.
[[nodiscard]] auto dispatch_transport_player_action(
    WormUiWorkspaceActionKind kind, const wormedit::ui::transport_request_t& transport,
    const wormedit::player_preview_settings_t& player_preview_settings, application_command_state_t& application_state,
    notification_sink_t notifications = notification_sink_t::muted()) -> std::optional<std::string>;

} // namespace sys
} // namespace wormedit
