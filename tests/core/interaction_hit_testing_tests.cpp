#include "interaction_test_fixture.h"
#include <wormedit/core/interaction_queries.h>
#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/core/lane_profiles.h>
#include <wormedit/formats/native_project.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <limits>
#include <span>
#include <string>
#include <utility>

using namespace wormedit;
using namespace wormedit::interaction_test;

TEST_CASE("hit testing returns lane, note, hold head, and cross-measure tail targets",
          "[unit][core][interaction][hit-test]") {
    auto song = make_song();
    song.charts.front().measures.front().notes = {
        {.id = object_id_t{101},
         .position = {measure_id_t{1}, 240},
         .lane = lane_id_t{1},
         .kind = note_kind_t::tap},
        {.id = object_id_t{102},
         .position = {measure_id_t{1}, 480},
         .lane = lane_id_t{1},
         .kind = note_kind_t::hold,
         .end = local_position_t{measure_id_t{2}, 120}},
        {.id = object_id_t{103},
         .position = {measure_id_t{1}, 240},
         .lane = lane_id_t{2},
         .kind = note_kind_t::tap},
    };
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    constexpr std::array snaps{std::uint64_t{4}};
    const auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1},
                                               {measure_id_t{1}, 0}, snaps, 4, 384.0);
    REQUIRE(setup);
    const auto built =
        build_editor_hit_test_index(history.document.charts.front(), history.document.revision);
    REQUIRE(std::holds_alternative<editor_hit_test_index_t>(built));
    const auto& index = std::get<editor_hit_test_index_t>(built);
    const auto hit = [&](double x, local_position_t position) {
        const auto y =
            editor_position_y_pixels(history.document.charts.front(), *setup.view, position);
        REQUIRE(y.has_value());
        return hit_test_editor(history.document.charts.front(), index, *setup.view,
                               {.x_pixels = x,
                                .y_pixels = *y,
                                .field_left_pixels = 100.0,
                                .field_width_pixels = 200.0,
                                .note_hit_radius_pixels = 3.0});
    };

    const auto tap = hit(150.0, {measure_id_t{1}, 240});
    REQUIRE(tap.has_value());
    CHECK(tap->kind == editor_hit_target_kind_t::note);
    CHECK(tap->note == object_id_t{101});
    const auto hold_head = hit(150.0, {measure_id_t{1}, 480});
    REQUIRE(hold_head.has_value());
    CHECK(hold_head->kind == editor_hit_target_kind_t::hold_head);
    CHECK(hold_head->note == object_id_t{102});
    const auto hold_tail = hit(150.0, {measure_id_t{2}, 120});
    REQUIRE(hold_tail.has_value());
    CHECK(hold_tail->kind == editor_hit_target_kind_t::hold_tail);
    CHECK(hold_tail->note == object_id_t{102});
    const auto hold_body = hit(150.0, {measure_id_t{1}, 720});
    REQUIRE(hold_body.has_value());
    CHECK(hold_body->kind == editor_hit_target_kind_t::note);
    CHECK(hold_body->note == object_id_t{102});
    CHECK(hold_body->note_kind == note_kind_t::hold);
    const auto empty_lane = hit(250.0, {measure_id_t{2}, 240});
    REQUIRE(empty_lane.has_value());
    CHECK(empty_lane->kind == editor_hit_target_kind_t::lane);
    CHECK(empty_lane->lane == lane_id_t{2});

    auto stale_view = *setup.view;
    ++stale_view.document_revision;
    CHECK_FALSE(hit_test_editor(history.document.charts.front(), index, stale_view,
                                {.x_pixels = 150.0,
                                 .y_pixels = 48.0,
                                 .field_left_pixels = 100.0,
                                 .field_width_pixels = 200.0}));
}

