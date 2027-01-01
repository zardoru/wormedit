#include "sys/commands/command_input.h"

#include "sys/app/application_command_state.h"
#include "sys/app/project_session.h"
#include "sys/commands/application_command_dispatch.h"
#include "sys/commands/menu_command_view.h"
#include "sys/commands/platform_shortcut_profile.h"
#include "sys/request_stamp_check.h"
#include "ui/frontend/compose_request.h"
#include "ui/frontend/frame_input.h"
#include "ui/frontend/runtime.h"
#include "ui/frontend/workspace.h"

#include <wormedit/core/notifications.h>

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace wormedit::sys {
namespace {

auto is_edit_command(const command_id_t& id) -> bool { return id.value.starts_with("edit."); }

void disable_edit_commands(command_registry_t& registry) {
    for (auto& command : registry.commands)
        if (is_edit_command(command.definition.id)) command.definition.enabled = false;
}

// SDL forwards key events before AppKit invokes key equivalents. Retire that
// same chord so a menu shortcut cannot run the registry command twice.
void retire_shortcut(const command_registry_t& registry, const command_id_t& id,
                     std::vector<ui::shortcut_event_t>& events) {
    const auto* command = find_command(registry, id);
    if (!command || command->current_shortcuts.empty()) return;
    const auto& binding = command->current_shortcuts.front();
    std::erase_if(events, [&binding](const ui::shortcut_event_t& event) {
        return is_chord_match(binding, {.key = event.hid_usage, .modifiers = event.modifiers},
                              platform_primary_modifier());
    });
}

void fill_palette_rows(const command_registry_t& registry, const command_shortcut_text_t& shortcuts,
                       std::vector<ui::command_menu_row_view_t>& rows) {
    rows.resize(registry.commands.size());
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const auto& definition = registry.commands[i].definition;
        rows[i] = {.id = definition.id.value, .label = definition.display_name, .shortcut = shortcuts.text(i),
                   .enabled = definition.enabled};
    }
}

auto move_to_bgm_shortcut(const command_registry_t& registry) -> std::string {
    const auto* command = find_command(registry, {"edit.move_to_bgm"});
    return command && !command->current_shortcuts.empty()
        ? shortcut_chord_text(command->current_shortcuts.front()) : std::string{};
}

} // namespace

command_input_t::command_input_t(project_session_t& session, application_command_state_t& commands,
                                 std::optional<editor_interaction_state_t>& interaction,
                                 notification_sink_t& notifications, command_invoker_t invoke)
    : session_(session), commands_(commands), interaction_(interaction), notifications_(notifications),
      registry_(command_registry_t::from(
          [invoke = std::move(invoke)](const command_invocation_context_t& invocation) -> dispatch_outcome_t {
              if (invocation.command.value == "workspace.command_menu")
                  return {.value = worm_ui_frontend_open_command_menu()};
              return invoke(invocation);
          })) {}

// Refreshing and invoking

auto command_input_t::refresh_states() -> diagnostic_list_t {
    return refresh_application_command_states(registry_, session_.history, session_.workspace, interaction_,
                                              commands_, session_.project_identity);
}

auto command_input_t::refresh_or_refuse() -> std::optional<command_dispatch_outcome_t> {
    auto diagnostics = refresh_states();
    if (diagnostics.empty()) return std::nullopt;
    return command_dispatch_outcome_t{.value = {.status = command_dispatch_status_t::rejected},
                                      .diagnostics = std::move(diagnostics)};
}

auto command_input_t::invoke(const command_id_t& id, const command_focus_t& focus) -> command_dispatch_outcome_t {
    if (auto refusal = refresh_or_refuse()) return std::move(*refusal);
    return invoke_command(registry_, id, focus);
}

