#include "interaction_test_fixture.h"
#include <wormedit/core/interaction_cursor_pose.h>
#include <wormedit/core/interaction_queries.h>
#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/formats/native_project.h>
#include "sys/compose/compose_playhead_cursor.h"
#include "sys/audio/inline_preview_cursor.h"
#include "sys/audio/preview_cursor_frame.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <source_location>
#include <string>
#include <utility>

using namespace wormedit;
using namespace wormedit::interaction_test;

TEST_CASE("Chart preview starts at the fractional cursor instead of its snapped row",
          "[unit][core][interaction][fractional-preview]") {
    auto song = make_song();
    auto& chart = song.charts.front();
    chart.bpms.push_back({.id = object_id_t{900}, .position = {measure_id_t{1}, 0},
                         .beats_per_minute = {120, 1}});
    const auto timing = timing_index_t::from(chart);
    expect_cursor_gesture(bool(timing.value));
    const local_position_t cursor{measure_id_t{1}, 480};
    expect_cursor_gesture(sys::preview_cursor_frame(chart, *timing.value, cursor) ==
                         std::variant<std::uint64_t, std::string>{std::uint64_t{44'100}});
    expect_cursor_gesture(sys::preview_cursor_frame(chart, *timing.value, cursor, 7.25) ==
                         std::variant<std::uint64_t, std::string>{std::uint64_t{44'766}});
    expect_cursor_gesture(sys::preview_cursor_frame(chart, *timing.value, cursor, -7.25) ==
                         std::variant<std::uint64_t, std::string>{std::uint64_t{43'434}});
    expect_cursor_gesture(std::holds_alternative<std::string>(sys::preview_cursor_frame(
        chart, *timing.value, cursor, std::numeric_limits<double>::infinity())));
}

TEST_CASE("Escape restoration returns the Compose cursor to its preplay position",
          "[unit][core][interaction][transport]") {
    auto history = document_history_t::from(make_song());
    auto state = make_state(history);
    const auto original = state.cursor;
    sys::inline_preview_cursor_t preview_cursor;
    preview_cursor.capture(&state);

    REQUIRE(sys::follow_compose_playhead(history, state, 1'200.0, true));
    REQUIRE(state.cursor != original);
    REQUIRE(preview_cursor.restore(history, &state));
    CHECK(state.cursor == original);
    CHECK_FALSE(preview_cursor.restore(history, &state));
}

TEST_CASE("Escape restoration also restores the drawn cursor offset and scroll",
          "[unit][core][interaction][transport]") {
    auto history = document_history_t::from(make_song());
    auto state = make_state(history);
    state.cursor_subrow = 3.5;
    const auto scroll = state.viewport_scroll_pixels;
    sys::inline_preview_cursor_t preview_cursor;
    preview_cursor.capture(&state);

    REQUIRE(sys::follow_compose_playhead(history, state, 1'200.0, true));
    REQUIRE(preview_cursor.restore(history, &state));
    CHECK(state.cursor_subrow == Catch::Approx(3.5));
    CHECK(state.viewport_scroll_pixels == Catch::Approx(scroll));
}

TEST_CASE("preview starts at the cursor time and Compose cursor follows the playhead",
          "[unit][core][interaction][transport]") {
    auto song = make_song();
    song.charts.front().bpms.push_back({.id = object_id_t{200},
                                       .position = {measure_id_t{1}, 0},
                                       .beats_per_minute = {120, 1}});
    auto history = document_history_t::from(std::move(song));
    const auto timing = timing_index_t::from(history.document.charts.front());
    REQUIRE(timing.value);
    const auto start = sys::preview_cursor_frame(
        history.document.charts.front(), *timing.value, {measure_id_t{1}, 480});
    auto state = make_state(history);
    const auto followed = sys::follow_compose_playhead(history, state, 1'200.0, true);
    const auto cursor_after_follow = state.cursor;
    const auto remained = sys::follow_compose_playhead(history, state, 1'319.0, true);
    const std::array checks{
        std::holds_alternative<std::uint64_t>(start),
        std::holds_alternative<std::uint64_t>(start) &&
            std::get<std::uint64_t>(start) == audio::output_sample_rate,
        followed,
        cursor_after_follow == local_position_t{measure_id_t{2}, 240},
        remained,
        state.cursor == cursor_after_follow,
    };
    CHECK(std::ranges::all_of(checks, [](bool value) { return value; }));
}

TEST_CASE("Following audio keeps the cursor at the anchor between snaps and edits clear the offset",
          "[unit][core][interaction][transport]") {
    auto history = document_history_t::from(make_song());
    auto state = make_state(history);
    state.viewport_height_pixels = 400.0;
    const auto& chart = history.document.charts.front();
    const auto index = measure_index_t::from(chart).value();
    const auto pixels_per_row = state.pixels_per_standard_measure / chart.divisions_per_standard_measure;
    for (const double row : {600.3, 600.9, 601.5, 613.77, 700.01}) {
        REQUIRE(sys::follow_compose_playhead(history, state, row, true,
            {chart.id, history.document.revision, &index}, 0.5));
        const auto view = std::get<editor_interaction_view_model_t>(inspect_editor_interaction(history, state));
        const auto cursor_row = static_cast<double>(*index.row_of(view.cursor)) + view.cursor_subrow;
        CHECK(cursor_row * pixels_per_row - view.viewport_scroll_pixels ==
              Catch::Approx(200.0).margin(0.01));
    }
    CHECK(state.cursor_subrow != 0.0);
    REQUIRE(dispatch_editor_action(history, state, move_edit_cursor_action_t{}));
    CHECK(state.cursor_subrow == 0.0);
}

TEST_CASE("Starting playback keeps the cursor where it sits instead of re-anchoring the camera",
          "[unit][core][interaction][transport]") {
    auto history = document_history_t::from(make_song());
    auto state = make_state(history);
    state.viewport_height_pixels = 400.0;
    const auto& chart = history.document.charts.front();
    const auto index = measure_index_t::from(chart).value();
    // Navigate so the cursor rests well away from the 20 percent margin.
    REQUIRE(sys::follow_compose_playhead(history, state, 2'400.0, false,
        {chart.id, history.document.revision, &index}));
    const auto scroll_before = state.viewport_scroll_pixels;
    sys::inline_preview_cursor_t preview_cursor;
    preview_cursor.capture_follow_anchor(history, &state);
    REQUIRE(preview_cursor.follow_anchor_fraction);
    REQUIRE(sys::follow_compose_playhead(history, state, 2'400.0, true,
        {chart.id, history.document.revision, &index}, *preview_cursor.follow_anchor_fraction));
    CHECK(state.viewport_scroll_pixels == Catch::Approx(scroll_before).margin(0.01));
}

TEST_CASE("Compose playback keeps the playhead anchored 20 percent from the chart start",
          "[unit][core][interaction][transport]") {
    auto history = document_history_t::from(make_song());
    auto state = make_state(history);
    state.viewport_height_pixels = 400.0;
    state.pixels_per_standard_measure = 400.0;
    state.viewport_scroll_pixels = 180.0;
    constexpr double pixels_per_row = 400.0 / 960.0;

    REQUIRE(sys::follow_compose_playhead(history, state, 1'200.0, true));
    const auto snapped_cursor = state.cursor;
    CHECK(state.viewport_scroll_pixels == Catch::Approx(1'200.0 * pixels_per_row - 80.0));
    REQUIRE(sys::follow_compose_playhead(history, state, 1'319.0, true));

    CHECK(state.cursor == snapped_cursor);
    CHECK(state.viewport_scroll_pixels == Catch::Approx(1'319.0 * pixels_per_row - 80.0));
    REQUIRE(sys::follow_compose_playhead(history, state, 0.0, true));
    CHECK(state.viewport_scroll_pixels == Catch::Approx(-80.0));
}

TEST_CASE("Paused Compose playback only scrolls once the playhead leaves the comfort band",
          "[unit][core][interaction][transport]") {
    auto history = document_history_t::from(make_song());
    auto state = make_state(history);
    state.viewport_height_pixels = 400.0;
    state.pixels_per_standard_measure = 400.0;
    state.viewport_scroll_pixels = 180.0;

    REQUIRE(sys::follow_compose_playhead(history, state, 1'200.0, false));
    const auto snapped_cursor = state.cursor;
    const auto first_scroll = state.viewport_scroll_pixels;
    REQUIRE(sys::follow_compose_playhead(history, state, 1'319.0, false));

    CHECK(state.cursor == snapped_cursor);
    CHECK(first_scroll == Catch::Approx(180.0));
    CHECK(state.viewport_scroll_pixels == Catch::Approx(180.0 + 119.0 * 400.0 / 960.0));
}

namespace {
void expect_configured_follow(bool value, std::source_location where = std::source_location::current()) {
    INFO("configured follow caller line " << where.line());
    CHECK(value);
}
void require_configured_follow(bool value, std::source_location where = std::source_location::current()) {
    INFO("configured follow requirement caller line " << where.line());
    REQUIRE(value);
}
}
TEST_CASE("configured playback anchor remains inspectable at chart boundaries and after pause", "[unit][core][interaction][transport]") {
    auto history = document_history_t::from(make_song());
    auto state = make_state(history);
    state.viewport_height_pixels = 400;
    state.pixels_per_standard_measure = 400;
    require_configured_follow(sys::follow_compose_playhead(history, state, 0, true, {}, 0.35));
    expect_configured_follow(state.viewport_scroll_pixels == -140);
    expect_configured_follow(state.viewport_minimum_margin_fraction == 0.35);
    expect_configured_follow(std::holds_alternative<editor_interaction_view_model_t>(inspect_editor_interaction(history, state)));
    require_configured_follow(sys::follow_compose_playhead(history, state, 1919, true, {}, 0.35));
    expect_configured_follow(std::abs(state.viewport_scroll_pixels - (1919.0 * 400 / 960 - 140)) < 0.001);
    expect_configured_follow(std::holds_alternative<editor_interaction_view_model_t>(inspect_editor_interaction(history, state)));
    require_configured_follow(sys::follow_compose_playhead(history, state, 0, true, {}, 0.35));
    require_configured_follow(sys::follow_compose_playhead(history, state, 0, false, {}, 0.35));
    // Pausing keeps a playhead already inside the original 20..80% comfort band.
    expect_configured_follow(state.viewport_scroll_pixels == -140);
    state.viewport_scroll_pixels = -20;
    require_configured_follow(sys::follow_compose_playhead(history, state, 0, false, {}, 0.35));
    expect_configured_follow(state.viewport_scroll_pixels == -80);
    const auto moved = dispatch_editor_action(history, state, move_edit_cursor_action_t{interaction_direction_t::forward});
    expect_configured_follow(bool(moved));
    expect_configured_follow(std::holds_alternative<editor_interaction_view_model_t>(inspect_editor_interaction(history, state)));
}
TEST_CASE("invalid configured playback anchors reject without changing interaction state", "[unit][core][interaction][transport]") {
    auto history = document_history_t::from(make_song());
    auto state = make_state(history);
    state.viewport_height_pixels = 400;
    state.pixels_per_standard_measure = 400;
    const auto cursor = state.cursor;
    const auto scroll = state.viewport_scroll_pixels;
    expect_configured_follow(!sys::follow_compose_playhead(history, state, 0, true, {}, 1.1));
    expect_configured_follow(state.cursor == cursor);
    expect_configured_follow(state.viewport_scroll_pixels == scroll);
    expect_configured_follow(state.viewport_minimum_margin_fraction == 0.2);
}

TEST_CASE("configured playback anchors reach both chart ends at zero and one hundred percent", "[unit][core][interaction][transport]") {
    auto history = document_history_t::from(make_song());
    auto state = make_state(history);
    state.viewport_height_pixels = 400;
    state.pixels_per_standard_measure = 400;
    for (const auto fraction : {0.0, 1.0}) {
        require_configured_follow(sys::follow_compose_playhead(history, state, 0, true, {}, fraction));
        expect_configured_follow(state.viewport_scroll_pixels == -400 * fraction);
        expect_configured_follow(std::holds_alternative<editor_interaction_view_model_t>(inspect_editor_interaction(history, state)));
        require_configured_follow(sys::follow_compose_playhead(history, state, 1919, true, {}, fraction));
        expect_configured_follow(std::abs(state.viewport_scroll_pixels - (1919.0 * 400 / 960 - 400 * fraction)) < 0.001);
        expect_configured_follow(std::holds_alternative<editor_interaction_view_model_t>(inspect_editor_interaction(history, state)));
    }
}

TEST_CASE("configured follow publishes its validated margins to scene consumers",
          "[unit][core][interaction][anchor-scene]") {
    auto history = document_history_t::from(make_song());
    auto state = make_state(history);
    state.viewport_height_pixels = 400;
    state.pixels_per_standard_measure = 400;
    for (const double anchor : {0.2, 0.35, 0.1}) {
        require_configured_follow(sys::follow_compose_playhead(history, state, 0, true, {}, anchor));
        const auto inspected = inspect_editor_interaction(history, state);
        require_configured_follow(std::holds_alternative<editor_interaction_view_model_t>(inspected));
        const auto& visible = std::get<editor_interaction_view_model_t>(inspected);
        expect_configured_follow(visible.viewport_minimum_margin_fraction == std::max(0.2, anchor));
        expect_configured_follow(visible.viewport_end_margin_fraction == std::min(0.2, anchor));
        expect_configured_follow(visible.viewport_scroll_pixels == -400 * anchor);
        expect_configured_follow(history.undo.empty());
    }
}

namespace {

auto warp_history() -> document_history_t {
    auto song = make_song();
    song.charts.front().warps.push_back(
        {.id = object_id_t{900}, .span = {{measure_id_t{2}, 240}, {measure_id_t{2}, 720}}});
    return document_history_t::from(std::move(song));
}

} // namespace

TEST_CASE("a warp refuses playable heads but takes fakes and mines",
          "[unit][core][interaction][dead-span]") {
    auto history = warp_history();
    auto state = make_state(history);
    const local_position_t inside{measure_id_t{2}, 480};

    CHECK_FALSE(dispatch_editor_action(history, state, place_tap_action_t{inside}));
    CHECK(note_count(history) == 0);

    state.armed_note_kind = note_kind_t::fake;
    CHECK(dispatch_editor_action(history, state, place_tap_action_t{inside}));
    state.armed_note_kind = note_kind_t::mine;
    CHECK(dispatch_editor_action(history, state,
                                 place_tap_action_t{{measure_id_t{2}, 240}}));
    CHECK(note_count(history) == 2);

    state.armed_note_kind = note_kind_t::tap;
    // The warp's own first and last rows take playable notes.
    CHECK(dispatch_editor_action(history, state, place_tap_action_t{{measure_id_t{2}, 720}}));
    auto edge = warp_history();
    auto edge_state = make_state(edge);
    CHECK(dispatch_editor_action(edge, edge_state, place_tap_action_t{{measure_id_t{2}, 240}}));
    CHECK(dispatch_editor_action(history, state, place_tap_action_t{{measure_id_t{2}, 0}}));
}

TEST_CASE("a hold may end inside a warp but not begin there",
          "[unit][core][interaction][dead-span]") {
    auto history = warp_history();
    auto state = make_state(history);
    state.armed_note_kind = note_kind_t::hold;

    REQUIRE(dispatch_editor_action(history, state, begin_hold_action_t{{measure_id_t{2}, 0}}));
    const auto ended = dispatch_editor_action(
        history, state, commit_hold_action_t{{measure_id_t{2}, 480}});
    REQUIRE(ended);
    REQUIRE(note_count(history) == 1);
    CHECK(history.document.charts.front().measures.back().notes.front().end.has_value());

    auto fresh = warp_history();
    auto fresh_state = make_state(fresh);
    fresh_state.armed_note_kind = note_kind_t::hold;
    REQUIRE(dispatch_editor_action(fresh, fresh_state,
                                   begin_hold_action_t{{measure_id_t{2}, 480}}));
    CHECK_FALSE(dispatch_editor_action(fresh, fresh_state,
                                       commit_hold_action_t{{measure_id_t{2}, 720}}));
    CHECK(note_count(fresh) == 0);
}

TEST_CASE("a fake hold keeps its kind and may begin inside a warp",
          "[unit][core][interaction][dead-span]") {
    auto history = warp_history();
    auto state = make_state(history);
    state.armed_note_kind = note_kind_t::fake;
    REQUIRE(dispatch_editor_action(history, state, begin_hold_action_t{{measure_id_t{2}, 480}}));
    REQUIRE(dispatch_editor_action(history, state,
                                   commit_hold_action_t{{measure_id_t{2}, 720}}));
    REQUIRE(note_count(history) == 1);
    const auto& note = history.document.charts.front().measures.back().notes.front();
    CHECK(note.kind == note_kind_t::fake);
    CHECK(note.end.has_value());
}

TEST_CASE("a rejected note move into a warp ends the gesture without a ghost",
          "[unit][core][interaction][dead-span]") {
    auto history = warp_history();
    auto state = make_state(history);
    REQUIRE(dispatch_editor_action(history, state, place_tap_action_t{{measure_id_t{2}, 0}}));
    const auto id = history.document.charts.front().measures.back().notes.front().id;
    REQUIRE(dispatch_editor_action(history, state, begin_note_move_gesture_action_t{id}));
    const auto released = dispatch_editor_action(
        history, state,
        update_note_move_gesture_action_t{.reference_position = {measure_id_t{2}, 480},
                                          .reference_lane = lane_id_t{1},
                                          .operation = wormedit::proposal_operation_t::apply});
    CHECK_FALSE(released);
    CHECK_FALSE(state.gesture<pending_note_move_gesture_t>() != nullptr);
    CHECK(history.document.charts.front().measures.back().notes.front().position ==
          local_position_t{measure_id_t{2}, 0});
}

TEST_CASE("picking a row drops the sub-row offset a fixed-cursor scroll left",
          "[unit][core][interaction][cursor_write_guard]") {
    auto history = document_history_t::from(make_song());
    auto state = make_state(history);
    state.cursor_subrow = 2.25;
    place_cursor_on_picked_row(state, {measure_id_t{2}, 240});
    CHECK(state.cursor_subrow == 0.0);
    CHECK((state.cursor == local_position_t{measure_id_t{2}, 240}));
}

TEST_CASE("Paused seeks align the chart position with the fixed screen anchor",
          "[unit][core][interaction][cursor][transport]") {
    auto history = document_history_t::from(make_song());
    auto state = make_state(history);
    const auto& chart = history.document.charts.front();
    const auto index = measure_index_t::from(chart).value();
    configure_cursor_viewport(state, 400, editor_field_scroll_direction_t::down);
    REQUIRE(sys::follow_compose_playhead(history, state, 1234.5, false,
        {chart.id, history.document.revision, &index}));
    const auto row = static_cast<double>(*index.row_of(state.cursor)) + state.cursor_subrow;
    CHECK(row * state.pixels_per_standard_measure / chart.divisions_per_standard_measure -
        state.viewport_scroll_pixels == Catch::Approx(80));
    CHECK(state.fixed_cursor_screen_y_pixels == 320);
    CHECK(history.undo.empty());
}
