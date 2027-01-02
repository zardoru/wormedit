#include "editor_scene_assertions.h"
#include "editor_scene_fixture.h"
#include "../support/stale_action_assertions.h"
#include <wormedit/core/editor_scene.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <memory>
#include <variant>
#include <vector>

using wormedit::test::lane;
using wormedit::test::scene_chart;
using wormedit::test::view;
using wormedit::test::has_code;

namespace {

auto make_stale_scene_preview(int kind) -> wormedit::editor_interaction_view_model_t {
    using namespace wormedit;
    auto result = view();
    switch (kind) {
    case 0:
        result.active_gesture = proposal_t<pending_note_duration_gesture_t, document_stamp_t>{
            .stamp = document_stamp_t::from(8), .payload = {
            .reference_note = object_id_t{11}, .notes = {object_id_t{11}},
            .preview_end = {measure_id_t{2}, 0},
            .preview = {{object_id_t{11}, note_kind_t::hold, local_position_t{measure_id_t{2}, 0}}}}};
        break;
    case 1:
        result.active_gesture = wormedit::proposal_t<wormedit::hold_gesture_preview_t, wormedit::document_stamp_t>{.stamp = wormedit::document_stamp_t::from(8), .payload = {.primary_hold = wormedit::pending_hold_t{.position = {measure_id_t{2}, 0}, .lane = lane_id_t{1},
             .preview_end = local_position_t{measure_id_t{2}, 240}}}};
        break;
    case 2:
        result.pending_virtual_hold = editor_interaction_view_model_t::virtual_hold_preview_t{
            .anchor_row = 0, .end_row = 240, .head_row = 0, .tail_row = 240,
            .lane = lane_id_t{1}, .document_revision = 8, .adds_note = true};
        break;
    case 3:
        result.active_gesture = wormedit::proposal_t<wormedit::pending_note_move_gesture_t, wormedit::document_stamp_t>{
        .stamp = wormedit::document_stamp_t::from(8), .payload = {
            .reference_note = object_id_t{11}, .notes = {object_id_t{11}},
            .preview_position = {measure_id_t{2}, 240},
            .preview = {{object_id_t{11}, lane_id_t{2}, local_position_t{measure_id_t{2}, 240},
                         local_position_t{measure_id_t{2}, 720}}}}};
        break;
    case 4:
        result.active_gesture = note_paint_gesture_preview_t{
            .stamp = wormedit::document_stamp_t::from(8), .targets = std::make_shared<const std::vector<note_paint_target_t>>(
                std::vector<note_paint_target_t>{{.lane = lane_id_t{1}, .position = {measure_id_t{1}, 720}}})};
        break;
    }
    return result;
}

} // namespace

TEST_CASE("Field scene preview expiry keeps hold duration move and paint guards",
          "[unit][core][editor-scene][captured-preview-stamp]") {
    const auto kind = GENERATE(0, 1, 2, 3, 4);
    auto chart = scene_chart();
    chart.source_family = wormedit::format_family_t::bms;
    const auto built = wormedit::build_editor_field_scene_index(chart, 7);
    REQUIRE(std::holds_alternative<wormedit::editor_field_scene_index_t>(built));
    const auto result = wormedit::editor_field_scene_view_t::from(
        chart, std::get<wormedit::editor_field_scene_index_t>(built),
        make_stale_scene_preview(kind),
        {.field_left_pixels = 10, .field_width_pixels = 200, .include_virtual_bms_tail = true});
    REQUIRE_FALSE(result);
    wormedit::test::check_stale_action_message(result.diagnostics, "Field scene preview");
}

