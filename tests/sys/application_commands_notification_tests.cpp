// The notifications that dispatched commands post.

#include "application_commands_timing_fixture.h"
#include "session_window_overloads.h"
#include "sys/app/application_command_state.h"
#include "sys/app/semantic_layer_state.h"
#include "sys/commands/application_command_dispatch.h"
#include "sys/commands/application_commands.h"
#include "sys/preferences/external_player.h"

#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/core/notifications.h>

#include <catch2/catch_test_macros.hpp>

#include <string>
#include <vector>

using namespace wormedit::sys;
using namespace wormedit::application_commands_test;

namespace {
void check_undo_notification(const std::vector<wormedit::notification_entry_t>& entries) {
    CHECK(entries[1].message == "Nothing to undo.");
    CHECK(entries[1].severity == wormedit::notification_severity_t::info);
    CHECK(entries[1].source == wormedit::notification_source_t::edit);
}

void check_clear_notification(const std::vector<wormedit::notification_entry_t>& entries) {
    CHECK(entries[0].message == "Semantic-layer target cleared.");
    CHECK(entries[0].severity == wormedit::notification_severity_t::info);
}

void check_long_command_detail(const TimingInsertFixture& fixture, const std::string& message) {
    const auto entries = fixture.center.snapshot(1);
    REQUIRE(entries.size() == 1);
    CHECK(entries[0].message.size() == wormedit::notification_message_max_bytes);
    CHECK(entries[0].detail == message);
}

void check_long_command_classification(const TimingInsertFixture& fixture) {
    const auto entries = fixture.center.snapshot(1);
    REQUIRE(entries.size() == 1);
    CHECK(entries[0].severity == wormedit::notification_severity_t::error);
    CHECK(entries[0].source == wormedit::notification_source_t::document);
}

void check_success_current_line(const wormedit::notification_entry_t& entry) {
    CHECK(entry.message == "Semantic-layer membership updated.");
    CHECK(entry.severity == wormedit::notification_severity_t::success);
    CHECK(entry.source == wormedit::notification_source_t::edit);
}

} // namespace

TEST_CASE("application command posts ordered typed no-op and state-clear results",
          "[unit][sys][application_commands][notifications]") {
    TimingInsertFixture fixture;
    const auto original_revision = fixture.fixture.history.document.revision;
    const auto undo = fixture.invoke(application_command_kind_t::history_undo);
    REQUIRE(undo.value);
    const auto cleared = fixture.invoke(application_command_kind_t::semantic_layer_clear_target);
    REQUIRE(cleared.value);

    fixture.center.drain_inbox(wormedit::notification_time_t{0});
    const auto entries = fixture.center.snapshot(4);
    REQUIRE(entries.size() == 2);
    check_undo_notification(entries);
    check_clear_notification(entries);
    CHECK(fixture.fixture.history.document.revision == original_revision);
    CHECK(fixture.fixture.history.undo.empty());
}

TEST_CASE("semantic command success remains current after a navigation hint",
          "[unit][sys][application_commands][notifications]") {
    TimingInsertFixture fixture;
    auto& chart = fixture.fixture.history.document.charts.front();
    chart.semantic_layers = {
        {.id = wormedit::layer_id_t{7}, .name = "First", .color = {32, 64, 128, 255}},
        {.id = wormedit::layer_id_t{8}, .name = "Second", .color = {64, 128, 32, 255}}};
    fixture.compose_state->set_selected_notes({wormedit::object_id_t{1}, wormedit::object_id_t{2}});
    fixture.application_state.project.semantic_layer->semantic_layer_target = wormedit::layer_id_t{8};
    const auto applied = fixture.invoke(application_command_kind_t::semantic_layer_apply);
    REQUIRE(applied.value);
    fixture.sink.post(wormedit::notification_severity_t::hint,
                       wormedit::notification_source_t::input, "Navigation canceled.");
    fixture.center.drain_inbox(wormedit::notification_time_t{0});

    REQUIRE(fixture.center.current_line() != nullptr);
    check_success_current_line(*fixture.center.current_line());
}

TEST_CASE("external player commands dispatch once and leave feedback to the producer",
          "[unit][sys][application_commands][notifications]") {
    TimingInsertFixture fixture;
    int dispatched{};
    auto& services = fixture.application_state.services;
    services.external_player = [&](auto action) { dispatched += action == external_player_action_t::play_start; };
    services.open_in_osu = [&] { dispatched += 10; };
    REQUIRE(fixture.invoke(application_command_kind_t::transport_external_play_start).value);
    REQUIRE(fixture.invoke(application_command_kind_t::transport_open_in_osu).value);
    CHECK(dispatched == 11);
    fixture.center.drain_inbox(wormedit::notification_time_t{0});
    CHECK(fixture.center.size() == 0);
}

TEST_CASE("application command notification severity preserves original rejection diagnostic",
          "[unit][sys][application_commands][notifications]") {
    TimingInsertFixture fixture;
    const auto result = reject_application_command(fixture.sink, "Precondition was rejected.",
        wormedit::notification_severity_t::warning, wormedit::notification_source_t::edit);
    REQUIRE(result.diagnostics.size() == 1);
    CHECK(result.diagnostics.front().severity == wormedit::diagnostic_severity_t::error);
    CHECK_FALSE(result.value);
    fixture.center.drain_inbox(wormedit::notification_time_t{0});
    REQUIRE(fixture.center.current_line());
    CHECK(fixture.center.current_line()->severity == wormedit::notification_severity_t::warning);
}

TEST_CASE("application command rejection preserves long diagnostic detail", "[notifications]") {
    TimingInsertFixture fixture;
    const auto message = std::string(600, 'x');
    const auto original_revision = fixture.fixture.history.document.revision;
    const auto result = reject_application_command(
        fixture.sink, message, wormedit::notification_severity_t::error,
        wormedit::notification_source_t::document);
    REQUIRE(result.diagnostics.size() == 1);
    CHECK(result.diagnostics.front().code == wormedit::diagnostic_code_t::unsupported_feature);
    CHECK_FALSE(result.value);
    fixture.center.drain_inbox(wormedit::notification_time_t{0});
    check_long_command_detail(fixture, message);
    check_long_command_classification(fixture);
    CHECK(fixture.fixture.history.document.revision == original_revision);
}

TEST_CASE("Space and explicit stop commands keep routine feedback out of history", "[commands][notification][transient]") {
    using namespace wormedit;
    TimingInsertFixture fixture;
    auto& state = fixture.application_state;
    int stops{};
    test_transport_t transport{state, true};
    transport.hard_stop = [&] { ++stops; };
    SECTION("Space hard stop") {
        require_command(fixture.invoke(application_command_kind_t::transport_play_stop).value);
    }
    SECTION("explicit stop") {
        require_command(fixture.invoke(application_command_kind_t::transport_stop).value);
    }
    fixture.center.drain_inbox(notification_time_t{0});
    check_command(stops == 1);
    check_command(fixture.center.snapshot(256).empty());
    require_command(fixture.center.current_line() != nullptr);
    check_command(fixture.center.current_line()->message == "Audio preview stopped.");
    check_command(fixture.center.statistics().posted == 0);
}
