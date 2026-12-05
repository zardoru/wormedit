#pragma once

#include <wormedit/core/result.h>

#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace wormedit {

inline constexpr std::uint64_t default_divisions_per_standard_measure = 960;

enum class measure_error_t {
    none,
    empty,
    invalid_syntax,
    non_positive,
    zero_denominator,
    overflow,
    zero_resolution,
    non_integral_capacity,
    meter_mismatch,
};

struct rational_t {
    [[nodiscard]] static auto from(std::string_view text) -> result_t<rational_t, measure_error_t>;

    std::uint64_t numerator{};
    std::uint64_t denominator{1};

    auto operator==(const rational_t&) const -> bool = default;
};

struct meter_t {
    std::uint32_t numerator{};
    std::uint32_t denominator{};

    auto operator==(const meter_t&) const -> bool = default;
};

using measure_parse_result_t = result_t<rational_t, measure_error_t>;

struct measure_definition_t {
    rational_t length;
    std::optional<meter_t> meter;
    auto operator==(const measure_definition_t&) const -> bool = default;
};

// A measure fraction placed on a row grid. offset_rows is the exact position
// minus the chosen row, in rows; it is zero only when the grid is exact.
struct measure_row_fit_t {
    std::uint64_t row{};
    double offset_rows{};
    bool is_exact{true};
    auto operator==(const measure_row_fit_t&) const -> bool = default;
};

struct measure_capacity_t {
    [[nodiscard]] static auto from(std::uint64_t divisions_per_standard_measure,
                                   const measure_definition_t& measure)
        -> result_t<measure_capacity_t, measure_error_t>;
    // Nearest row for a fraction in [0, 1]; a fraction of 1 is accepted only
    // when allows_end. Rounding never lands on the end row, so an inexact
    // fraction stays inside its measure.
    [[nodiscard]] auto nearest_row(rational_t fraction, bool allows_end) const
        -> std::optional<measure_row_fit_t>;
    std::uint64_t row_capacity{};
    auto operator==(const measure_capacity_t&) const -> bool = default;
};
struct measure_validation_t {
    [[nodiscard]] static auto from(result_t<measure_capacity_t, measure_error_t>&& outcome)
        -> measure_validation_t;
    std::optional<std::uint64_t> row_capacity;
    measure_error_t error{measure_error_t::none};

    [[nodiscard]] explicit operator bool() const noexcept
    {
        return row_capacity.has_value();
    }
};

struct bmson_grid_t {
    [[nodiscard]] static auto from(std::uint64_t divisions_per_standard_measure)
        -> std::optional<bmson_grid_t>;

    std::uint64_t resolution{};
    std::uint64_t pulses_per_editor_row{};
};

[[nodiscard]] auto parse_measure_length(std::string_view text) -> measure_parse_result_t;
// Candidate meters for a measure length, using denominators 4, 8 and 16 in
// that order. A candidate exists only when length * denominator is a positive
// integer that fits a meter numerator, so the list holds at most three entries
// and is empty when no such signature represents the length exactly.
[[nodiscard]] auto suggest_meters(const rational_t& length) -> std::vector<meter_t>;
[[nodiscard]] auto validate_measure(
    std::uint64_t divisions_per_standard_measure,
    const measure_definition_t& measure) -> measure_validation_t;
[[nodiscard]] auto bmson_pulse_for_row(
    const bmson_grid_t& grid,
    std::uint64_t absolute_editor_row) -> std::optional<std::uint64_t>;

} // namespace wormedit
