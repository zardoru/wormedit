#include "../support/stale_action_assertions.h"
#include "interaction_test_fixture.h"
#include <wormedit/core/interaction_cursor_pose.h>
#include <wormedit/core/interaction_queries.h>
#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/formats/native_project.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <utility>

using namespace wormedit;
using namespace wormedit::interaction_test;

TEST_CASE("area selection normalizes all drag directions and applies replace, add, and toggle",
          "[unit][core][interaction][selection][area]") {
    auto make_selection_history = [] {
        auto song = make_song();
        song.charts.front().measures.front().notes = {
            {.id = object_id_t{101}, .position = {measure_id_t{1}, 240}, .lane = lane_id_t{1}},
            {.id = object_id_t{102},
             .position = {measure_id_t{1}, 480},
             .lane = lane_id_t{2},
             .kind = note_kind_t::hold,
             .end = local_position_t{measure_id_t{1}, 720}},
        };
        REQUIRE(validate_document(song).empty());
        return document_history_t::from(std::move(song));
    };
    constexpr std::array snaps{std::uint64_t{4}};
    const std::array drag_corners{
        std::array{110.0, 45.0, 290.0, 100.0},
        std::array{290.0, 45.0, 110.0, 100.0},
        std::array{110.0, 100.0, 290.0, 45.0},
        std::array{290.0, 100.0, 110.0, 45.0},
    };
    for (const auto& drag : drag_corners) {
        auto history = make_selection_history();
        auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1},
                                             {measure_id_t{1}, 0}, snaps, 4, 192.0);
        REQUIRE(setup);
        auto state = std::move(*setup.state);
        const auto begun = dispatch_editor_action(
            history, state,
            begin_editor_area_selection_action_t{drag[0], drag[1], 100.0, 200.0,
                                                 editor_area_selection_mode_t::replace, true});
        REQUIRE(begun);
        REQUIRE(static_cast<bool>(begun.view->gesture<wormedit::editor_area_selection_preview_t>()));
        CHECK(state.selected_note_ids().empty());
        const auto committed =
            dispatch_editor_action(history, state,
                                   update_editor_area_selection_action_t{
                                       .x_pixels = drag[2],
                                       .y_pixels = drag[3],
                                       .pointer_captured = true,
                                       .operation = wormedit::proposal_operation_t::apply});
        REQUIRE(committed);
        CHECK(committed.view->selected_notes ==
              std::vector<object_id_t>{object_id_t{101}, object_id_t{102}});
        CHECK(committed.view->retained_selection_range ==
              position_span_t{{measure_id_t{1}, 240}, {measure_id_t{1}, 480}});
        CHECK_FALSE(static_cast<bool>(committed.view->gesture<wormedit::editor_area_selection_preview_t>()));
        CHECK_FALSE(committed.document_changed);
        CHECK(history.document.revision == 1);
    }

    auto history = make_selection_history();
    auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1}, {measure_id_t{1}, 0},
                                         snaps, 4, 192.0);
    REQUIRE(setup);
    auto state = std::move(*setup.state);
    REQUIRE(
        dispatch_editor_action(history, state, select_editor_notes_action_t{{object_id_t{102}}}));
    const auto select_first = [&](editor_area_selection_mode_t mode) {
        REQUIRE(dispatch_editor_action(
            history, state,
            begin_editor_area_selection_action_t{110.0, 46.0, 100.0, 200.0, mode, true}));
        return dispatch_editor_action(history, state,
                                      update_editor_area_selection_action_t{
                                          .x_pixels = 190.0,
                                          .y_pixels = 50.0,
                                          .pointer_captured = true,
                                          .operation = wormedit::proposal_operation_t::apply});
    };
    const auto added = select_first(editor_area_selection_mode_t::add);
    REQUIRE(added);
    CHECK(state.selected_note_ids() == std::vector<object_id_t>{object_id_t{102}, object_id_t{101}});
    const auto toggled = select_first(editor_area_selection_mode_t::toggle);
    REQUIRE(toggled);
    CHECK(state.selected_note_ids() == std::vector<object_id_t>{object_id_t{102}});
    const auto replaced = select_first(editor_area_selection_mode_t::replace);
    REQUIRE(replaced);
    CHECK(state.selected_note_ids() == std::vector<object_id_t>{object_id_t{101}});
    REQUIRE(dispatch_editor_action(
        history, state,
        begin_editor_area_selection_action_t{110.0, 70.0, 100.0, 200.0,
                                             editor_area_selection_mode_t::replace, true}));
    const auto cleared = dispatch_editor_action(
        history, state,
        update_editor_area_selection_action_t{.x_pixels = 190.0,
                                              .y_pixels = 75.0,
                                              .pointer_captured = true,
                                              .operation = wormedit::proposal_operation_t::apply});
    REQUIRE(cleared);
    CHECK(state.selected_note_ids().empty());
}

namespace {
auto solo_selection_song() -> song_document_t {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.semantic_layers = {{.id = layer_id_t{1}, .name = "Solo"},
                             {.id = layer_id_t{2}, .name = "Other"}};
    chart.measures.front().notes = {
        {.id = object_id_t{101}, .position = {measure_id_t{1}, 240}, .lane = lane_id_t{1},
         .semantic_layers = {layer_id_t{1}, layer_id_t{2}}},
        {.id = object_id_t{102}, .position = {measure_id_t{1}, 480}, .lane = lane_id_t{2},
         .kind = note_kind_t::hold, .end = local_position_t{measure_id_t{1}, 720},
         .semantic_layers = {layer_id_t{2}}},
        {.id = object_id_t{103}, .position = {measure_id_t{1}, 240}, .lane = lane_id_t{2}},
    };
    REQUIRE(validate_document(song).empty());
    return song;
}
auto solo_selection_state(const document_history_t& history) -> editor_interaction_state_t {
    constexpr std::array snaps{std::uint64_t{4}};
    auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1},
        {measure_id_t{1}, 0}, snaps, 4, 192.0);
    REQUIRE(setup);
    setup.state->solo_semantic_layer = layer_id_t{1};
    return std::move(*setup.state);
}
}

TEST_CASE("solo area selection filters candidates before replace add and toggle",
          "[unit][core][interaction][selection][solo]") {
    auto history = document_history_t::from(solo_selection_song());
    auto state = solo_selection_state(history);
    const auto mode = GENERATE(editor_area_selection_mode_t::replace,
        editor_area_selection_mode_t::add, editor_area_selection_mode_t::toggle);
    // Add/toggle keep prior selection from another layer; solo constrains new hits.
    state.set_selected_notes({object_id_t{102}});
    if (mode == editor_area_selection_mode_t::toggle)
        state.add_selected_object({editor_selection_object_kind_t::note, object_id_t{101}});
    REQUIRE(dispatch_editor_action(history, state, begin_editor_area_selection_action_t{
        110.0, 40.0, 100.0, 200.0, mode, true}));
    const auto committed = dispatch_editor_action(history, state,
        update_editor_area_selection_action_t{.x_pixels = 290.0, .y_pixels = 150.0,
            .pointer_captured = true, .operation = proposal_operation_t::apply});
    REQUIRE(committed);
    const auto expected = mode == editor_area_selection_mode_t::replace
        ? std::vector<object_id_t>{object_id_t{101}}
        : mode == editor_area_selection_mode_t::add
            ? std::vector<object_id_t>{object_id_t{102}, object_id_t{101}}
            : std::vector<object_id_t>{object_id_t{102}};
    CHECK(state.selected_note_ids() == expected);
}

TEST_CASE("solo hit testing excludes unlayered heads and other-layer hold heads tails and bodies",
          "[unit][core][interaction][selection][solo]") {
    auto history = document_history_t::from(solo_selection_song());
    auto state = solo_selection_state(history);
    auto view = std::get<editor_interaction_view_model_t>(inspect_editor_interaction(history, state));
    const auto& chart = history.document.charts.front();
    const auto index = std::get<editor_hit_test_index_t>(build_editor_hit_test_index(chart, 1));
    const auto [row, expected] = GENERATE(std::pair{240U, object_id_t{103}},
        std::pair{480U, object_id_t{102}}, std::pair{600U, object_id_t{102}},
        std::pair{720U, object_id_t{102}});
    const auto y = editor_position_y_pixels(chart, view, {measure_id_t{1}, row});
    REQUIRE(y);
    const editor_hit_test_request_t request{.x_pixels = 250.0, .y_pixels = *y,
        .field_left_pixels = 100.0, .field_width_pixels = 200.0, .note_hit_radius_pixels = 0.0};
    const auto hidden = hit_test_editor(chart, index, view, request);
    REQUIRE(hidden);
    CHECK_FALSE(hidden->note);
    view.solo_semantic_layer.reset();
    const auto normal = hit_test_editor(chart, index, view, request);
    REQUIRE(normal);
    CHECK(normal->note == expected);
}

