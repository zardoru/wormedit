#include "interaction_test_fixture.h"
#include <wormedit/core/timing_lane_catalog.h>
#include <wormedit/core/interaction_cursor_pose.h>
#include <wormedit/core/interaction_queries.h>
#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/formats/native_project.h>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <string>
#include <utility>

using namespace wormedit;
using namespace wormedit::interaction_test;

namespace {
void t475_check(bool value) { CHECK(value); }
void t475_require(bool value) { REQUIRE(value); }

auto t475_views_match(const editor_interaction_view_model_t& a,
                      const editor_interaction_view_model_t& b) -> bool {
    return a.chart == b.chart && a.active_lane == b.active_lane &&
        a.active_lane_name == b.active_lane_name && a.cursor == b.cursor &&
        a.virtual_bms_cursor_row == b.virtual_bms_cursor_row && a.cursor_subrow == b.cursor_subrow &&
        a.active_snap_denominator == b.active_snap_denominator && a.snap_enabled == b.snap_enabled &&
        a.y_lock == b.y_lock && a.supported_snap_denominators == b.supported_snap_denominators &&
        a.document_revision == b.document_revision &&
        a.pixels_per_standard_measure == b.pixels_per_standard_measure &&
        a.viewport_scroll_pixels == b.viewport_scroll_pixels &&
        a.viewport_height_pixels == b.viewport_height_pixels &&
        a.fixed_cursor_screen_y_pixels == b.fixed_cursor_screen_y_pixels &&
        a.active_gesture == b.active_gesture &&
        a.retained_selection_range == b.retained_selection_range &&
        a.retained_canvas_selection_range == b.retained_canvas_selection_range &&
        a.selected_canvas_measure == b.selected_canvas_measure &&
        a.selected_notes == b.selected_notes && a.selected_objects == b.selected_objects;
}

auto t475_results_match(
    const std::variant<editor_interaction_view_model_t, diagnostic_list_t>& a,
    const std::variant<editor_interaction_view_model_t, diagnostic_list_t>& b) -> bool {
    if (a.index() != b.index()) return false;
    if (const auto* view = std::get_if<editor_interaction_view_model_t>(&a))
        return t475_views_match(*view, std::get<editor_interaction_view_model_t>(b));
    const auto& left = std::get<diagnostic_list_t>(a);
    const auto& right = std::get<diagnostic_list_t>(b);
    if (left.size() != right.size()) return false;
    for (std::size_t i = 0; i < left.size(); ++i) {
        if (left[i].code != right[i].code || left[i].message != right[i].message) return false;
    }
    return true;
}

auto t475_retained_matches_legacy(document_history_t& history,
    const editor_interaction_state_t& state, editor_measure_geometry_t geometry) -> bool {
    return t475_results_match(inspect_editor_interaction(history, state, geometry),
                              inspect_editor_interaction(history, state));
}
} // namespace

TEST_CASE("retained interaction geometry matches exact views as selection and previews change",
          "[unit][core][interaction][geometry]") {
    auto song = make_song();
    song.charts.front().measures.front().notes.push_back({
        .id = object_id_t{77}, .position = {measure_id_t{1}, 480}, .lane = lane_id_t{1}});
    auto history = document_history_t::from(std::move(song));
    auto state = make_state(history);
    state.viewport_height_pixels = 400;
    state.pixels_per_standard_measure = 400;
    const auto& chart = history.document.charts.front();
    const auto index = measure_index_t::from(chart).value();
    auto geometry = editor_measure_geometry_t{chart.id, history.document.revision, &index};
    t475_check(t475_retained_matches_legacy(history, state, geometry));

    history.document.charts.front().lane_layouts.front().layout.lanes.front().name = "Renamed key";
    ++history.document.revision;
    const auto layout_index = measure_index_t::from(chart).value();
    geometry = {chart.id, history.document.revision, &layout_index};
    t475_check(t475_retained_matches_legacy(history, state, geometry));

    state.cursor = {measure_id_t{2}, 240};
    state.active_lane = lane_id_t{2};
    state.pixels_per_standard_measure = 320;
    state.viewport_scroll_pixels = 40;
    t475_require(static_cast<bool>(dispatch_editor_action(history, state,
        select_editor_notes_action_t{{object_id_t{77}}})));
    t475_check(t475_retained_matches_legacy(history, state, geometry));

    t475_require(static_cast<bool>(dispatch_editor_action(history, state,
        begin_hold_action_t{{measure_id_t{1}, 720}})));
    t475_require(static_cast<bool>(dispatch_editor_action(history, state,
        update_hold_preview_action_t{{measure_id_t{2}, 240}})));
    const auto retained = inspect_editor_interaction(history, state, geometry);
    t475_require(std::holds_alternative<editor_interaction_view_model_t>(retained));
    t475_check(std::get<editor_interaction_view_model_t>(retained).hold() != nullptr);
    t475_check(t475_retained_matches_legacy(history, state, geometry));
    t475_check(t475_retained_matches_legacy(history, state, geometry));
}

TEST_CASE("missing and stale retained interaction geometry falls back to exact inspection",
          "[unit][core][interaction][geometry]") {
    auto history = document_history_t::from(make_song());
    auto state = make_state(history);
    const auto& chart = history.document.charts.front();
    const auto index = measure_index_t::from(chart).value();
    const editor_measure_geometry_t valid{chart.id, history.document.revision, &index};
    t475_check(t475_retained_matches_legacy(history, state,
        {chart.id, history.document.revision, nullptr}));
    t475_check(t475_retained_matches_legacy(history, state,
        {chart_id_t{99}, history.document.revision, &index}));
    t475_check(t475_retained_matches_legacy(history, state,
        {chart.id, history.document.revision + 1, &index}));

    state.active_lane = lane_id_t{99};
    const auto exact_error = inspect_editor_interaction(history, state);
    t475_require(std::holds_alternative<diagnostic_list_t>(exact_error));
    t475_check(t475_results_match(inspect_editor_interaction(history, state, valid), exact_error));
}

