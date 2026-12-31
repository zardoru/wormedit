#include <wormedit/core/document.h>
#include <wormedit/core/numeric_text.h>
#include <wormedit/formats/osu_mania.h>

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using namespace wormedit;

namespace {
auto osu_source(std::string_view timing, std::string_view hits) -> std::string {
    return "osu file format v14\n[General]\nMode:3\n[Difficulty]\nCircleSize:4\n[TimingPoints]\n" +
           std::string(timing) + "[HitObjects]\n" + std::string(hits);
}

auto parsed_song(const std::string& source) -> osu_mania_parse_outcome_t {
    auto parsed = parse_osu_mania_bytes(std::as_bytes(std::span(source)));
    REQUIRE(parsed.value);
    CHECK(validate_document(*parsed.value).empty());
    return parsed;
}

auto written(const song_document_t& song) -> std::string {
    const auto result = write_osu_mania(song);
    REQUIRE(result.value);
    return *result.value;
}

struct red_line_t {
    double time{};
    double beat_length{};
};

auto section_lines(const std::string& osu, std::string_view section) -> std::vector<std::string> {
    std::vector<std::string> lines;
    bool inside{};
    for (const auto part : std::views::split(osu, '\n')) {
        const std::string line(part.begin(), part.end());
        if (line.starts_with('[')) inside = line == section;
        else if (inside && !line.empty()) lines.push_back(line);
    }
    return lines;
}

auto fields_of(const std::string& line) -> std::vector<std::string> {
    std::vector<std::string> fields;
    for (const auto part : std::views::split(line, ',')) fields.emplace_back(part.begin(), part.end());
    return fields;
}

auto red_lines(const std::string& osu) -> std::vector<red_line_t> {
    std::vector<red_line_t> result;
    for (const auto& line : section_lines(osu, "[TimingPoints]")) {
        const auto fields = fields_of(line);
        if (fields.at(6) != "1") continue;
        const auto time = parse_finite_double(fields[0]);
        const auto beat_length = parse_finite_double(fields[1]);
        REQUIRE((time && beat_length));
        result.push_back({*time, *beat_length});
    }
    return result;
}

auto note_times(const std::string& osu) -> std::vector<std::string> {
    std::vector<std::string> result;
    for (const auto& line : section_lines(osu, "[HitObjects]")) result.push_back(fields_of(line).at(2));
    return result;
}

void check_red_lines(const std::string& osu, const std::vector<red_line_t>& expected) {
    const auto actual = red_lines(osu);
    REQUIRE(actual.size() == expected.size());
    for (std::size_t index = 0; index < expected.size(); ++index) {
        INFO(index);
        CHECK(actual[index].time == Catch::Approx(expected[index].time).margin(0.001));
        CHECK(actual[index].beat_length == Catch::Approx(expected[index].beat_length).epsilon(0.005));
    }
}
} // namespace

TEST_CASE("osu!mania keeps the BPM of red lines that last a millisecond",
          "[unit][format][osu-mania][timing][short-red-lines]") {
    // One frame of an SV effect: near stops, then a jump, then the song's BPM again.
    const auto source = osu_source("0,428.571428571429,4,0,0,100,1,0\n"
                                   "1714,1000000,4,0,0,100,1,0\n"
                                   "1715,609.0452,4,0,0,100,1,0\n"
                                   "1716,0.6,4,0,0,100,1,0\n"
                                   "1718,428.571428571429,4,0,0,100,1,0\n",
                                   "64,192,429,1,0,0:0:0:0:\n64,192,1071,1,0,0:0:0:0:\n"
                                   "64,192,1715,1,0,0:0:0:0:\n64,192,1717,1,0,0:0:0:0:\n"
                                   "64,192,1932,1,0,0:0:0:0:\n");
    const auto parsed = parsed_song(source);
    CHECK(parsed.value->charts.front().divisions_per_standard_measure == 96'000'000);
    const auto osu = written(*parsed.value);
    check_red_lines(osu, {{0, 428.5714}, {1714, 1'000'000}, {1715, 609.0452}, {1716, 0.6}, {1718, 428.5714}});
    CHECK(note_times(osu) == note_times(source));

    const auto again = parsed_song(osu);
    check_red_lines(written(*again.value), red_lines(source));
}

