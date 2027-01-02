#include "editor_scene_fixture.h"
#include <wormedit/core/editor_scene.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

using wormedit::test::lane;
using wormedit::test::scene_chart;
using wormedit::test::view;

namespace {

void check_window_bounds(const wormedit::editor_field_rect_t& actual,
                         const wormedit::editor_field_rect_t& expected) {
    CHECK(actual.left == Catch::Approx(expected.left).margin(1e-9));
    CHECK(actual.right == Catch::Approx(expected.right).margin(1e-9));
    CHECK(actual.top == Catch::Approx(expected.top).margin(1e-9));
    CHECK(actual.bottom == Catch::Approx(expected.bottom).margin(1e-9));
}

template <typename Geometry, typename Check>
void check_window_geometry(const std::vector<Geometry>& actual,
                           const std::vector<Geometry>& expected, Check check) {
    REQUIRE(actual.size() == expected.size());
    for (std::size_t i = 0; i < actual.size(); ++i) check(actual[i], expected[i]);
}

void check_window_band(const wormedit::editor_field_layout_band_t& a,
                       const wormedit::editor_field_layout_band_t& e) {
    CHECK(std::tie(a.begin_row, a.end_row, a.profile_id, a.split_stage) ==
          std::tie(e.begin_row, e.end_row, e.profile_id, e.split_stage));
    CHECK(a.top_pixels == Catch::Approx(e.top_pixels).margin(1e-9));
    CHECK(a.bottom_pixels == Catch::Approx(e.bottom_pixels).margin(1e-9));
}

void check_window_lane(const wormedit::editor_field_lane_geometry_t& a,
                       const wormedit::editor_field_lane_geometry_t& e) {
    CHECK(std::tie(a.layout_band, a.lane, a.role, a.stage, a.glyph, a.display_order) ==
          std::tie(e.layout_band, e.lane, e.role, e.stage, e.glyph, e.display_order));
    check_window_bounds(a.bounds, e.bounds);
}

void check_window_endpoint(const wormedit::editor_field_note_endpoint_geometry_t& a,
                           const wormedit::editor_field_note_endpoint_geometry_t& e) {
    CHECK(std::tie(a.note, a.lane, a.sound, a.glyph, a.kind, a.tail, a.selected,
        a.semantic_color, a.proposal_origin, a.proposal_ghost, a.paint_preview,
        a.paint_erase_preview, a.paint_invalid_preview) ==
          std::tie(e.note, e.lane, e.sound, e.glyph, e.kind, e.tail, e.selected,
        e.semantic_color, e.proposal_origin, e.proposal_ghost, e.paint_preview,
        e.paint_erase_preview, e.paint_invalid_preview));
    check_window_bounds(a.bounds, e.bounds);
}

void check_window_hold(const wormedit::editor_field_hold_body_geometry_t& a,
                       const wormedit::editor_field_hold_body_geometry_t& e) {
    CHECK(std::tie(a.note, a.lane, a.selected, a.semantic_color, a.proposal_origin, a.proposal_ghost) ==
          std::tie(e.note, e.lane, e.selected, e.semantic_color, e.proposal_origin, e.proposal_ghost));
    check_window_bounds(a.bounds, e.bounds);
}

void check_window_bgm_lane(const wormedit::editor_field_bgm_lane_geometry_t& a,
                           const wormedit::editor_field_bgm_lane_geometry_t& e) {
    CHECK(std::tie(a.source_lane, a.source_order) == std::tie(e.source_lane, e.source_order));
    check_window_bounds(a.bounds, e.bounds);
}

void check_window_bgm_event(const wormedit::editor_field_bgm_event_geometry_t& a,
                            const wormedit::editor_field_bgm_event_geometry_t& e) {
    CHECK(std::tie(a.event, a.source_lane, a.sound, a.bmson_restart, a.selected) ==
          std::tie(e.event, e.source_lane, e.sound, e.bmson_restart, e.selected));
    check_window_bounds(a.bounds, e.bounds);
}

void check_window_bga_event(const wormedit::editor_field_bga_event_geometry_t& a,
                            const wormedit::editor_field_bga_event_geometry_t& e) {
    CHECK(std::tie(a.event, a.resource, a.kind, a.row, a.overlap_count, a.selected) ==
          std::tie(e.event, e.resource, e.kind, e.row, e.overlap_count, e.selected));
    check_window_bounds(a.bounds, e.bounds);
}

void check_window_grid_line(const wormedit::editor_field_grid_geometry_t& a,
                            const wormedit::editor_field_grid_geometry_t& e) {
    CHECK(std::tie(a.chart_row, a.kind, a.emphasis) == std::tie(e.chart_row, e.kind, e.emphasis));
    CHECK(a.y_pixels == Catch::Approx(e.y_pixels).margin(1e-9));
}

void check_window_cursor(const wormedit::editor_field_scene_view_t& actual,
                         const wormedit::editor_field_scene_view_t& expected) {
    REQUIRE(actual.cursor.has_value() == expected.cursor.has_value());
    if (actual.cursor) {
        CHECK(actual.cursor->lane == expected.cursor->lane);
        check_window_bounds(actual.cursor->bounds, expected.cursor->bounds);
    }
}

void check_window_scene(const wormedit::editor_field_scene_view_t& actual,
                        const wormedit::editor_field_scene_view_t& expected) {
    CHECK(actual.visible_begin_row == expected.visible_begin_row);
    CHECK(actual.visible_end_row == expected.visible_end_row);
    check_window_geometry(actual.layout_bands, expected.layout_bands, check_window_band);
    check_window_geometry(actual.lanes, expected.lanes, check_window_lane);
    check_window_geometry(actual.note_endpoints, expected.note_endpoints, check_window_endpoint);
    check_window_geometry(actual.hold_bodies, expected.hold_bodies, check_window_hold);
    check_window_geometry(actual.bgm_lanes, expected.bgm_lanes, check_window_bgm_lane);
    check_window_geometry(actual.bgm_events, expected.bgm_events, check_window_bgm_event);
    check_window_geometry(actual.bga_events, expected.bga_events, check_window_bga_event);
    check_window_geometry(actual.grid_lines, expected.grid_lines, check_window_grid_line);
    check_window_cursor(actual, expected);
    REQUIRE(actual.comparison_differences.size() == expected.comparison_differences.size());
}

auto window_chart() -> wormedit::chart_document_t {
    auto chart = scene_chart();
    for (std::uint64_t i = 3; i <= 24; ++i)
        chart.measures.push_back({.id = wormedit::measure_id_t{i},
            .definition = {{1, 1}, wormedit::meter_t{4, 4}},
            .notes = {{.id = wormedit::object_id_t{100 + i},
                .position = {wormedit::measure_id_t{i}, i * 17},
                .lane = wormedit::lane_id_t{1}}}});
    chart.measures[0].notes[1].end = wormedit::local_position_t{wormedit::measure_id_t{8}, 240};
    return chart;
}

void require_two_bga_events(const wormedit::editor_field_scene_view_result_t& result,
                            wormedit::object_id_t first, wormedit::object_id_t second) {
    REQUIRE(result);
    REQUIRE(result.scene->bga_events.size() == 2);
    CHECK(result.scene->bga_events[0].event == first);
    CHECK(result.scene->bga_events[1].event == second);
}

void require_metadata_bga_events(
    const wormedit::editor_field_scene_window_metadata_view_t& metadata) {
    REQUIRE(metadata.projection);
    REQUIRE(metadata.projection.scene->bga_events.size() == 2);
}

void check_single_bga_lane(const wormedit::editor_field_scene_view_result_t& frame) {
    REQUIRE(frame);
    CHECK(frame.scene->bga_lanes.size() == 1);
    CHECK(frame.scene->bga_events.size() == 1);
}

void check_bga_window_projection(const wormedit::chart_document_t& chart,
                                const wormedit::editor_field_scene_index_t& index,
                                const wormedit::editor_interaction_view_model_t& current,
                                const wormedit::editor_field_scene_request_t& request) {
    wormedit::editor_field_scene_window_t window;
    const auto initial = wormedit::editor_field_scene_view_result_t::from(
        wormedit::editor_field_scene_view_result_t::from(chart, index, current, request, window));
    REQUIRE(initial);
    const auto metadata = wormedit::editor_field_scene_window_metadata_view_t::from(
        chart, index, current, request, window);
    require_metadata_bga_events(metadata);
    const auto cached =
        wormedit::editor_field_scene_view_t::from(chart, index, current, request, window);
    const auto fresh = wormedit::editor_field_scene_view_t::from(chart, index, current, request);
    require_two_bga_events(cached, wormedit::object_id_t{900}, wormedit::object_id_t{901});
    require_two_bga_events(fresh, wormedit::object_id_t{900}, wormedit::object_id_t{901});
    check_window_scene(*cached.scene, *fresh.scene);
}

void check_reused_frame(const wormedit::chart_document_t& chart,
                        const wormedit::editor_field_scene_index_t& index,
                        const wormedit::editor_interaction_view_model_t& current,
                        const wormedit::editor_field_scene_request_t& request,
                        wormedit::editor_field_scene_window_t& window) {
    const auto reused =
        wormedit::editor_field_scene_view_t::from(chart, index, current, request, window);
    const auto fresh = wormedit::editor_field_scene_view_t::from(chart, index, current, request);
    REQUIRE(reused); REQUIRE(fresh);
    check_window_scene(*reused.scene, *fresh.scene);
}

} // namespace

