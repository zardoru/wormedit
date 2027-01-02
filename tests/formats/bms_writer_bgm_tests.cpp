#include "bms_writer_test_fixture.h"
#include "formats/bms_writer_internal.h"

#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/core/note_to_bgm.h>
#include <wormedit/core/resource_assignment.h>
#include <wormedit/formats/bms.h>
#include <wormedit/formats/bms_writer.h>
#include <wormedit/formats/conversion.h>
#include <wormedit/formats/native_project.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace wormedit::bms_writer_test;

TEST_CASE("virtual BMS #999 remains sparse until an edit and round-trips its measure number",
          "[unit][format][bms][writer][virtual-canvas]") {
    constexpr std::string_view source =
        "#PLAYER 1\n#TITLE Virtual extent\n#WAV01 click.wav\n#00002:1/2\n#00011:01\n";
    auto imported = parse(source, {.lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(imported.value.song);
    REQUIRE(imported.value.song->charts.size() == 1);
    REQUIRE(imported.value.song->charts.front().measures.size() == 1);
    const auto lane = imported.value.song->charts.front().measures.front().notes.front().lane;
    const auto sound = imported.value.song->charts.front().measures.front().notes.front().sound;
    REQUIRE(sound);
    const auto untouched = wormedit::write_bms_legacy_witness(*imported.value.song);
    REQUIRE(untouched.value);
    CHECK(*untouched.value == source);

    auto history = wormedit::document_history_t::from(std::move(*imported.value.song));
    constexpr std::array snaps{std::uint64_t{4}};
    auto setup = wormedit::editor_interaction_state_t::from(
        history, history.document.charts.front().id, lane,
        {history.document.charts.front().measures.front().id, 0}, snaps, 4);
    REQUIRE(setup);
    auto state = std::move(*setup.state);
    const auto placed = wormedit::dispatch_editor_action(
        history, state, wormedit::place_virtual_bms_tap_action_t{958'560, lane, *sound});
    REQUIRE(placed);
    REQUIRE(history.document.charts.front().measures.size() == 1'000);
    REQUIRE(history.document.charts.front().measures.back().notes.front().sound == sound);

    const auto written = wormedit::write_bms_legacy_witness(history.document);
    REQUIRE(written.value);
    CHECK(written.ok());
    CHECK(written.value->find("#99911:01") != std::string::npos);
    CHECK(written.value->find("#998") == std::string::npos);
    CHECK(written.value->find("#500") == std::string::npos);
    const auto reloaded = parse(*written.value, {.lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(reloaded.value.song);
    REQUIRE(reloaded.value.song->charts.front().measures.size() == 1'000);
    REQUIRE(reloaded.value.song->charts.front().measures.back().notes.size() == 1);
    CHECK(reloaded.value.song->charts.front().measures.back().notes.front().position.row == 0);
    CHECK((reloaded.value.song->charts.front().measures.front().definition.length ==
           wormedit::rational_t{1, 2}));
    REQUIRE(wormedit::undo_document_command(history));
    REQUIRE(history.document.charts.front().measures.size() == 1);
    const auto undone = wormedit::write_bms_legacy_witness(history.document);
    REQUIRE(undone.value);
    CHECK(*undone.value == source);
}

TEST_CASE("virtual BMS BGM and BGA resources export at #999",
          "[unit][format][bms][writer][virtual-canvas]") {
    constexpr std::string_view source =
        "#PLAYER 1\n#TITLE Virtual resources\n#WAV01 click.wav\n#BMP01 bg.png\n"
        "#00011:01\n";
    const auto imported = parse(source, {.lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(imported.value.song);
    for (const auto kind : {wormedit::resource_placement_kind_t::bgm_event,
                            wormedit::resource_placement_kind_t::bga_background}) {
        const auto wanted_namespace = kind == wormedit::resource_placement_kind_t::bgm_event
                                          ? "WAV"
                                          : "BMP";
        const auto resource = std::ranges::find_if(imported.value.song->resources,
                                                   [&](const auto& entry) {
            return std::ranges::any_of(entry.target_identities, [&](const auto& identity) {
                return identity.family == wormedit::format_family_t::bms &&
                       identity.namespace_name == wanted_namespace &&
                       identity.identifier == "01";
            });
        });
        REQUIRE(resource != imported.value.song->resources.end());
        auto history = wormedit::document_history_t::from(*imported.value.song);
        const auto placed = wormedit::apply_virtual_bms_resource_placement(
            history,
            {.chart = history.document.charts.front().id,
             .resource = resource->id,
             .canvas_row = 959'040,
             .kind = kind});
        REQUIRE(placed);
        const auto written = wormedit::write_bms_legacy_witness(history.document);
        REQUIRE(written.value);
        CHECK(written.ok());
        CHECK(written.value->find(kind == wormedit::resource_placement_kind_t::bgm_event
                                      ? "#99901:01"
                                      : "#99904:01") != std::string::npos);
        CHECK(written.value->find("#998") == std::string::npos);
        const auto reloaded = parse(*written.value,
                                    {.lane_profile_id = "bme-7k-outside-scratch"});
        REQUIRE(reloaded.value.song);
        REQUIRE(reloaded.value.song->charts.front().measures.size() == 1'000);
        if (kind == wormedit::resource_placement_kind_t::bgm_event) {
            CHECK(reloaded.value.song->charts.front().measures.back().bgm_events.size() == 1);
        } else {
            CHECK(reloaded.value.song->charts.front().bga_events.size() == 1);
            CHECK(reloaded.value.song->charts.front().bga_events.front().position.measure ==
                  reloaded.value.song->charts.front().measures.back().id);
        }
    }
}

TEST_CASE("moved BGM event exports in virtual BMS measure #999",
          "[unit][format][bms][writer][virtual-canvas][bgm-move]") {
    constexpr std::string_view source =
        "#PLAYER 1\n#TITLE Move BGM\n#WAV01 click.wav\n#00001:01\n";
    const auto imported = parse(source, {.lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(imported.value.song);
    const auto& source_chart = imported.value.song->charts.front();
    REQUIRE(source_chart.measures.front().bgm_events.size() == 1);
    const auto event = source_chart.measures.front().bgm_events.front().id;
    auto history = wormedit::document_history_t::from(*imported.value.song);
    REQUIRE(wormedit::apply_virtual_bms_bgm_event_move(
        history,
        {.chart = source_chart.id, .event = event, .canvas_row = 959'040}));
    const auto written = wormedit::write_bms_legacy_witness(history.document);
    REQUIRE(written.value);
    CHECK(written.ok());
    CHECK(written.value->find("#99901:01") != std::string::npos);
    CHECK(written.value->find("#00001:01") == std::string::npos);
    CHECK(written.value->find("#998") == std::string::npos);
    const auto reloaded = parse(*written.value,
                                {.lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(reloaded.value.song);
    REQUIRE(reloaded.value.song->charts.front().measures.size() == 1'000);
    CHECK(reloaded.value.song->charts.front().measures.back().bgm_events.size() == 1);
}

TEST_CASE("Deleting a selected imported BGM event updates repeated BMS channel lines",
          "[unit][format][bms][writer][interaction][delete]") {
    constexpr std::string_view source =
        "#PLAYER 1\n#TITLE BGM deletion\n#BPM 120\n"
        "#WAV01 first.wav\n#WAV02 second.wav\n"
        "#00001:01\n#00001:02\n";
    const auto imported = parse(source, {.lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(imported.value.song);
    REQUIRE(imported.ok());
    auto history = wormedit::document_history_t::from(*imported.value.song);
    const auto& chart = history.document.charts.front();
    REQUIRE(chart.measures.front().bgm_events.size() == 2);
    const auto removed = chart.measures.front().bgm_events.front().id;
    const auto retained = chart.measures.front().bgm_events.back().id;
    const auto lane = chart.lane_layouts.front().layout.lanes.front().id;
    const std::array snaps{std::uint64_t{1}};
    const auto setup = wormedit::editor_interaction_state_t::from(
        history, chart.id, lane, {chart.measures.front().id, 0}, snaps, 1);
    REQUIRE(setup);
    auto state = *setup.state;
    REQUIRE(wormedit::dispatch_editor_action(
        history, state,
        wormedit::select_editor_objects_action_t{
            {{wormedit::editor_selection_object_kind_t::bgm_event, removed}}}));
    REQUIRE(wormedit::dispatch_editor_action(
        history, state, wormedit::delete_editor_selection_action_t{}));
    REQUIRE(history.document.charts.front().measures.front().bgm_events.size() == 1);
    CHECK(history.document.charts.front().measures.front().bgm_events.front().id == retained);
    const auto written = wormedit::write_bms_legacy_witness(
        history.document, {.lane_profile_id = "bme-7k-outside-scratch",
                           .preserve_unchanged_source = false});
    REQUIRE(written.value);
    CHECK(written.ok());
    CHECK(written.value->find("#00001:02") != std::string::npos);
    CHECK(written.value->find("#00001:01") == std::string::npos);
    const auto reparsed = parse(*written.value, {.lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(reparsed.value.song);
    CHECK(reparsed.value.song->charts.front().measures.front().bgm_events.size() == 1);
}

TEST_CASE("BMS writer supports authored BGM lanes across measures", "[unit][format][bms][writer]") {
    auto song = *simple_chart().value.song;
    auto& chart = song.charts.front();
    chart.bgm_source_lanes.push_back({
        .id = wormedit::object_id_t{9001},
        .name = "Authored BGM",
        .source_order = 1,
    });
    chart.bgm_source_lanes.push_back({
        .id = wormedit::object_id_t{9002},
        .name = "Empty editor lane",
        .source_order = 2,
    });
    chart.measures[0].bgm_events.push_back({
        .id = wormedit::object_id_t{9003},
        .position = {chart.measures[0].id, 0},
        .source_lane = wormedit::object_id_t{9001},
        .sound = song.resources.front().id,
    });
    chart.measures[1].bgm_events.push_back({
        .id = wormedit::object_id_t{9004},
        .position = {chart.measures[1].id, chart.measures[1].definition.length.numerator * 120},
        .source_lane = wormedit::object_id_t{9001},
        .sound = song.resources.front().id,
    });

    const auto written = wormedit::write_bms_legacy_witness(
        song, {.lane_profile_id = "bme-7k-outside-scratch", .preserve_unchanged_source = false});
    REQUIRE(written.value.has_value());
    CHECK(written.ok());
    CHECK(has_warning(written, wormedit::bms_write_diagnostic_code_t::lossy_transform));
    CHECK(written.value->find("#00001:01") != std::string::npos);
    CHECK(written.value->find("#00101:0001") != std::string::npos);

    const auto reparsed = parse(*written.value, {.lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(reparsed.value.song.has_value());
    CHECK(reparsed.ok());
    CHECK(reparsed.value.song->charts.front().measures[0].bgm_events.size() == 1);
    // The `00` padding of `#00101:0001` is not an event.
    REQUIRE(reparsed.value.song->charts.front().measures[1].bgm_events.size() == 1);
    CHECK(reparsed.value.song->charts.front().measures[1].bgm_events.front().structural_slot == 1);
}

namespace {

struct bgm_cell_t {
    std::size_t measure{};
    std::size_t column{};
    std::uint64_t row{};
    std::string sound;
    auto operator==(const bgm_cell_t&) const -> bool = default;
};

// Id-independent view of every BGM event: measure, column index, row and sound.
auto bgm_cells(const wormedit::song_document_t& song) -> std::vector<bgm_cell_t> {
    const auto& chart = song.charts.front();
    std::vector<bgm_cell_t> cells;
    for (std::size_t measure = 0; measure < chart.measures.size(); ++measure) {
        for (const auto& event : chart.measures[measure].bgm_events) {
            const auto lane = std::ranges::find(chart.bgm_source_lanes, event.source_lane,
                                                &wormedit::bgm_source_lane_t::id);
            REQUIRE(lane != chart.bgm_source_lanes.end());
            std::string sound;
            if (event.sound) {
                sound = std::ranges::find(song.resources, *event.sound,
                                          &wormedit::resource_entry_t::id)->name;
            }
            cells.push_back({measure,
                             static_cast<std::size_t>(lane - chart.bgm_source_lanes.begin()),
                             event.position.row, sound});
        }
    }
    return cells;
}

} // namespace

TEST_CASE("BMS BGM lines share per-measure columns and `00` slots create no events",
          "[unit][format][bms][bgm-columns]") {
    const auto source = read_fixture_text("bms/bgm-columns-per-measure.bms");
    const auto imported = parse(source, {.lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(imported.value.song);
    REQUIRE(imported.ok());
    const auto& chart = imported.value.song->charts.front();
    REQUIRE(chart.measures.size() == 200);
    REQUIRE(chart.bgm_source_lanes.size() == 5);
    for (std::size_t column = 0; column < 5; ++column)
        CHECK(chart.bgm_source_lanes[column].name == "BGM " + std::to_string(column + 1));

    const auto cells = bgm_cells(*imported.value.song);
    CHECK(cells.size() == 602);
    // Even measure 000: three lines, one object each at their first slot.
    CHECK(cells[0] == bgm_cell_t{0, 0, 0, "bgm-a.wav"});
    CHECK(cells[1] == bgm_cell_t{0, 1, 0, "bgm-b.wav"});
    CHECK(cells[2] == bgm_cell_t{0, 2, 0, "bgm-c.wav"});
    // Odd measure 001 starts again at column 1; `0003` puts its object in slot 1 of 2.
    CHECK(cells[3] == bgm_cell_t{1, 0, 0, "bgm-a.wav"});
    CHECK(cells[4] == bgm_cell_t{1, 1, 0, "bgm-b.wav"});
    const auto half = chart.divisions_per_standard_measure / 2;
    CHECK(cells[5] == bgm_cell_t{1, 2, half, "bgm-c.wav"});

    const auto busiest = std::ranges::count(cells, std::size_t{100}, &bgm_cell_t::measure);
    CHECK(busiest == 5);
    for (const auto& cell : cells) CHECK(cell.column < 5);
}

TEST_CASE("BMS BGM columns export byte-identically unedited and keep each line's grid when edited",
          "[unit][format][bms][writer][bgm-columns]") {
    const auto source = read_fixture_text("bms/bgm-columns-per-measure.bms");
    const auto imported = parse(source, {.lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(imported.value.song);

    const auto unedited =
        wormedit::write_bms_legacy_witness(*imported.value.song, {.lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(unedited.value);
    CHECK(*unedited.value == source);

    const auto normalized = wormedit::write_bms_legacy_witness(
        *imported.value.song,
        {.lane_profile_id = "bme-7k-outside-scratch", .preserve_unchanged_source = false});
    REQUIRE(normalized.value);
    CHECK(normalized.ok());
    const auto find = [&](std::string_view text) { return normalized.value->find(text); };
    // Each line keeps its original subdivision, in column order within the measure.
    REQUIRE(find("#00101:01\n") != std::string::npos);
    REQUIRE(find("#00101:0200\n") != std::string::npos);
    REQUIRE(find("#00101:0003\n") != std::string::npos);
    CHECK(find("#00101:01\n") < find("#00101:0200\n"));
    CHECK(find("#00101:0200\n") < find("#00101:0003\n"));
    CHECK(find("#10001:0001\n") != std::string::npos);

    const auto reparsed =
        parse(*normalized.value, {.lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(reparsed.value.song);
    CHECK(reparsed.ok());
    CHECK(reparsed.value.song->charts.front().bgm_source_lanes.size() == 5);
    CHECK(bgm_cells(*reparsed.value.song) == bgm_cells(*imported.value.song));
}

TEST_CASE("BMS warns when a measure has more BGM lines than BMSE allows",
          "[unit][format][bms][bgm-columns][negative]") {
    std::string source = "#PLAYER 1\n#TITLE Crowded\n#BPM 120\n#WAV01 a.wav\n";
    for (int line = 0; line < 130; ++line) source += "#00001:01\n";
    const auto imported = parse(source, {.lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(imported.value.song);
    CHECK(imported.ok());
    CHECK(imported.value.song->charts.front().bgm_source_lanes.size() == 130);
    CHECK(std::ranges::any_of(imported.diagnostics, [](const auto& diagnostic) {
        return diagnostic.severity == wormedit::diagnostic_severity_t::warning &&
               diagnostic.message.find("128 BGM lines") != std::string::npos;
    }));
}

TEST_CASE("BGM hold export loss respects strict and warning conversion policies",
          "[unit][format][bms][writer][t423-codec]") {
    auto imported = parse("#PLAYER 1\n#BPM 120\n#WAV01 kick.wav\n#00051:0101\n",
                          {.lane_profile_id = "bme-7k-outside-scratch"});
    require_bms_export(imported.value.song);
    auto history = wormedit::document_history_t::from(*imported.value.song);
    const auto chart = history.document.charts.front().id;
    const std::array ids{history.document.charts.front().measures.front().notes.front().id};
    require_bms_export(wormedit::move_notes_to_bgm(history,
                                                 chart, ids, std::nullopt));
    wormedit::conversion_request_t request;
    request.target = wormedit::format_family_t::bms;
    request.chart = chart;
    const auto strict = wormedit::convert_document(history.document, request);
    CHECK(strict.has_errors());
    CHECK(strict.outputs.empty());
    request.loss_policy = wormedit::loss_policy_t::warn;
    const auto warning = wormedit::convert_document(history.document, request);
    for (const auto& diagnostic : warning.diagnostics) UNSCOPED_INFO(diagnostic.message);
    CHECK_FALSE(warning.has_errors());
    require_bms_export(warning.outputs.size() == 1);
    CHECK(warning.outputs.front().bytes.find("#00001:01") != std::string::npos);
    CHECK_FALSE(warning.diagnostics.empty());
}