auto command_input_t::make_focus(const ui::shortcut_input_t& shortcuts) const -> command_focus_t {
    const bool in_history = shortcuts.notification_history_focused;
    command_focus_t focus{
        .text_entry_active = shortcuts.text_entry_active,
        .ime_composition_active = shortcuts.ime_composition_active,
        .workspace_active = shortcuts.window_focused,
        .active_tab = in_history ? std::nullopt : std::optional{session_.workspace.active_tab},
        .visible_tabs = {workspace_tab_t::setup, workspace_tab_t::metadata, workspace_tab_t::compose,
                         workspace_tab_t::storyboard, workspace_tab_t::audio_slices,
                         workspace_tab_t::compare_validate},
    };
    if (!in_history && shortcuts.compose_lane_focused && shortcuts.focused_lane_id.value != 0)
        focus.focused_lane = shortcuts.focused_lane_id;
    return focus;
}

void command_input_t::post_rejection(const command_dispatch_outcome_t& outcome) {
    // A controller posts its own rejection once. Registry-level failures have
    // no controller, so the input boundary owns their notification.
    const auto* command = outcome.value.command ? find_command(registry_, *outcome.value.command) : nullptr;
    if (outcome.value.status == command_dispatch_status_t::rejected && command && command->definition.invoke)
        return;
    if (outcome.diagnostics.empty())
        notifications_.post(notification_severity_t::warning, notification_source_t::input,
                            "Shortcut command was rejected.");
    else
        post_diagnostic(outcome.diagnostics.front());
}

void command_input_t::post_diagnostic(const diagnostic_t& diagnostic) {
    notifications_.post(to_notification_severity(diagnostic.severity), notification_source_t::input,
                        diagnostic.message);
}

// Shortcuts

// A full-screen or focus preview hides Compose, so edit shortcuts (Delete, cut, paste...) would
// change notes nobody can see. Transport, navigation and view commands stay available.
auto command_input_t::is_compose_covered_by_preview() const -> bool {
    const auto& view = commands_.project.compose_view;
    return view.player_preview_visible &&
           view.player_preview_settings.layout != player_preview_layout_t::floating;
}

auto command_input_t::report_shortcut(const command_dispatch_outcome_t& outcome) -> bool {
    const auto& command = outcome.value.command;
    switch (outcome.value.status) {
    case command_dispatch_status_t::invoked:
    case command_dispatch_status_t::repeat_suppressed:
        return true;
    case command_dispatch_status_t::disabled:
        if (!is_compose_covered_by_preview() || !command || !is_edit_command(*command))
            notifications_.post(notification_severity_t::warning, notification_source_t::input,
                                unavailable_application_command_message(registry_, command, commands_));
        return true;
    case command_dispatch_status_t::conflict:
    case command_dispatch_status_t::invalid_event:
    case command_dispatch_status_t::rejected:
        post_rejection(outcome);
        return true;
    case command_dispatch_status_t::no_match:
    case command_dispatch_status_t::focus_consumed:
        return false;
    }
    return false;
}

auto command_input_t::dispatch_shortcuts(const ui::shortcut_input_t& shortcuts,
                                         std::optional<std::uint64_t>& tap_event_ns) -> shortcut_dispatch_t {
    if (shortcuts.overflowed || shortcuts.events.size() > ui::shortcut_event_admission_limit) {
        notifications_.post(notification_severity_t::warning, notification_source_t::input,
                            "Shortcut input exceeded its per-frame capacity and was discarded.");
        return {.handled = true, .preserves_editor_gesture = false};
    }
    shortcut_dispatch_t result;
    for (const auto& event : shortcuts.events) {
        // An earlier command may have changed what is available, or which tab is open.
        if (const auto refusal = refresh_or_refuse()) {
            post_rejection(*refusal);
            return {.handled = true, .preserves_editor_gesture = false};
        }
        if (is_compose_covered_by_preview()) disable_edit_commands(registry_);
        const auto focus = make_focus(shortcuts);
        tap_event_ns = event.timestamp_ns;
        const auto outcome = event.tap_timing_space
            ? invoke_command(registry_, {"timing.tap"}, focus)
            : dispatch_shortcut(registry_,
                                {.chord = {.key = event.hid_usage, .modifiers = event.modifiers},
                                 .auto_repeat = event.repeat},
                                focus, platform_primary_modifier());
        tap_event_ns.reset();
        if (!application_command_preserves_editor_gesture(outcome.value.command,
                                                          interaction_ ? &*interaction_ : nullptr))
            result.preserves_editor_gesture = false;
        if (report_shortcut(outcome)) result.handled = true;
    }
    return result;
}

