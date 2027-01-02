#include "editor_scene_assertions.h"
#include "editor_scene_fixture.h"
#include "../support/stale_action_assertions.h"
#include <wormedit/core/editor_scene.h>
#include <wormedit/core/lane_profiles.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <utility>
#include <variant>
#include <vector>

using wormedit::test::lane;
using wormedit::test::scene_chart;
using wormedit::test::view;
using wormedit::test::has_code;

TEST_CASE("Field scene index binding rejects captured chart and view revision expiry",
          "[unit][core][editor-scene][index-stamp]") {
    const auto different_chart = GENERATE(false, true);
    const auto chart = scene_chart();
    const auto built = wormedit::build_editor_field_scene_index(chart, 7);
    REQUIRE(std::holds_alternative<wormedit::editor_field_scene_index_t>(built));
    auto index = std::get<wormedit::editor_field_scene_index_t>(built);
    auto projected = view();
    if (different_chart) index.chart = wormedit::chart_id_t{99};
    else ++projected.document_revision;
    const auto result = wormedit::editor_field_scene_view_t::from(
        chart, index, projected, {.field_left_pixels = 10, .field_width_pixels = 200});
    REQUIRE_FALSE(result);
    wormedit::test::check_stale_action_message(result.diagnostics, "Field scene index");
}

TEST_CASE("Only the outer layouts continue lane decoration beyond the document",
          "[unit][core][editor-scene][lane-decoration]") {
    const auto chart = scene_chart();
    const auto built = wormedit::build_editor_field_scene_index(chart, 7);
    REQUIRE(std::holds_alternative<wormedit::editor_field_scene_index_t>(built));
    const auto result = wormedit::editor_field_scene_view_t::from(
        chart, std::get<wormedit::editor_field_scene_index_t>(built), view(),
        {.field_left_pixels = 10, .field_width_pixels = 200});
    REQUIRE(result);
    std::vector<std::pair<bool, bool>> extensions;
    for (const auto& lane : result.scene->lanes)
        extensions.emplace_back(lane.extends_before, lane.extends_after);
    const std::vector<std::pair<bool, bool>> expected{
        {true, false}, {true, false}, {false, true}, {false, true}};
    CHECK(extensions == expected);
}

