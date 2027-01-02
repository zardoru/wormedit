// BGA lane input, placement and visibility.

#include "compose_action_notification_fixture.h"

#include <wormedit/core/command.h>
#include <wormedit/core/interaction_dispatch.h>

#include <catch2/catch_test_macros.hpp>

#include <string>

using namespace wormedit;
using namespace wormedit::sys;
using namespace wormedit::compose_action_notification_test;

TEST_CASE("BGA production input changes Layer to Layer 2 with one undo", "[bga][compose-input]") {
    bga_input_fixture_t fixture;
    auto input = fixture.input(WORM_UI_COMPOSE_INPUT_BGA_EVENT_MOVE, visual_event_kind_t::layer2);
    INFO(fixture.dispatch_input(input));
    require_action(fixture.history.undo.size() == 1);
    const auto& event = fixture.history.document.charts.front().bga_events.front();
    check_action(event.kind == visual_event_kind_t::layer2);
    check_action(event.resource == resource_id_t{31});
    check_action(event.position == local_position_t{measure_id_t{1}, 240});
    require_action(undo_document_command(fixture.history));
    check_action(fixture.history.document.charts.front().bga_events.front().kind == visual_event_kind_t::layer);
}

TEST_CASE("BGA production dock placement targets Layer 2", "[bga][compose-input]") {
    bga_input_fixture_t fixture;
    auto input = fixture.input(WORM_UI_COMPOSE_INPUT_RESOURCE_POINTER_PLACE, visual_event_kind_t::layer2);
    input.input.compose_inputs[0].object_id.value = 31;
    INFO(fixture.dispatch_input(input));
    require_action(fixture.history.undo.size() == 1);
    require_action(fixture.history.document.charts.front().bga_events.size() == 2);
    check_action(fixture.history.document.charts.front().bga_events.back().kind == visual_event_kind_t::layer2);
}

TEST_CASE("BGA lane reveal is view-only and rejects an unsupported kind", "[bga][compose-input]") {
    bga_input_fixture_t fixture;
    const auto revision = fixture.history.document.revision;
    for (const auto kind : {visual_event_kind_t::background, visual_event_kind_t::layer,
                            visual_event_kind_t::layer2, visual_event_kind_t::poor}) {
        auto reveal = fixture.input(WORM_UI_COMPOSE_INPUT_BGA_LANE_REVEAL, kind);
        fixture.dispatch_input(reveal);
        check_action(fixture.history.document.revision == revision);
        check_action(fixture.history.undo.empty());
    }
    check_action(fixture.state.bga_revealed_lane_mask == 15);
    auto invalid = fixture.input(WORM_UI_COMPOSE_INPUT_BGA_LANE_REVEAL, visual_event_kind_t::storyboard);
    fixture.dispatch_input(invalid);
    check_action(fixture.state.bga_revealed_lane_mask == 15);
    check_action(fixture.history.undo.empty());
}

TEST_CASE("BGA lane visibility can hide and restore an authored lane", "[bga][compose-input]") {
    bga_input_fixture_t fixture;
    const auto revision = fixture.history.document.revision;
    const auto& chart = fixture.history.document.charts.front();
    auto hide = fixture.input(WORM_UI_COMPOSE_INPUT_BGA_LANE_HIDE, visual_event_kind_t::layer);
    fixture.dispatch_input(hide);
    check_action(editor_bga_visible_lane_mask(chart, fixture.state.bga_revealed_lane_mask,
                                             fixture.state.bga_hidden_lane_mask) == 4);
    auto reveal = fixture.input(WORM_UI_COMPOSE_INPUT_BGA_LANE_REVEAL, visual_event_kind_t::layer);
    fixture.dispatch_input(reveal);
    check_action(editor_bga_visible_lane_mask(chart, fixture.state.bga_revealed_lane_mask,
                                             fixture.state.bga_hidden_lane_mask) == 6);
    fixture.check_unchanged(revision);
}

TEST_CASE("BGA production invalid and stale move payloads preserve state", "[bga][compose-input]") {
    bga_input_fixture_t fixture;
    const auto revision = fixture.history.document.revision;
    auto invalid = fixture.input(WORM_UI_COMPOSE_INPUT_BGA_EVENT_MOVE, wormedit::ui::bga_lane_miss_t{});
    fixture.dispatch_input(invalid);
    invalid = fixture.input(WORM_UI_COMPOSE_INPUT_BGA_EVENT_MOVE, visual_event_kind_t::layer2);
    invalid.input.compose_inputs[0].timing_chart_id.value = 99;
    fixture.dispatch_input(invalid);
    invalid = fixture.input(WORM_UI_COMPOSE_INPUT_BGA_EVENT_MOVE, visual_event_kind_t::layer2);
    invalid.stamp.document_revision = revision + 1;
    fixture.dispatch_input(invalid);
    fixture.check_unchanged(revision);
    check_action(fixture.state.selected_object_ids().size() == 1);
}

