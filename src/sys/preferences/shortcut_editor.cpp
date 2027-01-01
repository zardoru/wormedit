#include "sys/preferences/shortcut_editor.h"

#include "sys/commands/platform_shortcut_profile.h"
#include "sys/preferences/options_runtime.h"
#include "ui/frontend/frame_input.h"
#include "ui/frontend/options_view.h"
#include <wormedit/core/notifications.h>
#include <wormedit/core/shortcut_profile_startup.h>

#include <algorithm>

namespace wormedit::sys {

auto shortcut_editor_t::profile_path(const program_preferences_runtime_t& preferences) -> std::filesystem::path {
    auto path = std::filesystem::path{preferences.preferences.general.shortcut_profile_path};
    if (path.is_relative()) path = preferences.path.parent_path() / path;
    return path;
}

void shortcut_editor_t::load_profile(const program_preferences_runtime_t& preferences,
    command_registry_t& registry, const notification_sink_t& notifications) {
    if (preferences.path.empty()) return;
    const auto result = apply_startup_shortcut_profile(profile_path(preferences), registry);
    if (!result.diagnostics.empty())
        notifications.post(to_notification_severity(result.diagnostics.front().severity),
                           notification_source_t::input, result.diagnostics.front().message);
}

void shortcut_editor_t::refill_view(ui::options_view_t& view, const options_runtime_t& options,
    const command_registry_t& registry) {
    if (!options.visible || options.category != WORM_UI_OPTIONS_INPUT) {
        cancel_capture();
        return;
    }
    rows_.refill(registry, platform_primary_modifier());
    view.shortcut_rows.assign(rows_.rows().begin(), rows_.rows().end());
    const auto capturing = capture_ ? std::ranges::find(rows_.commands(), *capture_) : rows_.commands().end();
    view.shortcut_capturing = capturing != rows_.commands().end();
    view.shortcut_capture_command_id = view.shortcut_capturing
        ? std::string_view{capturing->value} : std::string_view{};
    if (!view.shortcut_capturing) cancel_capture();
}

auto shortcut_editor_t::handle_action(const ui::options_action_t& action, const options_runtime_t& options,
    const notification_sink_t& notifications) -> bool {
    if (action.kind != WORM_UI_OPTIONS_SHORTCUT_CAPTURE && action.kind != WORM_UI_OPTIONS_SHORTCUT_CANCEL)
        return false;
    if (action.revision != options.revision) return true;
    if (action.kind == WORM_UI_OPTIONS_SHORTCUT_CANCEL) {
        cancel_capture();
        return true;
    }
    const auto command = std::ranges::find(rows_.commands(), action.shortcut_command_id, &command_id_t::value);
    if (command == rows_.commands().end()) {
        notifications.post(notification_severity_t::warning, notification_source_t::input,
                           "That shortcut row is no longer available.");
        return true;
    }
    capture_ = *command;
    return true;
}

void shortcut_editor_t::remap_and_save(command_registry_t& registry, const command_id_t& id,
    const shortcut_chord_t& chord, const program_preferences_runtime_t& preferences,
    const notification_sink_t& notifications) {
    const auto remapped = remap_command(registry, id, {chord});
    if (!remapped.value) {
        notifications.post(notification_severity_t::error, notification_source_t::input,
                           remapped.diagnostics.empty() ? "Shortcut could not be changed."
                                                        : remapped.diagnostics.front().message);
        return;
    }
    const auto saved = create_shortcut_profile_file(profile_path(preferences),
                                                     shortcut_profile_t::from(registry, "user"));
    if (saved)
        notifications.post(notification_severity_t::success, notification_source_t::input,
                           "Shortcut saved: " + id.value);
    else
        notifications.post(notification_severity_t::error, notification_source_t::system,
                           "Shortcut kept for this session, but the profile was not saved: " + saved.error().message);
    if (!remapped.diagnostics.empty())
        notifications.post(notification_severity_t::warning, notification_source_t::input,
                           "Shortcut conflict: " + remapped.diagnostics.front().message);
}

void shortcut_editor_t::consume_capture(std::vector<ui::shortcut_event_t>& events, command_registry_t& registry,
    const program_preferences_runtime_t& preferences, const notification_sink_t& notifications) {
    if (!capture_) return;
    const auto captured = capture_shortcut_batch(events);
    if (!captured.cancel && !captured.chord) return;
    events.clear();
    const auto id = *capture_;
    cancel_capture();
    if (captured.cancel) {
        notifications.post(notification_severity_t::info, notification_source_t::input,
                           "Shortcut change canceled.");
        return;
    }
    remap_and_save(registry, id, *captured.chord, preferences, notifications);
}

void shortcut_editor_t::cancel_capture() { capture_.reset(); }

} // namespace wormedit::sys
