#pragma once

// The Compose session behind the action notification tests: a one-chart document, its editor state
// and the jobs the action dispatcher starts.

#include "ui/frontend/compose_window.h"

#include <wormedit/core/command.h>
#include <wormedit/core/editor_navigation_input.h>
#include <wormedit/core/notifications.h>
#include <wormedit/core/viewport_input.h>
#include <wormedit/core/workspace.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <source_location>
#include <string>
#include <vector>

namespace wormedit {
struct editor_interaction_state_t;
class task_scheduler_t;
namespace sys {
struct application_command_state_t;
struct compose_scene_cache_t;
namespace runtime {
struct resource_copy_t;
class output_group_export_t;
} // namespace runtime
} // namespace sys
} // namespace wormedit

namespace wormedit::compose_action_notification_test {

void check_action(bool value, std::source_location source = std::source_location::current());
void require_action(bool value, std::source_location source = std::source_location::current());
void check_action_false(bool value, std::source_location source = std::source_location::current());
void require_action_false(bool value, std::source_location source = std::source_location::current());

// Owns what the Compose dispatchers borrow through compose_window_t.
struct compose_action_request_t {
    ui::compose_request_t compose;
    ui::request_stamp_t stamp;
    ui::sound_import_request_t sound_import;
    ui::sound_properties_request_t sound_properties;

    auto window() const -> ui::compose_window_t;
};

// Owns what Compose input dispatch reads and writes through compose_input_window_t.
struct compose_input_request_t {
    ui::frame_input_t input;
    ui::compose_request_t compose;
    ui::request_stamp_t stamp;
    ui::audio_offset_drag_request_t audio_offset_drag;

    auto window() -> ui::compose_input_window_t;
};

struct action_notification_fixture_t {
    notification_center_t center;
    notification_sink_t sink{center};
    document_history_t history;
    workspace_controller_t workspace;
    std::filesystem::path asset_base;
private:
    struct session_t;
    std::unique_ptr<session_t> session_;
public:
    editor_interaction_state_t& state;
    sys::application_command_state_t& application;
    task_scheduler_t& scheduler;
    sys::runtime::resource_copy_t& resource_copy;
    sys::runtime::output_group_export_t& export_runtime;

    action_notification_fixture_t();
    ~action_notification_fixture_t();
    void capture_hold();
    auto action(WormUiComposeActionKind kind) const -> compose_action_request_t;
    // One input event in a 900-pixel viewport, stamped with the current document.
    auto input_request(const ui::compose_input_action_t& event) const -> compose_input_request_t;
    auto dispatch(const compose_action_request_t& value, bool post_notifications = true) -> std::string;
    auto dispatch_workspace(const compose_action_request_t& value,
                            std::optional<editor_interaction_state_t>& interaction) -> bool;
    auto invoke_registered(const char* id) -> bool;
    auto entries() -> std::vector<notification_entry_t>;
protected:
    auto dispatch_input_with(compose_input_request_t& value, sys::compose_scene_cache_t& cache,
                             viewport_input_controller_t& viewport,
                             editor_navigation_input_controller_t& navigation,
                             double viewport_delta_seconds) -> std::string;
private:
    auto current_stamp() const -> ui::request_stamp_t;
};

// Adds one Layer image event and the pointer input path that edits it.
struct bga_input_fixture_t : action_notification_fixture_t {
    viewport_input_controller_t viewport;
    editor_navigation_input_controller_t navigation;
private:
    std::unique_ptr<sys::compose_scene_cache_t> cache_storage_;
public:
    sys::compose_scene_cache_t& cache;

    bga_input_fixture_t();
    ~bga_input_fixture_t();
    auto input(WormUiComposeInputKind kind,
               ui::bga_lane_target_t lane = visual_event_kind_t::background) -> compose_input_request_t;
    void check_unchanged(std::uint64_t revision) const;
    auto dispatch_input(compose_input_request_t& value, double viewport_delta_seconds = 0) -> std::string;
};

} // namespace wormedit::compose_action_notification_test