TEST_CASE("BGA production video overlay placement and replacement reject unchanged", "[bga][compose-input]") {
    bga_input_fixture_t fixture;
    const auto revision = fixture.history.document.revision;
    auto input = fixture.input(WORM_UI_COMPOSE_INPUT_RESOURCE_POINTER_PLACE, visual_event_kind_t::layer2);
    input.input.compose_inputs[0].object_id.value = 32;
    check_action(fixture.dispatch_input(input).find("Video can only") != std::string::npos);
    input = fixture.input(WORM_UI_COMPOSE_INPUT_RESOURCE_POINTER_REPLACE, visual_event_kind_t::layer);
    input.input.compose_inputs[0].object_id.value = 32;
    input.input.compose_inputs[0].lane_id.value = 41;
    check_action(fixture.dispatch_input(input).find("Video can only") != std::string::npos);
    fixture.check_unchanged(revision);
}

TEST_CASE("Compose BGA no-op remains producer-owned and posts info once", "[compose-action-notifications]") {
    action_notification_fixture_t fixture;
    const auto revision = fixture.history.document.revision;
    check_action(fixture.dispatch(fixture.action(WORM_UI_COMPOSE_ACTION_REMOVE_UNUSED_BGA)) == "No unused BGA resources.");
    const auto entries = fixture.entries();
    require_action(entries.size() == 1);
    check_action(entries.front().severity == notification_severity_t::info);
    check_action(entries.front().source == notification_source_t::edit);
    check_action(entries.front().count == 1);
    check_action(fixture.history.document.revision == revision);
    check_action(fixture.history.undo.empty());
}

TEST_CASE("BGA visibility reveals an empty base lane on the first click without a document edit",
          "[compose-action-notifications][bga][bga-visibility]") {
    action_notification_fixture_t fixture;
    const auto revision = fixture.history.document.revision;
    check_action(editor_bga_visible_lane_mask(fixture.history.document.charts.front(), 0) == 0);
    check_action(fixture.dispatch(fixture.action(WORM_UI_COMPOSE_ACTION_TOGGLE_BGA_LANE_VISIBILITY)) ==
        "BGA lane shown.");
    check_action(fixture.state.bga_lane_visible);
    check_action(fixture.state.bga_revealed_lane_mask == 1);
    check_action(fixture.dispatch(fixture.action(WORM_UI_COMPOSE_ACTION_TOGGLE_BGA_LANE_VISIBILITY)) ==
        "BGA lane hidden.");
    check_action(!fixture.state.bga_lane_visible);
    check_action(fixture.dispatch(fixture.action(WORM_UI_COMPOSE_ACTION_TOGGLE_BGA_LANE_VISIBILITY)) ==
        "BGA lane shown.");
    check_action(fixture.state.bga_revealed_lane_mask == 1);
    check_action(fixture.history.document.revision == revision);
    check_action(fixture.history.undo.empty());
    check_action(fixture.history.document.charts.front().bga_events.empty());
}

TEST_CASE("BGA visibility preserves authored and revealed kinds and rejects pending gestures",
          "[compose-action-notifications][bga][bga-visibility]") {
    bga_input_fixture_t fixture;
    const auto revision = fixture.history.document.revision;
    const auto mask = fixture.state.bga_revealed_lane_mask;
    check_action(fixture.dispatch(fixture.action(WORM_UI_COMPOSE_ACTION_TOGGLE_BGA_LANE_VISIBILITY)) ==
        "BGA lane hidden.");
    check_action(fixture.dispatch(fixture.action(WORM_UI_COMPOSE_ACTION_TOGGLE_BGA_LANE_VISIBILITY)) ==
        "BGA lane shown.");
    check_action(fixture.state.bga_revealed_lane_mask == mask);
    fixture.capture_hold();
    check_action(fixture.dispatch(fixture.action(WORM_UI_COMPOSE_ACTION_TOGGLE_BGA_LANE_VISIBILITY)).find("Finish or cancel") != std::string::npos);
    check_action(fixture.state.bga_lane_visible);
    check_action(fixture.history.document.revision == revision);
    check_action(fixture.history.undo.empty());
    check_action(fixture.history.document.charts.front().bga_events.size() == 1);
}
