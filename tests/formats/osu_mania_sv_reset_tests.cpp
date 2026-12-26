#include <wormedit/formats/osu_mania.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <span>
#include <string>
#include <string_view>
#include <vector>

using namespace wormedit;

namespace {
auto parse_timing(std::string_view timing) -> chart_document_t {
    const auto source = "osu file format v14\n[General]\nMode:3\n[Difficulty]\nCircleSize:4\n"
                        "[TimingPoints]\n" + std::string(timing) +
                        "[HitObjects]\n64,192,8000,1,0,0:0:0:0:\n";
    auto parsed = parse_osu_mania_bytes(std::as_bytes(std::span(source)));
    REQUIRE(parsed.value);
    return parsed.value->charts.front();
}

struct placed_sv_t {
    std::uint64_t measure{};
    signed_rational_t multiplier;
    auto operator==(const placed_sv_t&) const -> bool = default;
};

auto placed_svs(const chart_document_t& chart) -> std::vector<placed_sv_t> {
    std::vector<placed_sv_t> result;
    for (const auto& scroll : chart.scrolls)
        result.push_back({scroll.position.measure.value, scroll.multiplier});
    return result;
}

auto written_text(chart_document_t chart) -> std::string {
    song_document_t song{.id = song_id_t{1}};
    song.charts.push_back(std::move(chart));
    const auto written = write_osu_mania(song);
    REQUIRE(written.value);
    return *written.value;
}

auto reparsed(const std::string& text) -> chart_document_t {
    auto parsed = parse_osu_mania_bytes(std::as_bytes(std::span(text)));
    REQUIRE(parsed.value);
    return parsed.value->charts.front();
}
} // namespace

TEST_CASE("osu!mania red lines return SV to 1x", "[unit][format][osu-mania][sv]") {
    const auto chart = parse_timing("0,500,4,0,0,100,1,0\n2000,-500,4,0,0,100,0,0\n"
                                    "4000,400,4,0,0,100,1,0\n5600,300,4,0,0,100,1,0\n");
    CHECK(placed_svs(chart) == std::vector<placed_sv_t>{{2, {1, 5}}, {3, {1, 1}}});
    CHECK(placed_svs(reparsed(written_text(chart))) == placed_svs(chart));
}

TEST_CASE("osu!mania green lines at a red line set its SV in either file order",
          "[unit][format][osu-mania][sv]") {
    const std::string pair = GENERATE("4000,400,4,0,0,100,1,0\n4000,-50,4,0,0,100,0,0\n",
                                      "4000,-50,4,0,0,100,0,0\n4000,400,4,0,0,100,1,0\n");
    const auto chart = parse_timing("0,500,4,0,0,100,1,0\n2000,-500,4,0,0,100,0,0\n" + pair);
    CHECK(placed_svs(chart) == std::vector<placed_sv_t>{{2, {1, 5}}, {3, {2, 1}}});
}

TEST_CASE("osu!mania writer keeps an SV that continues across a red line",
          "[unit][format][osu-mania][sv]") {
    auto chart = parse_timing("0,500,4,0,0,100,1,0\n2000,-500,4,0,0,100,0,0\n"
                              "4000,400,4,0,0,100,1,0\n");
    REQUIRE(chart.scrolls.size() == 2);
    chart.scrolls.pop_back();
    const auto text = written_text(chart);
    const auto red = text.find("\n4000,400,4,");
    const auto green = text.find("\n4000,-500,4,");
    REQUIRE(red != std::string::npos);
    REQUIRE(green != std::string::npos);
    CHECK(red < green);
    CHECK(placed_svs(reparsed(text)) == std::vector<placed_sv_t>{{2, {1, 5}}, {3, {1, 5}}});
}
