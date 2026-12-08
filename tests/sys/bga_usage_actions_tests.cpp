#include "sys/resources/bga_usage_actions.h"
#if defined(WORMEDIT_HAS_AUDIO_DECODER)
#include "compose_window_overloads_view.h"
#include "sys/app/application_command_state.h"
#endif
#include "ui/frontend/actions.h"
#include "sys/resources/bga_usage_view.h"
#include "../support/bga_usage_fixture.h"
#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
using namespace wormedit;
using namespace wormedit::sys;
namespace {
struct usage_fixture_t {
    document_history_t history = document_history_t::from(test::bga_usage_song());
    workspace_controller_t workspace = *workspace_controller_t::from(history.document).value;
    std::optional<editor_interaction_state_t> interaction;
    ui::bga_dock_request_t request{.selected_project = song_id_t{1}, .selected_resource = resource_id_t{20},
        .find_uses_open = true, .visible = true};
    ui::workspace_action_t action{};
    usage_fixture_t() {
        workspace.active_tab = workspace_tab_t::compose;
        const auto view = bga_usage_view_t::from(history.document, resource_id_t{20});
        action.kind = WORM_UI_WORKSPACE_ACTION_BGA_USAGE_ACTIVATE;
        action.bga_usage = {view.song, view.revision, view.resource, view.asset, view.rows.back().target};
    }
    auto activate() -> std::optional<std::string> {
        return dispatch_bga_usage_action(action.bga_usage, request, history, workspace, interaction);
    }
};
}
TEST_CASE("BGA use activation opens the exact chart cursor and event without document edits", "[sys][bga-usage]") {
    usage_fixture_t f;
    REQUIRE_FALSE(f.activate());
    CHECK(f.workspace.selected_chart == chart_id_t{8});
    REQUIRE(f.interaction);
    CHECK(f.interaction->cursor == local_position_t{measure_id_t{2}, 720});
    CHECK(f.interaction->selected_object_ids() == std::vector<editor_selection_object_t>{{editor_selection_object_kind_t::bga_event, object_id_t{35}}});
    CHECK(f.history.document.revision == 4);
}
TEST_CASE("BGA use navigation preserves resource selection and Undo history", "[sys][bga-usage]") {
    usage_fixture_t f;
    f.workspace.selected_visual_asset = asset_id_t{11};
    REQUIRE_FALSE(f.activate());
    CHECK(f.workspace.selected_visual_asset == asset_id_t{11});
    CHECK(f.request.selected_resource == resource_id_t{20});
    CHECK(f.interaction->bga_lane_visible);
    CHECK(f.history.undo.empty());
    CHECK(f.history.document.charts.back().bga_events.front().resource == resource_id_t{20});
}
TEST_CASE("BGA usage rejects stale deleted hidden or changed row identity atomically", "[sys][bga-usage]") {
    usage_fixture_t f;
    const auto change = GENERATE(0, 1, 2, 3, 4, 5, 6, 7);
    switch (change) {
    case 0: ++f.action.bga_usage.revision; break;
    case 1: f.history.document.charts.back().bga_events.clear(); break;
    case 2: f.request.selected_resource = resource_id_t{21}; break;
    case 3: f.request.visible = false; break;
    case 4: f.request.find_uses_open = false; break;
    case 5: f.history.document.resources.clear(); break;
    case 6: f.action.bga_usage.target.kind = visual_event_kind_t::poor; break;
    case 7: ++f.action.bga_usage.target.position.row; break;
    }
    const auto chart = f.workspace.selected_chart;
    CHECK(f.activate().has_value());
    CHECK(f.workspace.selected_chart == chart);
    CHECK_FALSE(f.interaction);
    CHECK(f.history.undo.empty());
}
TEST_CASE("BGA usage reveals the event lane while retaining an existing chart view", "[sys][bga-usage]") {
    usage_fixture_t f;
    REQUIRE_FALSE(f.activate());
    f.interaction->bga_lane_visible = false;
    f.interaction->bga_hidden_lane_mask = editor_bga_lane_mask_all;
    const auto lane = editor_bga_lane_index(f.action.bga_usage.target.kind);
    REQUIRE(lane);
    f.interaction->active_snap_denominator = 8;
    REQUIRE_FALSE(f.activate());
    CHECK(f.interaction->bga_lane_visible);
    CHECK(f.interaction->bga_hidden_lane_mask == (editor_bga_lane_mask_all & ~(1U << *lane)));
    CHECK(f.interaction->active_snap_denominator == 8);
}
TEST_CASE("BGA use activation selects every modeled event lane ", "[sys][bga-usage]") {
    usage_fixture_t f;
    const auto index = GENERATE(0U, 1U, 2U, 3U, 4U);
    f.action.bga_usage.target = bga_usage_view_t::from(f.history.document, resource_id_t{20}).rows[index].target;
    REQUIRE_FALSE(f.activate());
    CHECK(f.interaction->cursor == f.action.bga_usage.target.position);
    CHECK(f.interaction->selected_object_ids().front().id == f.action.bga_usage.target.event);
}
TEST_CASE("BGA video usage activates through the base event lane", "[sys][bga-usage]") {
    usage_fixture_t f;
    f.request.selected_resource = resource_id_t{22};
    const auto view = bga_usage_view_t::from(f.history.document, resource_id_t{22});
    f.action.bga_usage = {view.song, view.revision, view.resource, view.asset, view.rows.front().target};
    REQUIRE_FALSE(f.activate());
    CHECK(f.interaction->chart == chart_id_t{7});
    CHECK(f.interaction->selected_object_ids().front().id == object_id_t{34});
    CHECK(f.history.document.revision == 4);
}