namespace {
void check_timing_catalog(bool condition) { REQUIRE(condition); }
}
TEST_CASE("Timing lane catalog maps every selection kind explicitly", "[core][catalog]") {
    for (const auto& lane : timing_lanes) {
        check_timing_catalog(timing_lane_for_selection(lane.selection_kind) == lane.kind);
        check_timing_catalog(selection_kind_for_timing_lane(lane.kind) == lane.selection_kind);
        check_timing_catalog(!lane.label.empty() && !lane.short_label.empty());
    }
    const std::array non_timing{editor_selection_object_kind_t::note, editor_selection_object_kind_t::bgm_event,
        editor_selection_object_kind_t::bga_event, editor_selection_object_kind_t::bookmark,
        editor_selection_object_kind_t::section, editor_selection_object_kind_t::bar_line};
    check_timing_catalog(non_timing.size() + timing_lanes.size() == editor_selection_object_kind_count);
    for (const auto kind : non_timing) check_timing_catalog(!timing_lane_for_selection(kind));
    check_timing_catalog(!timing_lane_for_selection(static_cast<editor_selection_object_kind_t>(100)));
    check_timing_catalog(!selection_kind_for_timing_lane(static_cast<timing_lane_kind_t>(100)));
}

namespace {
void check_replaced_project_duration(const editor_interaction_result_t& result,
                                     const document_history_t& history) {
    CHECK(result.accepted);
    CHECK(history.undo.size() == 1);
    CHECK(history.document.charts.front().measures.front().notes.front().end ==
          local_position_t{measure_id_t{1}, 480});
}
} // namespace

TEST_CASE("pointer gesture clocks preserve equal-revision project replacement and equality",
          "[core][interaction][gesture-stamp]") {
    auto song = make_song();
    song.charts.front().measures.front().notes = {{.id = object_id_t{101},
        .position = {measure_id_t{1}, 0}, .lane = lane_id_t{1}, .kind = note_kind_t::hold,
        .end = local_position_t{measure_id_t{1}, 240}}};
    auto history = document_history_t::from(std::move(song));
    auto original = make_state(history);
    REQUIRE(dispatch_editor_action(history, original,
                                   begin_note_duration_gesture_action_t{object_id_t{101}}));
    REQUIRE(original.gesture<pending_note_duration_gesture_t>());
    history.document.id = song_id_t{99};
    auto replacement = make_state(history);
    REQUIRE(dispatch_editor_action(history, replacement,
                                   begin_note_duration_gesture_action_t{object_id_t{101}}));
    CHECK(original.active_gesture == replacement.active_gesture);
    const auto applied = dispatch_editor_action(history, original,
        update_note_duration_gesture_action_t{.reference_end = {measure_id_t{1}, 480},
                                              .operation = proposal_operation_t::apply});
    check_replaced_project_duration(applied, history);
}

TEST_CASE("interaction results retain view failures and command effects", "[core][interaction][result]") {
    auto history = document_history_t::from(make_song());
    auto state = make_state(history);
    const auto ready = editor_interaction_result_t::from(history, state, true);
    CHECK((ready.accepted && ready.document_changed && ready.view && ready.diagnostics.empty()));

    state.chart = chart_id_t{999};
    const auto failed = editor_interaction_result_t::from(history, state, true);
    REQUIRE_FALSE(failed.diagnostics.empty());
    CHECK_FALSE((failed.accepted || failed.view || !failed.document_changed));

    // Cancellation is accepted even when the previous view cannot be recovered.
    const auto cancelled = dispatch_editor_action(history, state, cancel_editor_gesture_action_t{});
    CHECK((cancelled.accepted && !cancelled.view &&
           cancelled.diagnostics.size() == failed.diagnostics.size() &&
           cancelled.diagnostics.front().message == failed.diagnostics.front().message));
}

TEST_CASE("Failure view attachment preserves diagnostics and existing results",
          "[core][interaction][failure-view]") {
    auto history = document_history_t::from(make_song());
    auto state = make_state(history);
    const diagnostic_list_t diagnostics{error(diagnostic_code_t::invalid_id, "first failure"),
                                        error(diagnostic_code_t::collision, "second failure")};
    editor_interaction_result_t result{.diagnostics = diagnostics};
    result.ensure_view(history, state);
    feedback_require(result.view);
    feedback_check(!(result.accepted));
    feedback_check(result.diagnostics == diagnostics);
    feedback_check(result.view->cursor == state.cursor);
    const auto original_cursor = state.cursor;
    place_cursor_at(state, {measure_id_t{1}, 0});
    result.ensure_view(history, state);
    feedback_check(result.view->cursor == original_cursor);

    editor_interaction_result_t accepted{.accepted = true};
    accepted.ensure_view(history, state);
    feedback_check(!(accepted.view));
    state.chart = chart_id_t{999};
    editor_interaction_result_t unavailable{.diagnostics = diagnostics};
    unavailable.ensure_view(history, state);
    feedback_check(!(unavailable.view));
    feedback_check(unavailable.diagnostics == diagnostics);
}