TEST_CASE("overlapping hit records use stable hold-head priority",
          "[unit][core][interaction][hit-test][priority]") {
    auto song = make_song();
    song.charts.front().measures.front().notes = {
        {.id = object_id_t{101},
         .position = {measure_id_t{1}, 240},
         .lane = lane_id_t{1},
         .kind = note_kind_t::tap},
        {.id = object_id_t{102},
         .position = {measure_id_t{1}, 240},
         .lane = lane_id_t{1},
         .kind = note_kind_t::hold,
         .end = local_position_t{measure_id_t{1}, 480}},
    };
    auto history = document_history_t::from(std::move(song));
    constexpr std::array snaps{std::uint64_t{4}};
    const auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1},
                                               {measure_id_t{1}, 0}, snaps, 4, 192.0);
    REQUIRE(setup);
    const auto built = build_editor_hit_test_index(history.document.charts.front(), 1);
    REQUIRE(std::holds_alternative<editor_hit_test_index_t>(built));
    const auto y = editor_position_y_pixels(history.document.charts.front(), *setup.view,
                                            {measure_id_t{1}, 240});
    REQUIRE(y.has_value());
    const editor_hit_test_request_t request{
        .x_pixels = 150.0,
        .y_pixels = *y,
        .field_left_pixels = 100.0,
        .field_width_pixels = 200.0,
    };
    const auto first =
        hit_test_editor(history.document.charts.front(), std::get<editor_hit_test_index_t>(built),
                        *setup.view, request);
    const auto second =
        hit_test_editor(history.document.charts.front(), std::get<editor_hit_test_index_t>(built),
                        *setup.view, request);
    REQUIRE(first.has_value());
    REQUIRE(second.has_value());
    CHECK(first->kind == editor_hit_target_kind_t::hold_head);
    CHECK(first->note == object_id_t{102});
    CHECK(first == second);
}

