#include "stepmania_test_fixture.h"

#include <wormedit/formats/stepmania.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using namespace wormedit::stepmania_test;

namespace {

auto parse_inline(const std::string& source, wormedit::stepmania_profile_t profile)
    -> wormedit::stepmania_parse_outcome_t {
    return wormedit::parse_stepmania_bytes(
        std::as_bytes(std::span{source.data(), source.size()}), {.profile = profile});
}

auto sample_resources(const wormedit::song_document_t& song)
    -> std::vector<const wormedit::resource_entry_t*> {
    std::vector<const wormedit::resource_entry_t*> result;
    for (const auto& resource : song.resources)
        if (std::ranges::count(resource.roles, wormedit::resource_role_t::sample))
            result.push_back(&resource);
    return result;
}

auto resource_named(const wormedit::song_document_t& song, wormedit::resource_id_t id)
    -> std::string {
    const auto found = std::ranges::find(song.resources, id, &wormedit::resource_entry_t::id);
    return found == song.resources.end() ? std::string{} : found->name;
}

auto warning_count(const wormedit::stepmania_parse_outcome_t& result) -> std::size_t {
    return static_cast<std::size_t>(std::ranges::count(
        result.diagnostics, wormedit::diagnostic_severity_t::warning,
        &wormedit::stepmania_parse_diagnostic_t::severity));
}

} // namespace

TEST_CASE("StepMania SM keysounds bind per-note indices to sample resources",
          "[unit][format][stepmania][keysounds]") {
    const auto result = fixture("keysounds.sm", wormedit::stepmania_profile_t::sm);
    REQUIRE(result.value.has_value());
    REQUIRE_FALSE(!result.ok());
    const auto& song = *result.value;
    REQUIRE(wormedit::validate_document(song).empty());
    const auto samples = sample_resources(song);
    REQUIRE(samples.size() == 3);
    CHECK(samples[0]->name == "kick.wav");
    CHECK(samples[1]->name == "snare.wav");
    CHECK(samples[2]->name == "hat.wav");
    CHECK(samples[0]->missing);
    CHECK(samples[0]->provenance.source_field == "KEYSOUNDS");

    const auto& chart = song.charts.front();
    REQUIRE(chart.measures.size() == 2);
    const auto& first = chart.measures[0].notes;
    REQUIRE(first.size() == 3);
    CHECK(first[0].kind == wormedit::note_kind_t::tap);
    CHECK(first[0].sound == samples[0]->id);
    CHECK(first[0].provenance.source_spelling == "1[0]");
    CHECK(first[1].kind == wormedit::note_kind_t::hold);
    CHECK(first[1].sound == samples[1]->id);
    CHECK(first[1].provenance.source_spelling == "hold[1]");
    CHECK(first[2].kind == wormedit::note_kind_t::lift);
    CHECK(first[2].sound == samples[2]->id);
    const auto& second = chart.measures[1].notes;
    REQUIRE(second.size() == 2);
    CHECK(second[0].kind == wormedit::note_kind_t::mine);
    CHECK(second[0].sound == samples[0]->id);
    // Index 7 is outside the three-entry list: the note stays, soundless, with one warning.
    CHECK(second[1].kind == wormedit::note_kind_t::tap);
    CHECK_FALSE(second[1].sound.has_value());
    CHECK(second[1].provenance.source_spelling == "1[7]");
    REQUIRE(result.diagnostics.size() == 1);
    CHECK(result.diagnostics.front().severity == wormedit::diagnostic_severity_t::warning);
    CHECK(result.diagnostics.front().message.find("measure 2 row 2") != std::string::npos);
}

TEST_CASE("StepMania SSC keysounds honor the backslash-hash escape",
          "[unit][format][stepmania][keysounds]") {
    const auto result = fixture("keysounds.ssc", wormedit::stepmania_profile_t::ssc);
    REQUIRE(result.value.has_value());
    REQUIRE_FALSE(!result.ok());
    CHECK(result.diagnostics.empty());
    const auto& song = *result.value;
    const auto samples = sample_resources(song);
    REQUIRE(samples.size() == 2);
    CHECK(samples[0]->name == "#first.wav");
    CHECK(samples[1]->name == "second.wav");
    const auto& notes = song.charts.front().measures.front().notes;
    REQUIRE(notes.size() == 3);
    CHECK(resource_named(song, *notes[0].sound) == "second.wav");
    CHECK(resource_named(song, *notes[1].sound) == "#first.wav");
    CHECK(resource_named(song, *notes[2].sound) == "second.wav");
    CHECK(notes[0].sound == notes[2].sound);
}

