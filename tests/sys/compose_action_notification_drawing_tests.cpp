// Draw strokes for notes, BGA, BGM and BMSON stems.

#include "compose_action_notification_fixture.h"
#include "compose_scene_cache_fixture.h"
#include "sys/app/application_command_state.h"
#include "ui/compose_screen_axis.h"

#include <wormedit/core/command.h>
#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/core/workspace.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <bit>
#include <cstdint>
#include <functional>
#include <optional>
#include <ranges>
#include <string>

using namespace wormedit;
using namespace wormedit::sys;
using namespace wormedit::compose_action_notification_test;

namespace {
auto draw_bga_input(bga_input_fixture_t& fixture, WormUiComposeInputKind kind,
    uint64_t row, bool erase = false) -> compose_input_request_t {
    auto value = fixture.input(kind, visual_event_kind_t::layer2);
    value.input.compose_inputs[0].resource_id.value = erase ? 0 : 31;
    value.input.compose_inputs[0].paint_intent = erase ? 2 : 1;
    value.input.compose_inputs[0].y_pixels = ui::compose_source_y(
        row * fixture.state.pixels_per_standard_measure / 960.0 - fixture.state.viewport_scroll_pixels,
        fixture.state.viewport_height_pixels,
        compose_field_downscroll(fixture.history.document.charts.front(), fixture.application.preferences.editor_preferences));
    return value;
}

} // namespace

TEST_CASE("Draw BGA production stroke commits interpolated targets once and undo restores all",
          "[bga][draw][compose-input]") {
    bga_input_fixture_t fixture;
    fixture.application.project.compose_gesture.set_paint_tool(wormedit::sys::paint_tool_t::note);
    auto begin = draw_bga_input(fixture, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN, 240);
    (void)fixture.dispatch_input(begin);
    check_action(fixture.history.undo.empty());
    auto release = draw_bga_input(fixture, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_RELEASE, 720);
    INFO(fixture.dispatch_input(release));
    require_action(fixture.history.undo.size() == 1);
    check_action(fixture.history.document.charts.front().bga_events.size() == 4);
    check_action(!fixture.application.project.compose_gesture.bga_draw_stroke);
    require_action(undo_document_command(fixture.history));
    check_action(fixture.history.document.charts.front().bga_events.size() == 1);
}

TEST_CASE("Invalid paint selector rejects before touching a captured BGA stroke",
          "[bga][draw][compose-input][admission]") {
    bga_input_fixture_t fixture;
    fixture.application.project.compose_gesture.set_paint_tool(wormedit::sys::paint_tool_t::note);
    auto begin = draw_bga_input(fixture, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN, 240);
    (void)fixture.dispatch_input(begin);
    require_action(fixture.application.project.compose_gesture.bga_draw_stroke.has_value());
    const auto revision = fixture.history.document.revision;

    auto invalid_release = draw_bga_input(fixture, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_RELEASE, 720);
    invalid_release.input.compose_inputs[0].paint_intent = 255;
    const auto status = fixture.dispatch_input(invalid_release);
    check_action(!status.empty());
    const auto entries = fixture.entries();
    require_action(entries.size() == 1);
    check_action(entries.front().severity == notification_severity_t::warning);
    check_action(fixture.history.document.revision == revision);
    check_action(fixture.history.undo.empty());
    check_action(fixture.application.project.compose_gesture.bga_draw_stroke.has_value());

    auto release = draw_bga_input(fixture, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_RELEASE, 720, true);
    (void)fixture.dispatch_input(release);
    require_action(fixture.history.undo.size() == 1);
    check_action(fixture.history.document.charts.front().bga_events.size() == 4);
}