TEST_CASE("Compose scene window matches fresh geometry in both directions", "[editor-scene][scene-window]") {
    const auto chart = window_chart();
    const auto built = wormedit::build_editor_field_scene_index(chart, 7);
    REQUIRE(std::holds_alternative<wormedit::editor_field_scene_index_t>(built));
    const auto& index = std::get<wormedit::editor_field_scene_index_t>(built);
    for (const auto direction : {wormedit::editor_field_scroll_direction_t::up,
                                 wormedit::editor_field_scroll_direction_t::down}) {
        wormedit::editor_field_scene_window_t window;
        auto current = view();
        wormedit::editor_field_scene_request_t request{.field_left_pixels = 10,
            .field_width_pixels = 200, .scroll_direction = direction,
            .bgm_pane_left_pixels = 220, .bgm_pane_width_pixels = 36};
        for (const double scroll : {0.0, 19.75, 64.25, 120.5, 220.75, 401.25, 411.5, 500.25, 799.75}) {
            current.viewport_scroll_pixels = scroll;
            check_reused_frame(chart, index, current, request, window);
        }
        CHECK(window.reuse_count > 0);
        CHECK(window.rebuild_count < 9);
        current.active_lane = wormedit::lane_id_t{2};
        current.cursor = {wormedit::measure_id_t{4}, 480};
        check_reused_frame(chart, index, current, request, window);
    }
}