TEST_CASE("osu!mania puts notes of a finely timed chart on the usual rows",
          "[unit][format][osu-mania][timing][short-red-lines]") {
    const auto parsed = parsed_song(osu_source("0,1000,4,0,0,100,1,0\n4000,1000000,4,0,0,100,1,0\n"
                                               "4001,428.571428571429,4,0,0,100,1,0\n",
                                               // A sixth and a third of a beat, and between two rows.
                                               "64,192,167,1,0,0:0:0:0:\n64,192,333,1,0,0:0:0:0:\n"
                                               "64,192,73,1,0,0:0:0:0:\n"));
    const auto& chart = parsed.value->charts.front();
    REQUIRE(chart.divisions_per_standard_measure == 96'000'000);
    std::vector<std::uint64_t> rows;
    for (const auto& note : chart.measures.front().notes) rows.push_back(note.position.row);
    std::ranges::sort(rows);
    REQUIRE(rows.size() == 3);
    CHECK(rows[0] == 73 * 24'000);
    CHECK(rows[1] == 4'000'000);
    CHECK(rows[2] == 8'000'000);
}

TEST_CASE("osu!mania keeps the usual grid while red lines are long enough for it",
          "[unit][format][osu-mania][timing][short-red-lines]") {
    const auto parsed = parsed_song(osu_source("0,428.571428571429,4,0,0,100,1,0\n1000,431.2,4,0,0,100,1,0\n",
                                               "64,192,1500,1,0,0:0:0:0:\n"));
    CHECK(parsed.value->charts.front().divisions_per_standard_measure == 960);
}

TEST_CASE("osu!mania moves a red line onto its notes only where the line before keeps its BPM",
          "[unit][format][osu-mania][timing][short-red-lines]") {
    std::string hits;
    // Notes on a 150 BPM grid that begins half a millisecond before the red line.
    for (int note = 0; note < 32; ++note)
        hits += "64,192," + std::to_string(static_cast<int>(1000 + note * 100 - (note % 2))) + ",1,0,0:0:0:0:\n";
    const auto osu = written(*parsed_song(osu_source("0,400,4,0,0,100,1,0\n998,1000000,4,0,0,100,1,0\n"
                                                     "1000,400,4,0,0,100,1,0\n", hits)).value);
    check_red_lines(osu, {{0, 400}, {998, 1'000'000}, {1000, 400}});
}

TEST_CASE("osu!mania loads red lines with a negative beat length and writes them back",
          "[unit][format][osu-mania][timing][short-red-lines]") {
    const auto source = osu_source("0,428.571428571429,4,0,0,100,1,0\n"
                                   "1714,-83.7988826815643,1,0,0,100,1,0\n"
                                   "1722,-12.2050447518308,1,0,0,100,1,0\n"
                                   "1730,428.571428571429,4,0,0,100,1,0\n",
                                   "64,192,1724,1,0,0:0:0:0:\n64,192,2159,1,0,0:0:0:0:\n");
    auto parsed = parsed_song(source);
    CHECK(std::ranges::any_of(parsed.diagnostics, [](const auto& diagnostic) {
        return diagnostic.code == osu_mania_parse_diagnostic_code_t::reversed_timing &&
               diagnostic.severity == diagnostic_severity_t::warning && diagnostic.message.contains("negative beat length: 2.");
    }));
    const auto osu = written(*parsed.value);
    check_red_lines(osu, red_lines(source));
    CHECK(note_times(osu) == note_times(source));

    // A BPM of the charter's own is an ordinary one.
    auto& bpms = parsed.value->charts.front().bpms;
    const auto reversed = std::ranges::find_if(bpms, [](const auto& bpm) {
        return bpm.provenance.source_spelling.read().starts_with("1714,");
    });
    REQUIRE(reversed != bpms.end());
    reversed->beats_per_minute = {700, 1};
    CHECK(red_lines(written(*parsed.value)).at(1).beat_length > 0);
}