TEST_CASE("typed object hover is deterministic and supplies a same-object property request",
          "[unit][core][interaction][hover][double-click]") {
    auto song = make_song();
    song.audio_assets = {{.id = asset_id_t{1}}};
    song.resources = {{.id = resource_id_t{7},
                       .name = "Verse sample",
                       .asset = asset_id_t{1},
                       .roles = {resource_role_t::sample}}};
    song.charts.front().measures.front().notes = {
        {.id = object_id_t{101},
         .position = {measure_id_t{1}, 240},
         .lane = lane_id_t{1},
         .kind = note_kind_t::tap,
         .sound = resource_id_t{7},
         .label = "Verse"},
    };
    song.charts.front().bpms = {
        {.id = object_id_t{201}, .position = {measure_id_t{1}, 480}, .beats_per_minute = {180, 1}},
        {.id = object_id_t{202}, .position = {measure_id_t{1}, 720}, .beats_per_minute = {240, 1}},
    };
    song.charts.front().pauses = {
        {.id = object_id_t{203},
         .position = {measure_id_t{1}, 720},
         .kind = pause_kind_t::stop,
         .duration = {1, 2},
         .source_unit = pause_unit_t::seconds},
    };
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    constexpr std::array snaps{std::uint64_t{4}};
    const auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1},
                                               {measure_id_t{1}, 0}, snaps, 4, 384.0);
    REQUIRE(setup);
    const auto built = build_editor_hit_test_index(history.document.charts.front(), 1);
    REQUIRE(std::holds_alternative<editor_hit_test_index_t>(built));
    const auto& index = std::get<editor_hit_test_index_t>(built);

    const auto note_y = editor_position_y_pixels(history.document.charts.front(), *setup.view,
                                                 {measure_id_t{1}, 240});
    REQUIRE(note_y.has_value());
    const auto note_hover = hover_editor_object(history.document.charts.front(), index, *setup.view,
                                                {.x_pixels = 150.0,
                                                 .y_pixels = *note_y,
                                                 .field_left_pixels = 100.0,
                                                 .field_width_pixels = 200.0,
                                                 .hit_radius_pixels = 0.0,
                                                 .scope = {.notes = true}});
    REQUIRE(note_hover.has_value());
    CHECK(note_hover->object ==
          editor_selection_object_t{editor_selection_object_kind_t::note, object_id_t{101}});
    CHECK(note_hover->editor == editor_inline_editor_kind_t::note_properties);
    CHECK(note_hover->tooltip.find("Tap") != std::string::npos);
    CHECK(note_hover->tooltip.find("Verse") != std::string::npos);
    CHECK(note_hover->tooltip.find("sample 7") != std::string::npos);
    auto stale_view = *setup.view;
    ++stale_view.document_revision;
    CHECK_FALSE(hover_editor_object(history.document.charts.front(), index, stale_view,
                                    {.x_pixels = 150.0,
                                     .y_pixels = *note_y,
                                     .field_left_pixels = 100.0,
                                     .field_width_pixels = 200.0,
                                     .hit_radius_pixels = 0.0,
                                     .scope = {.notes = true}}));
    CHECK_FALSE(hover_editor_object(history.document.charts.front(), index, *setup.view,
                                    {.x_pixels = 400.0,
                                     .y_pixels = *note_y,
                                     .field_left_pixels = 100.0,
                                     .field_width_pixels = 200.0,
                                     .hit_radius_pixels = 0.0,
                                     .scope = {.notes = true}}));

    editor_double_click_state_t click_state;
    CHECK_FALSE(register_editor_object_click(click_state, index, *setup.view, note_hover, 150.0,
                                             *note_y, 100));
    const auto note_edit = register_editor_object_click(click_state, index, *setup.view, note_hover,
                                                        151.0, *note_y, 200);
    REQUIRE(note_edit.has_value());
    CHECK(note_edit->chart == chart_id_t{1});
    CHECK(note_edit->document_revision == 1);
    CHECK(note_edit->object == note_hover->object);
    CHECK(note_edit->editor == editor_inline_editor_kind_t::note_properties);
    CHECK_FALSE(click_state.previous_click.has_value());
    clear_editor_double_click_state(click_state);
    CHECK_FALSE(click_state.previous_click.has_value());

    const auto bpm_y = editor_position_y_pixels(history.document.charts.front(), *setup.view,
                                                {measure_id_t{1}, 480});
    REQUIRE(bpm_y.has_value());
    const auto bpm_request = editor_object_hover_request_t{
        .x_pixels = 150.0,
        .y_pixels = *bpm_y,
        .field_left_pixels = 100.0,
        .field_width_pixels = 200.0,
        .hit_radius_pixels = 0.0,
        .scope = {.notes = false, .timing = true},
    };
    const auto bpm_hover =
        hover_editor_object(history.document.charts.front(), index, *setup.view, bpm_request);
    REQUIRE(bpm_hover.has_value());
    CHECK(bpm_hover->object ==
          editor_selection_object_t{editor_selection_object_kind_t::bpm_event, object_id_t{201}});
    CHECK(bpm_hover->editor == editor_inline_editor_kind_t::bpm_event);
    CHECK(bpm_hover->tooltip.find("BPM 180") != std::string::npos);
    CHECK(hover_editor_object(history.document.charts.front(), index, *setup.view, bpm_request) ==
          bpm_hover);

    const auto overlap_y = editor_position_y_pixels(history.document.charts.front(), *setup.view,
                                                    {measure_id_t{1}, 720});
    REQUIRE(overlap_y.has_value());
    auto overlap_request = bpm_request;
    overlap_request.y_pixels = *overlap_y;
    const auto overlap =
        hover_editor_object(history.document.charts.front(), index, *setup.view, overlap_request);
    REQUIRE(overlap.has_value());
    CHECK(overlap->object ==
          editor_selection_object_t{editor_selection_object_kind_t::bpm_event, object_id_t{202}});
    CHECK(hover_editor_object(history.document.charts.front(), index, *setup.view,
                              overlap_request) == overlap);
}

