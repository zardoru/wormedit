#include "sys/compose/actions/compose_selection_transform.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/core/interaction_state.h>
#include <wormedit/core/command.h>
#include <wormedit/core/selection_transform.h>
#include <algorithm>
#include <array>
#include <vector>

using namespace wormedit;
using namespace wormedit::sys;

namespace {

auto transform_song() -> song_document_t {
    song_document_t song{
        .id = song_id_t{1},
        .revision = 1,
        .charts = {{
            .id = chart_id_t{2},
            .divisions_per_standard_measure = 960,
            .measures = {{.id = measure_id_t{3},
                          .notes = {{.id = object_id_t{40},
                                     .position = {measure_id_t{3}, 0},
                                     .lane = lane_id_t{1},
                                     .kind = note_kind_t::tap}}},
                         {.id = measure_id_t{4}}},
            .lane_layouts =
                {{.id = object_id_t{21},
                  .position = {measure_id_t{3}, 0},
                  .layout = {.profile_id = "three",
                             .lanes = {{.id = lane_id_t{1}, .name = "A", .display_order = 0},
                                       {.id = lane_id_t{2}, .name = "B", .display_order = 1},
                                       {.id = lane_id_t{3}, .name = "C", .display_order = 2}}}}},
            .input_profile = {.profile_id = "three",
                              .bindings = {{.key = physical_key_t::digit_1, .lane = lane_id_t{1}}}},
        }},
    };
    REQUIRE(validate_document(song).empty());
    return song;
}

struct fixture_t {
    document_history_t history{document_history_t::from(transform_song())};
    editor_interaction_state_t state;

    fixture_t() {
        constexpr std::array snaps{std::uint64_t{4}};
        auto setup = editor_interaction_state_t::from(history, chart_id_t{2}, lane_id_t{1},
                                             local_position_t{measure_id_t{3}, 0}, snaps, 4, 192.0);
        REQUIRE(setup);
        state = std::move(*setup.state);
        state.set_selected_notes({object_id_t{40}});
    }

    auto note() const -> const note_t& { return history.document.charts[0].measures[0].notes[0]; }

    auto transform(std::string_view id, notification_severity_t* severity = nullptr) -> std::string {
        const auto rows = selection_transforms();
        const auto row = std::ranges::find(rows, id, &selection_transform_t::id);
        REQUIRE(row != rows.end());
        return apply_selection_transform(history, state, *row, 1, severity);
    }
};

} // namespace

TEST_CASE("rotating left wraps the first key and undoes", "[sys][selection-transform]") {
    fixture_t fixture;
    REQUIRE(fixture.transform("rotate-left") == "Selection rotated.");
    CHECK(fixture.note().lane == lane_id_t{3});
    REQUIRE(undo_document_command(fixture.history));
    CHECK(fixture.note().lane == lane_id_t{1});
}

TEST_CASE("mirror and rotate move the selected note", "[sys][selection-transform]") {
    fixture_t fixture;
    CHECK(fixture.transform("mirror-lanes") == "Selection mirrored.");
    CHECK(fixture.note().lane == lane_id_t{3});
    CHECK(fixture.transform("rotate-right") == "Selection rotated.");
    CHECK(fixture.note().lane == lane_id_t{1});
}

TEST_CASE("shift moves the selection by one snap step", "[sys][selection-transform]") {
    fixture_t fixture;
    CHECK(fixture.transform("shift-later") == "Selection shifted by one snap step.");
    CHECK(fixture.history.document.charts[0].measures[0].notes[0].position.row == 240);
}

TEST_CASE("authored shift steps by the selection's own measure", "[sys][selection-transform][authored-snap]") {
    fixture_t fixture;
    auto song = transform_song();
    song.charts[0].measures[0].definition = {{5, 4}, meter_t{5, 4}};
    fixture.history = document_history_t::from(song);
    fixture.state.active_snap_space = quantization_space_t::authored_measure;
    CHECK(fixture.transform("shift-later") == "Selection shifted by one snap step.");
    // A quarter of the 1200-row 5/4 measure, not of a standard measure.
    CHECK(fixture.note().position.row == 300);
}

TEST_CASE("transforms need a selection", "[sys][selection-transform]") {
    fixture_t fixture;
    fixture.state.clear_object_selection();
    CHECK(fixture.transform("mirror-lanes") == "Select notes before transforming them.");
}

TEST_CASE("a time mirror of one tap changes nothing", "[sys][selection-transform]") {
    fixture_t fixture;
    // One tap alone is already symmetrical in time.
    auto severity = notification_severity_t::warning;
    CHECK(fixture.transform("mirror-time", &severity) == "The selection is already symmetrical in time.");
    CHECK(severity == notification_severity_t::info);
    CHECK(fixture.history.undo.empty());
}

TEST_CASE("a random transform moves the note and undoes", "[sys][selection-transform]") {
    fixture_t fixture;
    auto severity = notification_severity_t::warning;
    CHECK(fixture.transform(GENERATE("random-lanes", "s-random-lanes"), &severity) ==
          "Selection shuffled. Run it again for another draw.");
    CHECK(severity == notification_severity_t::success);
    CHECK(fixture.note().lane != lane_id_t{1});
    REQUIRE(undo_document_command(fixture.history));
    CHECK(fixture.note().lane == lane_id_t{1});
}

TEST_CASE("undoing an edit keeps the selection, without objects that no longer exist",
          "[sys][selection-transform][selection-history]") {
    fixture_t fixture;
    REQUIRE(fixture.transform("mirror-lanes") == "Selection mirrored.");
    REQUIRE(apply_editor_history(fixture.history, fixture.state, true).changed);
    CHECK(fixture.state.selected_note_ids() == std::vector{object_id_t{40}});

    auto song = fixture.history.document;
    song.charts[0].measures[0].notes.push_back({.id = object_id_t{41},
        .position = {measure_id_t{3}, 240}, .lane = lane_id_t{2}});
    REQUIRE(commit_document_command(fixture.history, std::move(song), "Add note"));
    fixture.state.set_selected_notes({object_id_t{40}, object_id_t{41}});
    REQUIRE(apply_editor_history(fixture.history, fixture.state, true).changed);
    CHECK(fixture.state.selected_note_ids() == std::vector{object_id_t{40}});
}
