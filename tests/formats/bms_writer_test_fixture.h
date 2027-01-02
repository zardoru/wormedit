#pragma once

// Shared fixtures for the BMS writer tests (bms_writer_tests.cpp and its topic splits).

#include "formats/bms_program_import_internal.h"

#include <wormedit/formats/bms.h>
#include <wormedit/formats/bms_writer.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <source_location>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace wormedit::bms_writer_test {

inline auto parse(std::string_view source, wormedit::bms_parse_options_t options = {})
    -> wormedit::bms_parse_outcome_t {
    return wormedit::parse_bms_legacy_witness(std::as_bytes(std::span{source.data(), source.size()}),
                                     std::move(options));
}

inline auto has_error(const wormedit::bms_write_outcome_t& result,
                      wormedit::bms_write_diagnostic_code_t code) -> bool {
    return std::ranges::any_of(result.diagnostics, [&](const auto& diagnostic) {
        return diagnostic.severity == wormedit::diagnostic_severity_t::error &&
               diagnostic.code == code;
    });
}

inline auto has_warning(const wormedit::bms_write_outcome_t& result,
                        wormedit::bms_write_diagnostic_code_t code) -> bool {
    return std::ranges::any_of(result.diagnostics, [&](const auto& diagnostic) {
        return diagnostic.severity == wormedit::diagnostic_severity_t::warning &&
               diagnostic.code == code;
    });
}

inline auto line_order(std::string_view text, std::string_view line) -> std::size_t {
    const auto position = text.find(line);
    if (position == std::string_view::npos)
        return std::string_view::npos;
    return static_cast<std::size_t>(std::ranges::count(text.substr(0, position), '\n'));
}

inline auto occurrences(std::string_view text, std::string_view needle) -> std::size_t {
    std::size_t count{};
    for (std::size_t position = 0;
         (position = text.find(needle, position)) != std::string_view::npos;
         position += needle.size()) {
        ++count;
    }
    return count;
}

inline auto simple_chart() -> wormedit::bms_parse_outcome_t {
    constexpr std::string_view source = "#PLAYER 1\n"
                                        "#TITLE Original title\n"
                                        "#SUBTITLE Side title\n"
                                        "#ARTIST Original artist\n"
                                        "#SUBARTIST Guest artist\n"
                                        "#PLAYLEVEL 12\n"
                                        "#RANK 2\n"
                                        "#STAGEFILE stage.png\n"
                                        "#BANNER banner.png\n"
                                        "#PREVIEW preview.ogg\n"
                                        "#GENRE Example\n"
                                        "#CUSTOM_EXTENSION retained value\n"
                                        "#BPM 120\n"
                                        "#WAV01 click.wav\n"
                                        "#00002:3/4\n"
                                        "#00102:5/4\n"
                                        "#00011:0101\n";
    wormedit::bms_parse_options_t options;
    options.lane_profile_id = "bme-7k-outside-scratch";
    return parse(source, std::move(options));
}

inline auto read_fixture_text(std::string_view relative) -> std::string {
    std::ifstream stream(std::filesystem::path(WORMEDIT_FIXTURE_DIR) / relative,
                         std::ios::binary);
    return {std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
}

template <typename T> void require_bms_export(const T& value,
    const std::source_location& where = std::source_location::current()) {
    INFO("BMS export assertion at " << where.line());
    if constexpr (requires { value.diagnostics; })
        for (const auto& diagnostic : value.diagnostics) UNSCOPED_INFO(diagnostic.message);
    REQUIRE(static_cast<bool>(value));
}

} // namespace wormedit::bms_writer_test