TEST_CASE("typed double-click requests clear across stale revisions, focus, and capture loss",
          "[unit][core][interaction][double-click][safety]") {
    auto song = make_song();
    song.charts.front().bpms = {
        {.id = object_id_t{201}, .position = {measure_id_t{1}, 240}, .beats_per_minute = {180, 1}},
    };
    auto history = document_history_t::from(std::move(song));
    constexpr std::array snaps{std::uint64_t{4}};
    const auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1},
                                               {measure_id_t{1}, 0}, snaps, 4, 384.0);
    REQUIRE(setup);
    const auto first_index = build_editor_hit_test_index(history.document.charts.front(), 1);
    REQUIRE(std::holds_alternative<editor_hit_test_index_t>(first_index));
    const auto y = editor_position_y_pixels(history.document.charts.front(), *setup.view,
                                            {measure_id_t{1}, 240});
    REQUIRE(y.has_value());
    const auto request = editor_object_hover_request_t{
        .x_pixels = 150.0,
        .y_pixels = *y,
        .field_left_pixels = 100.0,
        .field_width_pixels = 200.0,
        .hit_radius_pixels = 0.0,
        .scope = {.notes = false, .timing = true},
    };
    const auto first_hover =
        hover_editor_object(history.document.charts.front(),
                            std::get<editor_hit_test_index_t>(first_index), *setup.view, request);
    REQUIRE(first_hover.has_value());

    editor_double_click_state_t state;
    CHECK_FALSE(register_editor_object_click(state, std::get<editor_hit_test_index_t>(first_index),
                                             *setup.view, first_hover, 150.0, *y, 100));
    auto revised_view = *setup.view;
    ++revised_view.document_revision;
    const auto revised_index = build_editor_hit_test_index(history.document.charts.front(), 2);
    REQUIRE(std::holds_alternative<editor_hit_test_index_t>(revised_index));
    const auto revised_hover = hover_editor_object(history.document.charts.front(),
                                                   std::get<editor_hit_test_index_t>(revised_index),
                                                   revised_view, request);
    REQUIRE(revised_hover.has_value());
    CHECK_FALSE(register_editor_object_click(state,
                                             std::get<editor_hit_test_index_t>(revised_index),
                                             revised_view, revised_hover, 150.0, *y, 200));
    REQUIRE(state.previous_click.has_value());
    CHECK(state.previous_click->document_revision == 2);

    CHECK_FALSE(
        register_editor_object_click(state, std::get<editor_hit_test_index_t>(revised_index),
                                     revised_view, revised_hover, 150.0, *y, 250, {}, false, true));
    CHECK_FALSE(state.previous_click.has_value());
    CHECK_FALSE(
        register_editor_object_click(state, std::get<editor_hit_test_index_t>(revised_index),
                                     revised_view, revised_hover, 150.0, *y, 300, {}, true, false));
    CHECK_FALSE(state.previous_click.has_value());

    CHECK_FALSE(register_editor_object_click(state,
                                             std::get<editor_hit_test_index_t>(revised_index),
                                             revised_view, revised_hover, 150.0, *y, 400));
    const auto request_after_cancel =
        register_editor_object_click(state, std::get<editor_hit_test_index_t>(revised_index),
                                     revised_view, revised_hover, 150.0, *y, 450);
    REQUIRE(request_after_cancel.has_value());
    CHECK(request_after_cancel->document_revision == 2);
    CHECK(request_after_cancel->editor == editor_inline_editor_kind_t::bpm_event);
}

