#include <wormedit/core/player_preview.h>
#include <wormedit/core/export_cut_axis.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <ranges>

using namespace wormedit;

namespace {

auto lane(lane_id_t id, std::uint32_t order, lane_glyph_t glyph,
          stage_group_t stage = stage_group_t::none) -> lane_definition_t {
    return {.id = id,
            .name = "Lane " + std::to_string(id.value),
            .role = lane_role_t::playable,
            .stage = stage,
            .display_order = order,
            .glyph = glyph};
}

auto preview_chart() -> chart_document_t {
    chart_document_t chart{
        .id = chart_id_t{7},
        .divisions_per_standard_measure = 960,
        .beat_zero_audio_offset_seconds = {},
    };
    chart.measures = {
        {.id = measure_id_t{1},
         .definition = {{1, 1}, meter_t{4, 4}},
         .notes = {{.id = object_id_t{10},
                    .position = {measure_id_t{1}, 240},
                    .lane = lane_id_t{1}},
                   {.id = object_id_t{11},
                    .position = {measure_id_t{1}, 480},
                    .lane = lane_id_t{2},
                    .kind = note_kind_t::hold,
                    .end = local_position_t{measure_id_t{2}, 0}}}},
        {.id = measure_id_t{2}, .definition = {{1, 1}, meter_t{4, 4}}},
    };
    chart.bpms = {
        {.id = object_id_t{20}, .position = {measure_id_t{1}, 0}, .beats_per_minute = {120, 1}}};
    chart.lane_layouts = {
        {.id = object_id_t{30},
         .position = {measure_id_t{1}, 0},
         .layout = {.profile_id = "dance-single",
                    .display_name = "Dance Single",
                    .lanes = {lane(lane_id_t{1}, 0, lane_glyph_t::arrow_left, stage_group_t::left),
                              lane(lane_id_t{2}, 1, lane_glyph_t::arrow_down, stage_group_t::left),
                              lane(lane_id_t{3}, 0, lane_glyph_t::arrow_up, stage_group_t::right),
                              lane(lane_id_t{4}, 1, lane_glyph_t::arrow_right,
                                   stage_group_t::right)},
                    .split_stage = true,
                    .split_after_column = 2}},
    };
    return chart;
}

auto frame_at(const player_preview_index_t& index, std::uint64_t row,
              std::uint32_t sample_rate = 48'000) -> std::uint64_t {
    const auto time = index.timing.seconds_at(row);
    REQUIRE(time);
    const auto frame = sample_frame_at(*time.seconds, sample_rate);
    REQUIRE(frame);
    return *frame.frame;
}

auto request(std::uint64_t sample_frame = 0) -> player_preview_scene_request_t {
    return {.sample_frame = sample_frame,
            .sample_rate = 48'000,
            .viewport_width_pixels = 412.0,
            .viewport_height_pixels = 520.0,
            .receptor_y_pixels = 64.0,
            .pixels_per_beat = 96.0,
            .split_stage_gutter_pixels = 12.0,
            .skin = player_preview_skin_t::arrows};
}

auto has_code(const diagnostic_list_t& diagnostics, diagnostic_code_t code) -> bool {
    return std::ranges::any_of(diagnostics,
                               [code](const auto& diagnostic) { return diagnostic.code == code; });
}

void require_preview_scene(const player_preview_scene_view_outcome_t& result) {
    REQUIRE(result.diagnostics.empty());
    REQUIRE(result.value);
}

void check_preview_stage_order(const player_preview_scene_view_t& scene) {
    for (std::size_t i = 0; i < 4; ++i) {
        CHECK(scene.lanes[i].lane == lane_id_t{i + 1});
        CHECK(scene.lanes[i].stage == (i < 2 ? stage_group_t::left : stage_group_t::right));
    }
}

} // namespace