TEST_CASE("StepMania keysound lists keep placeholders and register only used files",
          "[unit][format][stepmania][keysounds]") {
    const std::string source =
        "#KEYSOUNDS:a.wav,,/abs.wav,b.wav;#BPMS:0=120;"
        "#NOTES:dance-single::Hard:1:0,0,0,0,0:\n1[3]000\n0[1]100\n0001\n0000\n;";
    const auto result = parse_inline(source, wormedit::stepmania_profile_t::sm);
    REQUIRE(result.value.has_value());
    CHECK(warning_count(result) == 2);
    const auto samples = sample_resources(*result.value);
    REQUIRE(samples.size() == 1);
    CHECK(samples.front()->name == "b.wav");
    const auto& notes = result.value->charts.front().measures.front().notes;
    REQUIRE(notes.size() == 3);
    CHECK(notes[0].sound == samples.front()->id);
    CHECK_FALSE(notes[1].sound.has_value());
    CHECK(notes[1].provenance.source_spelling == "1");
}

TEST_CASE("StepMania malformed keysound suffixes reject the chart",
          "[unit][format][stepmania][keysounds]") {
    for (const char* row : {"1[x]00", "1[]000", "1[2000", "1[-1]000", "1[0]x00"}) {
        const std::string source = std::string("#KEYSOUNDS:a.wav;#NOTES:dance-single::Hard:1:0:\n") +
                                   row + "\n;";
        const auto result = parse_inline(source, wormedit::stepmania_profile_t::sm);
        INFO(row);
        CHECK_FALSE(result.value.has_value());
        REQUIRE(!result.ok());
        CHECK(result.diagnostics.front().code ==
              wormedit::stepmania_parse_diagnostic_code_t::invalid_notes);
    }
    SECTION("a suffix does not hide a column count mismatch") {
        const auto result = parse_inline(
            "#KEYSOUNDS:a.wav;#NOTES:dance-single::Hard:1:0:\n1[0]00\n;",
            wormedit::stepmania_profile_t::sm);
        CHECK_FALSE(result.value.has_value());
    }
}

TEST_CASE("StepMania charts without keysounds import without sample resources or warnings",
          "[unit][format][stepmania][keysounds]") {
    for (const auto* name : {"pump-single.sm", "dance-solo.sm", "matched-timing.sm"}) {
        const auto result = fixture(name, wormedit::stepmania_profile_t::sm);
        INFO(name);
        REQUIRE(result.value.has_value());
        CHECK(result.diagnostics.empty());
        CHECK(sample_resources(*result.value).empty());
    }
    SECTION("an unreferenced list registers no resource") {
        const auto result = parse_inline(
            "#KEYSOUNDS:a.wav,b.wav;#NOTES:dance-single::Hard:1:0:\n1000\n0100\n0010\n0001\n;",
            wormedit::stepmania_profile_t::sm);
        REQUIRE(result.value.has_value());
        CHECK(result.diagnostics.empty());
        CHECK(sample_resources(*result.value).empty());
    }
}

TEST_CASE("StepMania K autokeysounds import as BGM events without judged notes",
          "[unit][format][stepmania][keysounds]") {
    const std::string source =
        "#KEYSOUNDS:a.wav,b.wav;#BPMS:0=120;"
        "#NOTES:dance-single::Hard:1:0,0,0,0,0:\n"
        "K[0]K[1]00\n0200\n0K[1]00\n0300\n,\n"
        "K000\nK[9]000\n1K[0]00\n0000\n;";
    const auto result = parse_inline(source, wormedit::stepmania_profile_t::sm);
    REQUIRE(result.value.has_value());
    REQUIRE_FALSE(!result.ok());
    REQUIRE(wormedit::validate_document(*result.value).empty());
    CHECK(warning_count(result) == 2);
    const auto& chart = result.value->charts.front();
    const auto samples = sample_resources(*result.value);
    REQUIRE(samples.size() == 2);
    // Judged notes: only the hold and the tap; K cells add none.
    CHECK(chart.measures[0].notes.size() == 1);
    CHECK(chart.measures[1].notes.size() == 1);
    REQUIRE(chart.bgm_source_lanes.size() == 2);
    const auto& first = chart.measures[0].bgm_events;
    REQUIRE(first.size() == 3);
    CHECK(first[0].source_lane == chart.bgm_source_lanes[0].id);
    CHECK(first[1].source_lane == chart.bgm_source_lanes[1].id);
    CHECK(first[0].position == first[1].position);
    CHECK(first[0].sound == samples[0]->id);
    CHECK(first[1].sound == samples[1]->id);
    CHECK(first[0].provenance.source_spelling == "K[0] column 0");
    CHECK(first[1].provenance.source_spelling == "K[1] column 1");
    // This K sits on a column whose hold body is open in the same lane.
    CHECK(first[2].source_lane == chart.bgm_source_lanes[0].id);
    CHECK(first[2].provenance.source_spelling == "K[1] column 1");
    const auto& second = chart.measures[1].bgm_events;
    REQUIRE(second.size() == 1);
    CHECK(second.front().source_lane == chart.bgm_source_lanes[0].id);
    CHECK(second.front().sound == samples[0]->id);
}