TEST_CASE("hover lookup stays row-indexed for fifty thousand typed events",
          "[unit][core][interaction][hover][scale]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    constexpr std::size_t event_count = 50'000;
    constexpr std::size_t events_per_measure = 960;
    chart.measures.clear();
    chart.bpms.clear();
    const auto measure_count = (event_count + events_per_measure - 1) / events_per_measure;
    chart.measures.reserve(measure_count);
    chart.bpms.reserve(event_count);
    for (std::size_t measure_number = 0; measure_number < measure_count; ++measure_number) {
        const auto measure_id = measure_id_t{measure_number + 1};
        chart.measures.push_back({.id = measure_id});
        const auto count =
            std::min(events_per_measure, event_count - measure_number * events_per_measure);
        for (std::size_t row = 0; row < count; ++row) {
            const auto event_number = measure_number * events_per_measure + row;
            chart.bpms.push_back({
                .id = object_id_t{event_number + 1001},
                .position = {measure_id, row},
                .beats_per_minute = {120, 1},
            });
        }
    }
    const auto diagnostics = validate_document(song);
    INFO("validation diagnostics: "
         << diagnostics.size() << (diagnostics.empty() ? "" : ": " + diagnostics.front().message));
    REQUIRE(diagnostics.empty());
    auto history = document_history_t::from(std::move(song));
    constexpr std::array snaps{std::uint64_t{4}};
    const auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1},
                                               {measure_id_t{1}, 0}, snaps, 4, 384.0);
    REQUIRE(setup);
    const auto built = build_editor_hit_test_index(history.document.charts.front(), 1);
    REQUIRE(std::holds_alternative<editor_hit_test_index_t>(built));
    const auto& index = std::get<editor_hit_test_index_t>(built);
    REQUIRE(index.hover_objects_by_id.size() == event_count + measure_count - 1); // plus one bar line per later measure
    REQUIRE(std::ranges::is_sorted(index.selection_spans, [](const auto& left, const auto& right) {
        if (left.begin_row != right.begin_row)
            return left.begin_row < right.begin_row;
        if (left.end_row != right.end_row)
            return left.end_row < right.end_row;
        return left.object < right.object;
    }));

    constexpr std::size_t target_event = event_count - 37;
    const auto target_measure = target_event / events_per_measure;
    const auto target_row = target_event % events_per_measure;
    const auto target_position = local_position_t{measure_id_t{target_measure + 1}, target_row};
    auto view = *setup.view;
    view.viewport_scroll_pixels =
        static_cast<double>(measure_count) * view.pixels_per_standard_measure -
        view.viewport_height_pixels;
    const auto y = editor_position_y_pixels(history.document.charts.front(), view, target_position);
    REQUIRE(y.has_value());
    const auto hover = hover_editor_object(history.document.charts.front(), index, view,
                                           {.x_pixels = 150.0,
                                            .y_pixels = *y,
                                            .field_left_pixels = 100.0,
                                            .field_width_pixels = 200.0,
                                            .hit_radius_pixels = 0.0,
                                            .scope = {.notes = false, .timing = true}});
    REQUIRE(hover.has_value());
    CHECK(hover->object.id == object_id_t{target_event + 1001});
}