TEST_CASE("player preview composes lanes receptors notes and holds from one transport frame",
          "[unit][core][player-preview]") {
    const auto chart = preview_chart();
    const auto built = player_preview_index_t::from(chart, 9);
    REQUIRE(built.value);
    REQUIRE(built.diagnostics.empty());
    const auto scene = player_preview_scene_view_t::from(*built.value, request());
    require_preview_scene(scene);
    CHECK(scene.value->chart == chart_id_t{7});
    CHECK(scene.value->document_revision == 9);
    CHECK(scene.value->absolute_row == signed_rational_t{0, 1});
    CHECK(scene.value->split_stage);
    REQUIRE(scene.value->lanes.size() == 4);
    REQUIRE(scene.value->receptors.size() == 4);
    check_preview_stage_order(*scene.value);
    CHECK(scene.value->lanes[0].bounds.left == 0.0);
    CHECK(scene.value->lanes[1].bounds.right == 200.0);
    CHECK(scene.value->lanes[2].bounds.left == 212.0);
    CHECK(scene.value->lanes[3].bounds.right == 412.0);
    CHECK(scene.value->receptors[0].glyph == lane_glyph_t::arrow_left);

    const auto tap = std::ranges::find(scene.value->note_endpoints, object_id_t{10},
                                       &player_preview_note_geometry_t::note);
    REQUIRE(tap != scene.value->note_endpoints.end());
    CHECK(tap->bounds.top == Catch::Approx(153.0));
    CHECK(tap->bounds.bottom == Catch::Approx(167.0));
    REQUIRE(scene.value->hold_bodies.size() == 1);
    CHECK(scene.value->hold_bodies[0].bounds.top == Catch::Approx(256.0));
    CHECK(scene.value->hold_bodies[0].bounds.bottom == Catch::Approx(448.0));
    CHECK(scene.value->visible_note_count == 2);
}

TEST_CASE("player preview skins share lanes and rows and anchor heads like Compose",
          "[unit][core][player-preview][skin]") {
    const auto built = player_preview_index_t::from(preview_chart(), 9);
    REQUIRE(built.value);
    REQUIRE(built.diagnostics.empty());
    auto arrows_request = request(frame_at(*built.value, 240));
    const auto arrows = player_preview_scene_view_t::from(*built.value, arrows_request);
    require_preview_scene(arrows);
    auto neutral_request = arrows_request;
    neutral_request.skin = player_preview_skin_t::neutral;
    const auto neutral = player_preview_scene_view_t::from(*built.value, neutral_request);
    require_preview_scene(neutral);
    auto mania_request = arrows_request;
    mania_request.skin = player_preview_skin_t::mania;
    const auto mania = player_preview_scene_view_t::from(*built.value, mania_request);
    require_preview_scene(mania);

    REQUIRE(arrows.value->note_endpoints.size() == neutral.value->note_endpoints.size());
    REQUIRE(arrows.value->note_endpoints.size() == mania.value->note_endpoints.size());
    for (std::size_t index = 0; index < arrows.value->note_endpoints.size(); ++index) {
        const auto& arrow = arrows.value->note_endpoints[index].bounds;
        const auto row_y = (arrow.top + arrow.bottom) / 2.0;
        const auto height = arrow.bottom - arrow.top;
        // Arrow heads center on their row; square and bar heads rest below it in upscroll.
        for (const auto* anchored : {&neutral.value->note_endpoints[index],
                                     &mania.value->note_endpoints[index]}) {
            CHECK(anchored->bounds.left == Catch::Approx(arrow.left));
            CHECK(anchored->bounds.right == Catch::Approx(arrow.right));
            CHECK(anchored->bounds.top == Catch::Approx(row_y));
            CHECK(anchored->bounds.bottom == Catch::Approx(row_y + height));
        }
        CHECK(neutral.value->note_endpoints[index].glyph == lane_glyph_t::square);
        CHECK(mania.value->note_endpoints[index].glyph == lane_glyph_t::bar);
    }
    const auto tap = std::ranges::find(arrows.value->note_endpoints, object_id_t{10},
                                       &player_preview_note_geometry_t::note);
    REQUIRE(tap != arrows.value->note_endpoints.end());
    CHECK((tap->bounds.top + tap->bounds.bottom) / 2.0 == Catch::Approx(64.0));
}

