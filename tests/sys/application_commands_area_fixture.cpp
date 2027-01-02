#include "application_commands_area_fixture.h"
#include "application_commands_area_request.h"
#include "compose_area_dispatch_fixture.h"
#include "ui/frontend/compose_window.h"

#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/core/notifications.h>
#include <wormedit/core/workspace.h>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <utility>

namespace wormedit::application_commands_test {

void check_command(bool condition) { CHECK(condition); }
void require_command(bool condition) { REQUIRE(condition); }

AreaFixture::AreaFixture()
    : action_storage_{std::make_unique<area_request_t>()}, action{*action_storage_} {
    chart_document_t chart{
        .id = chart_id_t{7},
        .divisions_per_standard_measure = 960,
        .measures = {{.id = measure_id_t{1}}, {.id = measure_id_t{2}}},
        .lane_layouts = {{.id = object_id_t{100},
                          .position = {measure_id_t{1}, 0},
                          .layout = {.profile_id = "area-test",
                                     .lanes = {{.id = lane_id_t{1}, .name = "Key"}}}}},
        .bpms = {{.id = object_id_t{101},
                  .position = {measure_id_t{1}, 0},
                  .beats_per_minute = {120, 1}},
                 {.id = object_id_t{102},
                  .position = {measure_id_t{1}, 480},
                  .beats_per_minute = {150, 1}}}};
    chart.measures.front().notes = {
        {.id = object_id_t{1}, .position = {measure_id_t{1}, 121}, .lane = lane_id_t{1}},
        {.id = object_id_t{2}, .position = {measure_id_t{1}, 480}, .lane = lane_id_t{1}},
        {.id = object_id_t{3}, .position = {measure_id_t{1}, 720}, .lane = lane_id_t{1}}};
    history = document_history_t::from({.id = song_id_t{1}, .revision = 9, .charts = {chart}});
    constexpr std::array snaps{std::uint64_t{4}, std::uint64_t{8}};
    auto setup = editor_interaction_state_t::from(history, chart_id_t{7}, lane_id_t{1},
                                         {measure_id_t{1}, 0}, snaps, 4);
    REQUIRE(setup);
    state = *setup.state;
    state.retained_selection_range =
        position_span_t{{measure_id_t{1}, 121}, {measure_id_t{1}, 480}};
    state.retained_canvas_selection_range = canvas_row_span_t{121, 480};
    state.set_selected_notes({object_id_t{1}});
    state.set_selected_objects({{editor_selection_object_kind_t::note, object_id_t{1}}});
    action.stamp = {.chart_id = state.chart,
                    .project_id = history.document.id,
                    .document_revision = history.document.revision};
    action.compose.area.begin_row = 121;
    action.compose.area.end_row = 620;
}

AreaFixture::~AreaFixture() = default;

auto AreaFixture::dispatch() -> std::string {
    const ui::sound_import_request_t sound_import{};
    const ui::sound_properties_request_t sound_properties{};
    const ui::compose_window_t window{action.compose, action.stamp, sound_import, sound_properties};
    const auto result = sys::dispatch_compose_area_action(window, history, state);
    REQUIRE(result);
    return *result;
}

} // namespace wormedit::application_commands_test
