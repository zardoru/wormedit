#include "../support/temporary_directory.h"
#include "osu_mania_test_fixture.h"

#include <wormedit/formats/native_project.h>
#include <wormedit/formats/osu_mania.h>

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

using namespace wormedit::osu_mania_test;

namespace {

auto check_hitsample_native_roundtrip(const wormedit::song_document_t& source) -> wormedit::song_document_t {
    auto reopened = native_reopen(source);
    const auto unchanged = write_inline(reopened);
    REQUIRE(unchanged.value);
    const auto original = write_inline(source);
    REQUIRE(original.value);
    CHECK(*unchanged.value == *original.value);
    return reopened;
}

void check_edited_hitsample_export(const wormedit::song_document_t& song, const wormedit::note_t& note) {
    const auto written = write_inline(song);
    REQUIRE(written.value);
    const auto again = parse_inline(*written.value);
    REQUIRE(again.value);
    const auto* edited = source_note(again.value->charts.front(), "64,");
    REQUIRE(edited);
    CHECK(edited->osu_hitsample == note.osu_hitsample);
}

} // namespace

TEST_CASE("osu!mania typed hitsamples survive native storage and drive edited export",
          "[unit][format][osu-mania][hitsound]") {
    const auto parsed = parse_inline(timing_fixture("0,500,4,0,0,100,1,0\n",
        "64,192,1000,1,14,1:2:3:40:custom.wav\n"
        "192,192,2000,128,8,3000:3:1:0:100:\n"));
    REQUIRE(parsed.value);
    auto reopened = check_hitsample_native_roundtrip(*parsed.value);
    const auto* source = source_note(reopened.charts.front(), "64,");
    REQUIRE(source);
    auto* note = reopened.charts.front().find_note(source->id);
    REQUIRE(note->osu_hitsample);
    const wormedit::osu_hitsample_t expected{
        .whistle = true, .finish = true, .clap = true,
        .normal_set = wormedit::osu_sample_set_t::normal,
        .addition_set = wormedit::osu_sample_set_t::soft,
        .custom_index = 3, .volume = 40, .filename = "custom.wav"};
    CHECK(*note->osu_hitsample == expected);
    auto edited = expected;
    edited.whistle = false;
    edited.normal_set = wormedit::osu_sample_set_t::drum;
    edited.volume = 70;
    note->osu_hitsample = edited;
    check_edited_hitsample_export(reopened, *note);
}

TEST_CASE("osu!mania timing sample index 0 stays the skin-only index",
          "[unit][format][osu-mania][hitsound]") {
    const auto parsed = parse_inline(timing_fixture("0,500,4,2,0,80,1,0\n1000,500,4,2,3,80,1,0\n",
        "64,192,500,1,0,0:0:0:0:\n64,192,1500,1,0,0:0:0:0:\n"));
    REQUIRE(parsed.value);
    const auto& chart = parsed.value->charts.front();
    const auto context = wormedit::osu_sample_context_index_t::from(chart);
    REQUIRE(context);
    const auto* first = source_note(chart, "64,192,500,");
    const auto* second = source_note(chart, "64,192,1500,");
    REQUIRE(first);
    REQUIRE(second);
    CHECK(context->at(first->position).custom_index == 0);
    CHECK(context->at(second->position).custom_index == 3);
}

TEST_CASE("osu!mania import adds beatmap-folder skin samples as Sounds",
          "[unit][format][osu-mania][hitsound]") {
    auto directory = wormedit::test::temporary_directory_t::from();
    REQUIRE(directory);
    for (const auto* name : {"soft-hitwhistle2.wav", "Normal-HitNormal.ogg", "tone.wav", "soft-hitnormal1.wav"})
        std::ofstream(directory->path() / name) << "audio";
    std::filesystem::create_directory(directory->path() / "drum-hitclap.wav");
    const auto source = timing_fixture("0,500,4,0,0,100,1,0\n", "64,192,500,1,2,0:0:0:0:soft-hitwhistle2.wav\n");
    const auto parsed = wormedit::parse_osu_mania_bytes(bytes(source), {.asset_base_directory = directory->path()});
    REQUIRE(parsed.value);
    const auto& resources = parsed.value->resources;
    std::vector<std::string> names;
    std::ranges::transform(resources, std::back_inserter(names), &wormedit::resource_entry_t::name);
    CHECK(names == std::vector<std::string>{"soft-hitwhistle2.wav", "Normal-HitNormal.ogg"});
    CHECK(std::ranges::all_of(resources, [](const auto& resource) {
        return resource.has_role(wormedit::resource_role_t::sample) && !resource.missing;
    }));
    CHECK(resources.back().provenance.source_field == "osu.skin_sample");
}

TEST_CASE("osu!mania rejects malformed typed hitsample settings",
          "[unit][format][osu-mania][hitsound]") {
    std::string sample;
    SECTION("normal set") { sample = "4:0:0:0:"; }
    SECTION("addition set") { sample = "0:-1:0:0:"; }
    SECTION("index") { sample = "0:0:-1:0:"; }
    SECTION("volume") { sample = "0:0:0:101:"; }
    SECTION("numeric") { sample = "0:0:no:0:"; }
    SECTION("quoted field") { sample = "\"0:0:0:0:tap,custom.wav\""; }
    const auto parsed = parse_inline(timing_fixture("0,500,4,0,0,100,1,0\n",
        "64,192,1000,1,0," + sample + "\n"));
    CHECK_FALSE(parsed.value);
}

