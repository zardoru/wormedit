#pragma once

#include <wormedit/core/document.h>

#include <cstdint>
#include <vector>

// The chart's own timing values by row, which recipes multiply.
namespace wormedit::sv_recipe_detail {

struct authored_multiplier_t {
    std::uint64_t row{};
    long double value{};
    auto operator==(const authored_multiplier_t&) const -> bool = default;
};

// Both lists are in playback order; the last value on a row is the one that lasts.
[[nodiscard]] auto base_events_for(const chart_document_t& chart, sv_recipe_output_t output,
                                   const measure_index_t& index) -> std::vector<authored_multiplier_t>;
[[nodiscard]] auto bpm_values_for(const chart_document_t& chart, const measure_index_t& index)
    -> std::vector<authored_multiplier_t>;
// The value in effect at `row`; 1 before the first event.
[[nodiscard]] auto base_value_at(const std::vector<authored_multiplier_t>& events, std::uint64_t row)
    -> long double;

} // namespace wormedit::sv_recipe_detail
