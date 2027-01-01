#pragma once

namespace wormedit {
struct lane_layout_t;
class native_project_autosave_loop_t;
class notification_sink_t;
struct program_preferences_t;
namespace ui { struct options_action_t; }

namespace sys {

struct application_command_state_t;
struct options_runtime_t;
struct program_preferences_runtime_t;
class shortcut_editor_t;

// Applies program settings to live application services around Options' draft and save logic.
class options_page_t {
public:
    options_page_t(options_runtime_t&, program_preferences_runtime_t&, application_command_state_t&,
                   native_project_autosave_loop_t&, const notification_sink_t&);

    void initialize_program_preferences();
    void apply_saved_display(const lane_layout_t*);
    void persist_session_preferences();

    // An accepted preparation lets the caller refresh audio devices before apply_action.
    [[nodiscard]] auto prepare_action(const ui::options_action_t&, const lane_layout_t*, shortcut_editor_t&) -> bool;
    void apply_action(const ui::options_action_t&, const lane_layout_t*);

private:
    [[nodiscard]] auto prepare_display_options(const ui::options_action_t&, const lane_layout_t*) -> bool;
    void apply_changed_saved_options(const program_preferences_t& previous, const lane_layout_t*);

    options_runtime_t& options_;
    program_preferences_runtime_t& program_;
    application_command_state_t& commands_;
    native_project_autosave_loop_t& autosave_;
    const notification_sink_t& notifications_;
};

} // namespace sys
} // namespace wormedit
