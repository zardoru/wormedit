#include "../../src/scripting/lua_generator.h"
#include <wormedit/core/generator.h>
#include <wormedit/core/lane_profiles.h>
#include <wormedit/core/rational.h>
#include <wormedit/core/timing.h>
#include <wormedit/core/timing_links.h>
#include <wormedit/formats/native_project_storage.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <string>
#include <utility>

using namespace wormedit;
using namespace wormedit::scripting;

namespace {

// Two 4/4 measures at 120 BPM with a tap at 3000 ms and a hold from 500 to 1000 ms.
auto timing_history() -> document_history_t {
    auto profile = make_osu_mania_profile(4);
    chart_document_t chart{.id = chart_id_t{2},
        .measures = {{.id = measure_id_t{3}}, {.id = measure_id_t{4}}},
        .lane_layouts = {{.id = object_id_t{5}, .position = {measure_id_t{3}, 0}, .layout = profile->layout}},
        .input_profile = profile->input,
        .bpms = {{.id = object_id_t{6}, .position = {measure_id_t{3}, 0}, .beats_per_minute = {120, 1}}}};
    const auto lane = profile->layout.lanes.front().id;
    chart.measures[0].notes = {{.id = object_id_t{7}, .position = {measure_id_t{3}, 240},
                                .lane = lane, .kind = note_kind_t::hold, .end = local_position_t{measure_id_t{3}, 480}}};
    chart.measures[1].notes = {{.id = object_id_t{8}, .position = {measure_id_t{4}, 480}, .lane = lane}};
    return document_history_t::from({.id = song_id_t{1}, .charts = {std::move(chart)}});
}

auto script(std::string source) -> generator_recipe_t {
    const auto hash = native_project_content_checksum(source);
    return {.api_version = "1", .source_path = "bars.lua", .source_hash = hash, .source = std::move(source),
            .chart = chart_id_t{2}};
}

auto propose(const document_history_t& history, const generator_recipe_t& recipe) -> generator_outcome_t {
    auto output = run_lua_generator(history.document, *history.read_chart(chart_id_t{2}), recipe);
    if (!output.ok()) return {.diagnostics = std::move(output.diagnostics)};
    return generator_preview_t::propose(history, recipe, std::move(output.value));
}

void apply(document_history_t& history, const generator_recipe_t& recipe) {
    const auto proposal = propose(history, recipe);
    INFO((proposal.diagnostics.empty() ? "success" : proposal.diagnostics.front().message));
    REQUIRE(proposal.value);
    REQUIRE(apply_generator(history, *proposal.value).applied);
}

void check_note_time(const document_history_t& history, object_id_t note, double milliseconds) {
    const auto& chart = history.document.charts.front();
    const auto measures = measure_index_t::from(chart);
    const auto timing = timing_index_t::from(chart, {.allow_bounded_clock = true});
    REQUIRE(measures);
    REQUIRE(timing.value);
    const auto time = timing.value->seconds_at(*measures, chart.find_note(note)->position);
    REQUIRE(time.seconds);
    CHECK(static_cast<double>(to_long_double(*time.seconds)) * 1000.0 == Catch::Approx(milliseconds).margin(0.01));
}

// The recipe still owns its only note, which sounds at a time.
void check_owned_note(const document_history_t& history, std::size_t recipe, double milliseconds) {
    const auto& note = history.document.generator_recipes.at(recipe).generated_notes.at(0).value;
    CHECK(*history.document.charts.front().find_note(note.id) == note);
    check_note_time(history, note.id, milliseconds);
}

void check_same_timing(const chart_document_t& actual, const chart_document_t& expected) {
    CHECK(actual.divisions_per_standard_measure == expected.divisions_per_standard_measure);
    CHECK(actual.measures == expected.measures);
    CHECK(actual.bpms == expected.bpms);
}

constexpr auto bars = "return {timing={{from_ms=1000,lines={{ms=1,bpm=0.5},{ms=2,bpm=60000},{ms=97,bpm=30}}}}}";

} // namespace