TEST_CASE("Compose scene window rebuilds for stable input changes and falls back for previews", "[editor-scene][scene-window]") {
    auto chart = window_chart();
    auto built = wormedit::build_editor_field_scene_index(chart, 7);
    auto index = std::get<wormedit::editor_field_scene_index_t>(built);
    auto current = view();
    wormedit::editor_field_scene_request_t request{.field_width_pixels = 200};
    wormedit::editor_field_scene_window_t window;
    check_reused_frame(chart, index, current, request, window);
    const auto rebuilt = window.rebuild_count;
    current.selected_notes.clear();
    check_reused_frame(chart, index, current, request, window);
    CHECK(window.rebuild_count == rebuilt + 1);
    current.pixels_per_standard_measure = 384;
    check_reused_frame(chart, index, current, request, window);
    CHECK(window.rebuild_count == rebuilt + 2);
    request.field_width_pixels = 240;
    check_reused_frame(chart, index, current, request, window);
    CHECK(window.rebuild_count == rebuilt + 3);
    current.document_revision = 8;
    index = std::get<wormedit::editor_field_scene_index_t>(wormedit::build_editor_field_scene_index(chart, 8));
    check_reused_frame(chart, index, current, request, window);
    CHECK(window.rebuild_count == rebuilt + 4);
    request.comparison_difference_rows = {{wormedit::measure_id_t{1}, 240}};
    check_reused_frame(chart, index, current, request, window);
    CHECK_FALSE(window.scene);
}

TEST_CASE("cached BGA projection returns each event once with fresh geometry parity",
          "[editor-scene][scene-window][bga]") {
    auto chart = window_chart();
    chart.bga_events = {
        {.id = wormedit::object_id_t{900},
         .position = {wormedit::measure_id_t{1}, 720},
         .resource = wormedit::resource_id_t{90}},
        {.id = wormedit::object_id_t{901},
         .position = {wormedit::measure_id_t{1}, 900},
         .resource = wormedit::resource_id_t{91},
         .kind = wormedit::visual_event_kind_t::video},
    };
    const auto index = std::get<wormedit::editor_field_scene_index_t>(
        wormedit::build_editor_field_scene_index(chart, 7));
    auto current = view();
    current.bga_lane_visible = true;
    auto request = wormedit::editor_field_scene_request_t{
        .field_left_pixels = 10.0,
        .field_width_pixels = 200.0,
        .bgm_pane_left_pixels = 220.0,
        .bgm_pane_width_pixels = 36.0,
        .bga_pane_left_pixels = 270.0,
        .bga_pane_width_pixels = 48.0,
    };
    for (const auto direction : {wormedit::editor_field_scroll_direction_t::up,
                                 wormedit::editor_field_scroll_direction_t::down}) {
        request.scroll_direction = direction;
        check_bga_window_projection(chart, index, current, request);
    }
}