TEST_CASE("Draw BGA deleted source and Timing focus reject without undo",
          "[bga][draw][compose-input]") {
    bga_input_fixture_t fixture;
    fixture.application.project.compose_gesture.set_paint_tool(wormedit::sys::paint_tool_t::note);
    auto begin = draw_bga_input(fixture, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN, 240);
    (void)fixture.dispatch_input(begin);
    fixture.history.document.resources.clear();
    const auto revision = fixture.history.document.revision;
    auto release = draw_bga_input(fixture, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_RELEASE, 480);
    (void)fixture.dispatch_input(release);
    fixture.check_unchanged(revision);
    check_action(!fixture.application.project.compose_gesture.bga_draw_stroke);
    fixture.application.project.compose_gesture.clear_paint_tool(wormedit::sys::paint_tool_t::note);
    (void)fixture.dispatch_input(begin);
    fixture.check_unchanged(revision);
    check_action(!fixture.application.project.compose_gesture.bga_draw_stroke);
}

TEST_CASE("Draw BGA interpolation follows measure-local snap across a five eighths measure",
          "[bga][draw][compose-input]") {
    bga_input_fixture_t fixture;
    auto& chart = fixture.history.document.charts.front();
    chart.measures.front().definition = {{5, 8}, meter_t{5, 8}};
    chart.measures.push_back({.id = measure_id_t{2}});
    fixture.application.project.compose_gesture.set_paint_tool(wormedit::sys::paint_tool_t::note);
    auto begin = draw_bga_input(fixture, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN, 480);
    (void)fixture.dispatch_input(begin);
    auto release = draw_bga_input(fixture, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_RELEASE, 720);
    (void)fixture.dispatch_input(release);
    require_action(fixture.history.undo.size() == 1);
    const auto& events = fixture.history.document.charts.front().bga_events;
    require_action(events.size() == 3);
    check_action(events[1].position == local_position_t{measure_id_t{1}, 480});
    check_action(events[2].position == local_position_t{measure_id_t{2}, 0});
    require_action(undo_document_command(fixture.history));
    check_action(fixture.history.document.charts.front().bga_events.size() == 1);
}

TEST_CASE("Draw source choice projects session state without changing the document",
          "[draw][compose-input]") {
    bga_input_fixture_t fixture;
    const auto revision = fixture.history.document.revision;
    auto input = fixture.input(WORM_UI_COMPOSE_INPUT_DRAW_SOURCE);
    input.input.compose_inputs[0].resource_role = wormedit::resource_role_t::bga;
    input.input.compose_inputs[0].resource_id.value = 31;
    (void)fixture.dispatch_input(input);
    check_action(fixture.application.project.compose_gesture.draw_source.is_bga());
    check_action(fixture.application.project.compose_gesture.draw_source.id.value == 31);
    fixture.check_unchanged(revision);
}

namespace {
auto note_draw_input(bga_input_fixture_t& fixture, WormUiComposeInputKind kind, uint8_t intent)
    -> compose_input_request_t {
    auto value = fixture.input(kind);
    value.input.compose_inputs[0].resource_role = wormedit::resource_role_t::sample;
    value.input.compose_inputs[0].resource_id.value = 0;
    value.input.compose_inputs[0].paint_intent = intent;
    const auto& chart = fixture.history.document.charts.front();
    const auto layout = compose_horizontal_layout(value.input.compose_input_viewport_width_pixels,
        maximum_layout_lane_count(chart), !chart.bgm_source_lanes.empty(),
        fixture.state.bga_lane_visible ? std::popcount(editor_bga_visible_lane_mask(
            chart, fixture.state.bga_revealed_lane_mask)) : 0,
        effective_compose_timing_lane_mask(fixture.application));
    value.input.compose_inputs[0].x_pixels = layout.field_left_pixels + layout.playable_field_width_pixels * .5;
    return value;
}

void add_draw_test_note(bga_input_fixture_t& fixture) {
    fixture.application.project.compose_gesture.set_paint_tool(wormedit::sys::paint_tool_t::note);
    fixture.history.document.charts.front().measures.front().notes = {{
        .id = object_id_t{91}, .position = {measure_id_t{1}, 240}, .lane = lane_id_t{1}}};
}

} // namespace

