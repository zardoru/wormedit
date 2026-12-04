#include <wormedit/formats/osu_mania.h>
#include <wormedit/formats/relative_path.h>
#include <wormedit/formats/stepmania.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace {

struct reader_case_t {
    std::string text;
    std::optional<std::string> accepted_as;
};

// Reader rule for resource names in existing charts: lenient about "./" and "//" (normalized),
// strict about traversal, absolute and drive forms, NUL and file-less names.
const std::array reader_cases{
    reader_case_t{"./song.ogg", "song.ogg"},
    reader_case_t{"sounds//kick.wav", "sounds/kick.wav"},
    reader_case_t{"sub\\a.ogg", "sub/a.ogg"},
    reader_case_t{"sub/./a.ogg", "sub/a.ogg"},
    reader_case_t{"sub/x/../a.ogg", std::nullopt},
    reader_case_t{"../x.ogg", std::nullopt},
    reader_case_t{"..\\x.ogg", std::nullopt},
    reader_case_t{"..", std::nullopt},
    reader_case_t{"/abs/x.ogg", std::nullopt},
    reader_case_t{"\\abs\\x.ogg", std::nullopt},
    reader_case_t{"C:/x.ogg", std::nullopt},
    reader_case_t{"", std::nullopt},
    reader_case_t{"./", std::nullopt},
    reader_case_t{"sound/", std::nullopt},
    reader_case_t{std::string("kick\0.ogg", 9), std::nullopt},
};

auto as_bytes(std::string_view text) -> std::span<const std::byte> {
    return std::as_bytes(std::span{text.data(), text.size()});
}

auto audio_source_paths(const wormedit::song_document_t& song) -> std::vector<std::string> {
    std::vector<std::string> paths;
    for (const auto& asset : song.audio_assets) paths.push_back(asset.source_path.generic_string());
    return paths;
}

} // namespace

TEST_CASE("chart resource reader normalizes lenient spellings and rejects traversal",
          "[formats][relative_path][reader]") {
    for (const auto& row : reader_cases) {
        INFO("input: " << row.text);
        const auto result = wormedit::relative_path_from_chart_text(row.text);
        if (!row.accepted_as) {
            CHECK_FALSE(result.has_value());
            continue;
        }
        REQUIRE(result.has_value());
        CHECK(result->generic_string() == *row.accepted_as);
    }
}

TEST_CASE("StepMania MUSIC with a leading dot segment imports the normalized path",
          "[formats][stepmania][reader]") {
    constexpr std::string_view source =
        "#MUSIC:./song.ogg;#BPMS:0=120;#NOTES:\n"
        "dance-single:\nTest:\nHard:\n5:\n0,0,0,0,0:\n1000\n0000\n0000\n0000\n;";
    const auto parsed = wormedit::parse_stepmania_bytes(as_bytes(source));
    REQUIRE(parsed.value.has_value());
    CHECK(audio_source_paths(*parsed.value) == std::vector<std::string>{"song.ogg"});
}

TEST_CASE("StepMania MUSIC with parent traversal stays unbound",
          "[formats][stepmania][reader]") {
    constexpr std::string_view source =
        "#MUSIC:../x.ogg;#BPMS:0=120;#NOTES:\n"
        "dance-single:\nTest:\nHard:\n5:\n0,0,0,0,0:\n1000\n0000\n0000\n0000\n;";
    const auto parsed = wormedit::parse_stepmania_bytes(as_bytes(source));
    REQUIRE(parsed.value.has_value());
    CHECK(parsed.value->audio_assets.empty());
}

TEST_CASE("osu! AudioFilename with doubled separators imports the normalized path",
          "[formats][osu_mania][reader]") {
    constexpr std::string_view source = R"osu(osu file format v14

[General]
AudioFilename: sounds//kick.wav
Mode: 3

[Metadata]
Title:Reader

[Difficulty]
CircleSize:4

[TimingPoints]
0,500,4,2,1,70,1,0

[HitObjects]
64,192,0,1,0,0:0:0:0:
)osu";
    const auto parsed = wormedit::parse_osu_mania_bytes(as_bytes(source));
    REQUIRE(parsed.value.has_value());
    CHECK(audio_source_paths(*parsed.value) == std::vector<std::string>{"sounds/kick.wav"});
}

TEST_CASE("osu! AudioFilename with parent traversal is rejected",
          "[formats][osu_mania][reader]") {
    constexpr std::string_view source = R"osu(osu file format v14

[General]
AudioFilename: ../x.ogg
Mode: 3

[Metadata]
Title:Reader

[Difficulty]
CircleSize:4

[TimingPoints]
0,500,4,2,1,70,1,0

[HitObjects]
64,192,0,1,0,0:0:0:0:
)osu";
    const auto parsed = wormedit::parse_osu_mania_bytes(as_bytes(source));
    CHECK_FALSE(parsed.ok());
    CHECK(std::ranges::any_of(parsed.diagnostics, [](const auto& diagnostic) {
        return diagnostic.code == wormedit::osu_mania_parse_diagnostic_code_t::invalid_resource_path;
    }));
}