TEST_CASE("hit-test buckets handle dense measures and 50k notes within a discrete safety ceiling",
          "[unit][core][interaction][hit-test][stress]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.divisions_per_standard_measure = 100'000;
    chart.measures.front().notes.reserve(50'000);
    for (std::uint64_t index = 0; index < 50'000; ++index) {
        chart.measures.front().notes.push_back({
            .id = object_id_t{1'000 + index},
            .position = {measure_id_t{1}, index * 2},
            .lane = lane_id_t{1},
            .kind = note_kind_t::tap,
        });
    }
    chart.measures.back().notes.push_back({
        .id = object_id_t{60'000},
        .position = {measure_id_t{2}, 600},
        .lane = lane_id_t{1},
        .kind = note_kind_t::tap,
    });
    REQUIRE(validate_document(song).empty());
    auto history = document_history_t::from(std::move(song));
    constexpr std::array snaps{std::uint64_t{100000}};
    auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1}, {measure_id_t{1}, 0},
                                         snaps, 100'000, 200.0);
    REQUIRE(setup);
    auto state = std::move(*setup.state);
    // Scroll so the last viewport row is the chart end, keeping measure 2's
    // note on screen; the scroll limit itself runs further past the end.
    const auto scrolled =
        dispatch_editor_action(history, state, scroll_editor_view_action_t{184.0});
    REQUIRE(scrolled);

    // This measures one-time index construction plus one pointer query against
    // the 125 ms discrete-interaction guard. It does not claim a 16.7 ms frame
    // budget for repeated rendering/drag updates.
    const auto started = std::chrono::steady_clock::now();
    const auto built =
        build_editor_hit_test_index(history.document.charts.front(), history.document.revision);
    REQUIRE(std::holds_alternative<editor_hit_test_index_t>(built));
    const auto& index = std::get<editor_hit_test_index_t>(built);
    REQUIRE(index.measure_buckets.size() == 2);
    CHECK(index.measure_buckets.front().size() == 50'000);
    CHECK(index.measure_buckets.back().size() == 1);
    const auto y = editor_position_y_pixels(history.document.charts.front(), *scrolled.view,
                                            {measure_id_t{2}, 600});
    REQUIRE(y.has_value());
    const auto hit = hit_test_editor(history.document.charts.front(), index, *scrolled.view,
                                     {.x_pixels = 150.0,
                                      .y_pixels = *y,
                                      .field_left_pixels = 100.0,
                                      .field_width_pixels = 200.0,
                                      .note_hit_radius_pixels = 2.0});
    const auto elapsed = std::chrono::steady_clock::now() - started;
    REQUIRE(hit.has_value());
    CHECK(hit->note == object_id_t{60'000});
    CHECK(elapsed < std::chrono::milliseconds{125});
}

namespace {

void check_dp_hit(const auto& hit, std::uint64_t column) {
    REQUIRE(hit);
    CHECK(hit->lane == lane_id_t{column + 1});
    CHECK(hit->note == object_id_t{201 + column});
}

} // namespace

TEST_CASE("DP hit testing and area selection keep stage-local lanes together",
          "[unit][core][interaction]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.lane_layouts.front().layout = {
        .profile_id = "dp-test",
        .lanes = {{.id = lane_id_t{1}, .name = "P1 key 1", .stage = stage_group_t::left,
                   .display_order = 0},
                  {.id = lane_id_t{2}, .name = "P1 key 2", .stage = stage_group_t::left,
                   .display_order = 1},
                  {.id = lane_id_t{3}, .name = "P2 key 1", .stage = stage_group_t::right,
                   .display_order = 0},
                  {.id = lane_id_t{4}, .name = "P2 key 2", .stage = stage_group_t::right,
                   .display_order = 1}},
        .split_stage = true,
        .split_after_column = 2};
    for (std::uint64_t i = 1; i <= 4; ++i)
        chart.measures.front().notes.push_back({.id = object_id_t{200 + i},
                                               .position = {measure_id_t{1}, 240},
                                               .lane = lane_id_t{i}});
    auto history = document_history_t::from(std::move(song));
    constexpr std::array snaps{std::uint64_t{4}};
    const auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1},
                                              {measure_id_t{1}, 0}, snaps, 4, 192.0);
    REQUIRE(setup);
    const auto built = build_editor_hit_test_index(history.document.charts.front(), 1);
    REQUIRE(std::holds_alternative<editor_hit_test_index_t>(built));
    for (std::uint64_t i = 0; i < 4; ++i) {
        const auto hit = hit_test_editor(
            history.document.charts.front(), std::get<editor_hit_test_index_t>(built), *setup.view,
            {.x_pixels = 125.0 + 50.0 * i, .y_pixels = 48.0,
             .field_left_pixels = 100.0, .field_width_pixels = 200.0});
        check_dp_hit(hit, i);
    }
    auto state = *setup.state;
    REQUIRE(dispatch_editor_action(
        history, state, begin_editor_area_selection_action_t{
                            101.0, 46.0, 100.0, 200.0, editor_area_selection_mode_t::replace, true}));
    REQUIRE(dispatch_editor_action(
        history, state,
        update_editor_area_selection_action_t{.x_pixels = 199.0,
                                              .y_pixels = 50.0,
                                              .pointer_captured = true,
                                              .operation = wormedit::proposal_operation_t::apply}));
    CHECK(state.selected_note_ids() == std::vector<object_id_t>{object_id_t{201}, object_id_t{202}});
}

namespace {
void check_scratch_pick(const document_history_t& history, const editor_interaction_state_t& state,
                        lane_id_t scratch) {
    const auto& chart = history.document.charts.front();
    const auto inspected = inspect_editor_interaction(history, state);
    REQUIRE(std::holds_alternative<editor_interaction_view_model_t>(inspected));
    const auto& viewed = std::get<editor_interaction_view_model_t>(inspected);
    const auto indexed = build_editor_hit_test_index(chart, history.document.revision);
    REQUIRE(std::holds_alternative<editor_hit_test_index_t>(indexed));
    const auto y = editor_position_y_pixels(chart, viewed, {measure_id_t{1}, 240});
    REQUIRE(y);
    const auto hit = hit_test_editor(chart, std::get<editor_hit_test_index_t>(indexed), viewed,
        {.x_pixels = 750, .y_pixels = *y, .field_width_pixels = 800});
    REQUIRE(hit);
    CHECK(hit->lane == scratch);
    CHECK(hit->note == object_id_t{101});
}
void check_scratch_move_commit(document_history_t& history) {
    CHECK(find_note(history, object_id_t{101})->lane == lane_id_t{1});
    CHECK(find_note(history, object_id_t{102})->lane == lane_id_t{3});
    REQUIRE(undo_document_command(history));
    CHECK(find_note(history, object_id_t{101})->lane == lane_id_t{2});
    CHECK(find_note(history, object_id_t{102})->lane == lane_id_t{1});
}
void check_scratch_move_preview(const editor_interaction_result_t& result) {
    REQUIRE(result);
    REQUIRE(result.view->gesture<pending_note_move_gesture_t>());
    const auto& moved = result.view->gesture<pending_note_move_gesture_t>()->preview;
    REQUIRE(moved.size() == 2);
    CHECK(moved[0].lane == lane_id_t{1});
    CHECK(moved[1].lane == lane_id_t{3});
}
}

TEST_CASE("Scratch presentation picking follows SP7 right view without changing chart channels or Undo",
          "[unit][core][interaction][scratch-presentation]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    const auto profile = make_bms_7k_profile();
    chart.lane_layouts.front().layout = profile.layout;
    chart.input_profile = profile.input;
    const auto scratch = std::ranges::find(profile.layout.lanes, lane_role_t::scratch,
                                           &lane_definition_t::role)->id;
    chart.measures.front().notes = {
        {.id = object_id_t{101}, .position = {measure_id_t{1}, 240}, .lane = scratch}};
    auto history = document_history_t::from(std::move(song));
    const auto before = write_native_project(history.document);
    REQUIRE(before.value);
    constexpr std::array snaps{std::uint64_t{4}};
    const auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, profile.layout.lanes.front().id,
        {measure_id_t{1}, 0}, snaps, 4);
    REQUIRE(setup);
    auto state = *setup.state;
    state.viewport_height_pixels = 600;
    state.scratch_on_right = {true, std::nullopt};
    check_scratch_pick(history, state, scratch);
    CHECK(write_native_project(history.document).value == before.value);
    CHECK(history.undo.empty());
}

TEST_CASE("Scratch presentation selected drag translates adjacent visual columns atomically",
          "[unit][core][interaction][gesture][scratch-presentation]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.lane_layouts.front().layout.lanes[1].display_order = 1;
    chart.lane_layouts.front().layout.lanes.push_back(
        {.id = lane_id_t{3}, .name = "Key 3", .display_order = 2});
    chart.measures.front().notes = {
        {.id = object_id_t{101}, .position = {measure_id_t{1}, 240}, .lane = lane_id_t{2}},
        {.id = object_id_t{102}, .position = {measure_id_t{1}, 480}, .lane = lane_id_t{1}}};
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    state.scratch_on_right = {false, std::nullopt};
    state.set_selected_notes({object_id_t{101}, object_id_t{102}});
    REQUIRE(dispatch_editor_action(history, state, begin_note_move_gesture_action_t{object_id_t{101}}));
    check_scratch_move_preview(dispatch_editor_action(history, state,
        update_note_move_gesture_action_t{{measure_id_t{2}, 0}, lane_id_t{1}}));
    CHECK(history.undo.empty());
    REQUIRE(dispatch_editor_action(
        history, state,
        update_note_move_gesture_action_t{.reference_position = {measure_id_t{2}, 0},
                                          .reference_lane = lane_id_t{1},
                                          .operation = wormedit::proposal_operation_t::apply}));
    check_scratch_move_commit(history);
}

namespace {
void require_specialstyle_pick(bool condition) { REQUIRE(condition); }
void check_specialstyle_pick(bool condition) { CHECK(condition); }
}

TEST_CASE("SpecialStyle picking uses complete head fills and excludes the stage gap",
          "[unit][core][interaction][hit-test][scratchpad-specialstyle]") {
    const auto column = GENERATE(std::size_t{7}, std::size_t{8}, std::size_t{15});
    const auto offset = GENERATE(1.0, 8.0, 15.0);
    auto song = make_song();
    const auto profile = make_osu_mania_profile(16, true);
    require_specialstyle_pick(profile.has_value());
    auto& chart = song.charts.front();
    chart.lane_layouts.front().layout = profile->layout;
    chart.measures.front().notes = {{.id = object_id_t{101},
        .position = {measure_id_t{1}, 240}, .lane = lane_id_t{column + 1}}};
    auto history = document_history_t::from(std::move(song));
    constexpr std::array snaps{std::uint64_t{4}};
    const auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1},
        {measure_id_t{1}, 0}, snaps, 4, 384.0);
    require_specialstyle_pick(static_cast<bool>(setup));
    const auto built = build_editor_hit_test_index(history.document.charts.front(), 1);
    require_specialstyle_pick(std::holds_alternative<editor_hit_test_index_t>(built));
    const auto& index = std::get<editor_hit_test_index_t>(built);
    const auto [left, right] = editor_presented_lane_bounds(profile->layout, 16, column, 100, 640, 14);
    auto request = editor_hit_test_request_t{.x_pixels = (left + right) / 2,
        .y_pixels = 48 + offset, .field_left_pixels = 100, .field_width_pixels = 640,
        .note_hit_radius_pixels = 0, .note_head_height_pixels = 16, .split_stage_gutter_pixels = 14};
    const auto hit = hit_test_editor(history.document.charts.front(), index, *setup.view, request);
    require_specialstyle_pick(hit.has_value());
    check_specialstyle_pick(hit->note == object_id_t{101});
    request.x_pixels = 420;
    check_specialstyle_pick(!hit_test_editor(history.document.charts.front(), index, *setup.view, request));
}

