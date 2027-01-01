#include "compose_event_fixture.h"
#include "nuklear_event_harness.h"
#include "nuklear_event_steps.h"
#include "sys/app/application_command_state.h"
#include "sys/compose/input/compose_input.h"
#include "sys/compose/views/compose_view.h"
#include "sys/project/workspace_view.h"
#include "ui/nuklear/app/frontend_compose_input.h"
#include "ui/nuklear/compose/compose_canvas.h"
#include "ui/nuklear/compose/compose_export_cuts.h"
#include <wormedit/core/command.h>
#include <wormedit/core/lane_profiles.h>
#include <wormedit/formats/native_project.h>
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <array>
#include <cstdio>
#include <source_location>
#include <stdexcept>
#include <string>
#include <utility>

namespace wormedit::test {
using namespace wormedit::sys;

struct t422_fixture_t::frontend_t {
    compose_scene_cache_t cache;
    application_command_state_t application;
    frontend_workspace_view_t flattened;
    viewport_input_controller_t viewport;
    editor_navigation_input_controller_t navigation;
    nuklear_event_harness_t harness{1800, 1400};
};

t422_fixture_t::~t422_fixture_t() = default;

t422_fixture_t::t422_fixture_t(song_document_t song)
    : frontend_(std::make_unique<frontend_t>()), history(document_history_t::from(std::move(song))),
      binding(workspace_controller_t::from(history)), cache(frontend_->cache), application(frontend_->application),
      flattened(frontend_->flattened), harness(frontend_->harness) {
    expect_t422(harness.ready());
    expect_t422(binding.value.has_value());
    binding.value->active_tab = workspace_tab_t::compose;
    binding.value->selected_chart = chart_id_t{1};
    project();
    if (interaction) {
        interaction->set_selected_notes({object_id_t{103}, object_id_t{101}, object_id_t{102}});
        interaction->set_selected_objects({
            {editor_selection_object_kind_t::note, object_id_t{103}},
            {editor_selection_object_kind_t::note, object_id_t{101}},
            {editor_selection_object_kind_t::note, object_id_t{102}}});
    }
    project();
    (void)harness.frame();
}

void t422_fixture_t::project(const timing_lane_pseudonote_outcome_t* stage) {
    flattened = {};
    flattened.view.compose.visible = true;
    populate_compose_view(flattened, history, *binding.value, cache, 1800, 1400,
                          interaction, application, stage);
    CAPTURE(flattened.projection_feedback.size(), cache.frame.projection_error,
            history.document.revision, interaction.has_value());
    for (const auto& feedback : flattened.projection_feedback)
        UNSCOPED_INFO(feedback.message);
    expect_t422(interaction.has_value());
    expect_t422(flattened.view.compose.scene_available);
    harness.view().active_tab = wormedit::workspace_tab_t::compose;
    harness.view().project_loaded = true;
    harness.view().project_id.value = history.document.id.value;
    harness.view().selected_chart_id = chart_id_t{1};
    harness.view().document_revision = history.document.revision;
    harness.view().compose = flattened.view.compose;
    harness.view().compose.visible = true;
}

auto t422_fixture_t::dispatch(const workspace_action_snapshot_t& snapshot) -> std::string {
    auto action = snapshot.get();
    return dispatch_action(ui::compose_input_window_of(action));
}

auto t422_fixture_t::dispatch_action(ui::compose_input_window_t action) -> std::string {
    const compose_input_inputs_t environment{
        .document = {.history = history, .workspace = *binding.value, .notifications = sink,
                     .auditions = &application.project.auditions},
        .commands = application, .controls = {cache, frontend_->viewport, frontend_->navigation}};
    return dispatch_compose_input_action(action, environment, *interaction, 0.0);
}

void expect_t422(bool condition, std::source_location source) {
    INFO("T422 expectation at " << source.line());
    REQUIRE(condition);
}

auto t422_song(bool occupied_target, bool target_missing_in_second_measure)
    -> song_document_t {
    const auto profile = make_osu_mania_profile(4);
    if (!profile)
        throw std::runtime_error("osu-mania-4k profile unavailable");
    song_document_t song;
    song.id = song_id_t{1};
    song.revision = 1;
    song.audio_assets = {{.id = asset_id_t{1}, .source_path = "t422-sample.wav"}};
    song.resources = {{.id = resource_id_t{1},
                       .name = "T422 sample",
                       .asset = asset_id_t{1},
                       .roles = {resource_role_t::sample}}};
    chart_document_t chart;
    chart.id = chart_id_t{1};
    chart.divisions_per_standard_measure = 960;
    chart.measures = {{.id = measure_id_t{1}, .definition = {{1, 1}, meter_t{4, 4}}},
                      {.id = measure_id_t{2}, .definition = {{1, 1}, meter_t{4, 4}}}};
    chart.lane_layouts = {
        {.id = object_id_t{1}, .position = {measure_id_t{1}, 0}, .layout = profile->layout}};
    if (target_missing_in_second_measure) {
        auto second_layout = profile->layout;
        second_layout.profile_id += "-without-lane-2";
        std::erase_if(second_layout.lanes,
                      [](const auto& lane) { return lane.id == lane_id_t{2}; });
        chart.lane_layouts.push_back({.id = object_id_t{4},
                                      .position = {measure_id_t{2}, 0},
                                      .layout = std::move(second_layout)});
    }
    chart.input_profile = profile->input;
    chart.semantic_layers = {{.id = layer_id_t{7}, .name = "T422 layer"}};
    chart.bpms = {
        {.id = object_id_t{2}, .position = {measure_id_t{1}, 0}, .beats_per_minute = {120, 1}}};
    chart.measures[0].notes = {{.id = object_id_t{102},
                                .position = {measure_id_t{1}, 360},
                                .lane = lane_id_t{1},
                                .kind = note_kind_t::hold,
                                .end = local_position_t{measure_id_t{1}, 600},
                                .sound = resource_id_t{1},
                                .semantic_layers = {layer_id_t{7}}},
                               {.id = object_id_t{101},
                                .position = {measure_id_t{1}, 120},
                                .lane = lane_id_t{1},
                                .sound = resource_id_t{1},
                                .semantic_layers = {layer_id_t{7}}}};
    chart.measures[1].notes = {{.id = object_id_t{103},
                                .position = {measure_id_t{2}, 120},
                                .lane = lane_id_t{1},
                                .sound = resource_id_t{1},
                                .semantic_layers = {layer_id_t{7}}}};
    if (occupied_target)
        chart.measures[0].notes.push_back(
            {.id = object_id_t{104}, .position = {measure_id_t{1}, 600}, .lane = lane_id_t{2}});
    song.charts.push_back(std::move(chart));
    return song;
}

auto t422_note(document_history_t& history, std::uint64_t id) -> note_t* {
    for (auto& measure : history.document.charts.front().measures)
        for (auto& note : measure.notes)
            if (note.id == object_id_t{id})
                return &note;
    return nullptr;
}

auto t422_lane_press(t422_fixture_t& fixture, SDL_Keymod modifiers) -> std::string {
    const auto press = key_event(SDL_EVENT_KEY_DOWN, SDLK_2, SDL_SCANCODE_2);
    const auto down = fixture.harness.frame(std::span{&press, 1}, modifiers);
    CAPTURE(down.get().input.compose_inputs.size(), fixture.harness.view().compose.visible,
            fixture.harness.view().compose.scene_available,
            fixture.harness.view().compose.lane_key_bindings.size(),
            fixture.harness.view().compose.selected_note_count,
            fixture.harness.view().active_tab, down.get().input.shortcuts.window_focused,
            down.get().input.shortcuts.text_entry_active, down.get().input.shortcuts.ime_composition_active);
    expect_t422(down.get().input.compose_inputs.size() == 1);
    expect_t422(down.get().input.compose_inputs[0].kind == WORM_UI_COMPOSE_INPUT_LANE_KEY_PRESS);
    expect_t422(down.get().input.compose_inputs[0].lane_id.value == 2);
    expect_t422(down.get().input.compose_inputs[0].successive == ((modifiers & SDL_KMOD_SHIFT) != 0));
    auto status = fixture.dispatch(down);
    fixture.project();
    const auto release = key_event(SDL_EVENT_KEY_UP, SDLK_2, SDL_SCANCODE_2);
    const auto up = fixture.harness.frame(std::span{&release, 1}, modifiers);
    (void)fixture.dispatch(up);
    fixture.project();
    return status;
}

auto t422_native_bytes(const song_document_t& song) -> std::string {
    const auto encoded = write_native_project(song);
    if (!encoded.value)
        throw std::runtime_error("T422 native snapshot serialization failed");
    return *encoded.value;
}

auto t422_note_screen_center(t422_fixture_t& fixture, std::uint64_t note_id)
    -> std::optional<std::pair<float, float>> {
    (void)fixture.harness.frame();
    const auto viewport = compose_canvas_viewport_for_testing();
    if (!viewport)
        return std::nullopt;
    const auto& view = fixture.harness.view().compose;
    for (std::size_t index = 0; index < view.note_endpoints.size(); ++index) {
        const auto& note = view.note_endpoints[index];
        if (note.note_id.value != note_id || note.tail)
            continue;
        const auto x = (note.bounds.left + note.bounds.right) * 0.5;
        const auto y = (note.bounds.top + note.bounds.bottom) * 0.5;
        return std::pair{
            viewport->x + static_cast<float>(x * viewport->width / view.viewport_width_pixels),
            viewport->y + static_cast<float>(y * viewport->height / view.viewport_height_pixels)};
    }
    return std::nullopt;
}

auto t424_song() -> wormedit::song_document_t {
    auto song = t422_song();
    song.charts.front().source_family = wormedit::format_family_t::bms;
    return song;
}

auto placement_point(t422_fixture_t& f, std::uint64_t row, std::uint64_t lane)
    -> std::pair<float, float> {
    (void)f.harness.frame();
    const auto viewport = compose_canvas_viewport_for_testing();
    expect_t422(viewport.has_value());
    const auto& view = f.harness.view().compose;
    const auto lanes = std::span{view.lanes};
    const auto found = std::ranges::find(lanes, wormedit::lane_id_t{lane}, &wormedit::ui::compose_lane_view_t::lane_id);
    expect_t422(found != lanes.end());
    const auto x = (found->bounds.left + found->bounds.right) / 2;
    const auto y = row * f.interaction->pixels_per_standard_measure / 960.0 -
                   f.interaction->viewport_scroll_pixels;
    return {viewport->x + static_cast<float>(x * viewport->width / view.viewport_width_pixels),
            viewport->y + static_cast<float>((view.downscroll ? view.viewport_height_pixels - y : y) * viewport->height / view.viewport_height_pixels)};
}

void placement_press(t422_fixture_t& f, std::pair<float, float> point) {
    const std::array events{mouse_motion(point.first, point.second),
        mouse_button(true, point.first, point.second)};
    (void)f.dispatch(f.harness.frame(events));
}

void placement_release(t422_fixture_t& f, std::pair<float, float> point) {
    const std::array events{mouse_motion(point.first, point.second),
        mouse_button(false, point.first, point.second)};
    (void)f.dispatch(f.harness.frame(events));
}

auto timing_pointer(t422_fixture_t& f, wormedit::timing_lane_kind_t lane, std::uint64_t row,
                    double lane_fraction) -> std::pair<float, float> {
    (void)f.harness.frame();
    const auto viewport = compose_canvas_viewport_for_testing();
    expect_t422(viewport.has_value());
    const auto& view = f.harness.view().compose;
    const auto extent = compose_timing_lane_inner_extent(view, lane);
    expect_t422(extent.has_value());
    const auto x = extent->first + (extent->second - extent->first) * lane_fraction;
    const auto y = row * f.interaction->pixels_per_standard_measure / 960.0 -
                   f.interaction->viewport_scroll_pixels;
    return {viewport->x + static_cast<float>(x * viewport->width / view.viewport_width_pixels),
            viewport->y + static_cast<float>((view.downscroll ? view.viewport_height_pixels - y : y) *
                                             viewport->height / view.viewport_height_pixels)};
}

auto make_timing_placement_song(bool cuts) -> song_document_t {
    auto song = t422_song();
    for (std::uint64_t id = 3; id <= 12; ++id)
        song.charts.front().measures.push_back({.id = measure_id_t{id}});
    if (cuts)
        song.export_cuts = {{.id = object_id_t{9001}, .label = "Intro",
            .begin_milliseconds = 0, .end_milliseconds = 16000},
            {.id = object_id_t{9002}, .label = "Inside viewport",
                .begin_milliseconds = 18000, .end_milliseconds = 19000}};
    return song;
}

} // namespace wormedit::test