TEST_CASE("player preview square skin uses bar heads and downscroll mirrors note positions",
          "[unit][core][player-preview][skin][direction]") {
    const auto built = player_preview_index_t::from(preview_chart(), 9);
    REQUIRE(built.value);
    REQUIRE(built.diagnostics.empty());
    auto up_request = request(frame_at(*built.value, 240));
    up_request.skin = player_preview_skin_t::squared;
    const auto up = player_preview_scene_view_t::from(*built.value, up_request);
    require_preview_scene(up);
    for (const auto& note : up.value->note_endpoints) CHECK(note.glyph == lane_glyph_t::bar);

    auto down_request = up_request;
    down_request.direction = player_preview_scroll_direction_t::toward_bottom;
    down_request.receptor_y_pixels = down_request.viewport_height_pixels - up_request.receptor_y_pixels;
    const auto down = player_preview_scene_view_t::from(*built.value, down_request);
    require_preview_scene(down);
    REQUIRE(down.value->note_endpoints.size() == up.value->note_endpoints.size());
    // Mirroring the field about its horizontal axis maps every head onto its upscroll position.
    for (std::size_t index = 0; index < up.value->note_endpoints.size(); ++index) {
        const auto& a = up.value->note_endpoints[index].bounds;
        const auto& b = down.value->note_endpoints[index].bounds;
        CHECK(b.top == Catch::Approx(up_request.viewport_height_pixels - a.bottom));
        CHECK(b.bottom == Catch::Approx(up_request.viewport_height_pixels - a.top));
    }
    CHECK(down.value->direction == player_preview_scroll_direction_t::toward_bottom);
}

namespace {
void check_preview_scene_rejected(const player_preview_scene_view_outcome_t& result) {
    CHECK_FALSE((result.value && result.diagnostics.empty()));
}
}

TEST_CASE("player preview draws measure lines and reports its visible lane count",
          "[unit][core][player-preview]") {
    const auto built = player_preview_index_t::from(preview_chart(), 9);
    REQUIRE(built.value);
    CHECK(built.value->visible_lane_count == 4);
    REQUIRE_FALSE(built.value->measures.empty());
    const auto scene = player_preview_scene_view_t::from(*built.value, request(0));
    require_preview_scene(scene);
    REQUIRE_FALSE(scene.value->measure_lines.empty());
    // The first measure starts at the receptor line while the transport sits at row 0.
    CHECK(scene.value->measure_lines.front().number == 1);
    CHECK(scene.value->measure_lines.front().y_pixels == Catch::Approx(64.0));
    for (const auto& note : scene.value->note_endpoints) CHECK(note.phase.period != 0);
}

TEST_CASE("player preview without notes survives a note cap that would discard the frame",
          "[unit][core][player-preview]") {
    const auto built = player_preview_index_t::from(preview_chart(), 9);
    REQUIRE(built.value);
    auto capped = request(frame_at(*built.value, 240));
    capped.maximum_visible_notes = 1;
    check_preview_scene_rejected(player_preview_scene_view_t::from(*built.value, capped));
    capped.include_notes = false;
    const auto scene = player_preview_scene_view_t::from(*built.value, capped);
    require_preview_scene(scene);
    CHECK(scene.value->note_endpoints.empty());
}

