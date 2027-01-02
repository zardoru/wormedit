#pragma once

// The session that command dispatch tests edit: the area fixture's chart bound to a Compose
// workspace, its timing preview and its notifications. Only the frame-timing test program links it.

#include "application_commands_area_fixture.h"

#include <wormedit/core/command_registry.h>
#include <wormedit/core/notifications.h>
#include <wormedit/core/timing_lane_controller.h>
#include <wormedit/core/workspace.h>

#include <memory>
#include <optional>
#include <string>

namespace wormedit::sys {
struct application_command_state_t;
enum class application_command_kind_t;
} // namespace wormedit::sys

namespace wormedit::application_commands_test {

struct TimingInsertFixture {
    AreaFixture fixture;
    workspace_controller_t workspace;
    std::optional<editor_interaction_state_t> compose_state;
    std::optional<timing_lane_pseudonote_outcome_t> preview;
private:
    std::unique_ptr<sys::application_command_state_t> application_storage_;
public:
    sys::application_command_state_t& application_state;
    notification_center_t center;
    notification_sink_t sink{center};
    local_position_t cursor{measure_id_t{1}, 720};

    TimingInsertFixture();
    ~TimingInsertFixture();
    auto invoke(sys::application_command_kind_t kind) -> dispatch_outcome_t;
    auto latest_message() -> std::string;
};

// Runs a command by its registered ID, so availability policy applies as it does from a menu.
auto invoke_selection_command(TimingInsertFixture& fixture, std::string id, bool modal = false)
    -> command_dispatch_outcome_t;

} // namespace wormedit::application_commands_test