TEST_CASE("Draw intent reaches the production note dispatcher and preserves occupied taps",
          "[draw][compose-input]") {
    bga_input_fixture_t fixture;
    add_draw_test_note(fixture);
    auto begin = note_draw_input(fixture, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN, 1);
    INFO(fixture.dispatch_input(begin));
    require_action(fixture.state.gesture<wormedit::pending_note_paint_gesture_t>() != nullptr);
    check_action(fixture.state.gesture<wormedit::pending_note_paint_gesture_t>()->intent == note_paint_intent_t::draw);
    auto end = note_draw_input(fixture, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_RELEASE, 1);
    INFO(fixture.dispatch_input(end));
    check_action(fixture.history.undo.empty());
    check_action(fixture.history.document.charts.front().measures.front().notes.front().id == object_id_t{91});
    check_action(!fixture.state.gesture<wormedit::pending_note_paint_gesture_t>());
}

TEST_CASE("Explicit erase reaches the production note dispatcher and undo restores the note",
          "[draw][compose-input]") {
    bga_input_fixture_t fixture;
    add_draw_test_note(fixture);
    auto begin = note_draw_input(fixture, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN, 2);
    (void)fixture.dispatch_input(begin);
    auto end = note_draw_input(fixture, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_RELEASE, 2);
    INFO(fixture.dispatch_input(end));
    require_action(fixture.history.undo.size() == 1);
    check_action(fixture.history.document.charts.front().measures.front().notes.empty());
    require_action(undo_document_command(fixture.history));
    check_action(fixture.history.document.charts.front().measures.front().notes.front().id == object_id_t{91});
}

TEST_CASE("Compose selector admission rejects invalid paint and span values before dispatch",
          "[compose-input][admission]") {
    bga_input_fixture_t fixture;
    fixture.application.project.compose_gesture.set_paint_tool(wormedit::sys::paint_tool_t::note);
    const auto revision = fixture.history.document.revision;
    const auto original_bga = fixture.history.document.charts.front().bga_events;
    const auto original_notes = fixture.history.document.charts.front().measures.front().notes;
    const auto rejected = [&](compose_input_request_t& action) {
        (void)fixture.entries();
        fixture.center.dismiss_all();
        const auto status = fixture.dispatch_input(action);
        const auto entries = fixture.entries();
        return !status.empty() && entries.size() == 1 &&
               entries.front().severity == notification_severity_t::warning;
    };

    auto invalid_note = note_draw_input(fixture, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN, 255);
    check_action(rejected(invalid_note));
    check_action(!fixture.state.gesture<wormedit::pending_note_paint_gesture_t>());

    auto invalid_semantic = fixture.input(WORM_UI_COMPOSE_INPUT_SEMANTIC_LAYER_PAINT_BEGIN);
    invalid_semantic.input.compose_inputs[0].paint_intent = 0;
    check_action(rejected(invalid_semantic));
    check_action(!fixture.state.is_pending());

    auto invalid_draw = draw_bga_input(fixture, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN, 240);
    invalid_draw.input.compose_inputs[0].paint_intent = 255;
    check_action(rejected(invalid_draw));
    check_action(!fixture.application.project.compose_gesture.bga_draw_stroke);

    auto invalid_source = fixture.input(WORM_UI_COMPOSE_INPUT_DRAW_SOURCE);
    invalid_source.input.compose_inputs[0].resource_role = wormedit::resource_role_t::bgm;
    check_action(rejected(invalid_source));
    check_action(fixture.application.project.compose_gesture.draw_source.is_none());

    for (const auto kind : {WORM_UI_COMPOSE_INPUT_KIAI_SPAN_EDIT,
                            WORM_UI_COMPOSE_INPUT_SPEED_SPAN_EDIT,
                            WORM_UI_COMPOSE_INPUT_PREVIEW_SPAN_EDIT,
                            WORM_UI_COMPOSE_INPUT_EXPORT_CUT_SPAN_EDIT,
                            WORM_UI_COMPOSE_INPUT_RECIPE_RANGE_EDIT,
                            WORM_UI_COMPOSE_INPUT_RECIPE_COMMAND}) {
        auto invalid = fixture.input(kind);
        invalid.input.compose_inputs[0].span_selector = static_cast<wormedit::span_handle_t>(255);
        check_action(rejected(invalid));
    }

    check_action(fixture.history.document.charts.front().bga_events == original_bga);
    check_action(fixture.history.document.charts.front().measures.front().notes == original_notes);
    check_action(fixture.history.document.revision == revision);
    check_action(fixture.history.undo.empty());
    check_action(!fixture.state.is_pending());
}

