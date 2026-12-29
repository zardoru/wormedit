#include "sys/compose/compose_speed_spans.h"
#include "sys/compose/compose_sv_graph.h"
#include "sys/compose/views/compose_recipe_areas.h"
#include "sys/compose/views/compose_timing_readout.h"

#include <wormedit/core/timing.h>

#include <catch2/catch_test_macros.hpp>

#include <optional>

using namespace wormedit;
using namespace wormedit::sys;

namespace {

// 120 BPM, then 180 at row 960; SV 1.5 at row 480 and 0.5 at row 960; SPD eases from 1 to 3 over
// rows 240 to 480.
struct fixture_t {
    chart_document_t chart{.id = chart_id_t{1}, .divisions_per_standard_measure = 960,
        .measures = {{.id = measure_id_t{1}}, {.id = measure_id_t{2}}},
        .bpms = {{.id = object_id_t{1}, .position = {measure_id_t{1}, 0}, .beats_per_minute = {120, 1}},
                 {.id = object_id_t{2}, .position = {measure_id_t{2}, 0}, .beats_per_minute = {180, 1}}}};
    timing_index_t timing;
    sv_steps_view_t scrolls;
    speed_spans_view_t speeds;
    recipe_areas_view_t recipes;

    fixture_t() {
        chart.scrolls = {{.id = object_id_t{3}, .position = {measure_id_t{1}, 480}, .multiplier = {3, 2}},
                         {.id = object_id_t{4}, .position = {measure_id_t{2}, 0}, .multiplier = {1, 2}}};
        chart.speeds = {{.id = object_id_t{5}, .position = {measure_id_t{1}, 240}, .multiplier = {3, 1},
                         .transition_beats = {1, 1}}};
        auto built = timing_index_t::from(chart);
        REQUIRE(built.value);
        timing = std::move(*built.value);
        const auto measures = measure_index_t::from(chart);
        REQUIRE(measures.has_value());
        scrolls = sv_steps_view_t::from(chart, *measures, 16);
        speeds = speed_spans_view_t::from(chart, timing, 16);
    }

    [[nodiscard]] auto value_at(timing_lane_kind_t lane, double row) const -> std::optional<double> {
        return timing_readout_source_t{.timing = timing, .scrolls = &scrolls, .speeds = &speeds,
                                       .recipes = &recipes}.value_at(lane, row);
    }
};

} // namespace

TEST_CASE("The BPM readout holds each tempo until the next one", "[unit][sys][timing-readout]") {
    const fixture_t fixture;
    const auto bpm = timing_lane_kind_t::bpm;
    CHECK(fixture.value_at(bpm, 0) == 120);
    CHECK(fixture.value_at(bpm, 959.5) == 120);
    CHECK(fixture.value_at(bpm, 960) == 180);
    CHECK(fixture.value_at(bpm, 5000) == 180);
}

TEST_CASE("The SV readout is 1 until the first event and then holds each value", "[unit][sys][timing-readout]") {
    const fixture_t fixture;
    const auto scroll = timing_lane_kind_t::scroll;
    CHECK(fixture.value_at(scroll, 479.5) == 1);
    CHECK(fixture.value_at(scroll, 480) == 1.5);
    CHECK(fixture.value_at(scroll, 1200) == 0.5);
}

TEST_CASE("The SPD readout follows a transition and then holds its target", "[unit][sys][timing-readout]") {
    const fixture_t fixture;
    const auto speed = timing_lane_kind_t::speed;
    CHECK(fixture.value_at(speed, 0) == 1);
    CHECK(fixture.value_at(speed, 240) == 1);
    CHECK(fixture.value_at(speed, 360) == 2);
    CHECK(fixture.value_at(speed, 480) == 3);
    CHECK(fixture.value_at(speed, 1500) == 3);
}

TEST_CASE("A playhead a sample's rounding away from an event reads the event", "[unit][sys][timing-readout]") {
    const fixture_t fixture;
    CHECK(fixture.value_at(timing_lane_kind_t::bpm, 959.99) == 180);
    CHECK(fixture.value_at(timing_lane_kind_t::speed, 240.01) == 1);
    CHECK(fixture.value_at(timing_lane_kind_t::scroll, -3) == 1);
}

TEST_CASE("Readouts inside a recipe show what its lane shows", "[unit][sys][timing-readout]") {
    fixture_t fixture;
    fixture.recipes.stacks = {{.output = sv_recipe_output_t::sv, .begin_row = 100, .end_row = 200,
                               .points = {{100, 2.0}, {150, 4.0}}},
                              {.output = sv_recipe_output_t::speeds, .begin_row = 600, .end_row = 700}};
    using enum timing_lane_kind_t;
    CHECK(fixture.value_at(scroll, 99) == 1);
    CHECK(fixture.value_at(scroll, 149) == 2);
    CHECK(fixture.value_at(scroll, 199) == 4);
    CHECK(fixture.value_at(scroll, 200) == 1);
    // A recipe that cannot be evaluated has no value to show.
    CHECK_FALSE(fixture.value_at(speed, 650));
    CHECK(fixture.value_at(speed, 700) == 3);
}
