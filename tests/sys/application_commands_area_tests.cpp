// Compose area edits: resize, quantize and delete.

#include "application_commands_area_fixture.h"
#include "application_commands_area_request.h"
#include "sys/compose/actions/compose_area_actions.h"

#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/formats/native_project.h>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <vector>

using namespace wormedit::sys;
using namespace wormedit::application_commands_test;

namespace {
void check_area_unchanged(const AreaFixture& fixture, const std::optional<std::string>& original) {
    CHECK(wormedit::write_native_project(fixture.history.document).value == original);
    CHECK(fixture.history.undo.empty());
    CHECK(fixture.state.selected_note_ids() ==
          std::vector<wormedit::object_id_t>{wormedit::object_id_t{1}});
}

void check_original_area(const AreaFixture& fixture) {
    using namespace wormedit;
    CHECK(fixture.state.retained_selection_range ==
          position_span_t{{measure_id_t{1}, 121}, {measure_id_t{1}, 480}});
}

} // namespace

TEST_CASE("Compose area resizing snaps only the moving edge and leaves edits and selection intact",
          "[unit][sys][commands]") {
    using namespace wormedit;
    AreaFixture fixture;
    const auto original = wormedit::write_native_project(fixture.history.document).value;
    REQUIRE(original);
    const auto selected = fixture.state.selected_object_ids();
    fixture.action.compose.kind = WORM_UI_COMPOSE_ACTION_AREA_RANGE_SET;
    CHECK(fixture.dispatch() == "Selected area resized.");
    CHECK(fixture.state.retained_canvas_selection_range == canvas_row_span_t{121, 720});
    check_area_unchanged(fixture, original);
    CHECK(fixture.state.selected_object_ids() == selected);
}

TEST_CASE("Compose area edge crossing normalizes rows and cancellation restores unsnapped bounds",
          "[unit][sys][commands]") {
    using namespace wormedit;
    AreaFixture fixture;
    const auto original = wormedit::write_native_project(fixture.history.document).value;
    REQUIRE(original);
    const auto selected = fixture.state.selected_object_ids();
    fixture.action.compose.kind = WORM_UI_COMPOSE_ACTION_AREA_RANGE_SET;
    fixture.action.compose.area.begin_edge = true;
    fixture.action.compose.area.begin_row = 900;
    fixture.action.compose.area.end_row = 480;
    CHECK(fixture.dispatch() == "Selected area resized.");
    CHECK(fixture.state.retained_canvas_selection_range == canvas_row_span_t{480, 960});
    fixture.action.compose.kind = WORM_UI_COMPOSE_ACTION_AREA_RANGE_RESTORE;
    fixture.action.compose.area.begin_row = 121;
    fixture.action.compose.area.end_row = 480;
    CHECK(fixture.dispatch() == "Area resize canceled.");
    check_original_area(fixture);
    CHECK(wormedit::write_native_project(fixture.history.document).value == original);
    CHECK(fixture.state.selected_object_ids() == selected);
}

TEST_CASE("Compose area actions reject stale sources and extreme rows atomically",
          "[unit][sys][commands]") {
    AreaFixture fixture;
    const auto original = wormedit::write_native_project(fixture.history.document).value;
    REQUIRE(original);
    const auto range = fixture.state.retained_selection_range;
    fixture.action.compose.kind = WORM_UI_COMPOSE_ACTION_AREA_RANGE_SET;
    SECTION("stale revision") {
        ++fixture.action.stamp.document_revision;
    }
    SECTION("other chart") {
        ++fixture.action.stamp.chart_id.value;
    }
    SECTION("overflow row") {
        fixture.action.compose.area.end_row = std::numeric_limits<std::uint64_t>::max();
    }
    CHECK(fixture.dispatch() != "Selected area resized.");
    CHECK(wormedit::write_native_project(fixture.history.document).value == original);
    CHECK(fixture.state.retained_selection_range == range);
    CHECK(fixture.history.undo.empty());
}

TEST_CASE("Compose area quantization changes selected notes only", "[unit][sys][commands]") {
    AreaFixture fixture;
    fixture.action.compose.kind = WORM_UI_COMPOSE_ACTION_AREA_QUANTIZE;
    fixture.action.compose.quantize.divisions = fixture.state.active_snap_denominator;
    fixture.action.compose.quantize.holds = wormedit::quantization_hold_t::both_endpoints;
    CHECK(fixture.dispatch() == "Selected objects quantized.");
    const auto& chart = fixture.history.document.charts.front();
    CHECK(chart.measures.front().notes[0].position.row == 240);
    CHECK(chart.measures.front().notes[1].position.row == 480);
    CHECK(chart.measures.front().notes[2].position.row == 720);
    CHECK(chart.bpms[1].position.row == 480);
    CHECK(fixture.history.undo.size() == 1);
}

TEST_CASE("Compose area deletion preserves notes and timing at the ending boundary",
          "[unit][sys][commands]") {
    AreaFixture fixture;
    fixture.action.compose.kind = WORM_UI_COMPOSE_ACTION_AREA_DELETE;
    CHECK(fixture.dispatch() == "Selected area contents deleted.");
    const auto& chart = fixture.history.document.charts.front();
    REQUIRE(chart.measures.front().notes.size() == 2);
    CHECK(chart.measures.front().notes.front().id == wormedit::object_id_t{2});
    CHECK(chart.measures.front().notes.back().id == wormedit::object_id_t{3});
    REQUIRE(chart.bpms.size() == 2);
    CHECK(fixture.history.undo.size() == 1);
}

