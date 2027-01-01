#pragma once

#include "sys/commands/shortcut_rows.h"
#include "ui/frontend/workspace_types.h"

#include <wormedit/core/command_registry.h>

#include <cstdint>
#include <optional>
#include <string_view>

namespace wormedit {
struct editor_interaction_state_t;
class notification_sink_t;
namespace ui {
struct compose_request_t;
struct request_stamp_t;
struct shortcut_input_t;
} // namespace ui
namespace sys {
struct application_command_state_t;
struct project_session_t;

// What one frame's shortcuts did.
struct shortcut_dispatch_t {
    // The frame's other edits give way, so one key press cannot change the chart twice.
    bool handled{};
    // Every command that ran may run beside a gesture in progress.
    bool preserves_editor_gesture{true};
};

// Carries each way of asking for a command (shortcut, menu, command palette, marker button,
// clipboard menu) to the command registry, and fills the menus from the same registry. Every
// request first refreshes which commands are available. A handler posts its own refusal; this type
// posts the ones where no handler ran.
class command_input_t {
public:
    // `invoke` runs a registered command. It is called only from the dispatch functions below.
    command_input_t(project_session_t&, application_command_state_t&,
                    std::optional<editor_interaction_state_t>& interaction, notification_sink_t&,
                    command_invoker_t invoke);

    // The shortcut editor and the saved profile change its bindings.
    auto registry() -> command_registry_t& { return registry_; }

    // Each frame, before the frontend draws: the menus, the command palette and their shortcut text.
    void fill_menus(ui::workspace_view_t& view);

    // `tap_event_ns` holds an event's time while its command runs, and nothing afterwards.
    auto dispatch_shortcuts(const ui::shortcut_input_t& shortcuts, std::optional<std::uint64_t>& tap_event_ns)
        -> shortcut_dispatch_t;

    // Call one of these two each frame, before the shortcuts; an empty ID asks for nothing.
    // The menu removes its command's own chord from `shortcuts`: on macOS the key press that
    // activates a menu item arrives as a shortcut too.
    void dispatch_menu_command(std::string_view id, const ui::compose_request_t& compose,
                               const ui::request_stamp_t& stamp, ui::shortcut_input_t& shortcuts);
    // `stamp` and `tab` are those of the frame that drew the palette.
    void dispatch_palette_command(std::string_view id, const ui::request_stamp_t& stamp, workspace_tab_t tab,
                                  const ui::shortcut_input_t& shortcuts);
    // True when this frame's menu or palette command changed the document, which makes the rest of
    // the frame's Compose input stale.
    [[nodiscard]] auto has_menu_revised_document() const -> bool { return menu_revised_document_; }

    // Each returns true when the action was one of its own.
    auto dispatch_clipboard_menu(WormUiClipboardAction action, const ui::shortcut_input_t& shortcuts) -> bool;
    auto dispatch_marker_button(WormUiWorkspaceActionKind kind, const ui::shortcut_input_t& shortcuts) -> bool;

private:
    auto refresh_states() -> diagnostic_list_t;
    // The refusal to report when the states could not be refreshed, and nothing when they were.
    auto refresh_or_refuse() -> std::optional<command_dispatch_outcome_t>;
    auto invoke(const command_id_t& id, const command_focus_t& focus) -> command_dispatch_outcome_t;
    void invoke_from_menu(std::string_view id, const command_focus_t& focus);
    // Returns true when the outcome used up the key press.
    auto report_shortcut(const command_dispatch_outcome_t& outcome) -> bool;
    void post_rejection(const command_dispatch_outcome_t& outcome);
    void post_diagnostic(const diagnostic_t& diagnostic);
    [[nodiscard]] auto make_focus(const ui::shortcut_input_t& shortcuts) const -> command_focus_t;
    [[nodiscard]] auto is_compose_covered_by_preview() const -> bool;

    project_session_t& session_;
    application_command_state_t& commands_;
    std::optional<editor_interaction_state_t>& interaction_;
    notification_sink_t& notifications_;
    command_registry_t registry_;
    command_shortcut_text_t shortcut_text_;
    bool menu_revised_document_{};
};

} // namespace sys
} // namespace wormedit
