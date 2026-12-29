#include <wormedit/formats/bms.h>
#include <wormedit/formats/conversion.h>
#include <wormedit/formats/osu_mania.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <span>
#include <string>
#include <vector>

// Charts whose whole song is keysounds, on their way to osu! and back.
using namespace wormedit;
namespace {

auto bytes_of(const std::string& text) -> std::span<const std::byte> { return std::as_bytes(std::span{text}); }

auto to_osu(const song_document_t& song) -> std::string {
    const auto converted = convert_document(song, {.target = format_family_t::osu_mania,
                                                   .branches = branch_projection_t::active_projection,
                                                   .loss_policy = loss_policy_t::warn});
    INFO((converted.diagnostics.empty() ? std::string{} : converted.diagnostics.front().message));
    REQUIRE(converted);
    REQUIRE(converted.outputs.size() == 1);
    return converted.outputs.front().bytes;
}

// The x of every note, from the first to the last.
auto note_positions(const std::string& chart) -> std::vector<int> {
    std::vector<int> result;
    auto line = chart.find('\n', chart.find("[HitObjects]")) + 1;
    while (line < chart.size()) {
        result.push_back(std::stoi(chart.substr(line)));
        const auto end = chart.find('\n', line);
        line = end == std::string::npos ? chart.size() : end + 1;
    }
    return result;
}

const std::string virtual_map = "osu file format v14\n[General]\nAudioFilename: virtual\nMode: 3\n[Metadata]\n"
    "Title:Song\nVersion:Hard\n[Difficulty]\nCircleSize:4\n[Events]\nSample,0,0,\"kick.ogg\",100\n"
    "[TimingPoints]\n0,500,4,2,0,80,1,0\n[HitObjects]\n64,192,1000,1,0,0:0:0:0:\n";

} // namespace

TEST_CASE("Both sides of a double BMS chart become the columns of one osu! chart", "[unit][format][osu-mania]") {
    // The left side's scratch and first key, then the right side's first key and scratch.
    const std::string text = "#PLAYER 3\n#TITLE Song\n#BPM 120\n#WAV01 kick.wav\n"
        "#00116:01000000\n#00111:00010000\n#00121:00000100\n#00126:00000001\n"
        "#00118:01\n#00119:01\n#00128:01\n#00129:01\n";
    const auto parsed = parse_bms_bytes(bytes_of(text), {.lane_profile_id = "bme-14k-left-outside-right-outside"});
    REQUIRE(parsed.value.song);
    const auto chart = to_osu(*parsed.value.song);
    INFO(chart);
    CHECK(chart.contains("CircleSize:16\n"));
    const auto positions = note_positions(chart);
    REQUIRE(positions.size() == 8);
    CHECK(positions.front() == 16);
    CHECK(std::vector(positions.end() - 3, positions.end()) == std::vector{48, 272, 496});
}

TEST_CASE("An osu! map without music does not name a missing song", "[unit][format][osu-mania]") {
    const auto parsed = parse_osu_mania_bytes(bytes_of(virtual_map));
    REQUIRE(parsed.value);
    CHECK(std::ranges::none_of(parsed.value->audio_assets, [](const auto& asset) {
        return asset.source_path == "virtual";
    }));
    CHECK(std::ranges::none_of(parsed.value->resources, [](const auto& resource) {
        return resource.has_role(resource_role_t::music);
    }));
}

TEST_CASE("An osu! export without music says so", "[unit][format][osu-mania]") {
    const std::string text = "#TITLE Song\n#BPM 120\n#WAV01 kick.wav\n#00111:01\n#00118:01\n#00119:01\n";
    const auto bms = parse_bms_bytes(bytes_of(text), {.lane_profile_id = "bme-7k-outside-scratch"});
    REQUIRE(bms.value.song);
    CHECK(to_osu(*bms.value.song).contains("AudioFilename: virtual\n"));
}

TEST_CASE("An osu! map opens when its last keysounds play after its last note", "[unit][format][osu-mania]") {
    auto map = virtual_map;
    map.insert(map.find("[TimingPoints]"), "Sample,-3000,0,\"kick.ogg\",100\nSample,9000,0,\"kick.ogg\",100\n");
    const auto parsed = parse_osu_mania_bytes(bytes_of(map));
    INFO((parsed.diagnostics.empty() ? std::string{} : parsed.diagnostics.front().message));
    REQUIRE(parsed.value);
    std::size_t sounds{};
    for (const auto& measure : parsed.value->charts.front().measures) sounds += measure.bgm_events.size();
    CHECK(sounds == 3);
    const auto again = to_osu(*parsed.value);
    CHECK(again.contains("Sample,-3000,"));
    CHECK(again.contains("Sample,9000,"));
}