TEST_CASE("virtual BMS hold preview draws its normalized union and subdued origins",
          "[unit][core][editor-scene][virtual-canvas][hold-preview]") {
    auto chart = scene_chart();
    chart.source_family = wormedit::format_family_t::bms;
    chart.measures[1].notes.push_back({.id = wormedit::object_id_t{200},
                                       .position = {wormedit::measure_id_t{2}, 600},
                                       .lane = wormedit::lane_id_t{1},
                                       .kind = wormedit::note_kind_t::hold,
                                       .end = wormedit::local_position_t{
                                           wormedit::measure_id_t{2}, 900}});
    chart.measures[1].notes.push_back({.id = wormedit::object_id_t{201},
                                       .position = {wormedit::measure_id_t{2}, 480},
                                       .lane = wormedit::lane_id_t{1},
                                       .kind = wormedit::note_kind_t::hold,
                                       .end = wormedit::local_position_t{
                                           wormedit::measure_id_t{2}, 600}});
    const auto built = wormedit::build_editor_field_scene_index(chart, 7);
    REQUIRE(std::holds_alternative<wormedit::editor_field_scene_index_t>(built));
    auto visible = view();
    visible.viewport_scroll_pixels = 288.0;
    visible.virtual_bms_cursor_row = 1'920;
    visible.pending_virtual_hold =
        wormedit::editor_interaction_view_model_t::virtual_hold_preview_t{
            .anchor_row = 1'920,
            .end_row = 1'680,
            .head_row = 1'440,
            .tail_row = 1'920,
            .lane = wormedit::lane_id_t{1},
            .document_revision = 7,
            .removals = std::make_shared<const std::vector<wormedit::object_id_t>>(
                std::vector<wormedit::object_id_t>{wormedit::object_id_t{200},
                                                   wormedit::object_id_t{201}}),
            .adds_note = true};
    const auto projected = wormedit::editor_field_scene_view_t::from(
        chart, std::get<wormedit::editor_field_scene_index_t>(built), visible,
        {.field_left_pixels = 10.0, .field_width_pixels = 200.0, .include_virtual_bms_tail = true});
    REQUIRE(projected);
    CHECK(std::ranges::any_of(projected.scene->hold_bodies, [](const auto& body) {
        return body.proposal_ghost && body.bounds.top == Catch::Approx(0.0) &&
               body.bounds.bottom == Catch::Approx(96.0);
    }));
    CHECK(std::ranges::any_of(projected.scene->note_endpoints, [](const auto& endpoint) {
        return endpoint.note == wormedit::object_id_t{201} && endpoint.proposal_origin;
    }));
}

TEST_CASE("keyboard hold previews cross from authored rows into virtual BMS measures",
          "[unit][core][editor-scene][virtual-canvas][hold-preview]") {
    auto chart = scene_chart();
    chart.source_family = wormedit::format_family_t::bms;
    const auto built = wormedit::build_editor_field_scene_index(chart, 7);
    REQUIRE(std::holds_alternative<wormedit::editor_field_scene_index_t>(built));
    auto visible = view();
    visible.viewport_scroll_pixels = 288.0;
    visible.active_gesture = wormedit::proposal_t<wormedit::hold_gesture_preview_t, wormedit::document_stamp_t>{.stamp = wormedit::document_stamp_t::from(7), .payload = {.primary_hold = wormedit::pending_hold_t{
        .position = {wormedit::measure_id_t{2}, 720},
        .lane = wormedit::lane_id_t{1},

        .preview_canvas_row = 2'160,
        .gesture_source = wormedit::hold_gesture_source_t::keyboard_lane}}};
    for (const auto lane_id : {wormedit::lane_id_t{1}, wormedit::lane_id_t{2}}) {
        visible.pending_canvas_keyboard_holds.push_back({
            .anchor_row = 1'680,
            .end_row = 2'160,
            .head_row = 1'680,
            .tail_row = 2'160,
            .lane = lane_id,
            .document_revision = 7,
            .removals = std::make_shared<const std::vector<wormedit::object_id_t>>(),
            .adds_note = true});
    }
    const auto projected = wormedit::editor_field_scene_view_t::from(
        chart, std::get<wormedit::editor_field_scene_index_t>(built), visible,
        {.field_left_pixels = 10.0, .field_width_pixels = 200.0, .include_virtual_bms_tail = true});
    REQUIRE(projected);
    CHECK(std::ranges::count_if(projected.scene->hold_bodies, [](const auto& body) {
              return body.proposal_ghost;
          }) == 2);
}