#if defined(WORMEDIT_HAS_AUDIO_DECODER)
namespace {
void check_bga_cleanup(bool value) { CHECK(value); }
void require_bga_cleanup(bool value) { REQUIRE(value); }
} // namespace

TEST_CASE("Compose BGA cleanup keeps referenced resources and rejects stale actions", "[sys][bga][remove]") {
    usage_fixture_t fixture;
    notification_center_t center;
    notification_sink_t sink{center};
    application_command_state_t application;
    fixture.interaction.emplace();
    fixture.interaction->chart = *fixture.workspace.selected_chart;
    const compose_action_inputs_t inputs{{fixture.history, fixture.workspace, sink},
                                         {application, fixture.interaction}};
    ui::workspace_action_t action{};
    action.compose.kind = WORM_UI_COMPOSE_ACTION_REMOVE_UNUSED_BGA;
    action.stamp.chart_id = fixture.interaction->chart;
    require_bga_cleanup(dispatch_compose_view_action(action, inputs, *fixture.interaction, 800, false) ==
            stale_action_message("Compose view action"));
    check_bga_cleanup(fixture.history.undo.empty());
    check_bga_cleanup(std::ranges::contains(fixture.history.document.resources, resource_id_t{23}, &resource_entry_t::id));
    center.drain_inbox(notification_time_t{0});
    const auto entries = center.snapshot(notification_capacity);
    require_bga_cleanup(entries.size() == 1);
    check_bga_cleanup(entries.front().severity == notification_severity_t::warning);
    check_bga_cleanup(entries.front().source == notification_source_t::edit);

    action.stamp.document_revision = fixture.history.document.revision;
    check_bga_cleanup(dispatch_compose_view_action(action, inputs, *fixture.interaction, 800, false) ==
          "Removed 1 unused BGA resources.");
    check_bga_cleanup(fixture.history.document.resources.size() == 3);
    check_bga_cleanup(std::ranges::contains(fixture.history.document.resources, resource_id_t{20}, &resource_entry_t::id));
    require_bga_cleanup(fixture.history.undo.size() == 1);
    require_bga_cleanup(undo_document_command(fixture.history));
    check_bga_cleanup(std::ranges::contains(fixture.history.document.resources, resource_id_t{23}, &resource_entry_t::id));
}
#endif
