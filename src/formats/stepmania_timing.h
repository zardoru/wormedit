#pragma once

#include <vector>

namespace wormedit {
struct chart_document_t;
}

namespace wormedit::stepmania_detail {

struct field_t;
struct stepmania_parse_state_t;

// Reads offset, BPMs, pauses, warps, scrolls and speeds into the chart. In SSC
// files a chart's own timing field replaces the song's field of the same name.
void parse_timing_fields(stepmania_parse_state_t& context, const std::vector<field_t>& song_fields,
                         const std::vector<field_t>& chart_fields, chart_document_t& chart);

} // namespace wormedit::stepmania_detail