TEST_CASE("field scene composes visible paint previews across measure and layout boundaries",
          "[unit][core][editor-scene][paint]") {
    const auto chart = scene_chart();
    const auto built = wormedit::build_editor_field_scene_index(chart, 7);
    REQUIRE(std::holds_alternative<wormedit::editor_field_scene_index_t>(built));
    auto scene_view = view();
    scene_view.active_gesture = wormedit::note_paint_gesture_preview_t{
        .stamp = wormedit::document_stamp_t::from(7),
        .targets = std::make_shared<const std::vector<wormedit::note_paint_target_t>>(
            std::vector<wormedit::note_paint_target_t>{
                {.lane = wormedit::lane_id_t{1}, .position = {wormedit::measure_id_t{1}, 720}},
                {.lane = wormedit::lane_id_t{1}, .position = {wormedit::measure_id_t{2}, 240}},
            }),
    };

    const auto result = wormedit::editor_field_scene_view_t::from(
        chart, std::get<wormedit::editor_field_scene_index_t>(built), scene_view,
        {.field_left_pixels = 10.0, .field_width_pixels = 200.0});
    REQUIRE(result);
    REQUIRE(result.scene->note_endpoints.size() == 4);
    const auto first = std::ranges::find_if(result.scene->note_endpoints, [](const auto& endpoint) {
        return endpoint.paint_preview && endpoint.lane == wormedit::lane_id_t{1} &&
               endpoint.bounds.top == Catch::Approx(48.0);
    });
    const auto second =
        std::ranges::find_if(result.scene->note_endpoints, [](const auto& endpoint) {
            return endpoint.paint_preview && endpoint.lane == wormedit::lane_id_t{1} &&
                   endpoint.bounds.top == Catch::Approx(144.0);
        });
    REQUIRE(first != result.scene->note_endpoints.end());
    REQUIRE(second != result.scene->note_endpoints.end());
    CHECK(first->note == wormedit::object_id_t{});
    CHECK(second->note == wormedit::object_id_t{});
    CHECK_FALSE(first->paint_erase_preview);
    CHECK_FALSE(second->paint_erase_preview);
    CHECK(first->bounds.left == Catch::Approx(10.0));
    CHECK(second->bounds.left == Catch::Approx(116.0));

    auto stale_view = scene_view;
    stale_view.gesture<wormedit::note_paint_gesture_preview_t>()->stamp = wormedit::document_stamp_t::from(8);
    const auto stale = wormedit::editor_field_scene_view_t::from(
        chart, std::get<wormedit::editor_field_scene_index_t>(built), stale_view,
        {.field_left_pixels = 10.0, .field_width_pixels = 200.0});
    CHECK_FALSE(stale);
    CHECK_FALSE(stale.scene.has_value());
    CHECK(has_code(stale.diagnostics, wormedit::diagnostic_code_t::invalid_hold));
}