// Menus and buttons

void command_input_t::fill_menus(ui::workspace_view_t& view) {
    for (const auto& diagnostic : refresh_states()) post_diagnostic(diagnostic);
    build_menu_commands_view(registry_, view, shortcut_text_);
    fill_palette_rows(registry_, shortcut_text_, view.command_menu_rows);
    view.compose.move_to_bgm_shortcut = move_to_bgm_shortcut(registry_);
}

void command_input_t::invoke_from_menu(std::string_view id, const command_focus_t& focus) {
    const auto& document = session_.history.document;
    const auto revision = document.revision;
    const auto outcome = invoke({std::string{id}}, focus);
    if (!outcome.diagnostics.empty()) post_rejection(outcome);
    menu_revised_document_ = document.revision != revision;
}

void command_input_t::dispatch_menu_command(std::string_view id, const ui::compose_request_t& compose,
                                            const ui::request_stamp_t& stamp, ui::shortcut_input_t& shortcuts) {
    menu_revised_document_ = false;
    if (id.empty() ||
        !compose_menu_command_is_current(compose, shortcuts, stamp, session_.history, session_.workspace))
        return;
    retire_shortcut(registry_, {std::string{id}}, shortcuts.events);
    auto focus = make_focus(shortcuts);
    // A Compose popup's own search field must not consume the command.
    if (compose.menu_command) focus.text_entry_active = false;
    invoke_from_menu(id, focus);
}

void command_input_t::dispatch_palette_command(std::string_view id, const ui::request_stamp_t& stamp,
                                               workspace_tab_t tab, const ui::shortcut_input_t& shortcuts) {
    menu_revised_document_ = false;
    const auto& workspace = session_.workspace;
    if (id.empty() || !shortcuts.window_focused || shortcuts.ime_composition_active ||
        !request_stamp_current(stamp, session_.history.document, workspace.selected_chart.value_or(chart_id_t{})) ||
        tab != workspace.active_tab)
        return;
    auto focus = make_focus(shortcuts);
    // Activation closes the palette; its own search field must not consume the command.
    focus.text_entry_active = false;
    invoke_from_menu(id, focus);
}

auto command_input_t::dispatch_clipboard_menu(WormUiClipboardAction action, const ui::shortcut_input_t& shortcuts)
    -> bool {
    if (action == WORM_UI_CLIPBOARD_NONE) return false;
    const auto* id = action == WORM_UI_CLIPBOARD_COPY  ? "edit.copy"
                     : action == WORM_UI_CLIPBOARD_CUT ? "edit.cut"
                                                       : "edit.paste";
    const auto outcome = invoke({id}, make_focus(shortcuts));
    if (!outcome.diagnostics.empty()) post_rejection(outcome);
    return true;
}

auto command_input_t::dispatch_marker_button(WormUiWorkspaceActionKind kind, const ui::shortcut_input_t& shortcuts)
    -> bool {
    const bool previous = kind == WORM_UI_WORKSPACE_ACTION_NAVIGATE_PREVIOUS_MARKER;
    if (!previous && kind != WORM_UI_WORKSPACE_ACTION_NAVIGATE_NEXT_MARKER) return false;
    const auto outcome = invoke({previous ? "navigation.previous_marker" : "navigation.next_marker"},
                                make_focus(shortcuts));
    if (outcome.value.status == command_dispatch_status_t::disabled)
        notifications_.post_transient_hint(notification_source_t::input,
                                           "No beat-anchored bookmarks or section boundaries are available.");
    else if (!outcome.value.is_invoked() && !outcome.diagnostics.empty())
        post_rejection(outcome);
    return true;
}

} // namespace wormedit::sys