TEST_CASE("Cached scene removes and restores a hidden BGA lane", "[editor-scene][scene-window][bga]") {
    using namespace wormedit;
    auto chart = window_chart();
    chart.bga_events = {{.id = object_id_t{900}, .position = {measure_id_t{1}, 720},
                         .resource = resource_id_t{90}}};
    const auto index = std::get<editor_field_scene_index_t>(build_editor_field_scene_index(chart, 7));
    auto current = view();
    const editor_field_scene_request_t request{
        .field_width_pixels = 200.0, .bga_pane_left_pixels = 220.0, .bga_pane_width_pixels = 48.0};
    editor_field_scene_window_t window;
    check_single_bga_lane(editor_field_scene_view_t::from(chart, index, current, request, window));
    current.bga_hidden_lane_mask = 1;
    const auto hidden = editor_field_scene_view_t::from(chart, index, current, request, window);
    REQUIRE(hidden);
    CHECK(hidden.scene->bga_lanes.empty());
    CHECK(hidden.scene->bga_events.empty());
    current.bga_hidden_lane_mask = 0;
    check_single_bga_lane(editor_field_scene_view_t::from(chart, index, current, request, window));
}

namespace {

void check_window_rejection(const wormedit::editor_field_scene_view_result_t& reused,
                            const wormedit::editor_field_scene_view_result_t& fresh) {
    REQUIRE_FALSE(reused);
    REQUIRE_FALSE(fresh);
    REQUIRE_FALSE(reused.diagnostics.empty());
    REQUIRE_FALSE(fresh.diagnostics.empty());
    CHECK(std::tie(reused.diagnostics.front().code, reused.diagnostics.front().message) ==
          std::tie(fresh.diagnostics.front().code, fresh.diagnostics.front().message));
}

} // namespace

TEST_CASE("Compose scene window preserves primitive rejection when cursor enters cached window", "[editor-scene][scene-window]") {
    auto chart = scene_chart();
    chart.measures.resize(1);
    chart.measures.front().notes.resize(1);
    chart.lane_layouts.resize(1);
    const auto built = wormedit::build_editor_field_scene_index(chart, 7);
    REQUIRE(std::holds_alternative<wormedit::editor_field_scene_index_t>(built));
    const auto& index = std::get<wormedit::editor_field_scene_index_t>(built);
    auto current = view();
    current.cursor = {wormedit::measure_id_t{1}, 240};
    current.active_lane = wormedit::lane_id_t{999};
    current.viewport_scroll_pixels = 0;
    current.viewport_height_pixels = 384;
    wormedit::editor_field_scene_request_t request{.field_width_pixels = 200};
    const auto initial = wormedit::editor_field_scene_view_t::from(chart, index, current, request);
    REQUIRE(initial);
    const auto& scene = *initial.scene;
    request.maximum_scene_primitives = scene.layout_bands.size() + scene.lanes.size() +
        scene.grid_lines.size() + scene.note_endpoints.size();
    wormedit::editor_field_scene_window_t window;
    REQUIRE(wormedit::editor_field_scene_view_t::from(chart, index, current, request, window));
    REQUIRE(window.scene);
    current.active_lane = wormedit::lane_id_t{1};
    const auto reused =
        wormedit::editor_field_scene_view_t::from(chart, index, current, request, window);
    const auto fresh = wormedit::editor_field_scene_view_t::from(chart, index, current, request);
    check_window_rejection(reused, fresh);
    CHECK_FALSE(window.scene);
    CHECK(window.reuse_count == 0);
}

namespace {

template <class Condition>
void check_metadata(const Condition& condition, const char* expectation) {
    INFO(expectation);
    CHECK(static_cast<bool>(condition));
}

template <class Condition>
void check_metadata_false(const Condition& condition, const char* expectation) {
    INFO(expectation);
    CHECK_FALSE(static_cast<bool>(condition));
}

template <class Condition>
void require_metadata(const Condition& condition, const char* expectation) {
    INFO(expectation);
    REQUIRE(static_cast<bool>(condition));
}

} // namespace