TEST_CASE("Picking rejects invalid head and stage geometry",
          "[unit][core][interaction][hit-test][scratchpad-specialstyle]") {
    auto history = document_history_t::from(make_song());
    constexpr std::array snaps{std::uint64_t{4}};
    const auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1},
        {measure_id_t{1}, 0}, snaps, 4, 384.0);
    require_specialstyle_pick(static_cast<bool>(setup));
    const auto built = build_editor_hit_test_index(history.document.charts.front(), 1);
    require_specialstyle_pick(std::holds_alternative<editor_hit_test_index_t>(built));
    const auto& index = std::get<editor_hit_test_index_t>(built);
    const auto invalid = GENERATE(-1.0, std::numeric_limits<double>::quiet_NaN(),
        std::numeric_limits<double>::infinity());
    auto request = editor_hit_test_request_t{.x_pixels = 150, .y_pixels = 48,
        .field_left_pixels = 100, .field_width_pixels = 200, .note_head_height_pixels = invalid};
    check_specialstyle_pick(!hit_test_editor(history.document.charts.front(), index, *setup.view, request));
    request.note_head_height_pixels = 16;
    request.split_stage_gutter_pixels = invalid;
    check_specialstyle_pick(!hit_test_editor(history.document.charts.front(), index, *setup.view, request));
    request.split_stage_gutter_pixels = 200;
    check_specialstyle_pick(!hit_test_editor(history.document.charts.front(), index, *setup.view, request));
}