TEST_CASE("solo row selection keeps timing objects",
          "[unit][core][interaction][selection][solo]") {
    auto song = solo_selection_song();
    song.charts.front().bpms.push_back({.id = object_id_t{104},
        .position = {measure_id_t{1}, 240}, .beats_per_minute = {120, 1}});
    auto history = document_history_t::from(std::move(song));
    auto state = solo_selection_state(history);
    const auto& chart = history.document.charts.front();
    const auto index = std::get<editor_hit_test_index_t>(build_editor_hit_test_index(chart, 1));
    const auto objects = editor_objects_in_row_range(chart, index, 0, 959,
        {.notes = true, .timing = true}, state.solo_semantic_layer);
    REQUIRE(std::holds_alternative<std::vector<editor_selection_object_t>>(objects));
    CHECK(std::get<std::vector<editor_selection_object_t>>(objects) ==
        std::vector<editor_selection_object_t>{{editor_selection_object_kind_t::note, object_id_t{101}},
            {editor_selection_object_kind_t::bpm_event, object_id_t{104}}});
}

TEST_CASE("solo Space range excludes its ending row and nonmatching notes",
          "[unit][core][interaction][selection][solo]") {
    auto history = document_history_t::from(solo_selection_song());
    auto state = solo_selection_state(history);
    const auto end = GENERATE(240U, 720U);
    REQUIRE(dispatch_editor_action(history, state, space_range_selection_action_t{}));
    REQUIRE(dispatch_editor_action(history, state,
        jump_edit_cursor_action_t{{measure_id_t{1}, end}, history.document.revision}));
    REQUIRE(dispatch_editor_action(history, state, space_range_selection_action_t{}));
    const auto expected = end == 240U ? std::vector<object_id_t>{}
        : std::vector<object_id_t>{object_id_t{101}};
    CHECK(state.selected_note_ids() == expected);
}

TEST_CASE("solo scoped selection and inversion operate on matching notes",
          "[unit][core][interaction][selection][solo]") {
    auto history = document_history_t::from(solo_selection_song());
    auto state = solo_selection_state(history);
    REQUIRE(select_editor_scope(history, state, {}, false));
    CHECK(state.selected_note_ids() == std::vector<object_id_t>{object_id_t{101}});
    REQUIRE(select_editor_scope(history, state, {}, true));
    CHECK(state.selected_note_ids().empty());
}

TEST_CASE("solo selection after cursor and disabling solo use their expected note sets",
          "[unit][core][interaction][selection][solo]") {
    auto history = document_history_t::from(solo_selection_song());
    auto state = solo_selection_state(history);
    REQUIRE(select_editor_scope(history, state, {}, false, local_position_t{measure_id_t{1}, 480}));
    CHECK(state.selected_note_ids().empty());
    state.solo_semantic_layer.reset();
    REQUIRE(select_editor_scope(history, state, {}, false));
    CHECK(state.selected_note_ids() == std::vector<object_id_t>{object_id_t{101}, object_id_t{102}, object_id_t{103}});
}

TEST_CASE("Space range selection excludes its ending row across measures and drag directions",
          "[unit][core][interaction][selection][space]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.lane_layouts.front().layout.lanes.push_back(
        {.id = lane_id_t{3}, .name = "Key 2", .display_order = 2});
    chart.measures.front().notes = {
        {.id = object_id_t{101}, .position = {measure_id_t{1}, 240}, .lane = lane_id_t{1}},
        {.id = object_id_t{102},
         .position = {measure_id_t{1}, 480},
         .lane = lane_id_t{1},
         .kind = note_kind_t::hold,
         .end = local_position_t{measure_id_t{2}, 240}},
        {.id = object_id_t{103},
         .position = {measure_id_t{1}, 720},
         .lane = lane_id_t{2},
         .kind = note_kind_t::hold,
         .end = local_position_t{measure_id_t{2}, 0}},
        {.id = object_id_t{105},
         .position = {measure_id_t{1}, 120},
         .lane = lane_id_t{3},
         .kind = note_kind_t::hold,
         .end = local_position_t{measure_id_t{2}, 400}},
    };
    chart.measures.back().notes = {
        {.id = object_id_t{104}, .position = {measure_id_t{2}, 240}, .lane = lane_id_t{2}},
    };
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    constexpr std::array snaps{std::uint64_t{4}};
    auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1},
                                         {measure_id_t{1}, 480}, snaps, 4, 300.0);
    REQUIRE(setup);
    auto state = std::move(*setup.state);
    REQUIRE(
        dispatch_editor_action(history, state, select_editor_notes_action_t{{object_id_t{101}}}));

    const auto armed = dispatch_editor_action(
        history, state, space_range_selection_action_t{editor_area_selection_mode_t::replace});
    REQUIRE(armed);
    REQUIRE(static_cast<bool>(armed.view->gesture<wormedit::space_range_selection_preview_t>()));
    CHECK(armed.view->gesture<wormedit::space_range_selection_preview_t>()->anchor ==
          local_position_t{measure_id_t{1}, 480});
    CHECK(*armed.view->gesture<wormedit::space_range_selection_preview_t>()->notes ==
          std::vector<object_id_t>{});
    CHECK(state.selected_note_ids() == std::vector<object_id_t>{object_id_t{101}});
    CHECK(history.document.revision == 1);

    const auto extended = dispatch_editor_action(
        history, state, move_edit_cursor_action_t{interaction_direction_t::forward});
    REQUIRE(extended);
    REQUIRE(static_cast<bool>(extended.view->gesture<wormedit::space_range_selection_preview_t>()));
    CHECK(extended.view->cursor == local_position_t{measure_id_t{1}, 720});
    CHECK(extended.view->gesture<wormedit::space_range_selection_preview_t>()->first_row == 480);
    CHECK(extended.view->gesture<wormedit::space_range_selection_preview_t>()->last_row == 720);
    CHECK(*extended.view->gesture<wormedit::space_range_selection_preview_t>()->notes ==
          std::vector<object_id_t>{object_id_t{102}, object_id_t{105}});
    CHECK(state.selected_note_ids() == std::vector<object_id_t>{object_id_t{101}});

    const auto committed = dispatch_editor_action(
        history, state, space_range_selection_action_t{editor_area_selection_mode_t::replace});
    REQUIRE(committed);
    CHECK(committed.view->selected_notes ==
          std::vector<object_id_t>{object_id_t{102}, object_id_t{105}});
    CHECK(committed.view->retained_selection_range ==
          position_span_t{{measure_id_t{1}, 480}, {measure_id_t{1}, 720}});
    CHECK_FALSE(static_cast<bool>(committed.view->gesture<wormedit::space_range_selection_preview_t>()));
    CHECK_FALSE(committed.document_changed);
    CHECK(history.document.revision == 1);

    // Move backward: hold bodies remain selected, but the tap at the end is excluded.
    REQUIRE(dispatch_editor_action(history, state,
                                   move_edit_cursor_action_t{interaction_direction_t::forward}));
    REQUIRE(dispatch_editor_action(history, state,
                                   move_edit_cursor_action_t{interaction_direction_t::forward}));
    CHECK(state.cursor == local_position_t{measure_id_t{2}, 240});
    const auto reverse_armed = dispatch_editor_action(
        history, state, space_range_selection_action_t{editor_area_selection_mode_t::replace});
    REQUIRE(reverse_armed);
    CHECK(*reverse_armed.view->gesture<wormedit::space_range_selection_preview_t>()->notes ==
          std::vector<object_id_t>{});
    const auto reversed = dispatch_editor_action(
        history, state, move_edit_cursor_action_t{interaction_direction_t::backward});
    REQUIRE(reversed);
    CHECK(reversed.view->cursor == local_position_t{measure_id_t{2}, 0});
    CHECK(reversed.view->gesture<wormedit::space_range_selection_preview_t>()->first_row == 960);
    CHECK(reversed.view->gesture<wormedit::space_range_selection_preview_t>()->last_row == 1200);
    CHECK(*reversed.view->gesture<wormedit::space_range_selection_preview_t>()->notes ==
          std::vector<object_id_t>{object_id_t{102}, object_id_t{103}, object_id_t{105}});
    const auto reverse_committed = dispatch_editor_action(
        history, state, space_range_selection_action_t{editor_area_selection_mode_t::replace});
    REQUIRE(reverse_committed);
    CHECK(state.selected_note_ids() == std::vector<object_id_t>{object_id_t{102}, object_id_t{103}, object_id_t{105}});
    CHECK(state.retained_selection_range ==
          position_span_t{{measure_id_t{2}, 0}, {measure_id_t{2}, 240}});
}