namespace {

auto read_fixture_text(std::string_view name) -> std::string {
    const auto bytes = read_binary(std::filesystem::path(WORMEDIT_FIXTURE_DIR) / "stepmania" / name);
    std::string text;
    for (const auto byte : bytes) text.push_back(static_cast<char>(byte));
    return text;
}

auto export_text(const wormedit::song_document_t& song, wormedit::stepmania_profile_t profile)
    -> wormedit::stepmania_write_outcome_t {
    return wormedit::write_stepmania(song, {.profile = profile});
}

auto warning_count_of(const wormedit::stepmania_write_outcome_t& result) -> std::size_t {
    return static_cast<std::size_t>(std::ranges::count(
        result.diagnostics, wormedit::diagnostic_severity_t::warning,
        &wormedit::stepmania_write_diagnostic_t::severity));
}

void check_unedited_round_trip(const std::string& source, wormedit::stepmania_profile_t profile) {
    const auto parsed = parse_inline(source, profile);
    REQUIRE(parsed.value.has_value());
    const auto written = export_text(*parsed.value, profile);
    for (const auto& diagnostic : written.diagnostics) UNSCOPED_INFO(diagnostic.message);
    REQUIRE_FALSE(!written.ok());
    REQUIRE(written.value.has_value());
    CHECK(*written.value == source);
}

} // namespace

TEST_CASE("StepMania keysound fixtures round-trip byte-for-byte when unedited",
          "[unit][format][stepmania][keysounds]") {
    check_unedited_round_trip(read_fixture_text("keysounds.sm"), wormedit::stepmania_profile_t::sm);
    check_unedited_round_trip(read_fixture_text("keysounds.ssc"), wormedit::stepmania_profile_t::ssc);
}

TEST_CASE("StepMania autokeysounds and placeholders round-trip byte-for-byte",
          "[unit][format][stepmania][keysounds]") {
    const std::string source =
        "#KEYSOUNDS:a.wav,,b.wav;\n#BPMS:0.000=120.000;\n#NOTES:\n"
        "dance-single:\n:\nEdit:\n1:\n0,0,0,0,0:\n"
        "K[0]K[2]00\n02[2]00\n0K[2]00\n0300\n,\n"
        "0001[1]\n0000\n0000\n0000\n;\n";
    const auto parsed = parse_inline(source, wormedit::stepmania_profile_t::sm);
    REQUIRE(parsed.value.has_value());
    const auto written = export_text(*parsed.value, wormedit::stepmania_profile_t::sm);
    REQUIRE(written.value.has_value());
    // Re-export of the re-import is a fixed point, and the keysound content survives.
    const auto again = parse_inline(*written.value, wormedit::stepmania_profile_t::sm);
    REQUIRE(again.value.has_value());
    const auto second = export_text(*again.value, wormedit::stepmania_profile_t::sm);
    CHECK(second.value == written.value);
    CHECK(written.value->find("#KEYSOUNDS:a.wav,,b.wav;") != std::string::npos);
    CHECK(written.value->find("K[0]K[2]00\n") != std::string::npos);
    CHECK(written.value->find("0K[2]00\n") != std::string::npos);
    CHECK(written.value->find("0001[1]\n") != std::string::npos);
}

TEST_CASE("StepMania export moves an autokeysound to a free column and reports a full row",
          "[unit][format][stepmania][keysounds]") {
    const std::string source =
        "#KEYSOUNDS:a.wav,b.wav;#BPMS:0=120;"
        "#NOTES:dance-single::Hard:1:0,0,0,0,0:\nK[0]K[1]00\n0000\n0000\n0000\n;";
    auto parsed = parse_inline(source, wormedit::stepmania_profile_t::sm);
    REQUIRE(parsed.value.has_value());
    auto& chart = parsed.value->charts.front();
    auto& measure = chart.measures.front();
    const auto add_tap = [&](std::size_t lane, std::uint64_t id) {
        measure.notes.push_back({.id = wormedit::object_id_t{id},
                                 .position = measure.bgm_events.front().position,
                                 .lane = chart.lane_layouts.front().layout.lanes[lane].id});
    };
    SECTION("a taken source column falls back to the first free column") {
        measure.bgm_events.pop_back();
        add_tap(0, 900);
        add_tap(1, 901);
        const auto written = export_text(*parsed.value, wormedit::stepmania_profile_t::sm);
        REQUIRE(written.value.has_value());
        CHECK(written.value->find("\n11K[0]0\n") != std::string::npos);
        CHECK(warning_count_of(written) == 0);
    }
    SECTION("a full row drops the event with a warning-level loss") {
        for (std::size_t lane = 0; lane < 4; ++lane) add_tap(lane, 900 + lane);
        const auto written = export_text(*parsed.value, wormedit::stepmania_profile_t::sm);
        REQUIRE(written.value.has_value());
        CHECK(written.value->find("K[") == std::string::npos);
        CHECK(warning_count_of(written) == 1);
    }
}