TEST_CASE("field scene composes split layout bands, exact grid, holds, selection, and cursor",
          "[unit][core][editor-scene]") {
    const auto chart = scene_chart();
    const auto built = wormedit::editor_field_scene_index_t::from(chart, 7);
    REQUIRE(built);
    const auto& indexed = *built;
    REQUIRE(indexed.notes.size() == 2);
    CHECK_FALSE(indexed.notes[0].sound);
    CHECK(indexed.notes[1].sound == wormedit::resource_id_t{40});
    REQUIRE(indexed.bgm_events.size() == 1);
    CHECK(indexed.bgm_events.front().event == wormedit::object_id_t{12});
    CHECK(indexed.bgm_events.front().source_lane == wormedit::object_id_t{30});
    CHECK(indexed.bgm_events.front().row == 480);
    const auto result = wormedit::editor_field_scene_view_result_t::from(
        wormedit::editor_field_scene_view_result_t::from(
            chart, indexed, view(),
            {.field_left_pixels = 10.0,
             .field_width_pixels = 200.0,
             .split_stage_gutter_pixels = 12.0,
             .comparison_difference_rows = {{wormedit::measure_id_t{2}, 0}}}));
    REQUIRE(result);
    const auto& scene = *result.scene;
    CHECK(scene.visible_begin_row == 480);
    CHECK(scene.visible_end_row == 1'440);
    REQUIRE(scene.layout_bands.size() == 2);
    CHECK(scene.layout_bands[0].profile_id == "first");
    CHECK(scene.layout_bands[1].profile_id == "second");
    CHECK(scene.lanes.size() == 4);
    REQUIRE(scene.comparison_differences.size() == 1);
    CHECK(scene.comparison_differences[0].bounds.left == 10.0);
    CHECK(scene.comparison_differences[0].bounds.right == 210.0);
    CHECK(scene.comparison_differences[0].bounds.top == Catch::Approx(91.0));
    CHECK(scene.comparison_differences[0].bounds.bottom == Catch::Approx(101.0));

    const auto first_lane_two = std::ranges::find_if(scene.lanes, [](const auto& geometry) {
        return geometry.layout_band == 0 && geometry.lane == wormedit::lane_id_t{2};
    });
    const auto second_lane_two = std::ranges::find_if(scene.lanes, [](const auto& geometry) {
        return geometry.layout_band == 1 && geometry.lane == wormedit::lane_id_t{2};
    });
    REQUIRE(first_lane_two != scene.lanes.end());
    REQUIRE(second_lane_two != scene.lanes.end());
    CHECK(first_lane_two->bounds.left == 116.0);
    CHECK(first_lane_two->bounds.right == 210.0);
    CHECK(second_lane_two->bounds.left == 10.0);
    CHECK(second_lane_two->bounds.right == 104.0);

    REQUIRE(scene.hold_bodies.size() == 2);
    CHECK(std::ranges::all_of(scene.hold_bodies, [](const auto& body) { return body.selected; }));
    CHECK(scene.hold_bodies[0].bounds.top == Catch::Approx(48.0));
    CHECK(scene.hold_bodies[0].bounds.bottom == Catch::Approx(96.0));
    CHECK(scene.hold_bodies[1].bounds.top == Catch::Approx(96.0));
    CHECK(scene.hold_bodies[1].bounds.bottom == Catch::Approx(144.0));
    REQUIRE(scene.note_endpoints.size() == 2);
    CHECK(std::ranges::all_of(scene.note_endpoints, [](const auto& endpoint) {
        return endpoint.sound == wormedit::resource_id_t{40};
    }));
    CHECK(std::ranges::all_of(scene.note_endpoints,
                              [](const auto& endpoint) { return endpoint.selected; }));
    CHECK(std::ranges::all_of(scene.note_endpoints, [](const auto& endpoint) {
        return endpoint.glyph == wormedit::lane_glyph_t::arrow_right;
    }));
    CHECK_FALSE(scene.note_endpoints[0].tail);
    CHECK(scene.note_endpoints[1].tail);

    REQUIRE(scene.cursor.has_value());
    CHECK(scene.cursor->lane == wormedit::lane_id_t{1});
    CHECK(scene.cursor->bounds.left == 116.0);
    CHECK(scene.cursor->bounds.top == Catch::Approx(95.0));
    CHECK(std::ranges::any_of(scene.grid_lines, [](const auto& line) {
        return line.kind == wormedit::editor_grid_line_kind_t::measure &&
               std::abs(line.y_pixels - 96.0) < 0.000001;
    }));

    auto zoomed_view = view();
    zoomed_view.pixels_per_standard_measure = 384.0;
    zoomed_view.viewport_scroll_pixels = 192.0;
    zoomed_view.viewport_height_pixels = 384.0;
    const auto zoomed =
        wormedit::editor_field_scene_view_t::from(chart, *built, zoomed_view,
                                                  {.field_left_pixels = 10.0,
                                                   .field_width_pixels = 200.0,
                                                   .split_stage_gutter_pixels = 12.0});
    REQUIRE(zoomed);
    REQUIRE(zoomed.scene->hold_bodies.size() == 2);
    CHECK(zoomed.scene->visible_begin_row == scene.visible_begin_row);
    CHECK(zoomed.scene->visible_end_row == scene.visible_end_row);
    CHECK(zoomed.scene->hold_bodies[0].bounds.top == Catch::Approx(96.0));
    CHECK(zoomed.scene->hold_bodies[0].bounds.bottom == Catch::Approx(192.0));
}

TEST_CASE("field scene leaves a blank margin before chart row zero",
          "[unit][core][editor-scene][scroll]") {
    const auto chart = scene_chart();
    const auto built = wormedit::build_editor_field_scene_index(chart, 7);
    REQUIRE(std::holds_alternative<wormedit::editor_field_scene_index_t>(built));
    auto visible = view();
    visible.cursor = {wormedit::measure_id_t{1}, 0};
    visible.viewport_scroll_pixels = -visible.viewport_height_pixels * 0.2;
    const auto scene = wormedit::editor_field_scene_view_t::from(
        chart, std::get<wormedit::editor_field_scene_index_t>(built), visible,
        {.field_left_pixels = 10.0, .field_width_pixels = 200.0});
    REQUIRE(scene);
    CHECK(scene.scene->visible_begin_row == 0);
    CHECK(std::ranges::any_of(scene.scene->grid_lines, [](const auto& line) {
        return line.kind == wormedit::editor_grid_line_kind_t::measure &&
               line.y_pixels == Catch::Approx(38.4);
    }));
    CHECK(std::ranges::none_of(scene.scene->grid_lines,
                               [](const auto& line) { return line.y_pixels < 38.4 - 0.001; }));
}

TEST_CASE("field cursor stays at its screen anchor when scroll reaches the first measure",
          "[unit][core][editor-scene][scroll][cursor]") {
    const auto chart = scene_chart();
    const auto built = wormedit::build_editor_field_scene_index(chart, 7);
    REQUIRE(std::holds_alternative<wormedit::editor_field_scene_index_t>(built));
    auto visible = view();
    visible.cursor = {wormedit::measure_id_t{1}, 0};
    visible.viewport_scroll_pixels = -visible.viewport_height_pixels * 0.2;
    for (const auto direction : {wormedit::editor_field_scroll_direction_t::up,
                                 wormedit::editor_field_scroll_direction_t::down}) {
        const auto result = wormedit::editor_field_scene_view_t::from(
            chart, std::get<wormedit::editor_field_scene_index_t>(built), visible,
            {.field_left_pixels = 10.0,
             .field_width_pixels = 200.0,
             .scroll_direction = direction,
             .fixed_cursor_screen_y_pixels = visible.viewport_height_pixels * 0.5});
        REQUIRE(result);
        REQUIRE(result.scene->cursor);
        const auto expected_y = visible.viewport_height_pixels * 0.5;
        CHECK(result.scene->cursor->bounds.top == Catch::Approx(expected_y - 1.0));
    }
}

TEST_CASE("field scene scroll direction anchors rectangular heads and keeps arrows centered",
          "[unit][core][editor-scene][scroll-direction]") {
    const auto chart = scene_chart();
    const auto built = wormedit::build_editor_field_scene_index(chart, 7);
    REQUIRE(std::holds_alternative<wormedit::editor_field_scene_index_t>(built));
    const auto& index = std::get<wormedit::editor_field_scene_index_t>(built);
    auto visible = view();
    visible.viewport_scroll_pixels = 0.0;
    const auto compose = [&](wormedit::editor_field_scroll_direction_t direction) {
        return wormedit::editor_field_scene_view_t::from(chart, index, visible,
                                                         {.field_left_pixels = 10.0,
                                                          .field_width_pixels = 200.0,
                                                          .note_head_height_pixels = 16.0,
                                                          .scroll_direction = direction,
                                                          .fixed_cursor_screen_y_pixels = 72.0,
                                                          .bgm_pane_left_pixels = 210.0,
                                                          .bgm_pane_width_pixels = 36.0});
    };
    const auto up = compose(wormedit::editor_field_scroll_direction_t::up);
    const auto down = compose(wormedit::editor_field_scroll_direction_t::down);
    REQUIRE(up);
    REQUIRE(down);
    const auto note = [](const auto& scene, wormedit::object_id_t id) {
        return std::ranges::find_if(scene.note_endpoints,
                                    [=](const auto& endpoint) { return endpoint.note == id; });
    };
    const auto up_bar = note(*up.scene, wormedit::object_id_t{10});
    const auto down_bar = note(*down.scene, wormedit::object_id_t{10});
    const auto up_arrow = note(*up.scene, wormedit::object_id_t{11});
    const auto down_arrow = note(*down.scene, wormedit::object_id_t{11});
    REQUIRE(up_bar != up.scene->note_endpoints.end());
    REQUIRE(down_bar != down.scene->note_endpoints.end());
    REQUIRE(up_arrow != up.scene->note_endpoints.end());
    REQUIRE(down_arrow != down.scene->note_endpoints.end());
    CHECK(up_bar->bounds.top == Catch::Approx(48.0));
    CHECK(up_bar->bounds.bottom == Catch::Approx(64.0));
    CHECK(down_bar->bounds.top == Catch::Approx(128.0));
    CHECK(down_bar->bounds.bottom == Catch::Approx(144.0));
    CHECK(up_arrow->bounds.top == Catch::Approx(136.0));
    CHECK(up_arrow->bounds.bottom == Catch::Approx(152.0));
    CHECK(down_arrow->bounds.top == Catch::Approx(40.0));
    CHECK(down_arrow->bounds.bottom == Catch::Approx(56.0));
    REQUIRE(up.scene->bgm_events.size() == 1);
    REQUIRE(down.scene->bgm_events.size() == 1);
    REQUIRE(up.scene->cursor.has_value());
    REQUIRE(down.scene->cursor.has_value());
    CHECK(up.scene->cursor->bounds.top == Catch::Approx(71.0));
    CHECK(down.scene->cursor->bounds.top == Catch::Approx(71.0));
    CHECK(up.scene->bgm_events.front().bounds.top == Catch::Approx(96.0));
    CHECK(down.scene->bgm_events.front().bounds.bottom == Catch::Approx(96.0));
    CHECK(std::ranges::all_of(down.scene->lanes, [](const auto& lane) {
        return lane.bounds.top <= lane.bounds.bottom;
    }));
    CHECK(std::ranges::all_of(down.scene->hold_bodies, [](const auto& hold) {
        return hold.bounds.top <= hold.bounds.bottom;
    }));
}

TEST_CASE("field scene can project the last sparse BMS measure with its active lanes",
          "[unit][core][editor-scene][virtual-canvas]") {
    auto chart = scene_chart();
    chart.source_family = wormedit::format_family_t::bms;
    const auto built = wormedit::build_editor_field_scene_index(chart, 7);
    REQUIRE(std::holds_alternative<wormedit::editor_field_scene_index_t>(built));
    const auto& indexed = std::get<wormedit::editor_field_scene_index_t>(built);
    auto visible = view();
    visible.viewport_scroll_pixels = 999.0 * visible.pixels_per_standard_measure;
    visible.virtual_bms_cursor_row = 959'040;
    const wormedit::editor_field_scene_request_t request{
        .field_left_pixels = 10.0, .field_width_pixels = 200.0, .include_virtual_bms_tail = true};
    const auto projected =
        wormedit::editor_field_scene_view_t::from(chart, indexed, visible, request);
    REQUIRE(projected);
    const auto& scene = *projected.scene;
    CHECK(scene.visible_begin_row == 959'040);
    CHECK(scene.visible_end_row == 960'000);
    REQUIRE(scene.layout_bands.size() == 1);
    CHECK(scene.layout_bands.front().profile_id == "second");
    CHECK(scene.layout_bands.front().end_row == 960'000);
    CHECK(scene.lanes.size() == 2);
    REQUIRE(scene.cursor);
    CHECK(scene.cursor->bounds.top == Catch::Approx(-1.0));
    CHECK(std::ranges::any_of(scene.grid_lines, [](const auto& line) {
        return line.kind == wormedit::editor_grid_line_kind_t::measure &&
               line.chart_row.whole_rows == 959'040;
    }));
    CHECK(chart.measures.size() == 2);
    CHECK(indexed.measures.entries.size() == 2);
    visible.pending_virtual_hold =
        wormedit::editor_interaction_view_model_t::virtual_hold_preview_t{
            .anchor_row = 959'040,
            .end_row = 959'280,
            .head_row = 959'040,
            .tail_row = 959'280,
            .lane = wormedit::lane_id_t{1},
            .document_revision = 7,
            .removals = std::make_shared<const std::vector<wormedit::object_id_t>>(),
            .adds_note = true};
    const auto with_hold =
        wormedit::editor_field_scene_view_t::from(chart, indexed, visible, request);
    REQUIRE(with_hold);
    CHECK(std::ranges::any_of(with_hold.scene->hold_bodies, [](const auto& body) {
        return body.proposal_ghost && body.bounds.top == Catch::Approx(0.0) &&
               body.bounds.bottom == Catch::Approx(48.0);
    }));
    auto authored_only = request;
    authored_only.include_virtual_bms_tail = false;
    CHECK_FALSE(wormedit::editor_field_scene_view_t::from(chart, indexed, visible, authored_only));
}

TEST_CASE("field scene resolves semantic layer colors by visible palette order",
          "[unit][core][editor-scene][semantic-layer]") {
    auto chart = scene_chart();
    chart.semantic_layers = {
        {.id = wormedit::layer_id_t{1},
         .name = "Hidden",
         .color = {11, 12, 13, 255},
         .visible = false},
        {.id = wormedit::layer_id_t{2}, .name = "Rhythm", .color = {31, 32, 33, 210}},
        {.id = wormedit::layer_id_t{3}, .name = "Vocal", .color = {51, 52, 53, 220}},
    };
    chart.measures.front().notes[1].semantic_layers = {
        wormedit::layer_id_t{1}, wormedit::layer_id_t{2}, wormedit::layer_id_t{3}};

    const auto built = wormedit::build_editor_field_scene_index(chart, 7);
    REQUIRE(std::holds_alternative<wormedit::editor_field_scene_index_t>(built));
    const auto result = wormedit::editor_field_scene_view_t::from(
        chart, std::get<wormedit::editor_field_scene_index_t>(built), view(),
        {.field_left_pixels = 10.0, .field_width_pixels = 200.0});
    REQUIRE(result);
    REQUIRE(result.scene->note_endpoints.size() == 2);
    REQUIRE(result.scene->hold_bodies.size() == 2);
    for (const auto& endpoint : result.scene->note_endpoints) {
        REQUIRE(endpoint.semantic_color.has_value());
        CHECK(*endpoint.semantic_color == wormedit::color_rgba_t{31, 32, 33, 210});
    }
    for (const auto& body : result.scene->hold_bodies) {
        REQUIRE(body.semantic_color.has_value());
        CHECK(*body.semantic_color == wormedit::color_rgba_t{31, 32, 33, 210});
    }

    const auto solo = wormedit::editor_field_scene_view_t::from(
        chart, std::get<wormedit::editor_field_scene_index_t>(built), view(),
        {.field_left_pixels = 10.0,
         .field_width_pixels = 200.0,
         .solo_semantic_layer = wormedit::layer_id_t{2}});
    REQUIRE(solo);
    CHECK(std::ranges::all_of(solo.scene->note_endpoints, [](const auto& endpoint) {
        return endpoint.note == wormedit::object_id_t{11};
    }));
    CHECK(std::ranges::all_of(solo.scene->hold_bodies, [](const auto& body) {
        return body.note == wormedit::object_id_t{11};
    }));

    const auto unknown_solo = wormedit::editor_field_scene_view_t::from(
        chart, std::get<wormedit::editor_field_scene_index_t>(built), view(),
        {.field_left_pixels = 10.0,
         .field_width_pixels = 200.0,
         .solo_semantic_layer = wormedit::layer_id_t{99}});
    CHECK_FALSE(unknown_solo);
    CHECK(has_code(unknown_solo.diagnostics, wormedit::diagnostic_code_t::invalid_id));

    auto filter_view = view();
    filter_view.viewport_scroll_pixels = 0.0;
    filter_view.viewport_height_pixels = 384.0;
    const auto required = wormedit::editor_field_scene_view_t::from(
        chart, std::get<wormedit::editor_field_scene_index_t>(built), filter_view,
        {.field_left_pixels = 10.0,
         .field_width_pixels = 200.0,
         .required_semantic_layers = {wormedit::layer_id_t{2}}});
    REQUIRE(required);
    REQUIRE(required.scene->note_endpoints.size() == 2);
    CHECK(std::ranges::all_of(required.scene->note_endpoints, [](const auto& endpoint) {
        return endpoint.note == wormedit::object_id_t{11};
    }));
    CHECK(std::ranges::all_of(required.scene->hold_bodies, [](const auto& body) {
        return body.note == wormedit::object_id_t{11};
    }));

    const auto excluded = wormedit::editor_field_scene_view_t::from(
        chart, std::get<wormedit::editor_field_scene_index_t>(built), filter_view,
        {.field_left_pixels = 10.0,
         .field_width_pixels = 200.0,
         .excluded_semantic_layers = {wormedit::layer_id_t{1}}});
    REQUIRE(excluded);
    REQUIRE(excluded.scene->note_endpoints.size() == 1);
    CHECK(excluded.scene->note_endpoints.front().note == wormedit::object_id_t{10});
    CHECK(excluded.scene->hold_bodies.empty());

    const auto filtered = wormedit::editor_field_scene_view_t::from(
        chart, std::get<wormedit::editor_field_scene_index_t>(built), view(),
        {.field_left_pixels = 10.0,
         .field_width_pixels = 200.0,
         .required_semantic_layers = {wormedit::layer_id_t{2}, wormedit::layer_id_t{3}},
         .excluded_semantic_layers = {wormedit::layer_id_t{1}}});
    REQUIRE(filtered);
    CHECK(filtered.scene->note_endpoints.empty());
    CHECK(filtered.scene->hold_bodies.empty());

    const auto contradictory = wormedit::editor_field_scene_view_t::from(
        chart, std::get<wormedit::editor_field_scene_index_t>(built), view(),
        {.field_left_pixels = 10.0,
         .field_width_pixels = 200.0,
         .required_semantic_layers = {wormedit::layer_id_t{2}},
         .excluded_semantic_layers = {wormedit::layer_id_t{2}}});
    CHECK_FALSE(contradictory);
    CHECK(has_code(contradictory.diagnostics, wormedit::diagnostic_code_t::invalid_id));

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
        chart, std::get<wormedit::editor_field_scene_index_t>(built), move_view,
        {.field_left_pixels = 10.0, .field_width_pixels = 200.0});
    REQUIRE(moved);
    const auto ghost = std::ranges::find_if(moved.scene->note_endpoints, [](const auto& endpoint) {
        return endpoint.note == wormedit::object_id_t{11} && endpoint.proposal_ghost;
    });
    REQUIRE(ghost != moved.scene->note_endpoints.end());
    REQUIRE(ghost->semantic_color.has_value());
    CHECK(*ghost->semantic_color == wormedit::color_rgba_t{31, 32, 33, 210});

    chart.semantic_layers[1].visible = false;
    const auto secondary_index = wormedit::build_editor_field_scene_index(chart, 8);
    REQUIRE(std::holds_alternative<wormedit::editor_field_scene_index_t>(secondary_index));
    const auto secondary_view = view(8);
    const auto secondary = wormedit::editor_field_scene_view_t::from(
        chart, std::get<wormedit::editor_field_scene_index_t>(secondary_index), secondary_view,
        {.field_left_pixels = 10.0, .field_width_pixels = 200.0});
    REQUIRE(secondary);
    REQUIRE(secondary.scene->note_endpoints.front().semantic_color.has_value());
    CHECK(*secondary.scene->note_endpoints.front().semantic_color ==
          wormedit::color_rgba_t{51, 52, 53, 220});
}

TEST_CASE("field scene composes an independently scrolled BGM pane",
          "[unit][core][editor-scene][bgm]") {
    auto chart = scene_chart();
    chart.bgm_source_lanes = {
        {.id = wormedit::object_id_t{31}, .name = "first", .source_order = 7},
        {.id = wormedit::object_id_t{30}, .name = "second", .source_order = 3},
        {.id = wormedit::object_id_t{32}, .name = "third", .source_order = 9},
    };
    chart.measures[0].bgm_events = {
        {.id = wormedit::object_id_t{12},
         .position = {wormedit::measure_id_t{1}, 480},
         .source_lane = wormedit::object_id_t{30},
         .sound = wormedit::resource_id_t{40}},
        {.id = wormedit::object_id_t{13},
         .position = {wormedit::measure_id_t{1}, 0},
         .source_lane = wormedit::object_id_t{31}},
    };
    chart.measures[1].bgm_events = {
        {.id = wormedit::object_id_t{14},
         .position = {wormedit::measure_id_t{2}, 480},
         .source_lane = wormedit::object_id_t{32}},
    };
    auto scene_view = view();
    scene_view.selected_objects.push_back(
        {wormedit::editor_selection_object_kind_t::bgm_event, wormedit::object_id_t{12}});
    const auto built = wormedit::build_editor_field_scene_index(chart, 7);
    REQUIRE(std::holds_alternative<wormedit::editor_field_scene_index_t>(built));

    const auto result = wormedit::editor_field_scene_view_t::from(
        chart, std::get<wormedit::editor_field_scene_index_t>(built), scene_view,
        {.field_left_pixels = 10.0,
         .field_width_pixels = 200.0,
         .bgm_pane_left_pixels = 220.0,
         .bgm_pane_width_pixels = 60.0,
         .bgm_lane_width_pixels = 40.0,
         .bgm_horizontal_scroll_pixels = 20.0});
    REQUIRE(result);
    REQUIRE(result.scene->bgm_lanes.size() == 2);
    CHECK(result.scene->bgm_lanes[0].source_lane == wormedit::object_id_t{31});
    CHECK(result.scene->bgm_lanes[0].source_order == 7);
    CHECK(result.scene->bgm_lanes[0].bounds.left == 220.0);
    CHECK(result.scene->bgm_lanes[0].bounds.right == 240.0);
    CHECK(result.scene->bgm_lanes[1].source_lane == wormedit::object_id_t{30});
    CHECK(result.scene->bgm_lanes[1].source_order == 3);
    CHECK(result.scene->bgm_lanes[1].bounds.left == 240.0);
    CHECK(result.scene->bgm_lanes[1].bounds.right == 280.0);
    REQUIRE(result.scene->bgm_events.size() == 1);
    CHECK(result.scene->bgm_events[0].event == wormedit::object_id_t{12});
    CHECK(result.scene->bgm_events[0].source_lane == wormedit::object_id_t{30});
    CHECK(result.scene->bgm_events[0].sound == wormedit::resource_id_t{40});
    CHECK(result.scene->bgm_events[0].selected);
    CHECK(result.scene->bgm_events[0].bounds.left == 240.0);
    CHECK(result.scene->bgm_events[0].bounds.right == 280.0);
    CHECK(result.scene->bgm_events[0].bounds.top == Catch::Approx(0.0));
    CHECK(result.scene->bgm_events[0].bounds.bottom == Catch::Approx(10.0));

    const auto disabled = wormedit::editor_field_scene_view_t::from(
        chart, std::get<wormedit::editor_field_scene_index_t>(built), scene_view,
        {.field_left_pixels = 10.0, .field_width_pixels = 200.0});
    REQUIRE(disabled);
    CHECK(disabled.scene->bgm_lanes.empty());
    CHECK(disabled.scene->bgm_events.empty());

    const auto primitive_count =
        result.scene->layout_bands.size() + result.scene->lanes.size() +
        result.scene->comparison_differences.size() + result.scene->grid_lines.size() +
        result.scene->hold_bodies.size() + result.scene->note_endpoints.size() +
        result.scene->bgm_lanes.size() + result.scene->bgm_events.size() +
        static_cast<std::size_t>(result.scene->cursor.has_value());
    const auto capped = wormedit::editor_field_scene_view_t::from(
        chart, std::get<wormedit::editor_field_scene_index_t>(built), scene_view,
        {.field_left_pixels = 10.0,
         .field_width_pixels = 200.0,
         .bgm_pane_left_pixels = 220.0,
         .bgm_pane_width_pixels = 60.0,
         .bgm_lane_width_pixels = 40.0,
         .bgm_horizontal_scroll_pixels = 20.0,
         .maximum_scene_primitives = primitive_count - 1});
    CHECK_FALSE(capped);
    CHECK_FALSE(capped.scene.has_value());

    const auto invalid_geometry = wormedit::editor_field_scene_view_t::from(
        chart, std::get<wormedit::editor_field_scene_index_t>(built), scene_view,
        {.field_left_pixels = 10.0,
         .field_width_pixels = 200.0,
         .bgm_pane_left_pixels = 220.0,
         .bgm_pane_width_pixels = -1.0});
    CHECK_FALSE(invalid_geometry);
    CHECK_FALSE(invalid_geometry.scene.has_value());

    const auto excessive_scroll = wormedit::editor_field_scene_view_t::from(
        chart, std::get<wormedit::editor_field_scene_index_t>(built), scene_view,
        {.field_left_pixels = 10.0,
         .field_width_pixels = 200.0,
         .bgm_pane_left_pixels = 220.0,
         .bgm_pane_width_pixels = 60.0,
         .bgm_lane_width_pixels = 40.0,
         .bgm_horizontal_scroll_pixels = 61.0});
    CHECK_FALSE(excessive_scroll);
    CHECK_FALSE(excessive_scroll.scene.has_value());
}

TEST_CASE("field scene rejects stale indexes and returns no partial geometry at hard caps",
          "[unit][core][editor-scene][bounds]") {
    const auto chart = scene_chart();
    const auto too_small = wormedit::build_editor_field_scene_index(
        chart, 7, {.maximum_notes = 1, .maximum_layout_segments = 2});
    REQUIRE(std::holds_alternative<wormedit::diagnostic_list_t>(too_small));
    CHECK(has_code(std::get<wormedit::diagnostic_list_t>(too_small),
                   wormedit::diagnostic_code_t::invalid_resolution));

    const auto no_bgm_capacity = wormedit::build_editor_field_scene_index(
        chart, 7, {.maximum_notes = 2, .maximum_bgm_events = 0, .maximum_layout_segments = 2});
    REQUIRE(std::holds_alternative<wormedit::diagnostic_list_t>(no_bgm_capacity));
    CHECK(has_code(std::get<wormedit::diagnostic_list_t>(no_bgm_capacity),
                   wormedit::diagnostic_code_t::invalid_resolution));

    auto duplicate_bgm = chart;
    duplicate_bgm.measures[1].bgm_events.push_back({.id = wormedit::object_id_t{12},
                                                    .position = {wormedit::measure_id_t{2}, 0},
                                                    .source_lane = wormedit::object_id_t{30}});
    const auto duplicate_bgm_index = wormedit::build_editor_field_scene_index(duplicate_bgm, 7);
    REQUIRE(std::holds_alternative<wormedit::diagnostic_list_t>(duplicate_bgm_index));
    CHECK(has_code(std::get<wormedit::diagnostic_list_t>(duplicate_bgm_index),
                   wormedit::diagnostic_code_t::duplicate_id));

    const auto built = wormedit::build_editor_field_scene_index(chart, 7);
    REQUIRE(std::holds_alternative<wormedit::editor_field_scene_index_t>(built));
    const auto& index = std::get<wormedit::editor_field_scene_index_t>(built);
    const auto stale = wormedit::editor_field_scene_view_t::from(
        chart, index, view(8), {.field_left_pixels = 0, .field_width_pixels = 200});
    CHECK_FALSE(stale);
    CHECK_FALSE(stale.scene.has_value());

    const auto capped = wormedit::editor_field_scene_view_t::from(
        chart, index, view(),
        {.field_left_pixels = 0, .field_width_pixels = 200, .maximum_scene_primitives = 1});
    CHECK_FALSE(capped);
    CHECK_FALSE(capped.scene.has_value());
    CHECK(has_code(capped.diagnostics, wormedit::diagnostic_code_t::invalid_resolution));

    const auto work_capped = wormedit::editor_field_scene_view_t::from(
        chart, index, view(),
        {.field_left_pixels = 0, .field_width_pixels = 200, .maximum_composition_operations = 1});
    CHECK_FALSE(work_capped);
    CHECK_FALSE(work_capped.scene.has_value());

    const auto bad_comparison = wormedit::editor_field_scene_view_t::from(
        chart, index, view(),
        {.field_left_pixels = 0,
         .field_width_pixels = 200,
         .comparison_difference_rows = {{wormedit::measure_id_t{999}, 0}}});
    CHECK_FALSE(bad_comparison);
    CHECK_FALSE(bad_comparison.scene.has_value());

    const auto duplicate_comparison = wormedit::editor_field_scene_view_t::from(
        chart, index, view(),
        {.field_left_pixels = 0,
         .field_width_pixels = 200,
         .comparison_difference_rows = {{wormedit::measure_id_t{1}, 720},
                                        {wormedit::measure_id_t{1}, 720}}});
    CHECK_FALSE(duplicate_comparison);
    CHECK(has_code(duplicate_comparison.diagnostics, wormedit::diagnostic_code_t::collision));

    const auto comparison_capped = wormedit::editor_field_scene_view_t::from(
        chart, index, view(),
        {.field_left_pixels = 0,
         .field_width_pixels = 200,
         .comparison_difference_rows = {{wormedit::measure_id_t{1}, 720},
                                        {wormedit::measure_id_t{2}, 0}},
         .maximum_comparison_difference_rows = 1});
    CHECK_FALSE(comparison_capped);
    CHECK_FALSE(comparison_capped.scene.has_value());
}

TEST_CASE("field scene interval tree narrows a sparse 50k-note viewport",
          "[unit][core][editor-scene][stress]") {
    auto chart = scene_chart();
    chart.divisions_per_standard_measure = 100'000;
    chart.measures.resize(1);
    chart.measures.front().notes.clear();
    chart.measures.front().notes.reserve(50'000);
    for (std::uint64_t note = 0; note < 50'000; ++note) {
        chart.measures.front().notes.push_back({.id = wormedit::object_id_t{100 + note},
                                                .position = {wormedit::measure_id_t{1}, note * 2},
                                                .lane = wormedit::lane_id_t{1}});
    }
    chart.lane_layouts.resize(1);
    auto scene_view = view();
    scene_view.cursor = {wormedit::measure_id_t{1}, 98'000};
    scene_view.pixels_per_standard_measure = 4'096.0;
    scene_view.viewport_height_pixels = 1.0;
    scene_view.viewport_scroll_pixels = 4'013.58;
    scene_view.selected_notes.clear();
    scene_view.selected_objects.clear();

    const auto built = wormedit::build_editor_field_scene_index(chart, 7);
    REQUIRE(std::holds_alternative<wormedit::editor_field_scene_index_t>(built));
    const auto result = wormedit::editor_field_scene_view_t::from(
        chart, std::get<wormedit::editor_field_scene_index_t>(built), scene_view,
        {.field_left_pixels = 0,
         .field_width_pixels = 100,
         .note_head_height_pixels = 0.1,
         .maximum_composition_operations = 2'000});
    REQUIRE(result);
    CHECK(result.scene->note_endpoints.size() < 20);
    CHECK(result.scene->cursor.has_value());
}

TEST_CASE("scene margin validation rejects invalid values and retains default twenty percent",
          "[editor-scene][anchor-scene]") {
    const auto chart = scene_chart();
    const auto index = std::get<wormedit::editor_field_scene_index_t>(
        wormedit::build_editor_field_scene_index(chart, 7));
    auto current = view();
    const wormedit::editor_field_scene_request_t request{.field_left_pixels = 10, .field_width_pixels = 200};
    wormedit::editor_field_scene_window_t window;
    REQUIRE(wormedit::editor_field_scene_view_t::from(chart, index, current, request, window));
    current.viewport_scroll_pixels = -current.viewport_height_pixels * 0.35;
    CHECK_FALSE(wormedit::editor_field_scene_view_t::from(chart, index, current, request));
    CHECK_FALSE(wormedit::editor_field_scene_view_t::from(chart, index, current, request, window));
    current.viewport_scroll_pixels = 0;
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double infinity = std::numeric_limits<double>::infinity();
    for (const auto [minimum, end] : {std::pair{0.19, 0.2}, std::pair{1.01, 0.2},
                                    std::pair{0.2, -0.01}, std::pair{0.2, 0.21},
                                    std::pair{nan, 0.2}, std::pair{0.2, nan}, std::pair{infinity, 0.2}}) {
        current.viewport_minimum_margin_fraction = minimum;
        current.viewport_end_margin_fraction = end;
        CHECK_FALSE(wormedit::editor_field_scene_view_t::from(chart, index, current, request));
        CHECK_FALSE(
            wormedit::editor_field_scene_view_t::from(chart, index, current, request, window));
    }
}

namespace {

void check_dp_field_lane(const auto& painted, wormedit::lane_id_t expected, bool left) {
    CHECK(painted.lane == expected);
    CHECK(painted.stage == (left ? wormedit::stage_group_t::left : wormedit::stage_group_t::right));
}

void check_dp_field_layout(const wormedit::lane_layout_t& layout) {
    using namespace wormedit;
    INFO(layout.profile_id);
    auto chart = scene_chart();
    chart.lane_layouts.resize(1);
    chart.lane_layouts.front().layout = layout;
    for (auto& measure : chart.measures) measure.notes.clear();
    const auto built = build_editor_field_scene_index(chart, 7);
    REQUIRE(std::holds_alternative<editor_field_scene_index_t>(built));
    auto dp_view = view();
    dp_view.active_lane = layout.lanes.front().id;
    dp_view.selected_notes.clear();
    dp_view.selected_objects.clear();
    const auto result =
        editor_field_scene_view_t::from(chart, std::get<editor_field_scene_index_t>(built), dp_view,
                                        {.field_left_pixels = 10.0,
                                         .field_width_pixels = 400.0,
                                         .split_stage_gutter_pixels = 12.0});
    REQUIRE(result);
    REQUIRE(result.scene->lanes.size() == layout.lanes.size());
    const auto split = *layout.split_after_column;
    for (std::size_t i = 0; i < layout.lanes.size(); ++i) {
        const auto& painted = result.scene->lanes[i];
        check_dp_field_lane(painted, layout.lanes[i].id, i < split);
    }
    CHECK(result.scene->lanes[split].bounds.left -
          result.scene->lanes[split - 1].bounds.right == Catch::Approx(12.0));

}

} // namespace

TEST_CASE("DP field keeps all P1 lanes before P2 with stage-local display orders",
          "[unit][core][editor-scene]") {
    for (const auto& descriptor : wormedit::built_in_bms_lane_profiles()) {
        if (descriptor.profile.layout.split_stage) check_dp_field_layout(descriptor.profile.layout);
    }
}

TEST_CASE("field scene skips selected IDs that no longer exist instead of rejecting the view",
          "[unit][core][editor-scene][selection]") {
    const auto chart = scene_chart();
    const auto built = wormedit::build_editor_field_scene_index(chart, 7);
    REQUIRE(std::holds_alternative<wormedit::editor_field_scene_index_t>(built));
    auto stale = view();
    stale.selected_notes = {wormedit::object_id_t{11}, wormedit::object_id_t{900},
                            wormedit::object_id_t{901}};
    const auto result = wormedit::editor_field_scene_view_t::from(
        chart, std::get<wormedit::editor_field_scene_index_t>(built), stale,
        {.field_left_pixels = 10.0, .field_width_pixels = 200.0});
    REQUIRE(result);
    CHECK(result.scene->visible_end_row > result.scene->visible_begin_row);
}

namespace {

auto scratch_geometry_chart(const wormedit::lane_input_profile_t& profile)
    -> wormedit::chart_document_t {
    auto chart = scene_chart();
    chart.lane_layouts.resize(1);
    chart.lane_layouts.front().layout = profile.layout;
    chart.input_profile = profile.input;
    for (auto& measure : chart.measures) measure.notes.clear();
    return chart;
}

auto scratch_geometry_view(const wormedit::chart_document_t& chart,
                           wormedit::editor_scratch_presentation_t sides)
    -> wormedit::editor_interaction_view_model_t {
    auto current = view();
    current.scratch_on_right = sides;
    current.active_lane = chart.lane_layouts.front().layout.lanes.front().id;
    current.selected_notes.clear();
    current.selected_objects.clear();
    return current;
}

auto scratch_geometry_index(const wormedit::chart_document_t& chart)
    -> wormedit::editor_field_scene_index_t {
    auto built = wormedit::build_editor_field_scene_index(chart, 7);
    REQUIRE(std::holds_alternative<wormedit::editor_field_scene_index_t>(built));
    return std::get<wormedit::editor_field_scene_index_t>(std::move(built));
}

void check_scratch_lane(const wormedit::editor_field_scene_view_t& scene, std::size_t slot,
                        wormedit::stage_group_t stage) {
    REQUIRE(scene.lanes.size() > slot);
    CHECK(scene.lanes[slot].role == wormedit::lane_role_t::scratch);
    CHECK(scene.lanes[slot].stage == stage);
}

} // namespace

TEST_CASE("Scratch presentation previews SP7 from the right without changing authored lanes",
          "[unit][core][editor-scene][scratch-presentation]") {
    const auto profile = wormedit::make_bms_7k_profile();
    auto chart = scratch_geometry_chart(profile);
    CHECK(wormedit::editor_presented_column(profile.layout, wormedit::lane_id_t{9999}, {}) == -1);
    const wormedit::editor_scratch_presentation_t sides{true, std::nullopt};
    const auto current = scratch_geometry_view(chart, sides);
    const auto index = scratch_geometry_index(chart);
    const auto result = wormedit::editor_field_scene_view_t::from(
        chart, index, current, {.field_width_pixels = 800, .scratch_on_right = sides});
    REQUIRE(result);
    check_scratch_lane(*result.scene, 7, wormedit::stage_group_t::left);
    CHECK(result.scene->lanes.front().role == wormedit::lane_role_t::playable);
    CHECK(chart.lane_layouts.front().layout.lanes.front().id == profile.layout.lanes.front().id);
    CHECK(chart.lane_layouts.front().layout.lanes.front().display_order == profile.layout.lanes.front().display_order);
}

TEST_CASE("Scratch presentation moves both DP5 scratches to each side's left and invalidates scene cache",
          "[unit][core][editor-scene][scratch-presentation]") {
    auto chart = scratch_geometry_chart(wormedit::make_bms_10k_standard_profile());
    const auto index = scratch_geometry_index(chart);
    auto current = scratch_geometry_view(chart, {});
    wormedit::editor_field_scene_request_t request{.field_width_pixels = 1212};
    wormedit::editor_field_scene_window_t window;
    REQUIRE(wormedit::editor_field_scene_view_t::from(chart, index, current, request, window));
    const auto rebuilds = window.rebuild_count;
    current.scratch_on_right = request.scratch_on_right = {false, false};
    CHECK_FALSE(wormedit::can_reuse_editor_field_scene_window(chart, index, current, request, window));
    const auto result =
        wormedit::editor_field_scene_view_t::from(chart, index, current, request, window);
    REQUIRE(result);
    check_scratch_lane(*result.scene, 0, wormedit::stage_group_t::left);
    check_scratch_lane(*result.scene, 6, wormedit::stage_group_t::right);
    CHECK(window.rebuild_count == rebuilds + 1);
}

TEST_CASE("field-scene index expected errors retain validation diagnostics", "[unit][core][editor-scene][results]") {
    auto chart = scene_chart();
    chart.id = {};
    const auto built = wormedit::editor_field_scene_index_t::from(chart, 7);
    REQUIRE_FALSE(built);
    REQUIRE(built.error().size() == 1);
    CHECK(built.error().front().code == wormedit::diagnostic_code_t::invalid_resolution);
    CHECK(built.error().front().message == "field-scene index limits and chart identity must be valid");
}

namespace {

auto has_warning_scene_adapter() -> bool {
    wormedit::editor_field_scene_view_outcome_t outcome{
        .value = wormedit::editor_field_scene_view_t{},
        .diagnostics = {{.severity = wormedit::diagnostic_severity_t::warning,
                         .code = wormedit::diagnostic_code_t::unsupported_feature,
                         .message = "warning"}}};
    if (!outcome.ok()) return false;
    auto legacy = wormedit::editor_field_scene_view_result_t::from(std::move(outcome));
    if (!legacy || legacy.has_errors()) return false;
    auto restored = std::move(legacy).into_outcome();
    return restored.value.has_value() && restored.ok() && restored.value->primitive_count() == 0 &&
        restored.diagnostics.size() == 1 && restored.diagnostics.front().message == "warning";
}

} // namespace

TEST_CASE("field-scene adapters preserve warning acceptance and scene presence", "[unit][core][editor-scene][results]") {
    CHECK(has_warning_scene_adapter());
}
