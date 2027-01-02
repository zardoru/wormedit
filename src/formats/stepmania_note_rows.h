#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace wormedit::stepmania_detail {

struct note_row_t {
    std::uint64_t position{};
    std::size_t line{};
    std::string symbols;
    std::vector<std::string> suffixes;
};

// Reads a #NOTES map into rows per measure; symbols are upper case, one per lane.
auto parse_row_map(std::string_view source, std::uint32_t lanes, std::uint64_t divisions,
                   std::size_t max_measures, std::size_t max_events, std::size_t source_order)
    -> std::vector<std::vector<note_row_t>>;

} // namespace wormedit::stepmania_detail
