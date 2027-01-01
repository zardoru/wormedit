#pragma once

#include "timing_arithmetic.h"

namespace wormedit::timing_detail {

auto compare_positive_fractions(std::uint64_t left_numerator, std::uint64_t left_denominator,
                                std::uint64_t right_numerator, std::uint64_t right_denominator)
    -> int;
auto compare_row_to_integer(signed_rational_t row, std::uint64_t integer) -> std::optional<int>;
auto timing_seconds_at_row(const timing_index_t& timing, signed_rational_t absolute_row,
                           timing_boundary_side_t side) -> timing_query_result_t;
auto error(timing_error_code_t code, std::string message, std::optional<object_id_t> object = std::nullopt)
    -> timing_diagnostic_t;
auto warning(timing_error_code_t code, std::string message,
             std::optional<object_id_t> object = std::nullopt) -> timing_diagnostic_t;
void fingerprint_mix(std::uint64_t& fingerprint, std::uint64_t value);
void fingerprint_position(std::uint64_t& fingerprint, local_position_t position);
auto timing_fingerprint(const chart_document_t& chart) -> std::uint64_t;

template <std::size_t Numerators, std::size_t Denominators>
auto positive_fraction(const std::uint64_t (&numerator_factors)[Numerators],
                       const std::uint64_t (&denominator_factors)[Denominators])
    -> std::optional<signed_rational_t> {
    auto numerators = std::to_array(numerator_factors);
    auto denominators = std::to_array(denominator_factors);
    if (std::ranges::find(denominators, std::uint64_t{}) != denominators.end()) {
        return std::nullopt;
    }
    if (std::ranges::find(numerators, std::uint64_t{}) != numerators.end()) {
        return signed_rational_t{};
    }
    for (auto& numerator : numerators) {
        for (auto& denominator : denominators) {
            const auto divisor = std::gcd(numerator, denominator);
            numerator /= divisor;
            denominator /= divisor;
        }
    }
    auto numerator = std::uint64_t{1};
    auto denominator = std::uint64_t{1};
    for (const auto factor : numerators) {
        const auto product = checked_math::checked_multiply(numerator, factor);
        if (!product || *product > timing_arithmetic::positive_limit) {
            return std::nullopt;
        }
        numerator = *product;
    }
    for (const auto factor : denominators) {
        const auto product = checked_math::checked_multiply(denominator, factor);
        if (!product) {
            return std::nullopt;
        }
        denominator = *product;
    }
    return timing_arithmetic::try_normalize({static_cast<std::int64_t>(numerator), denominator});
}

} // namespace wormedit::timing_detail