TEST_CASE("area and Space selection address scoped BGM, timing, and BGA objects by typed identity",
          "[unit][core][interaction][selection][tracks]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.bgm_source_lanes.push_back({.id = object_id_t{301}, .name = "BGM"});
    chart.measures.front().bgm_events.push_back({.id = object_id_t{201},
                                                 .position = {measure_id_t{1}, 240},
                                                 .source_lane = object_id_t{301}});
    chart.bpms.push_back({.id = object_id_t{202},
                          .position = {measure_id_t{1}, 240},
                          .beats_per_minute = signed_rational_t{120, 1}});
    chart.pauses.push_back({.id = object_id_t{203},
                            .position = {measure_id_t{1}, 240},
                            .kind = pause_kind_t::stop,
                            .duration = signed_rational_t{1, 2}});
    chart.pauses.push_back({.id = object_id_t{212},
                            .position = {measure_id_t{1}, 241},
                            .kind = pause_kind_t::delay,
                            .duration = signed_rational_t{1, 4}});
    chart.warps.push_back(
        {.id = object_id_t{204}, .span = {{measure_id_t{1}, 480}, {measure_id_t{1}, 720}}});
    chart.scrolls.push_back({.id = object_id_t{205},
                             .position = {measure_id_t{1}, 240},
                             .multiplier = signed_rational_t{2, 1}});
    chart.speeds.push_back({.id = object_id_t{206},
                            .position = {measure_id_t{1}, 240},
                            .multiplier = signed_rational_t{3, 2}});
    chart.kiai.push_back({.id = object_id_t{207}, .position = {measure_id_t{1}, 240}});
    chart.timing_anchors.push_back({.id = object_id_t{208}, .position = {measure_id_t{1}, 240}});
    chart.bookmarks.push_back({.id = object_id_t{210},
                               .label = "Beat marker",
                               .anchor = marker_anchor_t::beat,
                               .position = local_position_t{measure_id_t{1}, 240}});
    chart.sections.push_back(
        {.id = object_id_t{211},
         .label = "Section",
         .anchor = marker_anchor_t::beat,
         .beat_span = position_span_t{{measure_id_t{1}, 240}, {measure_id_t{1}, 300}}});
    chart.bookmarks.push_back({.id = object_id_t{213},
                               .label = "Audio marker",
                               .anchor = marker_anchor_t::audio_time,
                               .audio_milliseconds = 1'200});
    chart.sections.push_back(
        {.id = object_id_t{214},
         .label = "Audio section",
         .anchor = marker_anchor_t::audio_time,
         .audio_millisecond_span = std::pair<std::int64_t, std::int64_t>{1'000, 2'000}});
    song.visual_assets.push_back({.id = asset_id_t{302},
                                  .kind = asset_kind_t::image,
                                  .source_path = "background.png",
                                  .width = 1,
                                  .height = 1});
    song.resources.push_back({.id = resource_id_t{303},
                              .name = "background",
                              .asset = asset_id_t{302},
                              .roles = {resource_role_t::bga}});
    chart.bga_events.push_back({.id = object_id_t{209},
                                .position = {measure_id_t{1}, 240},
                                .resource = resource_id_t{303}});
    REQUIRE(validate_document(song).empty());

    auto history = document_history_t::from(std::move(song));
    constexpr std::array snaps{std::uint64_t{4}};
    auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1},
                                         {measure_id_t{1}, 240}, snaps, 4, 300.0);
    REQUIRE(setup);
    auto state = std::move(*setup.state);
    const editor_selection_scope_t scope{.notes = false, .bgm = true, .timing = true, .bga = true};
    const auto indexed =
        build_editor_hit_test_index(history.document.charts.front(), history.document.revision);
    REQUIRE(std::holds_alternative<editor_hit_test_index_t>(indexed));
    const auto& chart_ref = history.document.charts.front();
    const auto row_query = editor_objects_in_row_range(
        chart_ref, std::get<editor_hit_test_index_t>(indexed), 240, 240, scope);
    REQUIRE(std::holds_alternative<std::vector<editor_selection_object_t>>(row_query));
    const auto& row_objects = std::get<std::vector<editor_selection_object_t>>(row_query);
    CHECK(row_objects.size() == 10);
    CHECK(std::ranges::find(row_objects,
                            editor_selection_object_t{editor_selection_object_kind_t::bgm_event,
                                                      object_id_t{201}}) != row_objects.end());
    CHECK(std::ranges::find(row_objects,
                            editor_selection_object_t{editor_selection_object_kind_t::bga_event,
                                                      object_id_t{209}}) != row_objects.end());
    CHECK(editor_selection_object_t{editor_selection_object_kind_t::note, object_id_t{55}} !=
          editor_selection_object_t{editor_selection_object_kind_t::bga_event, object_id_t{55}});

    const auto fractional_area = [&](double first_y, double last_y) {
        return editor_objects_in_area_selection(
            chart_ref, std::get<editor_hit_test_index_t>(indexed), *setup.view,
            editor_area_selection_request_t{.start_x_pixels = 120.0,
                                            .start_y_pixels = first_y,
                                            .end_x_pixels = 180.0,
                                            .end_y_pixels = last_y,
                                            .field_left_pixels = 100.0,
                                            .field_width_pixels = 200.0,
                                            .scope = scope});
    };
    const auto just_after_row_240 = fractional_area(48.05, 48.10); // rows 240.25–240.5
    REQUIRE(std::holds_alternative<std::vector<editor_selection_object_t>>(just_after_row_240));
    const auto& fractional_objects =
        std::get<std::vector<editor_selection_object_t>>(just_after_row_240);
    CHECK(std::ranges::none_of(fractional_objects, [](const auto& object) {
        return object.id == object_id_t{201} || object.id == object_id_t{202} ||
               object.id == object_id_t{203} || object.id == object_id_t{205} ||
               object.id == object_id_t{206} || object.id == object_id_t{207} ||
               object.id == object_id_t{208} || object.id == object_id_t{209} ||
               object.id == object_id_t{210};
    }));
    CHECK(std::ranges::any_of(fractional_objects, [](const auto& object) {
        return object.kind == editor_selection_object_kind_t::section &&
               object.id == object_id_t{211};
    }));
    const auto across_row_241 = fractional_area(48.19, 48.21); // rows 240.95–241.05
    REQUIRE(std::holds_alternative<std::vector<editor_selection_object_t>>(across_row_241));
    CHECK(std::ranges::any_of(
        std::get<std::vector<editor_selection_object_t>>(across_row_241), [](const auto& object) {
            return object.kind == editor_selection_object_kind_t::delay_event &&
                   object.id == object_id_t{212};
        }));
    CHECK(std::ranges::none_of(
        std::get<editor_hit_test_index_t>(indexed).available_objects, [](const auto& object) {
            return object.id == object_id_t{213} || object.id == object_id_t{214};
        }));

    const auto area_begin = dispatch_editor_action(
        history, state,
        begin_editor_area_selection_action_t{120.0, 47.0, 100.0, 200.0,
                                             editor_area_selection_mode_t::replace, true, scope});
    REQUIRE(area_begin);
    REQUIRE(static_cast<bool>(area_begin.view->gesture<wormedit::editor_area_selection_preview_t>()));
    REQUIRE(area_begin.view->gesture<wormedit::editor_area_selection_preview_t>()->objects != nullptr);
    const auto area_commit = dispatch_editor_action(
        history, state,
        update_editor_area_selection_action_t{.x_pixels = 180.0,
                                              .y_pixels = 49.0,
                                              .pointer_captured = true,
                                              .operation = wormedit::proposal_operation_t::apply});
    REQUIRE(area_commit);
    CHECK(state.selected_note_ids().empty());
    CHECK(state.selected_object_ids().size() == 11);
    CHECK_FALSE(static_cast<bool>(area_commit.view->gesture<wormedit::editor_area_selection_preview_t>()));

    const editor_selection_scope_t bgm_only{.notes = false, .bgm = true};
    REQUIRE(dispatch_editor_action(
        history, state,
        begin_editor_area_selection_action_t{
            120.0, 47.0, 100.0, 200.0, editor_area_selection_mode_t::toggle, true, bgm_only}));
    REQUIRE(dispatch_editor_action(
        history, state,
        update_editor_area_selection_action_t{.x_pixels = 180.0,
                                              .y_pixels = 49.0,
                                              .pointer_captured = true,
                                              .operation = wormedit::proposal_operation_t::apply}));
    CHECK(state.selected_object_ids().size() == 10);
    CHECK(std::ranges::none_of(state.selected_object_ids(), [](const auto& object) {
        return object.kind == editor_selection_object_kind_t::bgm_event;
    }));
    REQUIRE(dispatch_editor_action(
        history, state,
        begin_editor_area_selection_action_t{120.0, 47.0, 100.0, 200.0,
                                             editor_area_selection_mode_t::add, true, bgm_only}));
    REQUIRE(dispatch_editor_action(
        history, state,
        update_editor_area_selection_action_t{.x_pixels = 180.0,
                                              .y_pixels = 49.0,
                                              .pointer_captured = true,
                                              .operation = wormedit::proposal_operation_t::apply}));
    CHECK(state.selected_object_ids().size() == 11);

    const auto before_cancel = state.selected_object_ids();
    REQUIRE(dispatch_editor_action(
        history, state,
        begin_editor_area_selection_action_t{120.0, 120.0, 100.0, 200.0,
                                             editor_area_selection_mode_t::toggle, true, scope}));
    REQUIRE(dispatch_editor_action(history, state, cancel_editor_area_selection_action_t{}));
    CHECK(state.selected_object_ids() == before_cancel);

    REQUIRE(dispatch_editor_action(
        history, state,
        space_range_selection_action_t{editor_area_selection_mode_t::replace, scope}));
    const auto moved = dispatch_editor_action(
        history, state, move_edit_cursor_action_t{interaction_direction_t::forward});
    REQUIRE(moved);
    REQUIRE(static_cast<bool>(moved.view->gesture<wormedit::space_range_selection_preview_t>()));
    const auto preview = moved.view->gesture<wormedit::space_range_selection_preview_t>()->objects;
    REQUIRE(preview != nullptr);
    CHECK(std::ranges::none_of(*preview, [](const auto& object) {
        return object.kind == editor_selection_object_kind_t::warp_event &&
               object.id == object_id_t{204};
    }));
    const auto committed = dispatch_editor_action(
        history, state, space_range_selection_action_t{editor_area_selection_mode_t::replace});
    REQUIRE(committed);
    CHECK(std::ranges::any_of(state.selected_object_ids(), [](const auto& object) {
        return object.kind == editor_selection_object_kind_t::bgm_event &&
               object.id == object_id_t{201};
    }));
    CHECK_FALSE(static_cast<bool>(committed.view->gesture<wormedit::space_range_selection_preview_t>()));
}