TEST_CASE("player preview validates Layer 2 identities, kind and frame bounds", "[player-preview][bga][layer2]") {
    const auto built = player_preview_index_t::from(preview_chart(), 9);
    REQUIRE(built.value);
    REQUIRE(built.diagnostics.empty());
    auto layer_request = request(100);
    layer_request.visual_layers.layer2 = {.sample_frame = 80, .object = object_id_t{80},
        .resource = resource_id_t{180}, .kind = visual_event_kind_t::layer2};
    const auto valid = player_preview_scene_view_t::from(*built.value, layer_request);
    require_preview_scene(valid);
    CHECK(valid.value->visual_layers.layer2 == layer_request.visual_layers.layer2);
    auto invalid = layer_request;
    invalid.visual_layers.layer2->kind = visual_event_kind_t::layer;
    check_preview_scene_rejected(player_preview_scene_view_t::from(*built.value, invalid));
    invalid = layer_request;
    invalid.visual_layers.layer2->object = {};
    check_preview_scene_rejected(player_preview_scene_view_t::from(*built.value, invalid));
    invalid = layer_request;
    invalid.visual_layers.layer2->resource = {};
    check_preview_scene_rejected(player_preview_scene_view_t::from(*built.value, invalid));
    invalid = layer_request;
    invalid.visual_layers.layer2->sample_frame = 101;
    check_preview_scene_rejected(player_preview_scene_view_t::from(*built.value, invalid));
}

TEST_CASE("player preview carries validated visual layers in the deterministic scene",
          "[unit][core][player-preview][bga]") {
    const auto built = player_preview_index_t::from(preview_chart(), 9);
    REQUIRE(built.value);
    REQUIRE(built.diagnostics.empty());
    auto visual_request = request(100);
    visual_request.visual_layers.background = {
        .sample_frame = 80,
        .object = object_id_t{80},
        .resource = resource_id_t{180},
        .kind = visual_event_kind_t::background,
    };
    visual_request.visual_layers.video = {
        .sample_frame = 100,
        .object = object_id_t{81},
        .resource = resource_id_t{181},
        .kind = visual_event_kind_t::video,
    };
    const auto scene = player_preview_scene_view_t::from(*built.value, visual_request);
    require_preview_scene(scene);
    CHECK(scene.value->visual_layers == visual_request.visual_layers);
    REQUIRE(scene.value->video_clock.has_value());
    CHECK(scene.value->video_clock->event == object_id_t{81});
    CHECK(scene.value->video_clock->elapsed_sample_frames == 0);
    CHECK(scene.value->video_clock->media_time_numerator == 0);
    CHECK(scene.value->video_clock->media_time_denominator == 1);
    CHECK(scene.value->visual_fit == visual_fit_policy_t::contain);

    auto covered = visual_request;
    covered.visual_fit = visual_fit_policy_t::cover;
    const auto cover_scene = player_preview_scene_view_t::from(*built.value, covered);
    require_preview_scene(cover_scene);
    CHECK(cover_scene.value->visual_fit == visual_fit_policy_t::cover);

    auto future = visual_request;
    future.visual_layers.background->sample_frame = 101;
    check_preview_scene_rejected(player_preview_scene_view_t::from(*built.value, future));

    auto wrong_slot = visual_request;
    wrong_slot.visual_layers.background->kind = visual_event_kind_t::layer;
    check_preview_scene_rejected(player_preview_scene_view_t::from(*built.value, wrong_slot));

    auto invalid_fit = visual_request;
    invalid_fit.visual_fit = static_cast<visual_fit_policy_t>(255);
    check_preview_scene_rejected(player_preview_scene_view_t::from(*built.value, invalid_fit));
}