TEST_CASE("field scene renders exact hold and duration proposal ghosts",
          "[unit][core][editor-scene][proposal]") {
    const auto chart = scene_chart();
    const auto built = wormedit::build_editor_field_scene_index(chart, 7);
    REQUIRE(std::holds_alternative<wormedit::editor_field_scene_index_t>(built));
    const auto& index = std::get<wormedit::editor_field_scene_index_t>(built);

    auto duration_view = view();
    duration_view.active_gesture = wormedit::proposal_t<wormedit::pending_note_duration_gesture_t, wormedit::document_stamp_t>{
        .stamp = wormedit::document_stamp_t::from(7), .payload = {
        .reference_note = wormedit::object_id_t{11},
        .notes = {wormedit::object_id_t{11}},
        .preview_end = {wormedit::measure_id_t{2}, 0},
        .preview = {{wormedit::object_id_t{11}, wormedit::note_kind_t::hold,
                     wormedit::local_position_t{wormedit::measure_id_t{2}, 0}}},
    }};
    const auto duration = wormedit::editor_field_scene_view_t::from(
        chart, index, duration_view, {.field_left_pixels = 10.0, .field_width_pixels = 200.0});
    REQUIRE(duration);
    CHECK(std::ranges::count_if(duration.scene->note_endpoints, [](const auto& endpoint) {
              return endpoint.note == wormedit::object_id_t{11} && endpoint.proposal_origin;
          }) == 2);
    CHECK(std::ranges::count_if(duration.scene->note_endpoints, [](const auto& endpoint) {
              return endpoint.note == wormedit::object_id_t{11} && endpoint.proposal_ghost;
          }) == 2);
    const auto proposed_tail =
        std::ranges::find_if(duration.scene->note_endpoints, [](const auto& endpoint) {
            return endpoint.note == wormedit::object_id_t{11} && endpoint.proposal_ghost &&
                   endpoint.tail;
        });
    REQUIRE(proposed_tail != duration.scene->note_endpoints.end());
    CHECK(proposed_tail->bounds.top == Catch::Approx(91.0));
    CHECK(std::ranges::count_if(duration.scene->hold_bodies, [](const auto& body) {
              return body.note == wormedit::object_id_t{11} && body.proposal_origin;
          }) == 2);
    CHECK(std::ranges::count_if(duration.scene->hold_bodies, [](const auto& body) {
              return body.note == wormedit::object_id_t{11} && body.proposal_ghost;
          }) == 1);

    auto move_view = view();
    move_view.active_gesture = wormedit::proposal_t<wormedit::pending_note_move_gesture_t, wormedit::document_stamp_t>{
        .stamp = wormedit::document_stamp_t::from(7), .payload = {
        .reference_note = wormedit::object_id_t{11},
        .notes = {wormedit::object_id_t{11}},
        .preview_position = {wormedit::measure_id_t{2}, 240},
        .preview = {{wormedit::object_id_t{11}, wormedit::lane_id_t{2},
                     wormedit::local_position_t{wormedit::measure_id_t{2}, 240},
                     wormedit::local_position_t{wormedit::measure_id_t{2}, 720}}},
    }};
    const auto moved = wormedit::editor_field_scene_view_t::from(
        chart, index, move_view, {.field_left_pixels = 10.0, .field_width_pixels = 200.0});
    REQUIRE(moved);
    CHECK(std::ranges::count_if(moved.scene->note_endpoints, [](const auto& endpoint) {
              return endpoint.note == wormedit::object_id_t{11} && endpoint.proposal_origin;
          }) == 2);
    CHECK(std::ranges::count_if(moved.scene->hold_bodies, [](const auto& body) {
              return body.note == wormedit::object_id_t{11} && body.proposal_origin;
          }) == 2);
    CHECK(std::ranges::count_if(moved.scene->note_endpoints, [](const auto& endpoint) {
              return endpoint.note == wormedit::object_id_t{11} && endpoint.proposal_ghost &&
                     endpoint.lane == wormedit::lane_id_t{2};
          }) == 1);
    CHECK(std::ranges::count_if(moved.scene->hold_bodies, [](const auto& body) {
              return body.note == wormedit::object_id_t{11} && body.proposal_ghost;
          }) == 1);

    auto hold_view = view();
    hold_view.active_gesture = wormedit::proposal_t<wormedit::hold_gesture_preview_t, wormedit::document_stamp_t>{.stamp = wormedit::document_stamp_t::from(7), .payload = {.primary_hold = wormedit::pending_hold_t{
        .position = {wormedit::measure_id_t{2}, 0},
        .lane = wormedit::lane_id_t{1},

        .preview_end = wormedit::local_position_t{wormedit::measure_id_t{2}, 240},
    }}};
    const auto hold = wormedit::editor_field_scene_view_t::from(
        chart, index, hold_view, {.field_left_pixels = 10.0, .field_width_pixels = 200.0});
    REQUIRE(hold);
    CHECK(std::ranges::count_if(hold.scene->note_endpoints, [](const auto& endpoint) {
              return endpoint.note == wormedit::object_id_t{} && endpoint.proposal_ghost;
          }) == 2);
    CHECK(std::ranges::count_if(hold.scene->hold_bodies, [](const auto& body) {
              return body.note == wormedit::object_id_t{} && body.proposal_ghost;
          }) == 1);

    auto reverse_hold_view = hold_view;
    reverse_hold_view.hold()->preview_end =
        wormedit::local_position_t{wormedit::measure_id_t{1}, 720};
    const auto reverse_hold = wormedit::editor_field_scene_view_t::from(
        chart, index, reverse_hold_view, {.field_left_pixels = 10.0, .field_width_pixels = 200.0});
    REQUIRE(reverse_hold);
    CHECK(std::ranges::count_if(reverse_hold.scene->note_endpoints, [](const auto& endpoint) {
              return endpoint.note == wormedit::object_id_t{} && endpoint.proposal_ghost;
          }) == 2);
    CHECK(std::ranges::count_if(reverse_hold.scene->hold_bodies, [](const auto& body) {
              return body.note == wormedit::object_id_t{} && body.proposal_ghost;
          }) == 1);

    auto merged_hold_view = view();
    merged_hold_view.active_gesture = wormedit::proposal_t<wormedit::hold_gesture_preview_t, wormedit::document_stamp_t>{.stamp = wormedit::document_stamp_t::from(7), .payload = {.primary_hold = wormedit::pending_hold_t{
        .position = {wormedit::measure_id_t{1}, 480},
        .lane = wormedit::lane_id_t{2},

        .preview_end = wormedit::local_position_t{wormedit::measure_id_t{1}, 720},
        .placement_preview =
            wormedit::pending_hold_placement_preview_t{
                .head = {wormedit::measure_id_t{1}, 480},
                .tail = wormedit::local_position_t{wormedit::measure_id_t{2}, 240},
                .removals = std::make_shared<const std::vector<wormedit::object_id_t>>(
                    std::vector<wormedit::object_id_t>{wormedit::object_id_t{11}}),
                .adds_note = true,
            },
    }}};
    const auto merged_hold = wormedit::editor_field_scene_view_t::from(
        chart, index, merged_hold_view, {.field_left_pixels = 10.0, .field_width_pixels = 200.0});
    REQUIRE(merged_hold);
    CHECK(std::ranges::count_if(merged_hold.scene->note_endpoints, [](const auto& endpoint) {
              return endpoint.note == wormedit::object_id_t{11} && endpoint.proposal_origin;
          }) == 2);
    CHECK(std::ranges::count_if(merged_hold.scene->hold_bodies, [](const auto& body) {
              return body.note == wormedit::object_id_t{11} && body.proposal_origin;
          }) == 2);
    CHECK(std::ranges::count_if(merged_hold.scene->note_endpoints, [](const auto& endpoint) {
              return endpoint.note == wormedit::object_id_t{} && endpoint.proposal_ghost;
          }) == 2);
    CHECK(std::ranges::count_if(merged_hold.scene->hold_bodies, [](const auto& body) {
              return body.note == wormedit::object_id_t{} && body.proposal_ghost;
          }) == 2);

    auto stale_view = duration_view;
    std::get<wormedit::proposal_t<wormedit::pending_note_duration_gesture_t, wormedit::document_stamp_t>>(*stale_view.active_gesture).stamp = wormedit::document_stamp_t::from(8);
    const auto stale = wormedit::editor_field_scene_view_t::from(
        chart, index, stale_view, {.field_left_pixels = 10.0, .field_width_pixels = 200.0});
    CHECK_FALSE(stale);
    CHECK_FALSE(stale.scene.has_value());
    CHECK(has_code(stale.diagnostics, wormedit::diagnostic_code_t::invalid_hold));

    const auto baseline = wormedit::editor_field_scene_view_t::from(
        chart, index, view(), {.field_left_pixels = 10.0, .field_width_pixels = 200.0});
    REQUIRE(baseline);
    const auto baseline_primitives =
        baseline.scene->layout_bands.size() + baseline.scene->lanes.size() +
        baseline.scene->comparison_differences.size() + baseline.scene->grid_lines.size() +
        baseline.scene->hold_bodies.size() + baseline.scene->note_endpoints.size() +
        (baseline.scene->cursor.has_value() ? 1U : 0U);
    auto capped_view = view();
    capped_view.active_gesture = wormedit::proposal_t<wormedit::hold_gesture_preview_t, wormedit::document_stamp_t>{.stamp = wormedit::document_stamp_t::from(7), .payload = {.primary_hold = wormedit::pending_hold_t{
        .position = {wormedit::measure_id_t{2}, 0},
        .lane = wormedit::lane_id_t{1},

    }}};
    const auto capped = wormedit::editor_field_scene_view_t::from(
        chart, index, capped_view,
        {.field_left_pixels = 10.0,
         .field_width_pixels = 200.0,
         .maximum_scene_primitives = baseline_primitives});
    CHECK_FALSE(capped);
    CHECK_FALSE(capped.scene.has_value());
    CHECK(has_code(capped.diagnostics, wormedit::diagnostic_code_t::invalid_resolution));
}

