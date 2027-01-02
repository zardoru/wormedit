#include "stepmania_position.h"

#include <wormedit/core/document.h>

#include <limits>

namespace wormedit::stepmania_detail {

auto local_position(std::uint64_t row, std::uint64_t divisions) -> local_position_t {
    return {measure_id_t{row / divisions + 1}, row % divisions};
}

auto absolute_row_for(const chart_document_t& chart, local_position_t position)
    -> std::optional<std::uint64_t> {
    if (position.row >= chart.divisions_per_standard_measure)
        return std::nullopt;
    const auto found = chart.find_measure(position.measure);
    if (found == nullptr)
        return std::nullopt;
    const auto index = static_cast<std::uint64_t>(found - chart.measures.data());
    if (index > (std::numeric_limits<std::uint64_t>::max() - position.row) /
                    chart.divisions_per_standard_measure)
        return std::nullopt;
    return index * chart.divisions_per_standard_measure + position.row;
}

} // namespace wormedit::stepmania_detail
