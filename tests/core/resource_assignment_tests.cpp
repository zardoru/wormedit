#include "resource_assignment_scenarios.h"
#include <wormedit/core/resource_assignment.h>
#include <wormedit/core/bms_native_content.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <utility>

using namespace wormedit;
using namespace wormedit::resource_assignment_fixture;

namespace {

auto find_test_bgm_event(const chart_document_t& chart, object_id_t id) -> const bgm_event_t* {
    for (const auto& measure : chart.measures) {
        const auto found = std::ranges::find(measure.bgm_events, id, &bgm_event_t::id);
        if (found != measure.bgm_events.end()) return &*found;
    }
    return nullptr;
}

} // namespace

TEST_CASE("BGA storyboard resource replacement keeps established assignment behavior", "[resource-assignment][bga]") {
    auto song = assignment_song();
    song.charts.front().bga_events.front().kind = visual_event_kind_t::storyboard;
    auto history = document_history_t::from(std::move(song));
    REQUIRE(apply_resource_assignment(history,
        {.chart = chart_id_t{2}, .resource = resource_id_t{4},
         .objects = {{editor_selection_object_kind_t::bga_event, object_id_t{12}}}}));
    CHECK(history.document.charts.front().bga_events.front().kind == visual_event_kind_t::storyboard);
    CHECK(history.document.charts.front().bga_events.front().resource == resource_id_t{4});
    CHECK(history.undo.size() == 1);
}

TEST_CASE("ordinary BGM move preserves identity and advances occupied source lanes",
          "[unit][core][resources][bgm-move]") {
    auto song = assignment_song();
    auto& chart = song.charts.front();
    chart.source_family = format_family_t::bms;
    chart.measures.push_back({.id = measure_id_t{4}});
    chart.bgm_source_lanes.push_back({.id = object_id_t{23}, .name = "BGM 2",
                                      .source_order = 1});
    chart.measures.back().bgm_events.push_back({.id = object_id_t{24},
                                                .position = {measure_id_t{4}, 120},
                                                .source_lane = object_id_t{20},
                                                .sound = resource_id_t{2}});
    auto history = document_history_t::from(std::move(song));
    const auto revision = history.document.revision;
    const auto moved = apply_bgm_event_move(history,
        {.chart = chart_id_t{2}, .event = object_id_t{11},
         .position = {measure_id_t{4}, 120}, .source_lane = object_id_t{20}});
    REQUIRE(moved);
    REQUIRE(history.undo.size() == 1);
    const auto& destination = history.document.charts.front().measures.back();
    REQUIRE(destination.bgm_events.size() == 2);
    const auto found = std::ranges::find(destination.bgm_events, object_id_t{11},
                                         &bgm_event_t::id);
    REQUIRE(found != destination.bgm_events.end());
    CHECK(found->position == (local_position_t{measure_id_t{4}, 120}));
    CHECK(found->source_lane == object_id_t{23});
    CHECK(found->sound == resource_id_t{1});
    CHECK(validate_document(history.document).empty());
    REQUIRE(undo_document_command(history));
    CHECK(history.document.charts.front().measures.front().bgm_events.front().id ==
          object_id_t{11});
}