TEST_CASE("osu Sample export reports the omitted BGM hold tail and retains the head",
          "[unit][format][osu-mania][writer][t423-codec]") {
    auto imported = parse_inline("osu file format v14\n[General]\nMode:3\n[Difficulty]\nCircleSize:4\n[Events]\nSample,500,0,\"kick.wav\",100\n[TimingPoints]\n0,500,4,1,0,100,1,0\n[HitObjects]\n");
    REQUIRE(imported.value);
    auto& chart = imported.value->charts.front();
    auto& event = chart.measures.front().bgm_events.front();
    event.end = wormedit::local_position_t{event.position.measure, event.position.row + 120};
    const auto written = write_inline(*imported.value);
    REQUIRE(written.value);
    CHECK(written.value->find("Sample,500,") != std::string::npos);
    CHECK(std::ranges::any_of(written.diagnostics, [](const auto& diagnostic) {
        return diagnostic.code == wormedit::osu_mania_write_diagnostic_code_t::lossy_transform &&
               diagnostic.message.find("hold tail") != std::string::npos;
    }));
}

namespace {

void check_sample_control_context(const wormedit::chart_document_t& chart, wormedit::local_position_t position,
                                  wormedit::osu_sample_set_t bank, std::int64_t volume) {
    const auto context = wormedit::osu_sample_context_index_t::from(chart);
    REQUIRE(context);
    const auto value = context->at(position);
    CHECK(std::tuple{value.normal_set, value.volume} == std::tuple{bank, volume});
}

void check_native_sample_controls(const wormedit::song_document_t& song) {
    const auto loaded = native_reopen(song);
    const auto& expected = song.charts.front();
    CHECK(loaded.charts.front().volumes == expected.volumes);
    CHECK(loaded.charts.front().sample_sets == expected.sample_sets);
}

} // namespace

TEST_CASE("osu sample-control lanes import unique rows and export inherited sample-only changes",
          "[formats][osu][sample-controls]") {
    using namespace wormedit;
    auto imported = parse_inline(timing_fixture(
        "0,500,4,1,2,60,1,0\n500,-50,4,2,3,80,0,1\n500,-25,4,3,4,70,0,1\n",
        "64,192,1000,1,2,0:0:0:0:\n"));
    REQUIRE(imported.value);
    auto& chart = imported.value->charts.front();
    CHECK(std::pair{chart.volumes.size(), chart.sample_sets.size()} == std::pair{2U, 2U});
    const auto note_position = chart.measures.front().notes.front().position;
    check_sample_control_context(chart, note_position, osu_sample_set_t::drum, 70);
    chart.volumes.push_back({.id = {900}, .position = note_position, .value = 0});
    chart.sample_sets.push_back({.id = {901}, .position = note_position, .value = 2});
    const auto written = write_osu_mania(*imported.value);
    REQUIRE(written.value);
    // One green line combines volume + set, preserving active 4x SV, index and kiai.
    CHECK(written.value->find("1000,-25,4,2,4,0,0,1") != std::string::npos);
    check_native_sample_controls(*imported.value);
}

TEST_CASE("Deleting every sample-control point does not revive retained import values",
          "[formats][osu][sample-controls]") {
    using namespace wormedit;
    auto imported = parse_inline(timing_fixture("0,500,4,3,4,20,1,0\n", "64,192,500,1,0\n"));
    REQUIRE(imported.value);
    auto& chart = imported.value->charts.front();
    chart.volumes.clear();
    chart.sample_sets.clear();
    const auto loaded = native_reopen(*imported.value);
    const auto position = chart.measures.front().notes.front().position;
    check_sample_control_context(loaded.charts.front(), position, osu_sample_set_t::normal, 100);
    const auto context = osu_sample_context_index_t::from(loaded.charts.front());
    REQUIRE(context);
    CHECK(context->at(position).custom_index == 4);
    const auto written = write_osu_mania(loaded);
    REQUIRE(written.value);
    CHECK(written.value->find("0,500,4,0,4,100,1,0") != std::string::npos);
}

TEST_CASE("Native schema 26 migration lifts retained osu sample fields with fresh point identities",
          "[formats][osu][sample-controls][migration]") {
    using namespace wormedit;
    const auto imported = parse_inline(timing_fixture(
        "0,500,4,2,3,60,1,0\n500,-50,4,3,4,25,0,1\n", "64,192,1000,1,0\n"));
    REQUIRE(imported.value);
    const auto written = write_native_project(*imported.value);
    REQUIRE(written.value);
    auto legacy = nlohmann::json::parse(*written.value);
    legacy["document"]["schema_version"] = 26U;
    auto& chart = legacy["document"]["charts"][0];
    chart.erase("volumes");
    chart.erase("sample_sets");
    const auto migrated = parse_native_project(legacy.dump());
    REQUIRE(migrated.value);
    const auto& loaded = migrated.value->charts.front();
    CHECK(std::pair{loaded.volumes.size(), loaded.sample_sets.size()} == std::pair{2U, 2U});
    CHECK(validate_document(*migrated.value).empty());
    check_sample_control_context(loaded, loaded.measures.front().notes.front().position,
        osu_sample_set_t::drum, 25);
    CHECK(migrated.value->schema_version == current_document_schema_version);
}