TEST_CASE("field scene shows simultaneous keyboard hold previews",
          "[unit][core][editor-scene][proposal]") {
    const auto chart = scene_chart();
    const auto built = wormedit::build_editor_field_scene_index(chart, 7);
    REQUIRE(std::holds_alternative<wormedit::editor_field_scene_index_t>(built));
    auto preview = view();
    preview.active_gesture = wormedit::proposal_t<wormedit::hold_gesture_preview_t, wormedit::document_stamp_t>{.stamp = wormedit::document_stamp_t::from(7), .payload = {.primary_hold = wormedit::pending_hold_t{
        .position = {wormedit::measure_id_t{2}, 0},
        .lane = wormedit::lane_id_t{1},

        .preview_end = wormedit::local_position_t{wormedit::measure_id_t{2}, 240},
    }}};
    preview.gesture<wormedit::hold_gesture_preview_t>()->additional_holds.push_back(wormedit::pending_hold_t{
        .position = {wormedit::measure_id_t{2}, 0},
        .lane = wormedit::lane_id_t{2},
        .preview_end = wormedit::local_position_t{wormedit::measure_id_t{2}, 240},
    });
    const auto scene = wormedit::editor_field_scene_view_t::from(
        chart, std::get<wormedit::editor_field_scene_index_t>(built), preview,
        {.field_left_pixels = 10.0, .field_width_pixels = 200.0});
    REQUIRE(scene);
    CHECK(std::ranges::count_if(scene.scene->note_endpoints, [](const auto& endpoint) {
              return endpoint.note == wormedit::object_id_t{} && endpoint.proposal_ghost;
          }) == 4);
    CHECK(std::ranges::count_if(scene.scene->hold_bodies, [](const auto& body) {
              return body.note == wormedit::object_id_t{} && body.proposal_ghost;
          }) == 2);
}