TEST_CASE("moving a tailed BGM head translates its end by the exact row delta",
          "[unit][core][resources][bgm-move]") {
    auto song = assignment_song();
    auto& chart = song.charts.front();
    chart.measures.push_back({.id = measure_id_t{4}});
    chart.measures.push_back({.id = measure_id_t{5}});
    chart.measures.front().bgm_events.front().end = local_position_t{measure_id_t{4}, 200};
    check_wav_slot(validate_document(song).empty());
    auto history = document_history_t::from(song);
    const auto moved = apply_bgm_event_move(history,
        {.chart = chart_id_t{2}, .event = object_id_t{11},
         .position = {measure_id_t{4}, 120}, .source_lane = object_id_t{20}});
    check_wav_slot(static_cast<bool>(moved));
    const auto locate_event = [&] {
        return find_test_bgm_event(history.document.charts.front(), object_id_t{11});
    };
    check_wav_slot(locate_event() != nullptr);
    check_wav_slot(locate_event()->position == local_position_t{measure_id_t{4}, 120});
    check_wav_slot(locate_event()->end == local_position_t{measure_id_t{5}, 80});
    check_wav_slot(static_cast<bool>(apply_bgm_event_move(history,
        {.chart = chart_id_t{2}, .event = object_id_t{11},
         .position = {measure_id_t{3}, 120}, .source_lane = object_id_t{20}})));
    check_wav_slot(locate_event() != nullptr);
    check_wav_slot(locate_event()->position == local_position_t{measure_id_t{3}, 120});
    check_wav_slot(locate_event()->end == local_position_t{measure_id_t{4}, 80});
    check_wav_slot(locate_event()->structural_slot == 0);
    check_wav_slot(locate_event()->provenance.source_field.empty());
    check_wav_slot(static_cast<bool>(undo_document_command(history)));
    check_wav_slot(locate_event()->end == local_position_t{measure_id_t{5}, 80});
    check_wav_slot(static_cast<bool>(undo_document_command(history)));
    check_wav_slot(history.document.charts.front().measures.front().bgm_events.front().end ==
                   local_position_t{measure_id_t{4}, 200});
    check_wav_slot(static_cast<bool>(redo_document_command(history)));
    check_wav_slot(static_cast<bool>(redo_document_command(history)));
    check_wav_slot(locate_event()->position == local_position_t{measure_id_t{3}, 120});
    check_wav_slot(locate_event()->end == local_position_t{measure_id_t{4}, 80});
}

TEST_CASE("BGM head movement rejects translated tails outside the chart without history",
          "[unit][core][resources][bgm-move]") {
    auto song = assignment_song();
    auto& chart = song.charts.front();
    chart.measures.push_back({.id = measure_id_t{4}});
    chart.measures.front().bgm_events.front().end = local_position_t{measure_id_t{4}, 900};
    check_wav_slot(validate_document(song).empty());
    auto history = document_history_t::from(song);
    const auto before = history.document;
    const auto result = apply_bgm_event_move(history,
        {.chart = chart_id_t{2}, .event = object_id_t{11},
         .position = {measure_id_t{3}, 480}, .source_lane = object_id_t{20}});
    check_wav_slot(!result);
    const auto before_bytes = write_native_project(before);
    const auto after_bytes = write_native_project(history.document);
    check_wav_slot(before_bytes.value.has_value());
    check_wav_slot(after_bytes.value.has_value());
    check_wav_slot(*after_bytes.value == *before_bytes.value);
    check_wav_slot(history.undo.empty());
}

TEST_CASE("BGM move appends a lane only when needed and rejects linked markers",
          "[unit][core][resources][bgm-move]") {
    auto song = assignment_song();
    auto history = document_history_t::from(std::move(song));
    CHECK_FALSE(apply_bgm_event_move(history,
        {.chart = chart_id_t{2}, .event = object_id_t{11},
         .position = {measure_id_t{3}, 240}}).applied);
    CHECK(history.undo.empty());
    history.document.charts.front().measures.front().bgm_events.push_back(
        {.id = object_id_t{23}, .position = {measure_id_t{3}, 360},
         .source_lane = object_id_t{20}, .sound = resource_id_t{2}});
    const auto moved = apply_bgm_event_move(history,
        {.chart = chart_id_t{2}, .event = object_id_t{11},
         .position = {measure_id_t{3}, 360}});
    REQUIRE(moved);
    const auto& chart = history.document.charts.front();
    REQUIRE(chart.bgm_source_lanes.size() == 2);
    const auto relocated = std::ranges::find(chart.measures.front().bgm_events,
                                             object_id_t{11}, &bgm_event_t::id);
    REQUIRE(relocated != chart.measures.front().bgm_events.end());
    CHECK(relocated->source_lane == chart.bgm_source_lanes.back().id);
    auto linked_song = assignment_song();
    linked_song.charts.front().measures.front().bgm_events.front().sound_channel_event =
        object_id_t{99};
    auto linked_history = document_history_t::from(std::move(linked_song));
    CHECK(has_code(apply_bgm_event_move(linked_history,
        {.chart = chart_id_t{2}, .event = object_id_t{11},
         .position = {measure_id_t{3}, 400}}),
        diagnostic_code_t::unsupported_feature));
    CHECK(linked_history.undo.empty());
}

