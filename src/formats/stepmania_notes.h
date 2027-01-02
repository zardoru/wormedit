#pragma once

#include <cstdint>
#include <vector>

namespace wormedit {
struct chart_document_t;
struct lane_layout_t;
}

namespace wormedit::stepmania_detail {

struct field_t;
struct note_row_t;
struct stepmania_parse_state_t;

// Turns note rows into the chart's notes, holds and autokeysound BGM events.
// The chart's measures must already cover every row.
void append_note_map_rows(stepmania_parse_state_t& context, chart_document_t& chart,
                          const std::vector<std::vector<note_row_t>>& rows,
                          std::uint32_t lane_count, const lane_layout_t& layout,
                          const field_t& note_field);

} // namespace wormedit::stepmania_detail
