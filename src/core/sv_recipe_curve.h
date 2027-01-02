#pragma once

#include <wormedit/core/sv_recipe.h>

#include <cstdint>
#include <optional>
#include <string>

// The recipe's own math: where its range and fractions fall on chart rows, and what its curve is
// worth there. Validation, sampling and preparation all evaluate through these.
namespace wormedit::sv_recipe_detail {

void reject(diagnostic_list_t& diagnostics, diagnostic_code_t code, std::string message);

// Rows into `span` at an exact fraction of it. Nothing when the fraction falls between rows.
[[nodiscard]] auto offset_for_fraction(std::uint64_t span, signed_rational_t fraction)
    -> std::optional<std::uint64_t>;
[[nodiscard]] auto offset_for_fraction_sum(std::uint64_t span, signed_rational_t left, signed_rational_t right)
    -> std::optional<std::uint64_t>;

[[nodiscard]] auto recipe_range(const sv_recipe_t& recipe, const measure_index_t& index)
    -> std::optional<sv_recipe_row_range_t>;
// The normalized position p in [0, 1] of a row in the range.
[[nodiscard]] auto recipe_position_for_row(const sv_recipe_row_range_t& range, std::uint64_t row) -> long double;

// NaN for a Lua curve, whose values come from the scoped backend.
[[nodiscard]] auto curve_value(const sv_recipe_t& recipe, long double p) -> long double;
[[nodiscard]] auto is_valid_curve_result(long double value, sv_recipe_output_t output) -> bool;
[[nodiscard]] auto is_step_curve(sv_recipe_curve_t curve) -> bool;

} // namespace wormedit::sv_recipe_detail