TEST_CASE("typed object selection validates BGM events and synchronizes note selection",
          "[unit][core][interaction][selection][tracks]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.bgm_source_lanes.push_back({.id = object_id_t{301}, .name = "BGM"});
    chart.measures.front().bgm_events.push_back({.id = object_id_t{201},
                                                 .position = {measure_id_t{1}, 240},
                                                 .source_lane = object_id_t{301}});
    chart.measures.front().notes.push_back(
        {.id = object_id_t{101}, .position = {measure_id_t{1}, 480}, .lane = lane_id_t{1}});
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);

    const auto bgm_selected =
        dispatch_editor_action(history, state,
                               select_editor_objects_action_t{
                                   {{editor_selection_object_kind_t::bgm_event, object_id_t{201}}},
                                   editor_area_selection_mode_t::replace,
                                   true});
    REQUIRE(bgm_selected);
    REQUIRE(bgm_selected.audition.has_value());
    CHECK(std::get<editor_object_audition_request_t>(*bgm_selected.audition) ==
          editor_object_audition_request_t{
              history.document.revision,
              chart_id_t{1},
              {editor_selection_object_kind_t::bgm_event, object_id_t{201}}});
    CHECK(state.selected_object_ids() ==
          std::vector<editor_selection_object_t>{
              {editor_selection_object_kind_t::bgm_event, object_id_t{201}}});
    CHECK(state.selected_note_ids().empty());

    const auto note_selected = dispatch_editor_action(
        history, state,
        select_editor_objects_action_t{{{editor_selection_object_kind_t::note, object_id_t{101}}}});
    REQUIRE(note_selected);
    CHECK_FALSE(note_selected.audition.has_value());
    CHECK(state.selected_note_ids() == std::vector<object_id_t>{object_id_t{101}});

    const auto bgm_added =
        dispatch_editor_action(history, state,
                               select_editor_objects_action_t{
                                   {{editor_selection_object_kind_t::bgm_event, object_id_t{201}}},
                                   editor_area_selection_mode_t::add,
                                   true});
    REQUIRE(bgm_added);
    REQUIRE(bgm_added.audition.has_value());
    CHECK(state.selected_object_ids() ==
          std::vector<editor_selection_object_t>{
              {editor_selection_object_kind_t::note, object_id_t{101}},
              {editor_selection_object_kind_t::bgm_event, object_id_t{201}}});
    CHECK(state.selected_note_ids() == std::vector<object_id_t>{object_id_t{101}});

    const auto bgm_toggled =
        dispatch_editor_action(history, state,
                               select_editor_objects_action_t{
                                   {{editor_selection_object_kind_t::bgm_event, object_id_t{201}}},
                                   editor_area_selection_mode_t::toggle,
                                   true});
    REQUIRE(bgm_toggled);
    CHECK_FALSE(bgm_toggled.audition.has_value());
    CHECK(state.selected_object_ids() == std::vector<editor_selection_object_t>{
                                        {editor_selection_object_kind_t::note, object_id_t{101}}});
    CHECK(state.selected_note_ids() == std::vector<object_id_t>{object_id_t{101}});

    const auto unknown = dispatch_editor_action(
        history, state,
        select_editor_objects_action_t{
            {{editor_selection_object_kind_t::bgm_event, object_id_t{999}}}});
    CHECK_FALSE(unknown);
    CHECK_FALSE(unknown.audition.has_value());
    CHECK(has_code(unknown.diagnostics, diagnostic_code_t::invalid_id));
    CHECK(state.selected_note_ids() == std::vector<object_id_t>{object_id_t{101}});

    const auto multiple_audition =
        dispatch_editor_action(history, state,
                               select_editor_objects_action_t{
                                   {{editor_selection_object_kind_t::note, object_id_t{101}},
                                    {editor_selection_object_kind_t::bgm_event, object_id_t{201}}},
                                   editor_area_selection_mode_t::replace,
                                   true});
    CHECK_FALSE(multiple_audition);
    CHECK_FALSE(multiple_audition.audition.has_value());
    CHECK(has_code(multiple_audition.diagnostics, diagnostic_code_t::invalid_id));
    CHECK(state.selected_note_ids() == std::vector<object_id_t>{object_id_t{101}});
}

