// Lane profile assignment and layout switches.

#include "../support/workspace_result_assertions.h"
#include "application_dispatch_fixture.h"
#include "compose_action_notification_fixture.h"

#include <wormedit/core/command.h>
#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/core/lane_profile_switch.h>
#include <wormedit/core/workspace.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string_view>

using namespace wormedit;
using namespace wormedit::sys;
using namespace wormedit::compose_action_notification_test;

namespace {
auto same_bgm_event(const bgm_event_t& left, const bgm_event_t& right) -> bool {
    return left.id == right.id && left.position == right.position &&
        left.source_lane == right.source_lane && left.sound == right.sound &&
        left.sound_channel_event == right.sound_channel_event &&
        left.structural_slot == right.structural_slot && left.branch == right.branch &&
        left.semantic_layers == right.semantic_layers;
}

} // namespace

TEST_CASE("Compose lane profile dispatcher creates the first BGM-only layout",
          "[compose-action-notifications][lane-profile]") {
    action_notification_fixture_t fixture;
    auto& charts = fixture.history.document.charts;
    charts.front().lane_layouts.clear();
    charts.front().input_profile.bindings.clear();
    const auto choices = lane_profile_choices();
    const auto bms7k = make_bms_7k_profile();
    const auto target = std::ranges::find(choices, bms7k.layout.profile_id, [](const auto& profile) {
        return std::string_view{profile.layout.profile_id};
    });
    REQUIRE(target != choices.end());
    auto action = fixture.action(WORM_UI_COMPOSE_ACTION_SET_LANE_PROFILE);
    action.compose.chart.lane_profile_index = static_cast<std::uint32_t>(target - choices.begin());
    CHECK(fixture.dispatch(action).starts_with("Lane profile set to "));
    REQUIRE(charts.front().lane_layouts.size() == 1);
    CHECK(charts.front().lane_layouts.front().layout.profile_id == bms7k.layout.profile_id);
    CHECK_FALSE(charts.front().input_profile.bindings.empty());
}

TEST_CASE("initial BGM-only profile assignment preserves its BGM event",
          "[compose-action-notifications][lane-profile]") {
    action_notification_fixture_t fixture;
    auto& charts = fixture.history.document.charts;
    charts.front().lane_layouts.clear();
    charts.front().input_profile.bindings.clear();
    charts.front().bgm_source_lanes = {{.id = object_id_t{20}, .name = "BGM", .source_order = 0}};
    charts.front().measures.front().bgm_events = {{.id = object_id_t{21},
        .position = {measure_id_t{1}, 120}, .source_lane = object_id_t{20}}};
    const auto original_id = charts.front().measures.front().bgm_events.front().id;
    const auto choices = lane_profile_choices();
    const auto bms7k = make_bms_7k_profile();
    const auto target = std::ranges::find(choices, bms7k.layout.profile_id, [](const auto& profile) {
        return std::string_view{profile.layout.profile_id};
    });
    REQUIRE(target != choices.end());
    auto action = fixture.action(WORM_UI_COMPOSE_ACTION_SET_LANE_PROFILE);
    action.compose.chart.lane_profile_index = static_cast<std::uint32_t>(target - choices.begin());
    REQUIRE(fixture.dispatch(action).starts_with("Lane profile set to "));
    REQUIRE(charts.front().measures.front().bgm_events.size() == 1);
    CHECK(charts.front().measures.front().bgm_events.front().id == original_id);
    CHECK(charts.front().measures.front().bgm_events.front().position.row == 120);
}