TEST_CASE("Read-only window metadata matches fresh current layout and cursor",
          "[editor-scene][window-metadata]") {
    const auto chart = window_chart();
    const auto index = std::get<wormedit::editor_field_scene_index_t>(
        wormedit::build_editor_field_scene_index(chart, 7));
    for (const auto direction : {wormedit::editor_field_scroll_direction_t::up,
                                 wormedit::editor_field_scroll_direction_t::down}) {
        auto current = view();
        wormedit::editor_field_scene_request_t request{.field_left_pixels = 10,
                                                       .field_width_pixels = 200,
                                                       .scroll_direction = direction,
                                                       .bgm_pane_left_pixels = 220,
                                                       .bgm_pane_width_pixels = 36};
        wormedit::editor_field_scene_window_t window;
        require_metadata(
            wormedit::editor_field_scene_view_t::from(chart, index, current, request, window),
            "wormedit::editor_field_scene_view_t::from(chart, index, current, request,      "
            "                                                            window)");
        const auto counters = std::pair{window.rebuild_count, window.reuse_count};
        for (const double scroll : {0.0, 19.75, 64.25, 19.75, 0.0}) {
            current.viewport_scroll_pixels = scroll;
            current.active_lane = wormedit::lane_id_t{2};
            current.cursor = {wormedit::measure_id_t{4}, 480};
            require_metadata(
                wormedit::can_reuse_editor_field_scene_window(chart, index, current, request,
                                                              window),
                "wormedit::can_reuse_editor_field_scene_window(chart, index, current, request,     "
                "                                                              window)");
            const auto metadata = wormedit::editor_field_scene_window_metadata_view_t::from(
                chart, index, current, request, window);
            const auto fresh =
                wormedit::editor_field_scene_view_t::from(chart, index, current, request);
            require_metadata(metadata.projection, "metadata.projection");
            require_metadata(fresh, "fresh");
            const auto& actual = *metadata.projection.scene;
            const auto& expected = *fresh.scene;
            check_metadata(actual.visible_begin_row == expected.visible_begin_row,
                           "actual.visible_begin_row == expected.visible_begin_row");
            check_metadata(actual.visible_end_row == expected.visible_end_row,
                           "actual.visible_end_row == expected.visible_end_row");
            check_window_geometry(actual.layout_bands, expected.layout_bands, check_window_band);
            check_window_geometry(actual.lanes, expected.lanes, check_window_lane);
            check_window_geometry(actual.bgm_lanes, expected.bgm_lanes, check_window_bgm_lane);
            check_window_cursor(actual, expected);
            check_metadata(actual.note_endpoints.empty(), "actual.note_endpoints.empty()");
            check_metadata(actual.hold_bodies.empty(), "actual.hold_bodies.empty()");
            check_metadata(actual.bgm_events.empty(), "actual.bgm_events.empty()");
            for (const auto& hold : expected.hold_bodies) {
                check_metadata(hold.bounds.top >= metadata.hold_clip_top - 1e-9,
                               "hold.bounds.top >= metadata.hold_clip_top - 1e-9");
                check_metadata(hold.bounds.bottom <= metadata.hold_clip_bottom + 1e-9,
                               "hold.bounds.bottom <= metadata.hold_clip_bottom + 1e-9");
            }
            check_metadata(std::pair{window.rebuild_count, window.reuse_count} == counters,
                           "std::pair{window.rebuild_count, window.reuse_count} == counters");
        }
    }
}

TEST_CASE("Read-only metadata rejects stale window keys and transient composition",
          "[editor-scene][window-metadata]") {
    const auto chart = window_chart();
    const auto index = std::get<wormedit::editor_field_scene_index_t>(
        wormedit::build_editor_field_scene_index(chart, 7));
    auto current = view();
    wormedit::editor_field_scene_request_t request{.field_width_pixels = 200};
    wormedit::editor_field_scene_window_t window;
    require_metadata(
        wormedit::editor_field_scene_view_t::from(chart, index, current, request, window),
        "         wormedit::editor_field_scene_view_t::from(chart, index, current, request, "
        "window)");
    current.selected_notes.clear();
    check_metadata_false(
        wormedit::can_reuse_editor_field_scene_window(chart, index, current, request, window),
        "         wormedit::can_reuse_editor_field_scene_window(chart, index, current, request, "
        "window)");
    check_metadata_false(
        wormedit::editor_field_scene_window_metadata_view_t::from(chart, index, current, request,
                                                                  window)
            .projection,
        "         wormedit::editor_field_scene_window_metadata_view_t::from(chart, index, current, "
        "request, window)             .projection");
    current = view();
    request.comparison_difference_rows = {{wormedit::measure_id_t{1}, 240}};
    check_metadata_false(
        wormedit::can_reuse_editor_field_scene_window(chart, index, current, request, window),
        "         wormedit::can_reuse_editor_field_scene_window(chart, index, current, request, "
        "window)");
    check_metadata_false(
        wormedit::editor_field_scene_window_metadata_view_t::from(chart, index, current, request,
                                                                  window)
            .projection,
        "         wormedit::editor_field_scene_window_metadata_view_t::from(chart, index, current, "
        "request, window)             .projection");
    check_metadata(wormedit::editor_field_scene_view_t::from(chart, index, current, request),
                   "wormedit::editor_field_scene_view_t::from(chart, index, current, request)");
}

