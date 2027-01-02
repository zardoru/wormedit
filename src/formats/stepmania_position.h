#pragma once

#include <wormedit/core/position_types.h>

#include <cstdint>
#include <optional>

namespace wormedit {
struct chart_document_t;
}

namespace wormedit::stepmania_detail {

// StepMania counts rows from the start of the chart, in measures of equal length.
auto local_position(std::uint64_t row, std::uint64_t divisions) -> local_position_t;
auto absolute_row_for(const chart_document_t& chart, local_position_t position)
    -> std::optional<std::uint64_t>;

} // namespace wormedit::stepmania_detail
