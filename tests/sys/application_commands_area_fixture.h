#pragma once

// The application command tests share this chart with a committed area selection. Its .cpp is part of
// both the core and the frame-timing test programs.

#include <wormedit/core/command.h>
#include <wormedit/core/interaction_state.h>

#include <memory>
#include <string>

namespace wormedit::application_commands_test {

void check_command(bool condition);
void require_command(bool condition);

struct area_request_t; // application_commands_area_request.h

struct AreaFixture {
    document_history_t history;
    editor_interaction_state_t state;
private:
    std::unique_ptr<area_request_t> action_storage_;
public:
    area_request_t& action;

    AreaFixture();
    ~AreaFixture();
    // Runs the production route of action.compose.kind, rejecting a stale stamp as Compose does.
    auto dispatch() -> std::string;
};

} // namespace wormedit::application_commands_test