TEST_CASE("field scene marks painted taps for erasure and enforces paint scene caps",
          "[unit][core][editor-scene][paint][bounds]") {
    const auto chart = scene_chart();
    const auto built = wormedit::build_editor_field_scene_index(chart, 7);
    REQUIRE(std::holds_alternative<wormedit::editor_field_scene_index_t>(built));
    const auto& index = std::get<wormedit::editor_field_scene_index_t>(built);
    auto occupied_view = view();
    occupied_view.viewport_scroll_pixels = 0.0;
    occupied_view.active_gesture = wormedit::note_paint_gesture_preview_t{
        .stamp = wormedit::document_stamp_t::from(7),
        .targets = std::make_shared<const std::vector<wormedit::note_paint_target_t>>(
            std::vector<wormedit::note_paint_target_t>{
                {.lane = wormedit::lane_id_t{1}, .position = {wormedit::measure_id_t{1}, 240}},
            }),
    };
    const auto occupied = wormedit::editor_field_scene_view_t::from(
        chart, index, occupied_view, {.field_left_pixels = 10.0, .field_width_pixels = 200.0});
    REQUIRE(occupied);
    const auto erased =
        std::ranges::find_if(occupied.scene->note_endpoints, [](const auto& endpoint) {
            return endpoint.note == wormedit::object_id_t{10};
        });
    REQUIRE(erased != occupied.scene->note_endpoints.end());
    CHECK(erased->paint_preview);
    CHECK(erased->paint_erase_preview);
    CHECK(std::ranges::count_if(occupied.scene->note_endpoints, [](const auto& endpoint) {
              return endpoint.paint_preview && endpoint.lane == wormedit::lane_id_t{1} &&
                     endpoint.bounds.top == Catch::Approx(48.0);
          }) == 1);

    auto collision_view = view();
    collision_view.viewport_scroll_pixels = 0.0;
    collision_view.active_gesture = wormedit::note_paint_gesture_preview_t{
        .stamp = wormedit::document_stamp_t::from(7),
        .targets = std::make_shared<const std::vector<wormedit::note_paint_target_t>>(
            std::vector<wormedit::note_paint_target_t>{
                {.lane = wormedit::lane_id_t{2}, .position = {wormedit::measure_id_t{1}, 840}},
            }),
    };
    const auto collision = wormedit::editor_field_scene_view_t::from(
        chart, index, collision_view, {.field_left_pixels = 10.0, .field_width_pixels = 200.0});
    REQUIRE(collision);
    const auto invalid =
        std::ranges::find_if(collision.scene->note_endpoints, [](const auto& endpoint) {
            return endpoint.paint_preview && endpoint.paint_invalid_preview;
        });
    REQUIRE(invalid != collision.scene->note_endpoints.end());
    CHECK_FALSE(invalid->paint_erase_preview);
    CHECK(invalid->lane == wormedit::lane_id_t{2});
    CHECK(invalid->bounds.top == Catch::Approx(163.0));

    auto base_view = view();
    const auto baseline = wormedit::editor_field_scene_view_t::from(
        chart, index, base_view, {.field_left_pixels = 10.0, .field_width_pixels = 200.0});
    REQUIRE(baseline);
    const auto base_primitives =
        baseline.scene->layout_bands.size() + baseline.scene->lanes.size() +
        baseline.scene->comparison_differences.size() + baseline.scene->grid_lines.size() +
        baseline.scene->hold_bodies.size() + baseline.scene->note_endpoints.size() +
        (baseline.scene->cursor.has_value() ? 1U : 0U);
    auto empty_cell_view = base_view;
    empty_cell_view.active_gesture = wormedit::note_paint_gesture_preview_t{
        .stamp = wormedit::document_stamp_t::from(7),
        .targets = std::make_shared<const std::vector<wormedit::note_paint_target_t>>(
            std::vector<wormedit::note_paint_target_t>{
                {.lane = wormedit::lane_id_t{1}, .position = {wormedit::measure_id_t{1}, 720}},
            }),
    };
    const auto primitive_capped =
        wormedit::editor_field_scene_view_t::from(chart, index, empty_cell_view,
                                                  {.field_left_pixels = 10.0,
                                                   .field_width_pixels = 200.0,
                                                   .maximum_scene_primitives = base_primitives});
    CHECK_FALSE(primitive_capped);
    CHECK_FALSE(primitive_capped.scene.has_value());
    CHECK(has_code(primitive_capped.diagnostics, wormedit::diagnostic_code_t::invalid_resolution));

    auto operation_view = base_view;
    operation_view.active_gesture = wormedit::note_paint_gesture_preview_t{
        .stamp = wormedit::document_stamp_t::from(7),
        .targets = std::make_shared<const std::vector<wormedit::note_paint_target_t>>(
            std::vector<wormedit::note_paint_target_t>{
                {.lane = wormedit::lane_id_t{1}, .position = {wormedit::measure_id_t{1}, 720}},
                {.lane = wormedit::lane_id_t{1}, .position = {wormedit::measure_id_t{2}, 240}},
            }),
    };
    const auto operation_capped =
        wormedit::editor_field_scene_view_t::from(chart, index, operation_view,
                                                  {.field_left_pixels = 10.0,
                                                   .field_width_pixels = 200.0,
                                                   .maximum_composition_operations = 3});
    CHECK_FALSE(operation_capped);
    CHECK_FALSE(operation_capped.scene.has_value());
    CHECK(has_code(operation_capped.diagnostics, wormedit::diagnostic_code_t::invalid_resolution));
}