TEST_CASE("Legacy note-paint selector zero still starts a toggle stroke",
          "[compose-input][admission][draw]") {
    bga_input_fixture_t fixture;
    fixture.application.project.compose_gesture.set_paint_tool(wormedit::sys::paint_tool_t::note);
    auto begin = note_draw_input(fixture, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN, 0);
    const auto status = fixture.dispatch_input(begin);
    check_action(!status.empty());
    const auto* pending = fixture.state.gesture<wormedit::pending_note_paint_gesture_t>();
    require_action(pending != nullptr);
    check_action(pending->intent == note_paint_intent_t::toggle);
    check_action(fixture.history.undo.empty());
}

namespace {
void prepare_t463_stem(bga_input_fixture_t& fixture) {
    auto& chart = fixture.history.document.charts.front();
    chart.source_family = format_family_t::bmson;
    fixture.history.document.audio_assets = {{.id = asset_id_t{81}}};
    fixture.history.document.resources.push_back({.id = resource_id_t{82}, .name = "voice.wav",
        .asset = asset_id_t{81}, .roles = {resource_role_t::sample, resource_role_t::bgm}});
    chart.bgm_source_lanes = {{.id = object_id_t{84}, .name = "Voice", .stem_channel = object_id_t{83}},
        {.id = object_id_t{85}, .name = "Packed"}};
    chart.sound_channels = {{.id = object_id_t{83}, .name = "voice.wav",
        .source_clip = {clip_id_t{88}, asset_id_t{81}, 0, std::nullopt},
        .events = {{.id = object_id_t{86}, .position = {measure_id_t{1}, 0}, .playable = false}}}};
    chart.measures.front().bgm_events = {{.id = object_id_t{87}, .position = {measure_id_t{1}, 0},
        .source_lane = object_id_t{84}, .sound = resource_id_t{82}, .sound_channel_event = object_id_t{86}}};
    fixture.application.project.compose_gesture.set_paint_tool(wormedit::sys::paint_tool_t::note);
    static_cast<void>(fixture.cache.scene.index.get_or_build(compose_scene_source_key_t{
        .document_identity = &fixture.history.document, .chart_identity = &chart},
        retained_scene_fixture_t{}));
    seed_stem_geometry_fixture(fixture.cache.stems.stem_index, chart_stamp_t::from(fixture.history.document, chart.id),
        {{.asset = asset_id_t{81}, .source_sample_rate = 44'100,
        .source_frame_count = 44'100, .output_sample_rate = 44'100, .output_frame_count = 44'100}});
}

void check_t463_point(uint64_t row, bool shift, bool expected_restart, bool empty = false) {
    bga_input_fixture_t fixture;
    prepare_t463_stem(fixture);
    if (empty) {
        fixture.history.document.charts.front().sound_channels.front().events.clear();
        fixture.history.document.charts.front().measures.front().bgm_events.clear();
    }
    auto input = draw_bga_input(fixture, shift ? WORM_UI_COMPOSE_INPUT_BMSON_STEM_POINT_RESTART :
        WORM_UI_COMPOSE_INPUT_BMSON_STEM_POINT_CONTINUE, row);
    input.input.compose_inputs[0].lane_id.value = 84;
    const auto before = fixture.history.document.charts.front().sound_channels.front().events.size();
    INFO(fixture.dispatch_input(input));
    require_action(fixture.history.undo.size() == 1);
    const auto& events = fixture.history.document.charts.front().sound_channels.front().events;
    require_action(events.size() == before + 1);
    check_action(events.back().continuation == !expected_restart);
    require_action(undo_document_command(fixture.history));
    check_action(fixture.history.document.charts.front().sound_channels.front().events.size() == before);
}

} // namespace

TEST_CASE("BMSON Draw uses retained native geometry for continue Shift EOF and empty stem undo",
          "[bmson][stem][draw][compose-input]") {
    check_t463_point(240, false, false);
    check_t463_point(240, true, true);
    check_t463_point(720, false, true);
    check_t463_point(240, false, true, true);
}

TEST_CASE("BMSON Draw rejects stale geometry and stem sources on packed columns atomically",
          "[bmson][stem][draw][compose-input]") {
    bga_input_fixture_t fixture;
    prepare_t463_stem(fixture);
    auto input = draw_bga_input(fixture, WORM_UI_COMPOSE_INPUT_BMSON_STEM_POINT_CONTINUE, 240);
    input.input.compose_inputs[0].lane_id.value = 84;
    auto stale_stem_stamp = fixture.cache.stems.stem_index.key()->stamp;
    stale_stem_stamp.document.revision = 0;
    seed_stem_geometry_fixture(fixture.cache.stems.stem_index, stale_stem_stamp,
                               fixture.cache.stems.stem_index.key()->bindings);
    const auto revision = fixture.history.document.revision;
    (void)fixture.dispatch_input(input);
    check_action(fixture.history.document.revision == revision);
    check_action(fixture.history.undo.empty());
    input.input.compose_inputs[0].kind = WORM_UI_COMPOSE_INPUT_BMSON_PACKED_DRAW;
    input.input.compose_inputs[0].lane_id.value = 85;
    input.input.compose_inputs[0].resource_id.value = 82;
    (void)fixture.dispatch_input(input);
    check_action(fixture.history.document.revision == revision);
    check_action(fixture.history.undo.empty());
    check_action(fixture.history.document.charts.front().sound_channels.size() == 1);
}

TEST_CASE("BMSON packed Draw creates its source channel and semantic event with one undo",
          "[bmson][stem][draw][compose-input]") {
    bga_input_fixture_t fixture;
    prepare_t463_stem(fixture);
    fixture.history.document.audio_assets.push_back({.id = asset_id_t{90}});
    fixture.history.document.resources.push_back({.id = resource_id_t{91}, .name = "kick.wav",
        .asset = asset_id_t{90}, .roles = {resource_role_t::sample}});
    auto input = draw_bga_input(fixture, WORM_UI_COMPOSE_INPUT_BMSON_PACKED_DRAW, 240);
    input.input.compose_inputs[0].lane_id.value = 85;
    input.input.compose_inputs[0].resource_id.value = 91;
    INFO(fixture.dispatch_input(input));
    require_action(fixture.history.undo.size() == 1);
    check_action(fixture.history.document.charts.front().sound_channels.size() == 2);
    check_action(fixture.history.document.charts.front().measures.front().bgm_events.size() == 2);
    require_action(undo_document_command(fixture.history));
    check_action(fixture.history.document.charts.front().sound_channels.size() == 1);
}

namespace {
auto draw_bgm_input(bga_input_fixture_t& fixture, WormUiComposeInputKind kind, uint64_t row,
                    bool erase = false) -> compose_input_request_t {
    auto value = draw_bga_input(fixture, kind, row, erase);
    value.input.compose_inputs[0].resource_role = wormedit::resource_role_t::bgm;
    value.input.compose_inputs[0].lane_id.value = 50;
    value.input.compose_inputs[0].resource_id.value = erase ? 0 : 33;
    return value;
}

void prepare_bgm_draw_fixture(bga_input_fixture_t& fixture) {
    fixture.history.document.audio_assets = {{.id = asset_id_t{71}}};
    fixture.history.document.resources.push_back({.id = resource_id_t{33}, .asset = asset_id_t{71},
        .roles = {resource_role_t::sample}});
    fixture.history.document.charts.front().bgm_source_lanes = {{.id = object_id_t{50}, .name = "BGM"}};
    fixture.application.project.compose_gesture.set_paint_tool(wormedit::sys::paint_tool_t::note);
}

auto draw_stroke_input(bga_input_fixture_t& fixture, bool bgm, WormUiComposeInputKind kind,
                       uint64_t row) -> compose_input_request_t {
    return bgm ? draw_bgm_input(fixture, kind, row) : draw_bga_input(fixture, kind, row);
}

auto bgm_event_count(const bga_input_fixture_t& fixture) -> std::size_t {
    const auto events = [](const auto& measure) { return measure.bgm_events.size(); };
    return std::ranges::fold_left(fixture.history.document.charts.front().measures | std::views::transform(events), 0UZ, std::plus{});
}

} // namespace

TEST_CASE("Clicking a sliced sound into the BGM area leaves its slices selected", "[bgm][draw][compose-input]") {
    bga_input_fixture_t fixture;
    prepare_bgm_draw_fixture(fixture);
    auto& document = fixture.history.document;
    document.audio_assets.front().source_path = "loop.ogg";
    for (const std::uint64_t id : {72, 73}) {
        document.audio_assets.push_back({.id = asset_id_t{id}, .source_path = "slices/" + std::to_string(id), .part = audio_part_t{
            .file = "loop.ogg", .begin_frame = (id - 72) * 22'050, .end_frame = (id - 71) * 22'050}});
        document.resources.push_back({.id = resource_id_t{id}, .asset = asset_id_t{id}, .roles = {resource_role_t::sample}});
    }
    for (const auto kind : {WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_RELEASE}) {
        auto input = draw_bgm_input(fixture, kind, 240);
        (void)fixture.dispatch_input(input);
    }
    check_action(bgm_event_count(fixture) == 2 && fixture.state.selected_object_ids().size() == 2);
}

TEST_CASE("A single BGM click stroke commits once without a draw warning",
          "[bgm][draw][compose-input]") {
    bga_input_fixture_t fixture;
    prepare_bgm_draw_fixture(fixture);
    // A click presses and releases on the same row, so the release lands on the begin's row.
    auto begin = draw_bgm_input(fixture, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN, 240);
    check_action(fixture.dispatch_input(begin) == "BGM Draw stroke preview updated.");
    auto release = draw_bgm_input(fixture, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_RELEASE, 240);
    check_action(fixture.dispatch_input(release) == "BGM Draw stroke committed.");
    require_action(fixture.history.undo.size() == 1);
    check_action(bgm_event_count(fixture) == 1 && !fixture.application.project.compose_gesture.bga_draw_stroke);
    require_action(undo_document_command(fixture.history));
    check_action(fixture.history.undo.empty());
}

TEST_CASE("Draw BGM production stroke commits once and erase removes the lane once",
          "[bgm][draw][compose-input]") {
    bga_input_fixture_t fixture;
    prepare_bgm_draw_fixture(fixture);
    auto begin = draw_bgm_input(fixture, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN, 240);
    (void)fixture.dispatch_input(begin);
    check_action(fixture.history.undo.empty());
    auto release = draw_bgm_input(fixture, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_RELEASE, 720);
    INFO(fixture.dispatch_input(release));
    require_action(fixture.history.undo.size() == 1);
    check_action(bgm_event_count(fixture) == 3 && !fixture.application.project.compose_gesture.bga_draw_stroke);
    auto erase_begin = draw_bgm_input(fixture, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN, 240, true);
    (void)fixture.dispatch_input(erase_begin);
    auto erase_release = draw_bgm_input(fixture, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_RELEASE, 480, true);
    INFO(fixture.dispatch_input(erase_release));
    check_action(fixture.history.undo.size() == 2 && bgm_event_count(fixture) == 1);
    require_action(undo_document_command(fixture.history));
    require_action(undo_document_command(fixture.history));
    check_action(bgm_event_count(fixture) == 0);
}

TEST_CASE("Captured BGA and BGM stroke expiry shares stale feedback without a document edit",
          "[bga][draw][compose-input][stroke-stamp]") {
    const auto bgm = GENERATE(false, true);
    bga_input_fixture_t fixture;
    if (bgm) prepare_bgm_draw_fixture(fixture);
    fixture.application.project.compose_gesture.set_paint_tool(wormedit::sys::paint_tool_t::note);
    auto begin = draw_stroke_input(fixture, bgm, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN, 240);
    (void)fixture.dispatch_input(begin);
    require_action(fixture.application.project.compose_gesture.bga_draw_stroke.has_value());
    --fixture.application.project.compose_gesture.bga_draw_stroke->stamp.document.revision;
    auto release = draw_stroke_input(fixture, bgm, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_RELEASE, 480);
    check_action(fixture.dispatch_input(release) == stale_action_message(bgm ? "BGM Draw stroke" : "BGA Draw stroke"));
    check_action(!fixture.application.project.compose_gesture.bga_draw_stroke);
    check_action(fixture.history.undo.empty());
}

TEST_CASE("Captured BGA stroke keeps revision-only project identity",
          "[bga][draw][compose-input][stroke-stamp]") {
    bga_input_fixture_t fixture;
    fixture.application.project.compose_gesture.set_paint_tool(wormedit::sys::paint_tool_t::note);
    auto begin = draw_bga_input(fixture, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN, 240);
    (void)fixture.dispatch_input(begin);
    require_action(fixture.application.project.compose_gesture.bga_draw_stroke.has_value());
    fixture.application.project.compose_gesture.bga_draw_stroke->stamp.document.project = song_id_t{99};
    auto release = draw_bga_input(fixture, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_RELEASE, 480);
    check_action(fixture.dispatch_input(release) == "BGA Draw stroke committed.");
    check_action(fixture.history.undo.size() == 1);
}

TEST_CASE("Captured BMSON razor expiry is distinct from starting a new stroke",
          "[compose-input][bmson-razor-stamp]") {
    bga_input_fixture_t fixture;
    fixture.history.document.charts.front().source_family = format_family_t::bmson;
    const auto kind = GENERATE(0, 1, 2, 3);
    auto& stroke = fixture.application.project.compose_gesture.bmson_razor_stroke;
    if (kind != 0) {
        stroke = application_command_state_t::bmson_razor_stroke_proposal_t{
            .stamp = chart_stamp_t::from(fixture.history.document, fixture.state.chart),
            .payload = {.reference = object_id_t{kind == 2 ? 99u : 41u}}};
        if (kind == 1) --stroke->stamp.document.revision;
        if (kind == 3) stroke->stamp.chart = chart_id_t{99};
    }
    auto action = fixture.input(WORM_UI_COMPOSE_INPUT_BMSON_RAZOR_RESTART);
    const auto message = fixture.dispatch_input(action);
    check_action(message == (kind == 1 ? stale_action_message("BMSON razor stroke")
        : "Begin a new BMSON razor stroke on the selected sound channel."));
    check_action(!stroke);
    check_action(fixture.history.undo.empty());
    const auto entries = fixture.entries();
    require_action(entries.size() == 1);
    check_action(entries.front().severity == notification_severity_t::warning);
}