TEST_CASE("player preview carries bounded evaluated storyboard instances",
          "[unit][core][player-preview][storyboard]") {
    const auto built = player_preview_index_t::from(preview_chart(), 9);
    REQUIRE(built.value);
    REQUIRE(built.diagnostics.empty());
    const std::array sprites{
        storyboard_draw_instance_t{.stable_id = 2,
                                   .source_order = 3,
                                   .layer = "Background",
                                   .origin = "Centre",
                                   .path = "back.png",
                                   .x = 320.0,
                                   .y = 240.0},
        storyboard_draw_instance_t{.stable_id = 4,
                                   .source_order = 5,
                                   .layer = "Foreground",
                                   .origin = "TopLeft",
                                   .path = "front.png",
                                   .x = 10.0,
                                   .y = 20.0,
                                   .rotation_radians = 0.25,
                                   .opacity = 0.75},
    };
    auto scene_request = request(100);
    scene_request.storyboard_instances = sprites;
    const auto scene = player_preview_scene_view_t::from(*built.value, scene_request);
    require_preview_scene(scene);
    CHECK(scene.value->storyboard_instances ==
          std::vector<storyboard_draw_instance_t>{sprites.begin(), sprites.end()});

    scene_request.maximum_storyboard_instances = 1;
    check_preview_scene_rejected(player_preview_scene_view_t::from(*built.value, scene_request));
    scene_request.maximum_storyboard_instances = 2;
    auto invalid = sprites;
    invalid.front().stable_id = 0;
    scene_request.storyboard_instances = invalid;
    check_preview_scene_rejected(player_preview_scene_view_t::from(*built.value, scene_request));
    invalid.front() = sprites.front();
    invalid.front().layer_order = 5;
    scene_request.storyboard_instances = invalid;
    check_preview_scene_rejected(player_preview_scene_view_t::from(*built.value, scene_request));
}

