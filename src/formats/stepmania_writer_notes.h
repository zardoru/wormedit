#pragma once

#include <wormedit/formats/stepmania.h>

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace wormedit::stepmania_detail {

// The song-level #KEYSOUNDS list as written: `names` keeps list positions (an
// empty name is a placeholder), `bound` marks entries some resource maps to.
struct keysound_table_t {
    std::vector<std::string> names;
    std::vector<bool> bound;
    std::map<resource_id_t, std::size_t> indices;

    static auto spelled_digits(std::string_view spelling) -> std::optional<std::string>;
    static auto digits_value(const std::string& digits) -> std::optional<std::uint64_t>;
    // `[n]` text for a sounded cell. An unchanged index keeps its original
    // spelling; a sound-less cell keeps an original index that bound nothing.
    auto suffix(const std::optional<resource_id_t>& sound, std::string_view spelling) const
        -> std::string;
};

// The chart's #NOTES rows, or nothing after reporting why they cannot be written.
auto note_map_text(const chart_document_t& chart,
                   std::vector<stepmania_write_diagnostic_t>& diagnostics,
                   std::size_t max_rows_per_measure, std::size_t max_output_bytes,
                   const keysound_table_t& keysounds)
    -> std::optional<std::string>;

} // namespace wormedit::stepmania_detail
