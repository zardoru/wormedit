#include "interaction_test_fixture.h"
#include <wormedit/core/interaction_queries.h>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>
#include <string>
#include <utility>
#include <variant>

using namespace wormedit;
using namespace wormedit::interaction_test;

namespace {
constexpr measure_id_t inserted{96};

// Two measures; the second was inserted, so its ID no longer matches the measure rail.
auto inserted_measure_history() -> document_history_t {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.measures.resize(1);
    chart.measures.push_back({.id = inserted,
                              .notes = {{.id = object_id_t{101}, .position = {inserted, 240}, .lane = lane_id_t{1}}}});
    chart.bpms = {{.id = object_id_t{201}, .position = {measure_id_t{1}, 0}, .beats_per_minute = {180, 1}},
                  {.id = object_id_t{202}, .position = {inserted, 480}, .beats_per_minute = {240, 1}}};
    REQUIRE(validate_document(song).empty());
    return document_history_t::from(std::move(song));
}

auto tooltip_at(std::uint64_t row, editor_selection_scope_t scope) -> std::string {
    auto history = inserted_measure_history();
    constexpr std::array snaps{std::uint64_t{4}};
    const auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1},
                                               {measure_id_t{1}, 0}, snaps, 4, 384.0);
    REQUIRE(setup);
    const auto& chart = history.document.charts.front();
    const auto built = build_editor_hit_test_index(chart, 1);
    const auto y = editor_position_y_pixels(chart, *setup.view, {inserted, row});
    REQUIRE(y);
    const auto hover = hover_editor_object(chart, std::get<editor_hit_test_index_t>(built), *setup.view,
                                           {.x_pixels = 150.0, .y_pixels = *y,
                                            .field_left_pixels = 100.0, .field_width_pixels = 200.0,
                                            .hit_radius_pixels = 0.0, .scope = scope});
    REQUIRE(hover);
    return hover->tooltip;
}
} // namespace

TEST_CASE("hover tooltips number measures by their place in the chart, not by ID",
          "[unit][core][interaction][hover]") {
    CHECK(tooltip_at(240, {.notes = true}) == "Tap · lane 1 · row 2:240/960");
    CHECK(tooltip_at(480, {.notes = false, .timing = true}) == "BPM 240 · row 2:480/960");
}
