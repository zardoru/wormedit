#pragma once

#include "sys/app/project_transition.h"
#include "ui/frontend/workspace_types.h"

#include <wormedit/core/result.h>

#include <filesystem>
#include <functional>
#include <string>
#include <string_view>

namespace wormedit {
class notification_sink_t;
struct notification_post_t;
namespace ui {
struct close_confirmation_view_t;
struct close_request_t;
struct project_open_request_t;
struct recovery_request_t;
} // namespace ui
namespace sys {
struct application_command_state_t;
struct application_jobs_t;
struct editor_views_t;
struct program_preferences_runtime_t;
struct project_save_report_t;
struct project_session_t;

// Opens, creates, saves, replaces and closes the project. project_transition_t decides what an
// unsaved-changes prompt leads to and project_session_t holds the open project; this type runs
// the work between them and moves the rest of the editor to the new project.
class project_lifecycle_t {
public:
    // Effects that belong to the application. Each runs synchronously, where the lifecycle calls it.
    struct effects_t {
        std::function<void()> request_quit;
        // Does nothing in builds without an audio decoder.
        std::function<void()> reconcile_audio_sources{[] {}};
    };

    project_lifecycle_t(project_session_t&, application_jobs_t&, application_command_state_t&,
                        editor_views_t&, program_preferences_runtime_t&, notification_sink_t&, effects_t);

    // Startup: an empty directory means recovery storage is unavailable.
    void bind_recovery_storage(std::filesystem::path directory);
    void remember_startup_file(const std::filesystem::path& path);
    void open_startup_chart(const std::filesystem::path& path);

    void request_transition(project_intent_t intent, bool confirm);
    // True when the action was a project transition, or a pending confirmation blocks the editor.
    auto dispatch_transition(WormUiWorkspaceActionKind kind, const ui::project_open_request_t& project_open,
                             const ui::close_request_t& close, bool confirm_close) -> bool;
    // Saving and cancelled imports. True when the action was one of these.
    auto dispatch_session_action(WormUiWorkspaceActionKind kind, const ui::project_open_request_t& project_open)
        -> bool;
    auto dispatch_recovery(WormUiWorkspaceActionKind kind, const ui::recovery_request_t& recovery) -> bool;
    void dispatch_dropped_chart();

    // Each frame: publish finished saves, then finished opens.
    void poll_file_jobs();
    void tick_autosave();

    [[nodiscard]] auto close_confirmation() const -> ui::close_confirmation_view_t;
    // Dropped audio starts a project only where there is no work to lose.
    [[nodiscard]] auto can_offer_audio_project_drop() const -> bool;

private:
    [[nodiscard]] auto open_identity() const -> project_open_identity_t;
    // Posts why and returns true when file work still needs this session.
    auto refuse_replacement_while_busy() -> bool;
    void finish_transition(project_transition_t::decision_t decision, bool keep_prompt = false);
    auto dispatch_close_decision(const ui::close_request_t& request,
                                 const std::optional<std::filesystem::path>& save_path) -> bool;

    [[nodiscard]] auto plan_save(std::filesystem::path destination) const
        -> result_t<std::filesystem::path, notification_post_t>;
    // Starts a save. A refusal is posted, and returned for the prompt that asked for the save.
    auto save(std::filesystem::path destination) -> result_t<void, std::string>;
    void save_before_transition(const std::filesystem::path& destination);
    void poll_save();
    void finish_save(const project_save_report_t& report, document_stamp_t stamp);

    void request_open(open_project_t intent);
    void open(open_project_t intent, project_open_identity_t origin);
    void poll_open();
    void finish_open(project_open_result_t opened);
    void publish_opened(project_open_result_t opened);

    void create_project(const new_project_t& request);
    void create_audio_project(const std::filesystem::path& audio_path, std::string_view layout_id);
    void begin_authoring_new_project();

    auto replace(song_document_t document, project_identity_t identity,
                 native_project_recovery_scan_outcome_t scan = {}) -> bool;
    void refresh_replaced_project();

    project_session_t& session_;
    application_jobs_t& jobs_;
    application_command_state_t& commands_;
    editor_views_t& views_;
    program_preferences_runtime_t& preferences_;
    notification_sink_t& notifications_;
    effects_t effects_;
    std::filesystem::path recovery_directory_;
};

} // namespace sys
} // namespace wormedit