TEST_CASE("Window metadata preserves invalid geometry and primitive limit fallback",
          "[editor-scene][window-metadata]") {
    const auto chart = window_chart();
    const auto index = std::get<wormedit::editor_field_scene_index_t>(
        wormedit::build_editor_field_scene_index(chart, 7));
    auto current = view();
    wormedit::editor_field_scene_request_t request{.field_width_pixels = 200};
    wormedit::editor_field_scene_window_t window;
    require_metadata(
        wormedit::editor_field_scene_view_t::from(chart, index, current, request, window),
        "         wormedit::editor_field_scene_view_t::from(chart, index, current, request, "
        "window)");
    current.viewport_height_pixels = -1;
    check_metadata_false(
        wormedit::can_reuse_editor_field_scene_window(chart, index, current, request, window),
        "         wormedit::can_reuse_editor_field_scene_window(chart, index, current, request, "
        "window)");
    check_metadata_false(
        wormedit::editor_field_scene_window_metadata_view_t::from(chart, index, current, request,
                                                                  window)
            .projection,
        "         wormedit::editor_field_scene_window_metadata_view_t::from(chart, index, current, "
        "request, window)             .projection");
    current = view();
    request.maximum_scene_primitives = 1;
    check_metadata_false(
        wormedit::editor_field_scene_window_metadata_view_t::from(chart, index, current, request,
                                                                  window)
            .projection,
        "         wormedit::editor_field_scene_window_metadata_view_t::from(chart, index, current, "
        "request, window)             .projection");
    check_metadata_false(
        wormedit::editor_field_scene_view_t::from(chart, index, current, request, window),
        "         wormedit::editor_field_scene_view_t::from(chart, index, current, request, "
        "window)");
    check_metadata_false(window.scene, "window.scene");
}

namespace {

void expect_rejected_anchor_scene(const wormedit::chart_document_t& chart,
    const wormedit::editor_field_scene_index_t& index,
    const wormedit::editor_interaction_view_model_t& current,
    const wormedit::editor_field_scene_request_t& request,
    wormedit::editor_field_scene_window_t& window) {
    CHECK_FALSE(wormedit::editor_field_scene_view_t::from(chart, index, current, request));
    CHECK_FALSE(wormedit::editor_field_scene_view_t::from(chart, index, current, request, window));
}

void check_configured_scene_window(const wormedit::chart_document_t& chart,
    const wormedit::editor_field_scene_index_t& index,
    wormedit::editor_field_scroll_direction_t direction, double anchor, double height) {
    auto current = view();
    current.viewport_height_pixels = height;
    current.viewport_minimum_margin_fraction = std::max(0.2, anchor);
    current.viewport_end_margin_fraction = std::min(0.2, anchor);
    wormedit::editor_field_scene_request_t request{
        .field_left_pixels = 10, .field_width_pixels = 200, .scroll_direction = direction};
    wormedit::editor_field_scene_window_t window;
    const double minimum = -height * current.viewport_minimum_margin_fraction;
    const double maximum = wormedit::editor_maximum_viewport_scroll(384.0, height,
        current.viewport_end_margin_fraction);
    for (const double scroll : {0.0, minimum, minimum + 0.5, maximum - 0.5, maximum}) {
        current.viewport_scroll_pixels = scroll;
        check_reused_frame(chart, index, current, request, window);
    }
    REQUIRE(window.reuse_count > 0);
    for (const double scroll : {minimum - 0.01, maximum + 0.01}) {
        current.viewport_scroll_pixels = scroll;
        expect_rejected_anchor_scene(chart, index, current, request, window);
    }
}

} // namespace

TEST_CASE("configured margins keep fresh and cached scene primitives bounded in both directions",
          "[editor-scene][anchor-scene]") {
    const auto chart = scene_chart();
    const auto index = std::get<wormedit::editor_field_scene_index_t>(
        wormedit::build_editor_field_scene_index(chart, 7));
    for (const auto direction : {wormedit::editor_field_scroll_direction_t::up,
                                 wormedit::editor_field_scroll_direction_t::down})
        for (const double anchor : {0.2, 0.35, 0.1})
            for (const double height : {192.0, 600.0})
                check_configured_scene_window(chart, index, direction, anchor, height);
}