TEST_CASE("selection index handles a sparse 50k BGM track and rejects malformed row queries",
          "[unit][core][interaction][selection][tracks][stress]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.divisions_per_standard_measure = 100'000;
    chart.measures.front().bgm_events.reserve(50'000);
    for (std::uint64_t event = 0; event < 50'000; ++event) {
        chart.measures.front().bgm_events.push_back({.id = object_id_t{10'000 + event},
                                                     .position = {measure_id_t{1}, event * 2},
                                                     .source_lane = object_id_t{900}});
    }
    const auto built = build_editor_hit_test_index(chart, 1);
    REQUIRE(std::holds_alternative<editor_hit_test_index_t>(built));
    const auto& index = std::get<editor_hit_test_index_t>(built);
    const auto result = editor_objects_in_row_range(
        chart, index, 98'000, 98'000, editor_selection_scope_t{.notes = false, .bgm = true});
    REQUIRE(std::holds_alternative<std::vector<editor_selection_object_t>>(result));
    CHECK(std::get<std::vector<editor_selection_object_t>>(result) ==
          std::vector<editor_selection_object_t>{
              {editor_selection_object_kind_t::bgm_event, object_id_t{59'000}}});
    CHECK(std::holds_alternative<diagnostic_list_t>(editor_objects_in_row_range(
        chart, index, 200'001, 200'001, editor_selection_scope_t{.notes = false, .bgm = true})));

    auto malformed = make_song().charts.front();
    malformed.measures.front().bgm_events = {
        {.id = object_id_t{700}, .position = {measure_id_t{1}, 0}, .source_lane = object_id_t{900}},
        {.id = object_id_t{700},
         .position = {measure_id_t{1}, 240},
         .source_lane = object_id_t{900}},
    };
    const auto rejected = build_editor_hit_test_index(malformed, 1);
    REQUIRE(std::holds_alternative<diagnostic_list_t>(rejected));
    CHECK(has_code(std::get<diagnostic_list_t>(rejected), diagnostic_code_t::duplicate_id));
}

TEST_CASE("Space range selection supports add and toggle and cancels safely",
          "[unit][core][interaction][selection][space][cancel]") {
    auto song = make_song();
    song.charts.front().measures.front().notes = {
        {.id = object_id_t{101}, .position = {measure_id_t{1}, 240}, .lane = lane_id_t{1}},
        {.id = object_id_t{102}, .position = {measure_id_t{1}, 480}, .lane = lane_id_t{2}},
    };
    auto history = document_history_t::from(std::move(song));
    constexpr std::array snaps{std::uint64_t{4}, std::uint64_t{8}};
    auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1},
                                         {measure_id_t{1}, 240}, snaps, 4, 192.0);
    REQUIRE(setup);
    auto state = std::move(*setup.state);
    REQUIRE(
        dispatch_editor_action(history, state, select_editor_notes_action_t{{object_id_t{101}}}));

    REQUIRE(dispatch_editor_action(
        history, state, space_range_selection_action_t{editor_area_selection_mode_t::add}));
    CHECK(state.selected_note_ids() == std::vector<object_id_t>{object_id_t{101}});
    const auto finer_snap = dispatch_editor_action(
        history, state, cycle_edit_snap_action_t{interaction_direction_t::forward});
    REQUIRE(finer_snap);
    CHECK(finer_snap.view->active_snap_denominator == 8);
    CHECK(finer_snap.view->gesture<wormedit::space_range_selection_preview_t>()->anchor ==
          local_position_t{measure_id_t{1}, 240});
    CHECK(finer_snap.view->gesture<wormedit::space_range_selection_preview_t>()->first_row == 240);
    CHECK(finer_snap.view->gesture<wormedit::space_range_selection_preview_t>()->last_row == 240);
    const auto first_step = dispatch_editor_action(
        history, state, move_edit_cursor_action_t{interaction_direction_t::forward});
    REQUIRE(first_step);
    CHECK(first_step.view->cursor == local_position_t{measure_id_t{1}, 360});
    CHECK(*first_step.view->gesture<wormedit::space_range_selection_preview_t>()->notes ==
          std::vector<object_id_t>{object_id_t{101}});
    const auto second_step = dispatch_editor_action(
        history, state, move_edit_cursor_action_t{interaction_direction_t::forward});
    REQUIRE(second_step);
    CHECK(second_step.view->cursor == local_position_t{measure_id_t{1}, 480});
    CHECK(*second_step.view->gesture<wormedit::space_range_selection_preview_t>()->notes ==
          std::vector<object_id_t>{object_id_t{101}});
    const auto added = dispatch_editor_action(
        history, state, space_range_selection_action_t{editor_area_selection_mode_t::replace});
    REQUIRE(added);
    CHECK(state.selected_note_ids() == std::vector<object_id_t>{object_id_t{101}});

    REQUIRE(dispatch_editor_action(
        history, state, space_range_selection_action_t{editor_area_selection_mode_t::toggle}));
    REQUIRE(dispatch_editor_action(history, state,
                                   move_edit_cursor_action_t{interaction_direction_t::backward}));
    REQUIRE(dispatch_editor_action(history, state,
                                   move_edit_cursor_action_t{interaction_direction_t::backward}));
    const auto toggled = dispatch_editor_action(
        history, state, space_range_selection_action_t{editor_area_selection_mode_t::replace});
    REQUIRE(toggled);
    CHECK(state.selected_note_ids().empty());

    REQUIRE(
        dispatch_editor_action(history, state, select_editor_notes_action_t{{object_id_t{101}}}));
    REQUIRE(dispatch_editor_action(
        history, state, space_range_selection_action_t{editor_area_selection_mode_t::replace}));
    const auto cancelled = dispatch_editor_action(
        history, state, cancel_editor_gesture_action_t{editor_gesture_cancel_reason_t::focus_lost});
    REQUIRE(cancelled);
    CHECK_FALSE(static_cast<bool>(state.gesture<wormedit::pending_space_range_selection_t>()));
    CHECK(state.selected_note_ids() == std::vector<object_id_t>{object_id_t{101}});

    REQUIRE(dispatch_editor_action(
        history, state, space_range_selection_action_t{editor_area_selection_mode_t::replace}));
    auto external_edit = history.document;
    external_edit.charts.front().lane_layouts.front().layout.display_name = "Changed layout";
    REQUIRE(commit_document_command(history, std::move(external_edit), "Change lane layout"));
    const auto stale = dispatch_editor_action(
        history, state, space_range_selection_action_t{editor_area_selection_mode_t::replace});
    CHECK_FALSE(stale);
    CHECK(has_code(stale.diagnostics, diagnostic_code_t::invalid_hold));
    test::check_stale_action_message(stale.diagnostics, "Editor gesture");
    CHECK(state.selected_note_ids() == std::vector<object_id_t>{object_id_t{101}});
    CHECK_FALSE(static_cast<bool>(state.gesture<wormedit::pending_space_range_selection_t>()));
    REQUIRE(dispatch_editor_action(
        history, state, cancel_editor_gesture_action_t{editor_gesture_cancel_reason_t::escape}));
    CHECK_FALSE(static_cast<bool>(state.gesture<wormedit::pending_space_range_selection_t>()));
    CHECK(state.selected_note_ids() == std::vector<object_id_t>{object_id_t{101}});
}

namespace {
auto advance_sparse_space_selection(document_history_t& history, editor_interaction_state_t& state)
    -> editor_interaction_result_t {
    REQUIRE(dispatch_editor_action(history, state,
        space_range_selection_action_t{editor_area_selection_mode_t::replace}));
    return dispatch_editor_action(history, state,
        jump_edit_cursor_action_t{{measure_id_t{1}, 24'002}, history.document.revision});
}
}

TEST_CASE("Space range selection uses span indexes for a sparse 50k-note chart",
          "[unit][core][interaction][selection][space][stress]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.divisions_per_standard_measure = 100'000;
    chart.measures.front().notes.reserve(50'000);
    for (std::uint64_t note = 0; note < 50'000; ++note) {
        chart.measures.front().notes.push_back({
            .id = object_id_t{1'000 + note},
            .position = {measure_id_t{1}, note * 2},
            .lane = lane_id_t{1},
        });
    }
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    constexpr std::array snaps{std::uint64_t{4}};
    auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1},
                                         {measure_id_t{1}, 24'000}, snaps, 4, 1200.0);
    REQUIRE(setup);
    auto state = std::move(*setup.state);
    const auto selected = advance_sparse_space_selection(history, state);
    REQUIRE(selected);
    REQUIRE(static_cast<bool>(selected.view->gesture<wormedit::space_range_selection_preview_t>()));
    CHECK(*selected.view->gesture<wormedit::space_range_selection_preview_t>()->notes ==
          std::vector<object_id_t>{object_id_t{13'000}});
    CHECK(state.selected_note_ids().empty());
}

TEST_CASE("area selection maps through zoom and scroll and intersects cross-measure hold bodies",
          "[unit][core][interaction][selection][area][mapping]") {
    auto song = make_song();
    song.charts.front().measures.front().notes = {
        {.id = object_id_t{101},
         .position = {measure_id_t{1}, 480},
         .lane = lane_id_t{1},
         .kind = note_kind_t::hold,
         .end = local_position_t{measure_id_t{2}, 480}},
    };
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    constexpr std::array snaps{std::uint64_t{4}};
    auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1}, {measure_id_t{1}, 0},
                                         snaps, 4, 300.0);
    REQUIRE(setup);
    auto state = std::move(*setup.state);
    const auto scrolled_before_zoom =
        dispatch_editor_action(history, state, scroll_editor_view_action_t{48.0});
    REQUIRE(scrolled_before_zoom);
    CHECK(scrolled_before_zoom.view->viewport_scroll_pixels == 48.0);
    const auto zoomed =
        dispatch_editor_action(history, state, adjust_editor_zoom_action_t{2.0, 100.0});
    REQUIRE(zoomed);
    const auto& chart = history.document.charts.front();
    const auto body_start = editor_position_y_pixels(chart, *zoomed.view, {measure_id_t{1}, 900});
    const auto body_end = editor_position_y_pixels(chart, *zoomed.view, {measure_id_t{2}, 40});
    REQUIRE(body_start.has_value());
    REQUIRE(body_end.has_value());
    CHECK(*body_start < *body_end);
    REQUIRE(dispatch_editor_action(
        history, state,
        begin_editor_area_selection_action_t{110.0, *body_start, 100.0, 200.0,
                                             editor_area_selection_mode_t::replace, true}));
    const auto selected_body = dispatch_editor_action(
        history, state,
        update_editor_area_selection_action_t{.x_pixels = 190.0,
                                              .y_pixels = *body_end,
                                              .pointer_captured = true,
                                              .operation = wormedit::proposal_operation_t::apply});
    REQUIRE(selected_body);
    CHECK(state.selected_note_ids() == std::vector<object_id_t>{object_id_t{101}});
    CHECK(history.document.revision == 1);

    const auto scrolled =
        dispatch_editor_action(history, state, scroll_editor_view_action_t{150.0});
    REQUIRE(scrolled);
    const auto tail_y = editor_position_y_pixels(chart, *scrolled.view, {measure_id_t{2}, 480});
    REQUIRE(tail_y.has_value());
    REQUIRE(dispatch_editor_action(
        history, state,
        begin_editor_area_selection_action_t{110.0, *tail_y, 100.0, 200.0,
                                             editor_area_selection_mode_t::replace, true}));
    const auto selected_tail = dispatch_editor_action(
        history, state,
        update_editor_area_selection_action_t{.x_pixels = 190.0,
                                              .y_pixels = *tail_y,
                                              .pointer_captured = true,
                                              .operation = wormedit::proposal_operation_t::apply});
    REQUIRE(selected_tail);
    CHECK(state.selected_note_ids() == std::vector<object_id_t>{object_id_t{101}});
}

TEST_CASE("area selection capture loss cancels and stale revisions preserve committed selection",
          "[unit][core][interaction][selection][area][cancel]") {
    auto song = make_song();
    song.charts.front().measures.front().notes = {
        {.id = object_id_t{101}, .position = {measure_id_t{1}, 240}, .lane = lane_id_t{1}},
        {.id = object_id_t{102}, .position = {measure_id_t{1}, 480}, .lane = lane_id_t{2}},
    };
    auto history = document_history_t::from(std::move(song));
    constexpr std::array snaps{std::uint64_t{4}};
    auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1}, {measure_id_t{1}, 0},
                                         snaps, 4, 192.0);
    REQUIRE(setup);
    auto state = std::move(*setup.state);
    REQUIRE(
        dispatch_editor_action(history, state, select_editor_notes_action_t{{object_id_t{101}}}));
    const auto failed_begin = dispatch_editor_action(
        history, state,
        begin_editor_area_selection_action_t{210.0, 95.0, 100.0, 200.0,
                                             editor_area_selection_mode_t::replace, false});
    CHECK_FALSE(failed_begin);
    CHECK(state.selected_note_ids() == std::vector<object_id_t>{object_id_t{101}});
    CHECK_FALSE(static_cast<bool>(state.gesture<wormedit::pending_editor_area_selection_t>()));

    REQUIRE(dispatch_editor_action(
        history, state,
        begin_editor_area_selection_action_t{210.0, 95.0, 100.0, 200.0,
                                             editor_area_selection_mode_t::replace, true}));
    const auto capture_lost = dispatch_editor_action(
        history, state, update_editor_area_selection_action_t{290.0, 100.0, false});
    REQUIRE(capture_lost);
    CHECK_FALSE(static_cast<bool>(state.gesture<wormedit::pending_editor_area_selection_t>()));
    CHECK(state.selected_note_ids() == std::vector<object_id_t>{object_id_t{101}});

    REQUIRE(dispatch_editor_action(
        history, state,
        begin_editor_area_selection_action_t{210.0, 95.0, 100.0, 200.0,
                                             editor_area_selection_mode_t::replace, true}));
    const auto capture_lost_on_release = dispatch_editor_action(
        history, state,
        update_editor_area_selection_action_t{.x_pixels = 290.0,
                                              .y_pixels = 100.0,
                                              .pointer_captured = false,
                                              .operation = wormedit::proposal_operation_t::apply});
    REQUIRE(capture_lost_on_release);
    CHECK_FALSE(static_cast<bool>(state.gesture<wormedit::pending_editor_area_selection_t>()));
    CHECK(state.selected_note_ids() == std::vector<object_id_t>{object_id_t{101}});

    REQUIRE(dispatch_editor_action(
        history, state,
        begin_editor_area_selection_action_t{210.0, 95.0, 100.0, 200.0,
                                             editor_area_selection_mode_t::replace, true}));
    auto external_edit = history.document;
    external_edit.metadata.title = "revision change";
    REQUIRE(commit_document_command(history, std::move(external_edit), "External edit"));
    const auto stale = dispatch_editor_action(
        history, state,
        update_editor_area_selection_action_t{.x_pixels = 290.0,
                                              .y_pixels = 100.0,
                                              .pointer_captured = true,
                                              .operation = wormedit::proposal_operation_t::apply});
    CHECK_FALSE(stale);
    CHECK(has_code(stale.diagnostics, diagnostic_code_t::invalid_hold));
    test::check_stale_action_message(stale.diagnostics, "Editor gesture");
    CHECK(state.selected_note_ids() == std::vector<object_id_t>{object_id_t{101}});
    CHECK_FALSE(static_cast<bool>(state.gesture<wormedit::pending_editor_area_selection_t>()));
    REQUIRE(dispatch_editor_action(history, state, cancel_editor_area_selection_action_t{}));
    CHECK(state.selected_note_ids() == std::vector<object_id_t>{object_id_t{101}});
    CHECK_FALSE(static_cast<bool>(state.gesture<wormedit::pending_editor_area_selection_t>()));
}

namespace {
struct selection_history_fixture_t {
    document_history_t history;
    editor_interaction_state_t state;
    selection_history_fixture_t() {
        auto song = make_song();
        song.charts.front().measures.front().notes = {
            {.id = object_id_t{101}, .position = {measure_id_t{1}, 240}, .lane = lane_id_t{1}},
            {.id = object_id_t{102}, .position = {measure_id_t{1}, 480}, .lane = lane_id_t{2}}};
        history = document_history_t::from(std::move(song));
        constexpr std::array snaps{std::uint64_t{4}};
        auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1},
            {measure_id_t{1}, 0}, snaps, 4, 192.0);
        REQUIRE(setup);
        state = std::move(*setup.state);
    }
    void select(object_id_t id) {
        REQUIRE(dispatch_editor_action(history, state, select_editor_notes_action_t{{id}}));
    }
    void set_title(std::string title) {
        auto changed = history.document;
        changed.metadata.title = std::move(title);
        REQUIRE(commit_document_command(history, std::move(changed), "Title"));
    }
    void step(bool undo, bool document_changed = false) {
        const auto result = apply_editor_history(history, state, undo);
        CHECK(result.changed);
        CHECK(result.document_changed == document_changed);
    }
    void check(std::vector<object_id_t> expected) const { CHECK(state.selected_note_ids() == expected); }
    void check_saved(std::optional<std::uint64_t> saved) const {
        CHECK(history.document.revision == saved);
        CHECK(history.saved_revision == saved);
        CHECK(history.undo.empty());
    }
    void check_navigation(bool undo, bool redo) const {
        CHECK(history.can_undo() == undo);
        CHECK(history.can_redo() == redo);
    }
    void begin_area() {
        REQUIRE(dispatch_editor_action(history, state,
            begin_editor_area_selection_action_t{210.0, 95.0, 100.0, 200.0}));
    }
    void update_area(proposal_operation_t operation = proposal_operation_t::revise) {
        REQUIRE(dispatch_editor_action(history, state,
            update_editor_area_selection_action_t{.x_pixels = 290.0, .y_pixels = 100.0,
                .operation = operation}));
    }
};
}

TEST_CASE("Selection history shares document chronology without changing saved revisions",
          "[core][interaction][selection-history]") {
    selection_history_fixture_t f;
    const auto saved = f.history.saved_revision;
    f.select(object_id_t{101});
    f.check_saved(saved);
    auto changed = f.history.document;
    changed.metadata.title = "Edited title";
    REQUIRE(commit_document_command(f.history, std::move(changed), "Title"));
    f.select(object_id_t{102});
    f.step(true); f.check({object_id_t{101}});
    CHECK(f.history.document.metadata.title == "Edited title");
    f.step(true, true); f.check({object_id_t{101}});
    CHECK(f.history.document.revision == 1);
    f.step(true); f.check({});
    f.check_navigation(false, true);
    f.step(false); f.check({object_id_t{101}});
    f.step(false, true);
    f.step(false); f.check({object_id_t{102}});
    f.check_navigation(true, false);
}

TEST_CASE("Selection history branches preserve document redo and ignore no-ops",
          "[core][interaction][selection-history]") {
    selection_history_fixture_t f;
    f.select(object_id_t{101});
    f.select(object_id_t{101});
    CHECK(f.history.selections.undo.size() == 1);
    f.set_title("Discarded title");
    f.step(true, true);
    f.select(object_id_t{102});
    CHECK(f.history.can_redo());
    f.step(false, true);
    CHECK(f.history.document.metadata.title == "Discarded title");
    f.step(true, true);
    f.step(true);
    CHECK(f.history.can_redo());
    f.set_title("New branch");
    CHECK_FALSE(f.history.can_redo());
}

TEST_CASE("Selection branches retain the order of multiple pending document edits",
          "[core][interaction][selection-history]") {
    selection_history_fixture_t f;
    for (const auto* title : {"First", "Second"}) f.set_title(title);
    f.step(true, true);
    f.step(true, true);
    f.select(object_id_t{101});
    f.select(object_id_t{102});
    f.step(true); f.check({object_id_t{101}});
    f.step(false); f.check({object_id_t{102}});
    f.step(false, true);
    CHECK(f.history.document.metadata.title == "First");
    f.step(false, true);
    CHECK(f.history.document.metadata.title == "Second");
    f.step(true, true);
    f.step(true, true);
    f.step(true); f.check({object_id_t{101}});
    f.step(true); f.check({});
    f.check_navigation(false, true);
}

TEST_CASE("Selection history cannot cross an evicted document boundary",
          "[core][interaction][selection-history]") {
    selection_history_fixture_t f;
    f.history.maximum_undo_entries = 1;
    f.select(object_id_t{101});
    for (const auto* title : {"First title", "Second title"}) {
        auto changed = f.history.document;
        changed.metadata.title = title;
        REQUIRE(commit_document_command(f.history, std::move(changed), "Title"));
    }
    CHECK(f.history.selections.undo.empty());
    f.step(true, true);
    CHECK_FALSE(f.history.can_undo());
}

TEST_CASE("Mouse selection previews keep the committed selection and cancellation adds no step",
          "[core][interaction][selection-history][area]") {
    selection_history_fixture_t f;
    f.select(object_id_t{101});
    f.begin_area();
    f.update_area();
    f.check({object_id_t{101}});
    CHECK(f.history.selections.undo.size() == 1);
    REQUIRE(dispatch_editor_action(f.history, f.state, cancel_editor_gesture_action_t{}));
    f.check({object_id_t{101}});
    CHECK(f.history.selections.undo.size() == 1);
    f.begin_area();
    f.update_area(proposal_operation_t::apply);
    f.check({object_id_t{102}});
    f.step(true); f.check({object_id_t{101}});
    CHECK(f.history.document.revision == 1);
}

TEST_CASE("area selection narrows a 50k-note query to a sparse row interval",
          "[unit][core][interaction][selection][area][stress]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.divisions_per_standard_measure = 100'000;
    chart.measures.front().notes.reserve(50'000);
    for (std::uint64_t note = 0; note < 50'000; ++note) {
        chart.measures.front().notes.push_back({
            .id = object_id_t{1'000 + note},
            .position = {measure_id_t{1}, note * 2},
            .lane = lane_id_t{1},
        });
    }
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    constexpr std::array snaps{std::uint64_t{4}};
    auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1}, {measure_id_t{1}, 0},
                                         snaps, 4, 1200.0);
    REQUIRE(setup);
    const auto built =
        build_editor_hit_test_index(history.document.charts.front(), history.document.revision);
    REQUIRE(std::holds_alternative<editor_hit_test_index_t>(built));
    const auto y = editor_position_y_pixels(history.document.charts.front(), *setup.view,
                                            {measure_id_t{1}, 24'000});
    REQUIRE(y.has_value());
    const editor_area_selection_request_t request{
        .start_x_pixels = 110.0,
        .start_y_pixels = *y - 1.0e-9,
        .end_x_pixels = 190.0,
        .end_y_pixels = *y + 1.0e-9,
        .field_left_pixels = 100.0,
        .field_width_pixels = 200.0,
    };
    const auto selected = editor_notes_in_area_selection(history.document.charts.front(),
                                                         std::get<editor_hit_test_index_t>(built),
                                                         *setup.view, request);
    REQUIRE(std::holds_alternative<std::vector<object_id_t>>(selected));
    CHECK(std::get<std::vector<object_id_t>>(selected) ==
          std::vector<object_id_t>{object_id_t{13'000}});
}

namespace {
struct global_marquee_fixture_t {
    document_history_t history;
    editor_interaction_state_t state;
};

auto global_marquee_fixture() -> global_marquee_fixture_t {
    auto song = make_song();
    song.charts.front().measures.front().notes = {
        {.id = object_id_t{101}, .position = {measure_id_t{1}, 240}, .lane = lane_id_t{1}},
        {.id = object_id_t{102}, .position = {measure_id_t{1}, 480}, .lane = lane_id_t{2}},
    };
    auto history = document_history_t::from(std::move(song));
    constexpr std::array snaps{std::uint64_t{4}};
    auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1},
                                         {measure_id_t{1}, 0}, snaps, 4, 192.0);
    REQUIRE(setup);
    return {std::move(history), std::move(*setup.state)};
}

auto outside_field_marquee(editor_area_selection_mode_t mode, bool capture)
    -> begin_editor_area_selection_action_t {
    return {.x_pixels = 30.0, .y_pixels = 46.0, .field_left_pixels = 100.0,
            .field_width_pixels = 200.0, .mode = mode, .pointer_captured = true,
            .canvas_pointer_capture = capture};
}

void commit_global_first_note(global_marquee_fixture_t& fixture,
                               editor_area_selection_mode_t mode) {
    REQUIRE(dispatch_editor_action(fixture.history, fixture.state,
                                    outside_field_marquee(mode, true)));
    REQUIRE(dispatch_editor_action(
        fixture.history, fixture.state,
        update_editor_area_selection_action_t{.x_pixels = 190.0,
                                              .y_pixels = 50.0,
                                              .pointer_captured = true,
                                              .operation = wormedit::proposal_operation_t::apply}));
}
} // namespace

TEST_CASE("global marquee explicitly permits starting in the rail while default capture stays strict",
          "[unit][core][interaction][selection][area][global]") {
    auto fixture = global_marquee_fixture();
    const auto strict = dispatch_editor_action(
        fixture.history, fixture.state,
        outside_field_marquee(editor_area_selection_mode_t::replace, false));
    CHECK_FALSE(strict);
    CHECK_FALSE(fixture.state.gesture<wormedit::pending_editor_area_selection_t>());
    commit_global_first_note(fixture, editor_area_selection_mode_t::replace);
    CHECK(fixture.state.selected_note_ids() == std::vector<object_id_t>{object_id_t{101}});
    CHECK(fixture.history.document.revision == 1);
    CHECK(fixture.history.undo.empty());
}

TEST_CASE("global marquee adds and toggles notes without changing the document",
          "[unit][core][interaction][selection][area][global]") {
    auto fixture = global_marquee_fixture();
    REQUIRE(dispatch_editor_action(fixture.history, fixture.state,
                                    select_editor_notes_action_t{{object_id_t{102}}}));
    commit_global_first_note(fixture, editor_area_selection_mode_t::add);
    CHECK(fixture.state.selected_note_ids() == std::vector<object_id_t>{object_id_t{102}, object_id_t{101}});
    commit_global_first_note(fixture, editor_area_selection_mode_t::toggle);
    CHECK(fixture.state.selected_note_ids() == std::vector<object_id_t>{object_id_t{102}});
    CHECK(fixture.history.document.revision == 1);
    CHECK(fixture.history.undo.empty());
}

TEST_CASE("global marquee cancellation preserves the previous committed selection",
          "[unit][core][interaction][selection][area][global][cancel]") {
    auto fixture = global_marquee_fixture();
    REQUIRE(dispatch_editor_action(fixture.history, fixture.state,
                                    select_editor_notes_action_t{{object_id_t{102}}}));
    REQUIRE(dispatch_editor_action(fixture.history, fixture.state,
                                    outside_field_marquee(editor_area_selection_mode_t::replace, true)));
    REQUIRE(dispatch_editor_action(fixture.history, fixture.state,
                                    cancel_editor_area_selection_action_t{}));
    CHECK(fixture.state.selected_note_ids() == std::vector<object_id_t>{object_id_t{102}});
    CHECK_FALSE(fixture.state.gesture<wormedit::pending_editor_area_selection_t>());
    CHECK(fixture.history.undo.empty());
}

namespace {
auto typed_global_marquee_fixture() -> global_marquee_fixture_t {
    auto fixture = global_marquee_fixture();
    auto& chart = fixture.history.document.charts.front();
    chart.bgm_source_lanes = {{.id = object_id_t{301}, .name = "BGM 1"},
                              {.id = object_id_t{302}, .name = "BGM 2"}};
    chart.measures.front().bgm_events = {
        {.id = object_id_t{201}, .position = {measure_id_t{1}, 240}, .source_lane = object_id_t{301}},
        {.id = object_id_t{202}, .position = {measure_id_t{1}, 240}, .source_lane = object_id_t{302}}};
    chart.bpms = {{.id = object_id_t{203}, .position = {measure_id_t{1}, 240},
                   .beats_per_minute = signed_rational_t{120, 1}}};
    REQUIRE(validate_document(fixture.history.document).empty());
    return fixture;
}

auto typed_global_geometry(const global_marquee_fixture_t& fixture)
    -> std::shared_ptr<const editor_area_geometry_snapshot_t> {
    auto snapshot = std::make_shared<editor_area_geometry_snapshot_t>();
    snapshot->chart = fixture.state.chart;
    snapshot->document_revision = fixture.history.document.revision;
    snapshot->objects = {
        {{editor_selection_object_kind_t::bgm_event, object_id_t{201}}, 330.0, 44.0, 350.0, 52.0},
        {{editor_selection_object_kind_t::bgm_event, object_id_t{202}}, 365.0, 44.0, 385.0, 52.0},
        {{editor_selection_object_kind_t::bpm_event, object_id_t{203}}, 20.0, 44.0, 40.0, 52.0}};
    return snapshot;
}

auto begin_typed_global_marquee(const global_marquee_fixture_t& fixture, double x)
    -> begin_editor_area_selection_action_t {
    return {.x_pixels = x, .y_pixels = 45.0, .field_left_pixels = 100.0,
            .field_width_pixels = 200.0, .mode = editor_area_selection_mode_t::replace,
            .pointer_captured = true, .scope = {.notes = false, .bgm = true, .timing = true},
            .canvas_pointer_capture = true, .object_geometry = typed_global_geometry(fixture)};
}
} // namespace

TEST_CASE("global marquee selects only the intersected BGM lane using typed geometry",
          "[unit][core][interaction][selection][area][global][geometry]") {
    auto fixture = typed_global_marquee_fixture();
    REQUIRE(dispatch_editor_action(fixture.history, fixture.state,
                                    begin_typed_global_marquee(fixture, 320.0)));
    REQUIRE(dispatch_editor_action(
        fixture.history, fixture.state,
        update_editor_area_selection_action_t{.x_pixels = 355.0,
                                              .y_pixels = 55.0,
                                              .pointer_captured = true,
                                              .operation = wormedit::proposal_operation_t::apply}));
    CHECK((fixture.state.selected_object_ids() == std::vector<editor_selection_object_t>{
        {editor_selection_object_kind_t::bgm_event, object_id_t{201}}}));
    CHECK(fixture.state.selected_note_ids().empty());
    CHECK(fixture.history.undo.empty());
}

TEST_CASE("global marquee in the timing rail excludes same-row BGM and playable objects",
          "[unit][core][interaction][selection][area][global][geometry]") {
    auto fixture = typed_global_marquee_fixture();
    REQUIRE(dispatch_editor_action(fixture.history, fixture.state,
                                    begin_typed_global_marquee(fixture, 10.0)));
    REQUIRE(dispatch_editor_action(
        fixture.history, fixture.state,
        update_editor_area_selection_action_t{.x_pixels = 45.0,
                                              .y_pixels = 55.0,
                                              .pointer_captured = true,
                                              .operation = wormedit::proposal_operation_t::apply}));
    CHECK((fixture.state.selected_object_ids() == std::vector<editor_selection_object_t>{
        {editor_selection_object_kind_t::bpm_event, object_id_t{203}}}));
    CHECK(fixture.state.selected_note_ids().empty());
    CHECK(fixture.history.document.revision == 1);
}

TEST_CASE("stale global marquee geometry cannot alter the committed selection",
          "[unit][core][interaction][selection][area][global][geometry][revision]") {
    auto fixture = typed_global_marquee_fixture();
    REQUIRE(dispatch_editor_action(fixture.history, fixture.state,
                                    select_editor_notes_action_t{{object_id_t{102}}}));
    auto action = begin_typed_global_marquee(fixture, 320.0);
    auto stale = std::make_shared<editor_area_geometry_snapshot_t>(*action.object_geometry);
    stale->document_revision += 1;
    action.object_geometry = std::move(stale);
    const auto rejected = dispatch_editor_action(fixture.history, fixture.state, action);
    CHECK_FALSE(rejected);
    test::check_stale_action_message(rejected.diagnostics, "Projected selection geometry");
    CHECK(fixture.state.selected_note_ids() == std::vector<object_id_t>{object_id_t{102}});
    CHECK_FALSE(fixture.state.gesture<wormedit::pending_editor_area_selection_t>());
    CHECK(fixture.history.undo.empty());
}

namespace {
auto projected_global_marquee(const global_marquee_fixture_t& fixture)
    -> begin_editor_area_selection_action_t {
    auto action = begin_typed_global_marquee(fixture, 320.0);
    auto snapshot = std::make_shared<editor_area_geometry_snapshot_t>(*action.object_geometry);
    snapshot->projection = editor_area_geometry_projection_t{
        fixture.state.viewport_scroll_pixels, fixture.state.pixels_per_standard_measure,
        fixture.state.viewport_height_pixels};
    action.object_geometry = std::move(snapshot);
    return action;
}

void check_global_projection_change_rejected(double editor_interaction_state_t::* field) {
    auto fixture = typed_global_marquee_fixture();
    REQUIRE(dispatch_editor_action(fixture.history, fixture.state,
                                    select_editor_notes_action_t{{object_id_t{102}}}));
    REQUIRE(dispatch_editor_action(fixture.history, fixture.state,
                                    projected_global_marquee(fixture)));
    fixture.state.*field *= 2.0;
    CHECK_FALSE(dispatch_editor_action(
        fixture.history, fixture.state,
        update_editor_area_selection_action_t{.x_pixels = 355.0,
                                              .y_pixels = 55.0,
                                              .pointer_captured = true,
                                              .operation = wormedit::proposal_operation_t::apply}));
    CHECK(fixture.state.selected_note_ids() == std::vector<object_id_t>{object_id_t{102}});
    CHECK(fixture.history.undo.empty());
}
} // namespace

TEST_CASE("global marquee keeps the captured source anchor when viewport scroll changes",
          "[unit][core][interaction][selection][area][global][geometry][scroll]") {
    auto fixture = typed_global_marquee_fixture();
    REQUIRE(dispatch_editor_action(fixture.history, fixture.state,
                                    projected_global_marquee(fixture)));
    // Simulate updated frontend viewport geometry during the captured drag.
    fixture.state.viewport_scroll_pixels = 24.0;
    REQUIRE(dispatch_editor_action(
        fixture.history, fixture.state,
        update_editor_area_selection_action_t{.x_pixels = 355.0,
                                              .y_pixels = 31.0,
                                              .pointer_captured = true,
                                              .operation = wormedit::proposal_operation_t::apply}));
    CHECK((fixture.state.selected_object_ids() == std::vector<editor_selection_object_t>{
        {editor_selection_object_kind_t::bgm_event, object_id_t{201}}}));
    CHECK(fixture.history.document.revision == 1);
    CHECK(fixture.history.undo.empty());
}

TEST_CASE("global marquee rejects changed zoom without committing its pending selection",
          "[unit][core][interaction][selection][area][global][geometry][zoom]") {
    check_global_projection_change_rejected(&editor_interaction_state_t::pixels_per_standard_measure);
}

TEST_CASE("global marquee rejects changed viewport height without committing its pending selection",
          "[unit][core][interaction][selection][area][global][geometry][resize]") {
    check_global_projection_change_rejected(&editor_interaction_state_t::viewport_height_pixels);
}

namespace {
void check_exact_drag_preview(const editor_interaction_result_t& result) {
    REQUIRE(result.view->gesture<wormedit::editor_area_selection_preview_t>());
    CHECK(result.view->gesture<wormedit::editor_area_selection_preview_t>()->top_pixels == 45.0);
    CHECK(result.view->gesture<wormedit::editor_area_selection_preview_t>()->bottom_pixels == 100.0);
}
void check_retained_drag_range(const document_history_t& history,
                              const editor_interaction_state_t& state, bool snap) {
    CHECK(state.retained_selection_range ==
        position_span_t{{measure_id_t{1}, snap ? 240U : 225U},
                        {measure_id_t{1}, snap ? 480U : 500U}});
    CHECK(history.document.revision == 1);
    CHECK(history.undo.empty());
}
void check_retained_area_snap(bool snap) {
    auto history = document_history_t::from(make_song());
    constexpr std::array snaps{std::uint64_t{4}};
    auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1},
        {measure_id_t{1}, 0}, snaps, 4, 192.0);
    REQUIRE(setup);
    auto state = *setup.state;
    state.snap_enabled = snap;
    REQUIRE(dispatch_editor_action(history, state, begin_editor_area_selection_action_t{
        110.0, 45.0, 100.0, 200.0, editor_area_selection_mode_t::replace, true}));
    const auto moved = dispatch_editor_action(history, state,
        update_editor_area_selection_action_t{190.0, 100.0, true});
    REQUIRE(moved);
    check_exact_drag_preview(moved);
    REQUIRE(dispatch_editor_action(
        history, state,
        update_editor_area_selection_action_t{.x_pixels = 190.0,
                                              .y_pixels = 100.0,
                                              .pointer_captured = true,
                                              .operation = wormedit::proposal_operation_t::apply}));
    check_retained_drag_range(history, state, snap);
}
}
TEST_CASE("Mouse box stays exact while its retained area follows the active snap",
          "[unit][core][interaction][selection][area][regression]") {
    check_retained_area_snap(true);
    check_retained_area_snap(false);
}

TEST_CASE("Pointer zoom synchronizes the edit row beneath a fixed cursor line",
          "[unit][core][interaction][cursor][zoom]") {
    auto history = document_history_t::from(make_song());
    auto state = make_state(history);
    const auto& chart = history.document.charts.front();
    const auto index = measure_index_t::from(chart).value();
    configure_cursor_viewport(state, 400, editor_field_scroll_direction_t::down);
    REQUIRE(dispatch_editor_action(history, state,
        scroll_editor_view_action_t{200.3, 320, editor_field_scroll_direction_t::down}));
    REQUIRE(dispatch_editor_action(history, state, adjust_editor_zoom_action_t{1.5, 20}));
    const auto row = static_cast<double>(*index.row_of(state.cursor)) + state.cursor_subrow;
    CHECK(row * state.pixels_per_standard_measure / chart.divisions_per_standard_measure -
        state.viewport_scroll_pixels == Catch::Approx(80));
    CHECK(state.fixed_cursor_screen_y_pixels == 320);
    CHECK(history.undo.empty());
}

TEST_CASE("stale selected objects are pruned once per document revision and survivors stay",
          "[core][interaction][selection]") {
    auto song = make_song();
    auto& measure = song.charts.front().measures.front();
    measure.notes.push_back({.id = object_id_t{5}, .position = {measure_id_t{1}, 0}, .lane = lane_id_t{1}});
    measure.notes.push_back({.id = object_id_t{6}, .position = {measure_id_t{1}, 480}, .lane = lane_id_t{1}});
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    state.set_selected_notes({object_id_t{5}, object_id_t{6}});
    state.set_selected_objects({{editor_selection_object_kind_t::note, object_id_t{5}},
                              {editor_selection_object_kind_t::note, object_id_t{6}}});
    state.retained_selection_range = position_span_t{{measure_id_t{1}, 0}, {measure_id_t{2}, 0}};
    CHECK_FALSE(prune_stale_selection(history.document.charts.front(), 1, state));

    // A command removed note 6 and measure 2 (here: a edited copy of the chart).
    auto edited = history.document.charts.front();
    edited.measures.front().notes.pop_back();
    edited.measures.pop_back();
    CHECK(prune_stale_selection(edited, 2, state));
    CHECK(state.selected_note_ids() == std::vector<object_id_t>{object_id_t{5}});
    REQUIRE(state.selected_object_ids().size() == 1);
    CHECK(state.selected_object_ids().front().id == object_id_t{5});
    CHECK_FALSE(state.retained_selection_range.has_value());

    // Same revision: nothing is rescanned, even if a stale id reappears.
    state.add_selected_object({editor_selection_object_kind_t::note, object_id_t{99}});
    CHECK_FALSE(prune_stale_selection(edited, 2, state));
    CHECK(state.selected_note_ids().size() == 2);
}