TEST_CASE("undo removes an initial BGM-only lane profile without changing BGM",
          "[compose-action-notifications][lane-profile]") {
    action_notification_fixture_t fixture;
    auto& charts = fixture.history.document.charts;
    charts.front().lane_layouts.clear();
    charts.front().input_profile.bindings.clear();
    charts.front().bgm_source_lanes = {{.id = object_id_t{20}, .name = "BGM", .source_order = 0}};
    charts.front().measures.front().bgm_events = {{.id = object_id_t{21},
        .position = {measure_id_t{1}, 120}, .source_lane = object_id_t{20}}};
    const auto original_id = charts.front().measures.front().bgm_events.front().id;
    auto action = fixture.action(WORM_UI_COMPOSE_ACTION_SET_LANE_PROFILE);
    const auto choices = lane_profile_choices();
    const auto bms7k = make_bms_7k_profile();
    const auto target = std::ranges::find(choices, bms7k.layout.profile_id, [](const auto& profile) {
        return std::string_view{profile.layout.profile_id};
    });
    require_action(target != choices.end());
    action.compose.chart.lane_profile_index = static_cast<std::uint32_t>(target - choices.begin());
    require_action(fixture.dispatch(action).starts_with("Lane profile set to "));
    require_action(fixture.history.undo.size() == 1);
    require_action(undo_document_command(fixture.history));
    check_action(charts.front().lane_layouts.empty());
    require_action(charts.front().measures.front().bgm_events.size() == 1);
    check_action(charts.front().measures.front().bgm_events.front().id == original_id);
}

TEST_CASE("Compose lane profile picker retains the active gesture warning without a layout",
          "[compose-action-notifications][lane-profile]") {
    action_notification_fixture_t fixture;
    fixture.history.document.charts.front().lane_layouts.clear();
    fixture.capture_hold();
    const auto action = fixture.action(WORM_UI_COMPOSE_ACTION_SET_LANE_PROFILE);
    check_action(fixture.dispatch(action) ==
        "Finish or cancel the active Compose gesture before changing the lane profile.");
    CHECK(fixture.history.undo.empty());
    CHECK(fixture.history.document.charts.front().lane_layouts.empty());
}

TEST_CASE("BGM-only workspace boundary applies the emitted first-profile action",
          "[compose-action-notifications][lane-profile]") {
    action_notification_fixture_t fixture;
    auto& chart = fixture.history.document.charts.front();
    chart.lane_layouts.clear();
    chart.input_profile.bindings.clear();
    chart.bgm_source_lanes = {{.id = object_id_t{20}, .name = "BGM", .source_order = 0}};
    chart.measures.front().bgm_events = {{.id = object_id_t{21},
        .position = {measure_id_t{1}, 120}, .source_lane = object_id_t{20}}};
    const auto original_bgm = chart.measures.front().bgm_events.front();
    const auto choices = lane_profile_choices();
    const auto target = std::ranges::find(choices, "bms-10k-scratchless", [](const auto& choice) {
        return std::string_view{choice.layout.profile_id};
    });
    REQUIRE(target != choices.end());
    auto action = fixture.action(WORM_UI_COMPOSE_ACTION_SET_LANE_PROFILE);
    action.compose.chart.lane_profile_index = static_cast<std::uint32_t>(target - choices.begin());
    std::optional<editor_interaction_state_t> interaction;
    require_action(fixture.dispatch_workspace(action, interaction));
    const auto& applied_chart = fixture.history.document.charts.front();
    require_action(applied_chart.lane_layouts.size() == 1);
    check_action(applied_chart.lane_layouts.front().layout.profile_id == "bms-10k-scratchless");
    check_action((applied_chart.lane_layouts.front().position == local_position_t{measure_id_t{1}, 0}));
    check_action_false(applied_chart.input_profile.bindings.empty());
    require_action(applied_chart.measures.front().bgm_events.size() == 1);
    check_action(same_bgm_event(applied_chart.measures.front().bgm_events.front(), original_bgm));
    require_action(fixture.history.undo.size() == 1);
    require_action(undo_document_command(fixture.history));
    const auto& undone_chart = fixture.history.document.charts.front();
    check_action(undone_chart.lane_layouts.empty());
    check_action(same_bgm_event(undone_chart.measures.front().bgm_events.front(), original_bgm));
}

TEST_CASE("BGM-only workspace boundary inserts an initial layout profile",
          "[compose-action-notifications][lane-profile]") {
    action_notification_fixture_t fixture;
    auto& chart = fixture.history.document.charts.front();
    chart.lane_layouts.clear();
    chart.input_profile.bindings.clear();
    auto action = fixture.action(WORM_UI_COMPOSE_ACTION_APPLY_LANE_LAYOUT_PROFILE);
    action.compose.measure.number = 1;
    action.compose.chart.lane_layout_profile_id = "bms-10k-scratchless";
    std::optional<editor_interaction_state_t> interaction;
    require_action(fixture.dispatch_workspace(action, interaction));
    const auto& applied_chart = fixture.history.document.charts.front();
    require_action(applied_chart.lane_layouts.size() == 1);
    check_action(applied_chart.lane_layouts.front().layout.profile_id == "bms-10k-scratchless");
    check_action_false(applied_chart.input_profile.bindings.empty());
    check_action(fixture.history.undo.size() == 1);
}

