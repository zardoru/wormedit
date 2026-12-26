#include <wormedit/formats/osu_mania.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <span>
#include <string>
#include <string_view>
#include <vector>

using namespace wormedit;

namespace {
auto versioned_chart(std::string_view version, std::string_view tap_time) -> std::string {
    return "osu file format v" + std::string(version) +
           "\n[General]\nMode: 3\n[Difficulty]\nCircleSize:4\n"
           "[TimingPoints]\n36,396.32736640465,4,3,0,60,1,0\n38184,-100,4,3,0,60,0,0\n"
           "[HitObjects]\n64,192," + std::string(tap_time) + ",1,0,0:0:0:0:\n"
           "448,192,12819,128,0,13017:0:0:0:0:\n";
}

auto parse_text(const std::string& source) -> osu_mania_parse_outcome_t {
    return parse_osu_mania_bytes(std::as_bytes(std::span(source)));
}

auto has_same_timeline(const chart_document_t& left, const chart_document_t& right) -> bool {
    return left.bpms == right.bpms && left.scrolls == right.scrolls &&
           std::ranges::equal(left.measures, right.measures, {}, &measure_chunk_t::notes,
                              &measure_chunk_t::notes);
}

auto is_written_as_v14(const song_document_t& song) -> bool {
    const auto written = write_osu_mania(song);
    return written.value && written.value->starts_with("osu file format v14\n") &&
           written.value->contains("64,192,12720,1,") &&
           written.value->contains("448,192,12819,128,0,13017:");
}
} // namespace

TEST_CASE("osu!mania reader accepts older stable versions and writes them as v14",
          "[unit][format][osu-mania][version]") {
    const std::string version = GENERATE("5", "12", "13");
    CAPTURE(version);
    const auto current = parse_text(versioned_chart("14", "12720"));
    const auto older = parse_text(versioned_chart(version, "12720"));
    REQUIRE(current.value);
    REQUIRE(older.value);
    CHECK(has_same_timeline(older.value->charts.front(), current.value->charts.front()));
    CHECK(is_written_as_v14(*older.value));
}

TEST_CASE("osu!mania older stable versions keep integer hit-object times",
          "[unit][format][osu-mania][version]") {
    const auto parsed = parse_text(versioned_chart("12", "12720.5"));
    CHECK_FALSE(parsed.value);
    CHECK(std::ranges::any_of(parsed.diagnostics, [](const auto& diagnostic) {
        return diagnostic.code == osu_mania_parse_diagnostic_code_t::invalid_hit_object;
    }));
}

TEST_CASE("osu!mania reader skips a byte-order mark", "[unit][format][osu-mania]") {
    const auto plain = versioned_chart("14", "12720");
    const auto marked = parse_text("\xef\xbb\xbf" + plain);
    REQUIRE(marked.value);
    CHECK(has_same_timeline(marked.value->charts.front(), parse_text(plain).value->charts.front()));
}
