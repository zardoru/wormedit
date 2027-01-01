#include "sys/preferences/options_page.h"

#include "sys/app/application_command_state.h"
#include "sys/audio/transport_player_actions.h"
#include "sys/preferences/display_presentation.h"
#include "sys/preferences/options_runtime.h"
#include "sys/preferences/shortcut_editor.h"
#include "ui/frontend/runtime.h"
#include <wormedit/persistence/autosave_loop.h>

#include <algorithm>
#include <chrono>
#include <optional>
#include <utility>

namespace wormedit::sys {

options_page_t::options_page_t(options_runtime_t& options, program_preferences_runtime_t& program,
    application_command_state_t& commands, native_project_autosave_loop_t& autosave,
    const notification_sink_t& notifications)
    : options_(options), program_(program), commands_(commands), autosave_(autosave), notifications_(notifications) {}

void options_page_t::initialize_program_preferences() {
    const auto& saved = program_.preferences;
    worm_ui_frontend_set_dock_layout(saved.layout.dock);
    commands_.preferences.minimap_click_moves_paused_playhead = saved.minimap.click_moves_paused_playhead;
    commands_.preferences.editor_preferences = saved.editor;
    commands_.preferences.default_lane_keys = saved.default_lane_keys;
    commands_.preferences.lane_keys = saved.lane_keys;
    for (const auto& warning : program_.warnings)
        notifications_.post(notification_severity_t::warning, notification_source_t::system, warning);
}

void options_page_t::apply_saved_display(const lane_layout_t* layout) {
    const auto message = update_frontend_display_preferences(layout, options_, program_.preferences.display,
                                                             commands_.scratch_on_right);
    if (!message.empty())
        notifications_.post(notification_severity_t::warning, notification_source_t::system, message);
}

void options_page_t::persist_session_preferences() {
    auto candidate = program_.preferences;
    if (!worm_ui_frontend_dock_layout_is_editing()) candidate.layout.dock = worm_ui_frontend_dock_layout();
    const auto& live = commands_.preferences;
    const bool minimap_changed = candidate.minimap.click_moves_paused_playhead != live.minimap_click_moves_paused_playhead;
    candidate.minimap.click_moves_paused_playhead = live.minimap_click_moves_paused_playhead;
    candidate.editor.scroll_directions = live.editor_preferences.scroll_directions;
    if (live.transport_keep_pitch_available && commands_.has_transport())
        candidate.audio.playback_rate = audio::playback_rates[
            std::min(live.transport_rate_index, audio::playback_rates.size() - 1)];
    if (live.transport_keep_pitch_available) candidate.audio.keep_pitch = live.transport_keep_pitch;
    if (candidate == program_.preferences) return;
    const auto error = apply_program_preferences(program_, std::move(candidate));
    if (!error.empty())
        notifications_.post(notification_severity_t::error, notification_source_t::system, error);
    else if (minimap_changed)
        notifications_.post(notification_severity_t::success, notification_source_t::system,
                            "Minimap paused-click preference saved.");
}

auto options_page_t::prepare_action(const ui::options_action_t& action, const lane_layout_t* layout,
    shortcut_editor_t& shortcuts) -> bool {
    if (shortcuts.handle_action(action, options_, notifications_)) return false;
    return prepare_display_options(action, layout);
}

auto options_page_t::prepare_display_options(const ui::options_action_t& action, const lane_layout_t* layout) -> bool {
    if (action.kind != WORM_UI_OPTIONS_APPLY || !options_.visible ||
        action.revision != options_.revision || !options_.diagnostics.empty() ||
        options_.draft.display == options_.baseline.display) return true;
    const auto candidate = prepare_options_apply(options_, program_.preferences);
    if (!candidate) {
        if (options_.notification) notifications_.post(*options_.notification);
        return false;
    }
    auto message = update_frontend_display_preferences(layout, options_, candidate->display, commands_.scratch_on_right);
    if (message.empty()) return true;
    options_.status = std::move(message);
    notifications_.post(notification_severity_t::warning, notification_source_t::system, options_.status);
    return false;
}

void options_page_t::apply_changed_saved_options(const program_preferences_t& previous, const lane_layout_t* layout) {
    const auto& saved = program_.preferences;
    if (saved.layout.dock != previous.layout.dock)
        worm_ui_frontend_set_dock_layout(saved.layout.dock);
    if (saved.default_lane_keys != previous.default_lane_keys)
        commands_.preferences.default_lane_keys = saved.default_lane_keys;
    if (saved.lane_keys != previous.lane_keys)
        commands_.preferences.lane_keys = saved.lane_keys;
    if (saved.general.autosave_minutes != previous.general.autosave_minutes)
        (void)autosave_.set_interval(std::chrono::minutes{saved.general.autosave_minutes});
    if (saved.editor != previous.editor)
        commands_.preferences.editor_preferences = saved.editor;
    if (saved.minimap != previous.minimap)
        commands_.preferences.minimap_click_moves_paused_playhead = saved.minimap.click_moves_paused_playhead;
    initialize_preferred_transport(saved, commands_, &previous.audio);
    if (saved.display != previous.display) apply_saved_display(layout);
}

void options_page_t::apply_action(const ui::options_action_t& action, const lane_layout_t* layout) {
    const auto previous = action.kind == WORM_UI_OPTIONS_APPLY ? std::optional{program_.preferences} : std::nullopt;
    const bool accepted = apply_options_action(options_, program_, action);
    if (action.kind != WORM_UI_OPTIONS_NONE)
        (void)update_frontend_display_preferences(layout, options_,
            current_display_preferences(options_, program_.preferences.display), commands_.scratch_on_right,
            display_preferences_update_t::draft_preview);
    if (options_.notification) notifications_.post(*options_.notification);
    if (accepted && previous) apply_changed_saved_options(*previous, layout);
}

} // namespace wormedit::sys
