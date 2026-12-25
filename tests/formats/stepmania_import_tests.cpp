#include <wormedit/formats/stepmania.h>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <span>
#include <string>
#include <string_view>

using namespace wormedit;
namespace {
auto parsed(std::string_view source, stepmania_profile_t profile = stepmania_profile_t::sm) -> stepmania_parse_outcome_t {
    return parse_stepmania_bytes(std::as_bytes(std::span{source}), {.profile = profile});
}
auto note_count(const song_document_t& song) -> std::size_t {
    std::size_t count{};
    for (const auto& measure : song.charts.front().measures) count += measure.notes.size();
    return count;
}
constexpr std::string_view playable =
    "#NOTES:\ndance-single:\n:\nHard:\n5:\n0,0,0,0,0:\n1000\n0000\n0000\n0000\n;\n";
constexpr std::string_view lights =
    "#NOTES:\nlights-cabinet:\n:\nEasy:\n1:\n0,0,0,0,0:\n100000\n000000\n000000\n000000\n;\n";
} // namespace

TEST_CASE("StepMania note data may carry comments on any line", "[unit][format][stepmania][import]") {
    const auto rows = GENERATE(as<std::string_view>{},
        "  // measure 1\n1000\n0000\n0000\n0000\n,  // measure 2\n0100\n0000\n0000\n0001\n",
        "1000 // first; still a comment, too\n0000\n0000\n0000\n,//2\r\n0100\r\n0000\r\n0000\r\n0001\r\n");
    const auto sm = parsed("#TITLE:t;\n#BPMS:0=120;\n#NOTES:\ndance-single:\n:\nHard:\n5:\n0,0,0,0,0:" + std::string{rows} + ";\n");
    REQUIRE(sm.value);
    CHECK(sm.value->charts.front().measures.size() == 2);
    CHECK(note_count(*sm.value) == 3);
}

TEST_CASE("A StepMania URL outside note data is not a comment", "[unit][format][stepmania][import]") {
    const auto result = parsed("#TITLE:t;\n#CREDIT:http://example.test/a;\n#BPMS:0=120;\n" + std::string{playable});
    REQUIRE(result.value);
    const auto written = write_stepmania(*result.value);
    REQUIRE(written.value);
    CHECK(written.value->find("http://example.test/a") != std::string::npos);
}

TEST_CASE("A chart type without lanes is left out with a warning", "[unit][format][stepmania][import]") {
    const auto header = std::string{"#TITLE:t;\n#BPMS:0=120;\n"};
    const auto result = parsed(header + std::string{lights} + std::string{playable});
    REQUIRE(result.value);
    CHECK(result.value->charts.size() == 1);
    CHECK(note_count(*result.value) == 1);
    CHECK(std::ranges::any_of(result.diagnostics, [](const auto& diagnostic) {
        return diagnostic.message == "Left out 1 lights-cabinet chart: Wormedit has no lanes for this type.";
    }));
    CHECK_FALSE(parsed(header + std::string{lights}).value);
}

TEST_CASE("StepMania files take no negative BPM, which would read back as a warp", "[unit][format][stepmania][negative-bpm]") {
    auto result = parsed("#TITLE:t;\n#BPMS:0=120;\n" + std::string{playable});
    REQUIRE(result.value);
    auto& chart = result.value->charts.front();
    chart.bpms.push_back({.id = object_id_t{900'000}, .position = {chart.measures.front().id, chart.divisions_per_standard_measure / 2},
        .beats_per_minute = {-120, 1}, .provenance = {.source_order = 900'000}});
    const auto written = write_stepmania(*result.value);
    CHECK_FALSE(written.value);
    CHECK(std::ranges::any_of(written.diagnostics, [](const auto& diagnostic) {
        return diagnostic.message == "StepMania cannot represent a negative BPM";
    }));
}