TEST_CASE("virtual BMS BGM move materializes destination with one undo step",
          "[unit][core][resources][bgm-move][virtual-canvas]") {
    auto song = assignment_song();
    song.charts.front().source_family = format_family_t::bms;
    auto history = document_history_t::from(std::move(song));
    const auto revision = history.document.revision;
    const auto moved = apply_virtual_bms_bgm_event_move(history,
        {.chart = chart_id_t{2}, .event = object_id_t{11},
         .canvas_row = 959'061, .source_lane = object_id_t{20},
         .snap = {4}});
    REQUIRE(moved);
    CHECK(history.undo.size() == 1);
    const auto& chart = history.document.charts.front();
    REQUIRE(chart.measures.size() == 1'000);
    CHECK(chart.measures.front().bgm_events.empty());
    REQUIRE(chart.measures.back().bgm_events.size() == 1);
    const auto& event = chart.measures.back().bgm_events.front();
    CHECK(event.id == object_id_t{11});
    CHECK(event.sound == resource_id_t{1});
    CHECK(event.source_lane == object_id_t{20});
    CHECK(event.position.row == 0);
    CHECK(validate_document(history.document).empty());
    REQUIRE(undo_document_command(history));
    CHECK(history.document.charts.front().measures.size() == 1);
    CHECK(history.document.charts.front().measures.front().bgm_events.front().id ==
          object_id_t{11});
}

TEST_CASE("invalid virtual BGM move leaves authored extent unchanged",
          "[unit][core][resources][bgm-move][virtual-canvas]") {
    auto song = assignment_song();
    song.charts.front().source_family = format_family_t::bms;
    auto history = document_history_t::from(std::move(song));
    CHECK_FALSE(apply_virtual_bms_bgm_event_move(history,
        {.chart = chart_id_t{2}, .event = object_id_t{999}, .canvas_row = 959'040}));
    CHECK_FALSE(apply_virtual_bms_bgm_event_move(history,
        {.chart = chart_id_t{2}, .event = object_id_t{11}, .canvas_row = 960'000}));
    CHECK(history.document.charts.front().measures.size() == 1);
    CHECK(history.undo.empty());
}

TEST_CASE("virtual BMS BGM and BGA placement commit geometry with the event",
          "[unit][core][resources][virtual-canvas]") {
    for (const auto kind : {resource_placement_kind_t::bgm_event,
                            resource_placement_kind_t::bga_background}) {
        auto song = assignment_song();
        song.charts.front().source_family = format_family_t::bms;
        auto history = document_history_t::from(std::move(song));
        const auto revision = history.document.revision;
        const auto resource = kind == resource_placement_kind_t::bgm_event
                                  ? resource_id_t{1}
                                  : resource_id_t{3};
        const auto placed = apply_virtual_bms_resource_placement(
            history,
            {.chart = chart_id_t{2},
             .resource = resource,
             .canvas_row = 959'050,
             .source_lane = kind == resource_placement_kind_t::bgm_event
                                ? object_id_t{20}
                                : object_id_t{},
             .kind = kind,
             .snap = {4}});
        REQUIRE(placed);
        CHECK(history.undo.size() == 1);
        const auto& chart = history.document.charts.front();
        REQUIRE(chart.measures.size() == 1'000);
        if (kind == resource_placement_kind_t::bgm_event) {
            REQUIRE(chart.measures.back().bgm_events.size() == 1);
            CHECK(chart.measures.back().bgm_events.front().sound == resource);
            CHECK(chart.measures.back().bgm_events.front().position.row == 0);
        } else {
            REQUIRE(chart.bga_events.size() == 2);
            CHECK(chart.bga_events.back().resource == resource);
            CHECK(chart.bga_events.back().position.measure == chart.measures.back().id);
            CHECK(chart.bga_events.back().position.row == 0);
        }
        REQUIRE(undo_document_command(history));
        CHECK(history.document.charts.front().measures.size() == 1);
    }
}

TEST_CASE("invalid virtual BMS resource placement leaves history unchanged",
          "[unit][core][resources][virtual-canvas]") {
    auto song = assignment_song();
    song.charts.front().source_family = format_family_t::bms;
    auto history = document_history_t::from(std::move(song));
    CHECK_FALSE(apply_virtual_bms_resource_placement(
        history,
        {.chart = chart_id_t{2}, .resource = resource_id_t{3},
         .canvas_row = 959'040, .kind = resource_placement_kind_t::bgm_event}));
    CHECK_FALSE(apply_virtual_bms_resource_placement(
        history,
        {.chart = chart_id_t{2}, .resource = resource_id_t{1},
         .canvas_row = 960'000, .kind = resource_placement_kind_t::bgm_event}));
    CHECK(history.document.charts.front().measures.size() == 1);
    CHECK(history.undo.empty());
}

TEST_CASE("resource placement picker advances in eligible catalog order without wrapping",
          "[unit][core][resources]") {
    auto song = assignment_song();
    CHECK(next_eligible_placement_resource(song, resource_id_t{1}, resource_role_t::sample) ==
          resource_id_t{2});
    CHECK_FALSE(next_eligible_placement_resource(song, resource_id_t{2},
                                                 resource_role_t::sample));
    CHECK(next_eligible_placement_resource(song, resource_id_t{3}, resource_role_t::bga) ==
          resource_id_t{4});
    CHECK_FALSE(next_eligible_placement_resource(song, resource_id_t{4}, resource_role_t::bga));
    CHECK_FALSE(next_eligible_placement_resource(song, resource_id_t{99},
                                                 resource_role_t::sample));
    song.resources.insert(song.resources.begin() + 1,
                          {.id = resource_id_t{6}, .asset = asset_id_t{99},
                           .roles = {resource_role_t::sample}});
    CHECK(next_eligible_placement_resource(song, resource_id_t{1}, resource_role_t::sample) ==
          resource_id_t{2});
}

TEST_CASE("resource placement adds typed events with collision and lane allocation",
          "[unit][core][resources]") {
    auto history = document_history_t::from(assignment_song());
    const auto sample = apply_resource_placement(
        history, {.chart = chart_id_t{2}, .resource = resource_id_t{2},
                     .position = {measure_id_t{3}, 480}, .lane = lane_id_t{1},
                     .kind = resource_placement_kind_t::sample_note});
    REQUIRE(sample);
    CHECK(history.document.charts.front().measures.front().notes.back().sound ==
          resource_id_t{2});

    const auto bgm = apply_resource_placement(
        history, {.chart = chart_id_t{2}, .resource = resource_id_t{2},
                     .position = {measure_id_t{3}, 240},
                     .kind = resource_placement_kind_t::bgm_event});
    REQUIRE(bgm);
    const auto& chart = history.document.charts.front();
    REQUIRE(chart.bgm_source_lanes.size() == 2);
    CHECK(chart.measures.front().bgm_events.back().source_lane ==
          chart.bgm_source_lanes.back().id);
    const auto reused = apply_resource_placement(
        history, {.chart = chart_id_t{2}, .resource = resource_id_t{2},
                     .position = {measure_id_t{3}, 480},
                     .kind = resource_placement_kind_t::bgm_event});
    REQUIRE(reused);
    CHECK(history.document.charts.front().bgm_source_lanes.size() == 2);
    CHECK(history.document.charts.front().measures.front().bgm_events.back().source_lane ==
          object_id_t{20});

    const auto bga = apply_resource_placement(
        history, {.chart = chart_id_t{2}, .resource = resource_id_t{4},
                     .position = {measure_id_t{3}, 240},
                     .kind = resource_placement_kind_t::bga_background});
    REQUIRE(bga);
    CHECK(history.document.charts.front().bga_events.back().resource == resource_id_t{4});
    CHECK(history.undo.size() == 4);
    REQUIRE(undo_document_command(history));
    CHECK(history.document.charts.front().bga_events.size() == 1);
}

TEST_CASE("resource placement rejects incompatible and occupied targets atomically",
          "[unit][core][resources]") {
    auto history = document_history_t::from(assignment_song());
    const auto sample = place_resource_action_t{
        .chart = chart_id_t{2}, .resource = resource_id_t{2},
        .position = {measure_id_t{3}, 120}, .lane = lane_id_t{1},
        .kind = resource_placement_kind_t::sample_note};
    CHECK(has_code(apply_resource_placement(history, sample),
                   diagnostic_code_t::collision));
    auto incompatible = sample;
    incompatible.resource = resource_id_t{4};
    CHECK(has_code(apply_resource_placement(history, incompatible),
                   diagnostic_code_t::unsupported_feature));
    auto missing = sample;
    missing.resource = resource_id_t{5};
    CHECK(has_code(apply_resource_placement(history, missing),
                   diagnostic_code_t::dangling_resource));
    auto visual = place_resource_action_t{
        .chart = chart_id_t{2}, .resource = resource_id_t{4},
        .position = {measure_id_t{3}, 360},
        .kind = resource_placement_kind_t::bga_background};
    CHECK(has_code(apply_resource_placement(history, visual),
                   diagnostic_code_t::collision));
    CHECK(history.document.revision == 4);
    CHECK(history.undo.empty());
}

TEST_CASE("BGM placement creates the first source lane when the chart has none",
          "[unit][core][resources]") {
    auto song = assignment_song();
    song.charts.front().measures.front().bgm_events.clear();
    song.charts.front().bgm_source_lanes.clear();
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    const auto applied = apply_resource_placement(
        history, {.chart = chart_id_t{2}, .resource = resource_id_t{2},
                     .position = {measure_id_t{3}, 240},
                     .kind = resource_placement_kind_t::bgm_event});
    REQUIRE(applied);
    REQUIRE(history.document.charts.front().bgm_source_lanes.size() == 1);
    REQUIRE(history.document.charts.front().measures.front().bgm_events.size() == 1);
    CHECK(history.document.charts.front().measures.front().bgm_events.front().source_lane ==
          history.document.charts.front().bgm_source_lanes.front().id);
    REQUIRE(undo_document_command(history));
    CHECK(history.document.charts.front().bgm_source_lanes.empty());
}

TEST_CASE("pointer resource placement snaps exactly and respects a requested BGM lane",
          "[unit][core][resources]") {
    auto history = document_history_t::from(assignment_song());
    const auto& chart = history.document.charts.front();
    const auto snapped = resolve_resource_placement_position(
        chart, {measure_id_t{3}, 190}, {8});
    REQUIRE(snapped);
    CHECK(snapped->row == 240);
    const auto tie = resolve_resource_placement_position(
        chart, {measure_id_t{3}, 180}, {8});
    REQUIRE(tie);
    CHECK(tie->row == 120);
    CHECK_FALSE(resolve_resource_placement_position(
        chart, {measure_id_t{3}, 190}, {7}));

    const auto occupied = apply_resource_placement(
        history, {.chart = chart_id_t{2}, .resource = resource_id_t{2},
                     .position = {measure_id_t{3}, 190},
                     .source_lane = object_id_t{20},
                     .kind = resource_placement_kind_t::bgm_event,
                     .snap = {8}});
    CHECK_FALSE(occupied);
    CHECK(has_code(occupied, diagnostic_code_t::collision));
    const auto placed = apply_resource_placement(
        history, {.chart = chart_id_t{2}, .resource = resource_id_t{2},
                     .position = {measure_id_t{3}, 510},
                     .source_lane = object_id_t{20},
                     .kind = resource_placement_kind_t::bgm_event,
                     .snap = {8}});
    REQUIRE(placed);
    CHECK(history.document.charts.front().measures.front().bgm_events.back().position.row == 480);
    CHECK(history.document.charts.front().measures.front().bgm_events.back().source_lane ==
          object_id_t{20});
    CHECK(history.document.charts.front().bgm_source_lanes.size() == 1);
}

TEST_CASE("resource assignment changes typed note and BGM references atomically",
          "[unit][core][resources]") {
    auto history = document_history_t::from(assignment_song());
    const auto applied = apply_resource_assignment(
        history,
        {.chart = chart_id_t{2},
         .resource = resource_id_t{2},
         .objects = {{editor_selection_object_kind_t::note, object_id_t{10}},
                     {editor_selection_object_kind_t::bgm_event, object_id_t{11}}}});
    REQUIRE(applied);
    const auto& measure = history.document.charts.front().measures.front();
    CHECK(measure.notes.front().sound == resource_id_t{2});
    CHECK(measure.bgm_events.front().sound == resource_id_t{2});
    CHECK(history.document.charts.front().bga_events.front().resource == resource_id_t{3});
    CHECK(history.undo.size() == 1);

    const auto no_op = apply_resource_assignment(
        history,
        {.chart = chart_id_t{2},
         .resource = resource_id_t{2},
         .objects = {{editor_selection_object_kind_t::note, object_id_t{10}}}});
    CHECK_FALSE(no_op.applied);
    CHECK(no_op.diagnostics.empty());
    CHECK(history.undo.size() == 1);
    REQUIRE(undo_document_command(history));
    CHECK(history.document.charts.front().measures.front().notes.front().sound == resource_id_t{1});
    REQUIRE(redo_document_command(history));
    CHECK(history.document.charts.front().measures.front().bgm_events.front().sound ==
          resource_id_t{2});
}

TEST_CASE("resource assignment changes BGA references through the same command",
          "[unit][core][resources]") {
    auto history = document_history_t::from(assignment_song());
    const auto applied = apply_resource_assignment(
        history,
        {.chart = chart_id_t{2},
         .resource = resource_id_t{4},
         .objects = {{editor_selection_object_kind_t::bga_event, object_id_t{12}}}});
    REQUIRE(applied);
    CHECK(history.document.charts.front().bga_events.front().resource == resource_id_t{4});
    CHECK(history.document.charts.front().bga_events.front().kind ==
          visual_event_kind_t::background);
}

TEST_CASE("resource assignment rejects incompatible and incomplete selections",
          "[unit][core][resources]") {
    auto history = document_history_t::from(assignment_song());
    const auto note =
        editor_selection_object_t{editor_selection_object_kind_t::note, object_id_t{10}};
    const auto bgm =
        editor_selection_object_t{editor_selection_object_kind_t::bgm_event, object_id_t{11}};
    CHECK(has_code(
        apply_resource_assignment(
            history, {.chart = chart_id_t{2}, .resource = resource_id_t{4}, .objects = {note}}),
        diagnostic_code_t::unsupported_feature));
    CHECK(has_code(
        apply_resource_assignment(
            history, {.chart = chart_id_t{2}, .resource = resource_id_t{5}, .objects = {note}}),
        diagnostic_code_t::dangling_resource));
    CHECK(has_code(
        apply_resource_assignment(
            history,
            {.chart = chart_id_t{2}, .resource = resource_id_t{2}, .objects = {note, note}}),
        diagnostic_code_t::duplicate_id));
    CHECK(
        has_code(apply_resource_assignment(
                     history,
                     {.chart = chart_id_t{2},
                      .resource = resource_id_t{2},
                      .objects = {note, {editor_selection_object_kind_t::note, object_id_t{99}}}}),
                 diagnostic_code_t::invalid_id));
    CHECK(has_code(
        apply_resource_assignment(
            history,
            {.chart = chart_id_t{2},
             .resource = resource_id_t{2},
             .objects = {note, {editor_selection_object_kind_t::bga_event, object_id_t{12}}}}),
        diagnostic_code_t::unsupported_feature));
    CHECK(has_code(apply_resource_assignment(
                       history,
                       {.chart = chart_id_t{2}, .resource = resource_id_t{2}, .objects = {bgm}},
                       {.maximum_chart_objects = 1}),
                   diagnostic_code_t::invalid_resolution));
    CHECK(history.document.revision == 4);
    CHECK(history.document.charts.front().measures.front().notes.front().sound == resource_id_t{1});
    CHECK(history.document.charts.front().measures.front().bgm_events.front().sound ==
          resource_id_t{1});
    CHECK(history.undo.empty());
}

TEST_CASE("resource assignment protects retained BMSON sound links",
          "[unit][core][resources][bmson]") {
    auto song = assignment_song();
    auto& chart = song.charts.front();
    chart.measures.front().notes.front().sound_channel_event = object_id_t{51};
    chart.sound_channels = {
        {.id = object_id_t{50},
         .source_clip = {.id = clip_id_t{1}, .source = asset_id_t{1}, .end_frame = 48'000},
         .events = {
             {.id = object_id_t{51}, .position = {measure_id_t{3}, 120}, .lane = lane_id_t{1}}}}};
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    const auto rejected = apply_resource_assignment(
        history,
        {.chart = chart_id_t{2},
         .resource = resource_id_t{2},
         .objects = {{editor_selection_object_kind_t::note, object_id_t{10}}}});
    CHECK_FALSE(rejected);
    CHECK(has_code(rejected, diagnostic_code_t::unsupported_feature));
    CHECK(history.document.revision == 4);
    CHECK(history.undo.empty());
}

namespace {

void require_resource_role(bool value) { REQUIRE(value); }

} // namespace

TEST_CASE("Resource role validation agrees for placement and assignment",
          "[unit][core][resources][resource-role]") {
    auto song = assignment_song();
    song.resources[1].roles = {resource_role_t::sample};
    auto assigned = document_history_t::from(song);
    const auto bgm = apply_resource_assignment(assigned,
        {.chart = chart_id_t{2}, .resource = resource_id_t{2},
         .objects = {{editor_selection_object_kind_t::bgm_event, object_id_t{11}}}});
    require_resource_role(bgm.applied);
    auto placed = document_history_t::from(song);
    require_resource_role(apply_resource_placement(placed,
        {.chart = chart_id_t{2}, .resource = resource_id_t{2}, .position = {measure_id_t{3}, 480},
         .kind = resource_placement_kind_t::bgm_event}).applied);
    song.resources[1].roles = {resource_role_t::bgm};
    auto rejected = document_history_t::from(song);
    const auto revision = rejected.document.revision;
    require_resource_role(has_code(apply_resource_assignment(rejected,
        {.chart = chart_id_t{2}, .resource = resource_id_t{2},
         .objects = {{editor_selection_object_kind_t::bgm_event, object_id_t{11}},
                     {editor_selection_object_kind_t::note, object_id_t{10}}}}),
        diagnostic_code_t::unsupported_feature));
    require_resource_role(has_code(apply_resource_placement(rejected,
        {.chart = chart_id_t{2}, .resource = resource_id_t{2}, .position = {measure_id_t{3}, 480},
         .lane = lane_id_t{1}, .kind = resource_placement_kind_t::sample_note}),
        diagnostic_code_t::unsupported_feature));
    require_resource_role(rejected.document.revision == revision);
    require_resource_role(rejected.undo.empty());
    require_resource_role(rejected.document.charts.front().measures.front().bgm_events.front().sound == resource_id_t{1});
}