TEST_CASE("Lua snapshots give notes and measures their time", "[lua-generator][timing-passage]") {
    const auto history = timing_history();
    const auto output = propose(history, script(R"(
local hold, tap = wormedit.notes[1], wormedit.notes[2]
assert(hold.ms == 500 and hold.end_ms == 1000 and tap.ms == 3000 and tap.end_ms == nil)
assert(wormedit.measures[2].start_ms == 2000)
return {notes={}})"));
    INFO((output.diagnostics.empty() ? "success" : output.diagnostics.front().message));
    CHECK(output.value);
}

TEST_CASE("Lua timing lines apply as one command and keep notes in time", "[lua-generator][timing-passage]") {
    auto history = timing_history();
    const auto before = history.document.charts.front();
    apply(history, script(bars));
    CHECK(history.undo.size() == 1);
    CHECK(history.document.charts.front().measures.size() == 6);
    check_note_time(history, object_id_t{8}, 3000);

    const auto written = history.document.charts.front();
    apply(history, history.document.generator_recipes.front());
    CHECK(history.document.charts.front().measures.size() == written.measures.size());
    check_note_time(history, object_id_t{8}, 3000);

    REQUIRE(undo_document_command(history));
    REQUIRE(undo_document_command(history));
    check_same_timing(history.document.charts.front(), before);
}

TEST_CASE("Lua timing lines move the notes generators own without breaking them", "[lua-generator][timing-passage]") {
    auto history = timing_history();
    const auto notes = script("return {notes={{key='a',measure='4',row=0,lane=wormedit.lane_profile[1].lanes[2].id}}}");
    apply(history, notes);
    apply(history, script(std::string{"local bars = (function() "} + bars + " end)()\n" +
        "bars.notes = {{key='b',measure='4',row=240,lane=wormedit.lane_profile[1].lanes[3].id}}\nreturn bars"));

    REQUIRE(history.document.generator_recipes.size() == 2);
    check_owned_note(history, 0, 2000);
    check_owned_note(history, 1, 2500);
}

TEST_CASE("Lua timing lines leave an edited generator's record alone", "[lua-generator][timing-passage]") {
    auto history = timing_history();
    apply(history, script("return {notes={{key='a',measure='4',row=0,lane=wormedit.lane_profile[1].lanes[2].id}}}"));
    const auto generated = history.document.generator_recipes.front().generated_notes.front().value;
    history.document.charts.front().find_note(generated.id)->label = "manual";
    apply(history, script(bars));
    CHECK(history.document.generator_recipes.front().generated_notes.front().value == generated);
}

TEST_CASE("Lua timing lines reject malformed values", "[lua-generator][timing-passage][negative]") {
    const auto source = GENERATE("return {timing={{from_ms=0}}}",
        "return {timing={{from_ms=0,lines={}}}}",
        "return {timing={{from_ms=0,lines={{ms=0,bpm=60}}}}}",
        "return {timing={{from_ms=0,lines={{ms=1,bpm=-60}}}}}",
        "return {timing={{from_ms=0,lines={{ms=1,bpm=60,rows=4}}}}}",
        "return {timing={{from_ms=-5,lines={{ms=1,bpm=60}}}}}");
    CHECK_FALSE(propose(timing_history(), script(source)).value);
}

TEST_CASE("Lua timing lines do not change timing that another difficulty follows", "[lua-generator][timing-passage][negative]") {
    auto history = timing_history();
    auto follower = history.document.charts.front();
    follower.id = chart_id_t{50};
    follower.timing_links.value(timing_category_t::bpm) = timing_category_link_t{.source = chart_id_t{2}};
    history.document.charts.push_back(std::move(follower));
    CHECK_FALSE(propose(history, script(bars)).value);
}