TEST_CASE("cached scene validates changed margins instead of retaining its old allowance",
          "[editor-scene][anchor-scene]") {
    const auto chart = scene_chart();
    const auto index = std::get<wormedit::editor_field_scene_index_t>(
        wormedit::build_editor_field_scene_index(chart, 7));
    auto current = view();
    const wormedit::editor_field_scene_request_t request{.field_left_pixels = 10, .field_width_pixels = 200};
    wormedit::editor_field_scene_window_t window;
    check_reused_frame(chart, index, current, request, window);
    current.viewport_minimum_margin_fraction = 0.35;
    current.viewport_scroll_pixels = -current.viewport_height_pixels * 0.35;
    check_reused_frame(chart, index, current, request, window);
    REQUIRE(window.reuse_count > 0);
    const auto reused = window.reuse_count;
    current.viewport_minimum_margin_fraction = 0.2;
    expect_rejected_anchor_scene(chart, index, current, request, window);
    CHECK(window.reuse_count == reused);
    current.viewport_scroll_pixels = 0;
    current.viewport_end_margin_fraction = 0.1;
    check_reused_frame(chart, index, current, request, window);
}

namespace {

auto coverage_window_chart() -> wormedit::chart_document_t {
    auto chart = window_chart();
    for (std::uint64_t i = 25; i <= 100; ++i) {
        chart.measures.push_back({.id = wormedit::measure_id_t{i},
            .definition = {{1, 1}, wormedit::meter_t{4, 4}},
            .notes = {{.id = wormedit::object_id_t{100 + i},
                .position = {wormedit::measure_id_t{i}, (i * 17) % 960},
                .lane = wormedit::lane_id_t{1}}}});
    }
    return chart;
}

void check_complete_tile_coverage(const wormedit::editor_field_scene_window_t& window,
                                 const wormedit::editor_interaction_view_model_t& current,
                                 double scale, bool downscroll) {
    constexpr double guard = 96;
    const auto begin = current.viewport_scroll_pixels;
    const auto end = begin + current.viewport_height_pixels;
    const auto source_begin = window.view.viewport_scroll_pixels;
    const auto source_end = source_begin + window.view.viewport_height_pixels;
    const auto covered_begin = (source_begin == 0 ? 0 : source_begin + guard) * scale;
    const auto covered_end = (source_end - guard) * scale;
    const auto visible_begin = downscroll ? -end * scale : begin * scale;
    const auto visible_end = downscroll ? -begin * scale : end * scale;
    const auto tile_begin = std::floor(visible_begin / 512) * 512;
    const auto tile_end = std::ceil(visible_end / 512) * 512;
    CHECK((downscroll ? -covered_end : covered_begin) <= tile_begin + 1e-8);
    CHECK((downscroll ? -covered_begin : covered_end) >= tile_end - 1e-8);
}

} // namespace

TEST_CASE("Retained source margin covers complete GPU tiles without moving visible geometry",
          "[editor-scene][tile-window-coverage]") {
    const auto chart = coverage_window_chart();
    const auto index = std::get<wormedit::editor_field_scene_index_t>(
        wormedit::build_editor_field_scene_index(chart, 7));
    for (const auto direction : {wormedit::editor_field_scroll_direction_t::up,
                                 wormedit::editor_field_scroll_direction_t::down}) {
        auto current = view();
        current.viewport_height_pixels = 532;
        wormedit::editor_field_scene_request_t request{.field_left_pixels = 10,
            .field_width_pixels = 200, .scroll_direction = direction,
            .bgm_pane_left_pixels = 220, .bgm_pane_width_pixels = 36,
            .retained_window_minimum_margin_pixels = 1120};
        wormedit::editor_field_scene_window_t window;
        for (const double scroll : {0.0, 67.25, 620.74, 785.694, 2048.75, 2896.25,
                                   2200.5, 785.0, 0.0}) {
            current.viewport_scroll_pixels = scroll;
            check_reused_frame(chart, index, current, request, window);
            for (const double scale : {1.0, .992, 496.0 / 532.0, .5})
                check_complete_tile_coverage(window, current, scale,
                    direction == wormedit::editor_field_scroll_direction_t::down);
        }
        CHECK(window.reuse_count > 0);
    }
}

