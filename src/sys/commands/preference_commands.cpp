#include "sys/commands/preference_commands.h"

#include "sys/commands/application_command_dispatch.h"
#include "sys/commands/application_commands.h"
#include "sys/preferences/options_runtime.h"

#include <wormedit/core/notifications.h>

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <utility>

namespace wormedit::sys {
namespace {

// The commands that only switch one saved editor preference on or off.
struct preference_toggle_t {
    application_command_kind_t command{};
    bool editor_preferences_t::* setting{};
    std::string_view label;
};
constexpr std::array preference_toggles{
    preference_toggle_t{application_command_kind_t::audio_toggle_click_audition,
                        &editor_preferences_t::audition_on_click, "Play sound on click"},
    preference_toggle_t{application_command_kind_t::audio_toggle_playback_audition,
                        &editor_preferences_t::audition_on_playback, "Play hitsounds on playback"},
    preference_toggle_t{application_command_kind_t::view_toggle_timing_readout,
                        &editor_preferences_t::timing_readout_visible, "Timing values at the playhead"},
};

} // namespace

auto invoke_preference_command(application_command_kind_t command, options_runtime_t& options,
                               program_preferences_runtime_t& program, editor_preferences_t& active,
                               notification_sink_t& notifications) -> std::optional<dispatch_outcome_t> {
    if (command == application_command_kind_t::workspace_options) {
        open_options(options, program.preferences);
        return dispatch_outcome_t{.value = true};
    }
    const auto toggle = std::ranges::find(preference_toggles, command, &preference_toggle_t::command);
    if (toggle == preference_toggles.end()) return std::nullopt;
    auto& enabled = active.*toggle->setting;
    if (auto error = toggle_editor_preference(program, toggle->setting, enabled); !error.empty())
        return reject_application_command(notifications, std::move(error), notification_severity_t::error,
                                          notification_source_t::system);
    notifications.post(notification_severity_t::success, notification_source_t::input,
                       std::string{toggle->label} + (enabled ? " enabled." : " disabled."));
    return dispatch_outcome_t{.value = true};
}

} // namespace wormedit::sys