TEST_CASE("Compose area resizing retains virtual canvas rows without materializing measures",
          "[unit][sys][commands]") {
    using namespace wormedit;
    AreaFixture fixture;
    fixture.history.document.charts.front().source_family = format_family_t::bms;
    fixture.state.retained_selection_range.reset();
    fixture.state.retained_canvas_selection_range = canvas_row_span_t{2400, 4800};
    const auto original = wormedit::write_native_project(fixture.history.document).value;
    REQUIRE(original);
    fixture.action.compose.kind = WORM_UI_COMPOSE_ACTION_AREA_RANGE_SET;
    fixture.action.compose.area.is_virtual = true;
    fixture.action.compose.area.begin_row = 2400;
    fixture.action.compose.area.end_row = 5000;
    CHECK(fixture.dispatch() == "Selected area resized.");
    CHECK(fixture.state.retained_canvas_selection_range == canvas_row_span_t{2400, 5040});
    CHECK_FALSE(fixture.state.retained_selection_range);
    check_area_unchanged(fixture, original);
    fixture.action.compose.area.end_row = 960000;
    CHECK(fixture.dispatch() != "Selected area resized.");
    CHECK(wormedit::write_native_project(fixture.history.document).value == original);
}

TEST_CASE("Compose area deletion rejects unsupported timing atomically", "[unit][sys][commands]") {
    AreaFixture fixture;
    fixture.history.document.charts.front().bpms[1].position.row = 240;
    const auto original = wormedit::write_native_project(fixture.history.document).value;
    REQUIRE(original);
    CHECK_FALSE(compose_area_delete_supported(fixture.history, fixture.state));
    fixture.action.compose.kind = WORM_UI_COMPOSE_ACTION_AREA_DELETE;
    CHECK(fixture.dispatch().find("notes and BGM only") != std::string::npos);
    CHECK(wormedit::write_native_project(fixture.history.document).value == original);
    CHECK(fixture.history.undo.empty());
}

TEST_CASE("Compose area deletion removes interior BGM and preserves the ending boundary",
          "[unit][sys][commands]") {
    using namespace wormedit;
    AreaFixture fixture;
    auto& chart = fixture.history.document.charts.front();
    chart.bpms.resize(1);
    chart.bgm_source_lanes.push_back({.id = object_id_t{300}, .name = "BGM"});
    chart.measures.front().bgm_events = {{.id = object_id_t{200},
                                          .position = {measure_id_t{1}, 240},
                                          .source_lane = object_id_t{300}},
                                         {.id = object_id_t{201},
                                          .position = {measure_id_t{1}, 480},
                                          .source_lane = object_id_t{300}},
                                         {.id = object_id_t{202},
                                          .position = {measure_id_t{1}, 720},
                                          .source_lane = object_id_t{300}}};
    REQUIRE(compose_area_delete_supported(fixture.history, fixture.state));
    const auto index = measure_index_t::from(chart).value();
    CHECK(compose_area_delete_supported(chart, index, fixture.state));
    fixture.action.compose.kind = WORM_UI_COMPOSE_ACTION_AREA_DELETE;
    CHECK(fixture.dispatch() == "Selected area contents deleted.");
    const auto& events = fixture.history.document.charts.front().measures.front().bgm_events;
    REQUIRE(events.size() == 2);
    CHECK(events.front().id == object_id_t{201});
    CHECK(fixture.history.undo.size() == 1);
}

TEST_CASE("Compose area edges follow measure-local active grid across odd measure lengths",
          "[unit][sys][commands]") {
    using namespace wormedit;
    AreaFixture fixture;
    auto& chart = fixture.history.document.charts.front();
    chart.measures.front().definition = {{5, 8}, meter_t{5, 8}};
    chart.measures.front().notes.back().position.row = 520;
    fixture.state.retained_selection_range =
        position_span_t{{measure_id_t{2}, 17}, {measure_id_t{2}, 480}};
    fixture.action.compose.kind = WORM_UI_COMPOSE_ACTION_AREA_RANGE_SET;
    fixture.action.compose.area.begin_row = 617;
    fixture.action.compose.area.end_row = 1100;
    CHECK(fixture.dispatch() == "Selected area resized.");
    CHECK(fixture.state.retained_canvas_selection_range == canvas_row_span_t{617, 1080});
    REQUIRE(fixture.state.retained_selection_range);
    CHECK(fixture.state.retained_selection_range->begin == local_position_t{measure_id_t{2}, 17});
    CHECK(fixture.state.retained_selection_range->end == local_position_t{measure_id_t{2}, 480});
}

TEST_CASE("Compose area quantization rejects ambiguous identities without edits", "[unit][sys][commands]") {
    AreaFixture fixture;
    auto& chart = fixture.history.document.charts.front();
    chart.bpms.back().id = wormedit::object_id_t{1};
    const auto revision = fixture.history.document.revision;
    const auto position = chart.measures.front().notes.front().position;
    fixture.action.compose.kind = WORM_UI_COMPOSE_ACTION_AREA_QUANTIZE;
    fixture.action.compose.quantize.divisions = fixture.state.active_snap_denominator;
    fixture.action.compose.quantize.holds = wormedit::quantization_hold_t::both_endpoints;
    CHECK(fixture.dispatch().find("reuses an object ID") != std::string::npos);
    CHECK(fixture.history.document.revision == revision);
    CHECK(chart.measures.front().notes.front().position == position);
    CHECK(chart.bpms.back().id == wormedit::object_id_t{1});
    CHECK(fixture.history.undo.empty());
}
