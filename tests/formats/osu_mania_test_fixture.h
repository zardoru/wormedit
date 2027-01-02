#pragma once

// Shared fixtures for the osu!mania codec tests (osu_mania_tests.cpp and its topic splits).

#include <wormedit/formats/native_project.h>
#include <wormedit/formats/osu_mania.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace wormedit::osu_mania_test {

inline auto bytes(std::string_view source) -> std::vector<std::byte> {
    std::vector<std::byte> result;
    result.reserve(source.size());
    for (const auto character : source) {
        result.push_back(static_cast<std::byte>(static_cast<unsigned char>(character)));
    }
    return result;
}

inline auto read_fixture(std::string_view name) -> std::vector<std::byte> {
    std::ifstream stream(std::filesystem::path(WORMEDIT_FIXTURE_DIR) / "osu" / name,
                         std::ios::binary);
    const std::string source{std::istreambuf_iterator<char>(stream),
                             std::istreambuf_iterator<char>()};
    return bytes(source);
}

inline auto fixture(std::string_view name) -> wormedit::osu_mania_parse_outcome_t {
    return wormedit::parse_osu_mania_bytes(read_fixture(name));
}

inline auto parse_inline(std::string_view source) -> wormedit::osu_mania_parse_outcome_t {
    return wormedit::parse_osu_mania_bytes(bytes(source));
}

inline auto timing_fixture(std::string_view timing, std::string_view hits,
                            std::string_view version = "14") -> std::string {
    return "osu file format v" + std::string(version) +
           "\n[General]\nMode:3\n[Difficulty]\nCircleSize:4\n[TimingPoints]\n" +
           std::string(timing) + "[HitObjects]\n" + std::string(hits);
}

inline auto source_note(const wormedit::chart_document_t& chart, std::string_view prefix)
    -> const wormedit::note_t* {
    for (const auto& measure : chart.measures)
        for (const auto& note : measure.notes)
            if (note.provenance.source_spelling.read().starts_with(prefix)) return &note;
    return nullptr;
}

inline auto native_reopen(const wormedit::song_document_t& song) -> wormedit::song_document_t {
    const auto written = wormedit::write_native_project(song);
    REQUIRE(written.value);
    auto parsed = wormedit::parse_native_project(*written.value);
    REQUIRE(parsed.value);
    return std::move(*parsed.value);
}

inline auto write_inline(const wormedit::song_document_t& song,
                         wormedit::osu_mania_write_options_t options = {})
    -> wormedit::osu_mania_write_outcome_t {
    return wormedit::write_osu_mania(song, options);
}

inline constexpr std::string_view rewiring_source = R"osu(osu file format v14

[General]
AudioFilename: music.ogg
Mode: 3
PreviewTime: 12500

[Editor]
Bookmarks: 1000,2500

[Metadata]
Title:Rewiring check
Artist:Wormedit
Creator:Test author
Version:Timing reset fixture
Tags:one two-three
UnknownField:retain me

[Difficulty]
HPDrainRate:5
CircleSize:4
OverallDifficulty:7
ApproachRate:9

[Events]
0,0,"background.jpg",0,0
Video,1000,"background.mp4",0,0

[TimingPoints]
0,500,4,2,1,70,1,0
1000,-50,4,3,2,65,0,9
1500,500,2,2,1,70,1,0
2499,400,2,2,1,70,1,0
2499,400,3,2,1,70,1,0

[HitObjects]
64,192,-500,1,0,0:0:0:0:
128,192,1000,1,0,0:0:0:0:
192,192,1400,128,0,2500:0:0:0:
256,192,1500,1,0,0:0:0:0:
320,192,2499,1,0,0:0:0:0:
384,192,2500,1,0,0:0:0:0:
)osu";

inline auto has_code(const wormedit::osu_mania_parse_outcome_t& result,
                     wormedit::osu_mania_parse_diagnostic_code_t code) -> bool {
    return std::ranges::any_of(result.diagnostics, [code](const auto& diagnostic) {
        return diagnostic.code == code &&
               diagnostic.severity == wormedit::diagnostic_severity_t::error;
    });
}

inline auto note_source_times(const wormedit::chart_document_t& chart) -> std::vector<std::int64_t> {
    std::vector<std::int64_t> result;
    for (const auto& measure : chart.measures) {
        for (const auto& note : measure.notes) {
            const auto& source = note.provenance.source_spelling.read();
            const auto first = source.find(',');
            const auto second = first == std::string::npos ? first : source.find(',', first + 1);
            const auto begin = second == std::string::npos ? second : second + 1;
            const auto end = begin == std::string::npos ? begin : source.find(',', begin);
            if (begin == std::string::npos || end == std::string::npos)
                continue;
            std::int64_t time{};
            const auto parsed = std::from_chars(source.data() + begin, source.data() + end, time);
            if (parsed.ec == std::errc{} && parsed.ptr == source.data() + end)
                result.push_back(time);
        }
    }
    std::ranges::sort(result);
    return result;
}

} // namespace wormedit::osu_mania_test
