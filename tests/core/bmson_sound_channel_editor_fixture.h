#pragma once

// Shared by the BMSON sound channel editor test files. Keep it to fixtures and predicates.

#include <wormedit/core/command.h>
#include <wormedit/core/document.h>
#include <wormedit/formats/bmson.h>

#include <catch2/catch_test_macros.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <span>
#include <string>

namespace wormedit::bmson_sound_channel_test {

inline auto fixture() -> wormedit::song_document_t {
    std::ifstream input(std::filesystem::path(WORMEDIT_FIXTURE_DIR) / "bmson" /
                            "published-vox-slicing.bmson", std::ios::binary);
    const std::string bytes{std::istreambuf_iterator<char>(input),
                            std::istreambuf_iterator<char>()};
    const auto parsed = wormedit::parse_bmson_bytes(
        std::as_bytes(std::span{bytes.data(), bytes.size()}));
    REQUIRE(parsed.value.has_value());
    return *parsed.value;
}

inline auto first_measure_position(const wormedit::song_document_t& song, std::uint64_t row)
    -> wormedit::local_position_t {
    return {song.charts.front().measures.front().id, row};
}

inline void require_t463_applied(const wormedit::document_command_result_t& result) {
    INFO((result.diagnostics.empty() ? "No diagnostic" : result.diagnostics.front().message));
    REQUIRE(result.applied);
}

template <typename T>
void expect_bmson_core(const T& condition) {
    REQUIRE(static_cast<bool>(condition));
}

} // namespace wormedit::bmson_sound_channel_test