TEST_CASE("No-state first-profile workspace action rejects stale and existing layouts",
          "[compose-action-notifications][lane-profile]") {
    action_notification_fixture_t fixture;
    auto& chart = fixture.history.document.charts.front();
    chart.lane_layouts.clear();
    auto action = fixture.action(WORM_UI_COMPOSE_ACTION_SET_LANE_PROFILE);
    std::optional<editor_interaction_state_t> interaction;
    SECTION("wrong chart") { ++action.stamp.chart_id.value; }
    SECTION("stale revision") { --action.stamp.document_revision; }
    SECTION("chart already has a layout") {
        chart.lane_layouts = action_notification_song().charts.front().lane_layouts;
    }
    const auto revision = fixture.history.document.revision;
    require_action(fixture.dispatch_workspace(action, interaction));
    check_action(fixture.history.document.revision == revision);
    check_action(fixture.history.undo.empty());
    const auto entries = fixture.entries();
    require_action(entries.size() == 1);
    check_action(entries.front().severity == notification_severity_t::warning);
    check_action(chart.lane_layouts.empty() == (action.stamp.chart_id.value != fixture.state.chart.value ||
        action.stamp.document_revision != revision));
}

TEST_CASE("Created seven-key layout dispatches a compatible profile without moving notes",
          "[compose-action-notifications][lane-profile][compatible-layout]") {
    action_notification_fixture_t fixture;
    const auto profile = make_osu_mania_profile(7);
    require_action(profile.has_value());
    auto& chart = fixture.history.document.charts.front();
    chart.lane_layouts.front().layout = profile->layout;
    chart.lane_layouts.front().layout.profile_id = "created-7k";
    chart.input_profile = profile->input;
    chart.measures.front().notes = {{.id = object_id_t{30}, .position = {measure_id_t{1}, 240},
                                    .lane = lane_id_t{3}}};
    auto action = fixture.action(WORM_UI_COMPOSE_ACTION_SET_LANE_PROFILE);
    action.compose.chart.lane_profile_index = 0;
    check_action(fixture.dispatch(action) == "Lane profile set to 7K.");
    const auto& updated = fixture.history.document.charts.front();
    check_action(updated.lane_layouts.front().layout.profile_id == "osu-mania-7k");
    check_action(updated.measures.front().notes.front().lane == lane_id_t{3});
    check_action(updated.measures.front().notes.front().position.row == 240);
    check_action(fixture.history.undo.size() == 1);
    require_action(undo_document_command(fixture.history));
    check_action(fixture.history.document.charts.front().lane_layouts.front().layout.profile_id == "created-7k");
}

TEST_CASE("Late lane-layout rejection rebinds an already materialized virtual measure",
          "[compose-action-notifications][compose-outcome]") {
    action_notification_fixture_t fixture;
    fixture.history.document.charts.front().source_family = format_family_t::bms;
    fixture.history = document_history_t::from(fixture.history.document);
    wormedit::test::require_workspace_result(rebind_workspace(fixture.workspace, fixture.history));
    auto action = fixture.action(WORM_UI_COMPOSE_ACTION_APPLY_LANE_LAYOUT_PROFILE);
    action.compose.measure.number = 2;
    check_action(fixture.dispatch(action) == "Choose a lane layout profile first.");
    check_action(fixture.history.document.charts.front().measures.size() == 2);
    check_action(fixture.history.undo.size() == 1);
    check_action(fixture.workspace.document_revision == fixture.history.document.revision);
    check_action(fixture.workspace.history.undo_depth == 1);
    const auto entries = fixture.entries();
    require_action(entries.size() == 1);
    check_action(entries.front().severity == notification_severity_t::warning);
}