TEST_CASE("player preview uses scroll displacement and remains still through a stop",
          "[unit][core][player-preview][timing]") {
    auto chart = preview_chart();
    chart.scrolls = {
        {.id = object_id_t{40}, .position = {measure_id_t{1}, 0}, .multiplier = {-1, 1}}};
    chart.pauses = {{.id = object_id_t{41},
                     .position = {measure_id_t{1}, 240},
                     .kind = pause_kind_t::stop,
                     .duration = {1, 1},
                     .source_unit = pause_unit_t::seconds}};
    const auto built = player_preview_index_t::from(chart, 10);
    REQUIRE(built.value);
    REQUIRE(built.diagnostics.empty());

    auto reverse_request = request();
    reverse_request.pixels_per_beat = 32.0;
    const auto before = player_preview_scene_view_t::from(*built.value, reverse_request);
    require_preview_scene(before);
    const auto tap_before = std::ranges::find(before.value->note_endpoints, object_id_t{10},
                                              &player_preview_note_geometry_t::note);
    REQUIRE(tap_before != before.value->note_endpoints.end());
    CHECK((tap_before->bounds.top + tap_before->bounds.bottom) / 2.0 == Catch::Approx(32.0));

    const auto event_time = built.value->timing.seconds_at(240);
    const auto departure_time =
        built.value->timing.seconds_at(240, timing_boundary_side_t::after_stops);
    REQUIRE(event_time);
    REQUIRE(departure_time);
    const auto event_frame = sample_frame_at(*event_time.seconds, 48'000);
    REQUIRE(event_frame);
    const auto middle_seconds = signed_rational_t{event_time.seconds->numerator * 2 + 1,
                                                  event_time.seconds->denominator * 2};
    const auto middle_frame = sample_frame_at(middle_seconds, 48'000);
    REQUIRE(middle_frame);
    reverse_request.sample_frame = *event_frame.frame;
    const auto at_event = player_preview_scene_view_t::from(*built.value, reverse_request);
    reverse_request.sample_frame = *middle_frame.frame;
    const auto during_stop = player_preview_scene_view_t::from(*built.value, reverse_request);
    require_preview_scene(at_event);
    require_preview_scene(during_stop);
    CHECK(at_event.value->absolute_row == during_stop.value->absolute_row);
    CHECK(at_event.value->note_endpoints == during_stop.value->note_endpoints);
    CHECK(at_event.value->hold_bodies == during_stop.value->hold_bodies);
}

TEST_CASE(
    "player preview extrapolates count-in and rejects bounded composition overflow atomically",
    "[unit][core][player-preview][count-in][negative]") {
    auto chart = preview_chart();
    chart.beat_zero_audio_offset_seconds = {1, 1};
    const auto built = player_preview_index_t::from(chart, 11);
    REQUIRE(built.value);
    REQUIRE(built.diagnostics.empty());
    const auto before_chart = player_preview_scene_view_t::from(*built.value, request());
    require_preview_scene(before_chart);
    CHECK(before_chart.value->pre_zero);
    CHECK(before_chart.value->absolute_row == signed_rational_t{-480, 1});
    const auto tap = std::ranges::find(before_chart.value->note_endpoints, object_id_t{10},
                                       &player_preview_note_geometry_t::note);
    REQUIRE(tap != before_chart.value->note_endpoints.end());
    CHECK((tap->bounds.top + tap->bounds.bottom) / 2.0 == Catch::Approx(352.0));

    auto bounded_request = request(frame_at(*built.value, 0));
    bounded_request.maximum_visible_notes = 1;
    const auto over_note_cap = player_preview_scene_view_t::from(*built.value, bounded_request);
    check_preview_scene_rejected(over_note_cap);
    CHECK_FALSE(over_note_cap.value.has_value());
    CHECK(has_code(over_note_cap.diagnostics, diagnostic_code_t::invalid_resolution));

    bounded_request.maximum_visible_notes = 10;
    bounded_request.maximum_composition_operations = 1;
    const auto over_operation_cap = player_preview_scene_view_t::from(*built.value, bounded_request);
    check_preview_scene_rejected(over_operation_cap);
    CHECK_FALSE(over_operation_cap.value.has_value());
}

TEST_CASE("player preview interval tree narrows a dense immutable visual schedule",
          "[unit][core][player-preview][performance]") {
    auto chart = preview_chart();
    chart.divisions_per_standard_measure = 60'000;
    chart.measures.resize(1);
    chart.measures[0].notes.clear();
    chart.measures[0].notes.reserve(20'000);
    for (std::uint64_t row = 0; row < 20'000; ++row) {
        chart.measures[0].notes.push_back({.id = object_id_t{1'000 + row},
                                           .position = {measure_id_t{1}, row},
                                           .lane = lane_id_t{1}});
    }
    const auto built = player_preview_index_t::from(chart, 12, {.maximum_notes = 20'000});
    REQUIRE(built.value);
    REQUIRE(built.diagnostics.empty());
    auto narrow = request();
    narrow.viewport_height_pixels = 8.0;
    narrow.receptor_y_pixels = 4.0;
    narrow.pixels_per_beat = 24'000.0;
    narrow.note_head_height_pixels = 1.0;
    narrow.receptor_height_pixels = 2.0;
    const auto scene = player_preview_scene_view_t::from(*built.value, narrow);
    require_preview_scene(scene);
    CHECK(scene.value->composition_operations < 256);
    CHECK(scene.value->visible_note_count < 16);
}

TEST_CASE("player preview retains warning-bearing values and diagnostics", "[core][player-preview][results]") {
    const diagnostic_t warning{.severity = diagnostic_severity_t::warning,
        .code = diagnostic_code_t::unsupported_feature, .message = "warning"};
    const player_preview_index_outcome_t index{.value = player_preview_index_t{}, .diagnostics = {warning}};
    CHECK(index.ok());
    CHECK(index.value.has_value());
    REQUIRE(index.diagnostics.size() == 1);
    CHECK(index.diagnostics.front() == warning);
    const player_preview_scene_view_outcome_t scene{.value = player_preview_scene_view_t{}, .diagnostics = {warning}};
    CHECK(scene.ok());
    CHECK(scene.value.has_value());
    check_preview_scene_rejected(scene);
    REQUIRE(scene.diagnostics.size() == 1);
    CHECK(scene.diagnostics.front() == warning);
}

TEST_CASE("player preview hides invisible notes that Compose still shows",
          "[unit][core][player-preview][invisible]") {
    auto chart = preview_chart();
    chart.measures.front().notes.front().kind = note_kind_t::invisible;
    const auto built = player_preview_index_t::from(chart, 9);
    REQUIRE(built.value);
    REQUIRE(built.diagnostics.empty());
    const auto scene = player_preview_scene_view_t::from(*built.value,
                                                         request(frame_at(*built.value, 240)));
    require_preview_scene(scene);
    CHECK(std::ranges::find(scene.value->note_endpoints, object_id_t{10},
                            &player_preview_note_geometry_t::note) ==
          scene.value->note_endpoints.end());
    CHECK(std::ranges::find(scene.value->note_endpoints, object_id_t{11},
                            &player_preview_note_geometry_t::note) !=
          scene.value->note_endpoints.end());
}

namespace {
auto cut_preview_chart() -> chart_document_t {
    auto chart = preview_chart();
    chart.measures[0].notes = {
        {.id = object_id_t{10}, .position = {measure_id_t{1}, 240}, .lane = lane_id_t{1}},
        {.id = object_id_t{12}, .position = {measure_id_t{1}, 720}, .lane = lane_id_t{1}}};
    chart.measures[1].notes = {
        {.id = object_id_t{13}, .position = {measure_id_t{2}, 240}, .lane = lane_id_t{1}}};
    return chart;
}

auto cut_axis_for(const chart_document_t& chart) -> export_cut_axis_t {
    // Beats two to four at 120 BPM: rows 480 to 960.
    const std::array cuts{export_cut_t{.id = object_id_t{1}, .begin_milliseconds = 1000,
                                       .end_milliseconds = 2000}};
    const auto timeline = export_cut_timeline_t::from(cuts);
    REQUIRE(timeline.ok());
    const auto timing = timing_index_t::from(chart);
    REQUIRE(timing.value);
    auto axis = export_cut_axis_t::from(*timing.value, timeline.value);
    REQUIRE(axis.ok());
    return std::move(axis.value);
}

auto note_y(const player_preview_scene_view_t& scene, object_id_t note) -> double {
    const auto endpoint = std::ranges::find(scene.note_endpoints, note,
                                            &player_preview_note_geometry_t::note);
    REQUIRE(endpoint != scene.note_endpoints.end());
    return endpoint->bounds.top;
}

auto build_cut_index(const chart_document_t& chart, const export_cut_axis_t& axis)
    -> player_preview_index_t {
    auto built = player_preview_index_t::from(chart, 9, {.cut_axis = &axis});
    REQUIRE(built.value);
    REQUIRE(built.diagnostics.empty());
    return std::move(*built.value);
}

void check_cut_measure(const player_preview_index_t& index) {
    const auto measure = std::ranges::find(index.measures, 2U, &player_preview_measure_source_t::number);
    REQUIRE(measure != index.measures.end());
    CHECK(measure->displacement_beats == Catch::Approx(2.0));
}

auto cut_scene_note_y(const player_preview_index_t& index, std::uint64_t row) -> double {
    auto at = request(frame_at(index, row));
    at.viewport_height_pixels = 900.0;
    const auto scene = player_preview_scene_view_t::from(index, at);
    require_preview_scene(scene);
    return note_y(*scene.value, object_id_t{13});
}
} // namespace

TEST_CASE("player preview hides cut notes and removes the cut's displacement",
          "[unit][core][player-preview]") {
    const auto chart = cut_preview_chart();
    const auto axis = cut_axis_for(chart);
    const auto index = build_cut_index(chart, axis);
    REQUIRE(index.cuts.size() == 1);
    CHECK(index.cuts[0].removed_beats == Catch::Approx(2.0));
    // The note inside the cut is hidden; the one after it moves up by the cut's two beats.
    REQUIRE(index.notes.size() == 2);
    CHECK(index.notes[0].note == object_id_t{10});
    CHECK(index.notes[1].note == object_id_t{13});
    CHECK(index.notes[1].begin_displacement_beats == Catch::Approx(3.0));
    check_cut_measure(index);
}

TEST_CASE("player preview scrolls continuously across an export cut",
          "[unit][core][player-preview]") {
    const auto chart = cut_preview_chart();
    const auto axis = cut_axis_for(chart);
    const auto index = build_cut_index(chart, axis);
    // The cut's two edges are the same place on the field.
    CHECK(cut_scene_note_y(index, 480) == Catch::Approx(cut_scene_note_y(index, 960)));
}
