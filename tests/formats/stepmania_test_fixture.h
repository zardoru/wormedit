#pragma once

// Shared fixtures for the StepMania codec tests (stepmania_tests.cpp and its topic splits).

#include <wormedit/formats/stepmania.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace wormedit::stepmania_test {

inline auto read_binary(const std::filesystem::path& path) -> std::vector<std::byte> {
    std::ifstream stream(path, std::ios::binary);
    const std::string source{std::istreambuf_iterator<char>(stream),
                             std::istreambuf_iterator<char>()};
    std::vector<std::byte> bytes;
    bytes.reserve(source.size());
    for (const auto character : source)
        bytes.push_back(static_cast<std::byte>(static_cast<unsigned char>(character)));
    return bytes;
}

inline auto fixture(std::string_view name, wormedit::stepmania_profile_t profile,
                    wormedit::stepmania_timing_syntax_t syntax =
                        wormedit::stepmania_timing_syntax_t::unspecified,
                    wormedit::stepmania_implementation_profile_t implementation =
                        wormedit::stepmania_implementation_profile_t::unspecified)
    -> wormedit::stepmania_parse_outcome_t {
    auto options = wormedit::stepmania_parse_options_t{};
    options.profile = profile;
    options.source_timing_syntax = syntax;
    options.source_implementation_profile = implementation;
    return wormedit::parse_stepmania_bytes(
        read_binary(std::filesystem::path(WORMEDIT_FIXTURE_DIR) / "stepmania" / name), options);
}

inline auto at(wormedit::local_position_t position, std::uint64_t measure, std::uint64_t row) -> bool {
    return position.measure.value == measure && position.row == row;
}

} // namespace wormedit::stepmania_test