TEST_CASE("Default source padding preserves three viewport windows and invalid padding falls back",
          "[editor-scene][tile-window-coverage]") {
    const auto chart = coverage_window_chart();
    const auto index = std::get<wormedit::editor_field_scene_index_t>(
        wormedit::build_editor_field_scene_index(chart, 7));
    auto current = view();
    wormedit::editor_field_scene_request_t request{.field_width_pixels = 200};
    wormedit::editor_field_scene_window_t window;
    check_reused_frame(chart, index, current, request, window);
    CHECK(window.view.viewport_height_pixels == current.viewport_height_pixels * 3);
    const auto rebuilt = window.rebuild_count;
    request.retained_window_minimum_margin_pixels = 1120;
    check_reused_frame(chart, index, current, request, window);
    CHECK(window.rebuild_count == rebuilt + 1);
    for (const double invalid : {-1.0, std::numeric_limits<double>::infinity(),
                                 std::numeric_limits<double>::quiet_NaN()}) {
        request.retained_window_minimum_margin_pixels = invalid;
        CHECK_FALSE(wormedit::can_reuse_editor_field_scene_window(chart, index, current, request, window));
        check_reused_frame(chart, index, current, request, window);
    }
}

TEST_CASE("Expanded source budget failure retains valid fresh visible primitives",
          "[editor-scene][tile-window-coverage]") {
    const auto chart = coverage_window_chart();
    const auto index = std::get<wormedit::editor_field_scene_index_t>(
        wormedit::build_editor_field_scene_index(chart, 7));
    auto current = view();
    current.viewport_height_pixels = 532;
    wormedit::editor_field_scene_request_t request{.field_width_pixels = 200,
        .maximum_scene_primitives = 64,
        .retained_window_minimum_margin_pixels = 1120};
    wormedit::editor_field_scene_window_t window;
    check_reused_frame(chart, index, current, request, window);
    CHECK_FALSE(window.scene);
    CHECK(window.rebuild_count == 0);
    CHECK_FALSE(wormedit::can_reuse_editor_field_scene_window(chart, index, current, request, window));
}

namespace {

auto bgm_width_window_snapshots_owned_values() -> bool {
    auto chart = scene_chart();
    chart.bgm_source_lanes.front().stem_channel = wormedit::object_id_t{100};
    const auto index = std::get<wormedit::editor_field_scene_index_t>(
        wormedit::build_editor_field_scene_index(chart, 7));
    auto current = view();
    std::vector<double> widths{120.0};
    wormedit::editor_field_scene_request_t request{.field_left_pixels = 10,
        .field_width_pixels = 200, .bgm_pane_left_pixels = 220,
        .bgm_pane_width_pixels = 300};
    request.bgm_lane_widths_pixels = widths;
    wormedit::editor_field_scene_window_t window;
    auto initial =
        wormedit::editor_field_scene_view_t::from(chart, index, current, request, window);
    if (!initial || window.bgm_lane_widths_snapshot != std::vector<double>{120.0} ||
        !window.request.bgm_lane_widths_pixels.empty()) return false;
    const auto first_rebuild = window.rebuild_count;
    widths[0] = 150.0;
    if (window.bgm_lane_widths_snapshot.front() != 120.0) return false;
    request.bgm_lane_widths_pixels = widths;
    auto changed =
        wormedit::editor_field_scene_view_t::from(chart, index, current, request, window);
    if (!changed || window.rebuild_count != first_rebuild + 1 ||
        window.bgm_lane_widths_snapshot != std::vector<double>{150.0}) return false;
    const auto second_rebuild = window.rebuild_count;
    auto reused = wormedit::editor_field_scene_view_t::from(chart, index, current, request, window);
    if (!reused || window.rebuild_count != second_rebuild || window.reuse_count == 0) return false;

    widths.reserve(64);
    widths[0] = 180.0;
    request.bgm_lane_widths_pixels = widths;
    if (window.bgm_lane_widths_snapshot.front() != 150.0) return false;
    const auto reallocated =
        wormedit::editor_field_scene_view_t::from(chart, index, current, request, window);
    return reallocated && window.rebuild_count == second_rebuild + 1 &&
        window.bgm_lane_widths_snapshot == std::vector<double>{180.0} &&
        window.request.bgm_lane_widths_pixels.empty();
}

} // namespace

TEST_CASE("BGM scene window snapshots lane widths and invalidates on in-place changes",
          "[unit][core][editor-scene][scene-window][bgm-width]") {
    CHECK(bgm_width_window_snapshots_owned_values());
}
