#include "application_commands_timing_fixture.h"
#include "../support/workspace_result_assertions.h"
#include "application_dispatch_fixture.h"

#include <wormedit/core/interaction_dispatch.h>

#include <catch2/catch_test_macros.hpp>

#include <utility>

namespace wormedit::application_commands_test {

TimingInsertFixture::TimingInsertFixture()
    : application_storage_{std::make_unique<sys::application_command_state_t>()},
      application_state{*application_storage_} {
    auto& chart = fixture.history.document.charts.front();
    chart.scrolls.push_back({.id = object_id_t{103},
                             .position = {measure_id_t{1}, 600},
                             .multiplier = {3, 2}});
    const auto moved = dispatch_editor_action(
        fixture.history, fixture.state,
        jump_edit_cursor_action_t{cursor, fixture.history.document.revision});
    REQUIRE(moved.accepted);
    const auto workspace_result = workspace_controller_t::from(fixture.history);
    test::require_workspace_result(workspace_result);
    workspace = *workspace_result.value;
    workspace.active_tab = workspace_tab_t::compose;
    workspace.selected_chart = chart.id;
    compose_state = fixture.state;
}

TimingInsertFixture::~TimingInsertFixture() = default;

auto TimingInsertFixture::invoke(sys::application_command_kind_t kind) -> dispatch_outcome_t {
    return sys::invoke_application_command({.kind = kind}, fixture.history, workspace, compose_state,
                                           preview, application_state, sink);
}

auto TimingInsertFixture::latest_message() -> std::string {
    center.drain_inbox(notification_time_t{0});
    const auto entries = center.snapshot(1);
    return entries.empty() ? std::string{} : entries.front().message;
}

auto invoke_selection_command(TimingInsertFixture& fixture, std::string id, bool modal)
    -> command_dispatch_outcome_t {
    const auto registry = command_registry_t::from([&](const command_invocation_context_t& context) {
        const auto parsed = sys::parse_application_command(context.command.value);
        if (!parsed) return dispatch_outcome_t{};
        return fixture.invoke(parsed->kind);
    });
    return invoke_command(registry, {std::move(id)}, {.modal_active = modal, .workspace_active = true,
        .active_tab = workspace_tab_t::compose, .visible_tabs = {workspace_tab_t::compose}});
}

} // namespace wormedit::application_commands_test
