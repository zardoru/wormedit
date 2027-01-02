#include "sv_recipe_curve.h"
#include "checked_math.h"
#include <wormedit/core/rational.h>

#include <cmath>
#include <limits>
#include <numeric>
#include <utility>

namespace wormedit {

void sv_recipe_detail::reject(diagnostic_list_t& diagnostics, diagnostic_code_t code, std::string message) {
    diagnostics.push_back(error(code, std::move(message)));
}

auto sv_recipe_detail::offset_for_fraction(std::uint64_t span, signed_rational_t fraction)
    -> std::optional<std::uint64_t> {
    if (fraction.numerator < 0 || fraction.denominator == 0) {
        return std::nullopt;
    }
    return checked_math::multiply_divide_exact(span, static_cast<std::uint64_t>(fraction.numerator),
                                 fraction.denominator);
}

auto sv_recipe_detail::offset_for_fraction_sum(std::uint64_t span, signed_rational_t left, signed_rational_t right)
    -> std::optional<std::uint64_t> {
    if (left.numerator < 0 || right.numerator < 0 || left.denominator == 0 ||
        right.denominator == 0) {
        return std::nullopt;
    }
    auto left_numerator = static_cast<std::uint64_t>(left.numerator);
    auto right_numerator = static_cast<std::uint64_t>(right.numerator);
    auto left_denominator = left.denominator;
    auto right_denominator = right.denominator;
    const auto common = std::gcd(left_denominator, right_denominator);
    const auto left_factor = right_denominator / common;
    const auto right_factor = left_denominator / common;
    if ((left_factor != 0 &&
         left_numerator > std::numeric_limits<std::uint64_t>::max() / left_factor) ||
        (right_factor != 0 &&
         right_numerator > std::numeric_limits<std::uint64_t>::max() / right_factor) ||
        (left_denominator != 0 &&
         left_factor > std::numeric_limits<std::uint64_t>::max() / left_denominator)) {
        return std::nullopt;
    }
    left_numerator *= left_factor;
    right_numerator *= right_factor;
    if (right_numerator > std::numeric_limits<std::uint64_t>::max() - left_numerator) {
        return std::nullopt;
    }
    const auto denominator = left_denominator * left_factor;
    return checked_math::multiply_divide_exact(span, left_numerator + right_numerator, denominator);
}

auto sv_recipe_detail::recipe_range(const sv_recipe_t& recipe, const measure_index_t& index)
    -> std::optional<sv_recipe_row_range_t> {
    const auto begin = index.row_of(recipe.range.begin);
    const auto end = index.row_of(recipe.range.end, measure_chart_end_policy_t::allow);
    if (!begin || !end || *end <= *begin) {
        return std::nullopt;
    }
    return sv_recipe_row_range_t{*begin, *end};
}

auto sv_recipe_detail::curve_value(const sv_recipe_t& recipe, long double p) -> long double {
    const auto& values = recipe.parameters;
    switch (recipe.curve) {
    case sv_recipe_curve_t::constant:
        return to_long_double(values.value_from);
    case sv_recipe_curve_t::linear: {
        const auto from = to_long_double(values.value_from);
        return from + (to_long_double(values.value_to) - from) * p;
    }
    case sv_recipe_curve_t::exponential: {
        const auto from = to_long_double(values.value_from);
        const auto delta = to_long_double(values.value_to) - from;
        const auto shape = to_long_double(values.shape);
        if (std::abs(shape) < 1.0e-8L) {
            return from + delta * p;
        }
        return from + delta * std::expm1(shape * p) / std::expm1(shape);
    }
    case sv_recipe_curve_t::bump: {
        const auto begin = to_long_double(values.bump_start);
        const auto end = begin + to_long_double(values.bump_length);
        return p >= begin && p < end ? to_long_double(values.bump_x)
                                     : to_long_double(values.bump_y);
    }
    case sv_recipe_curve_t::lua_expression:
        break;  // Script values are materialized through the scoped backend.
    }
    return std::numeric_limits<long double>::quiet_NaN();
}

auto sv_recipe_detail::is_valid_curve_result(long double value, sv_recipe_output_t output) -> bool {
    constexpr long double maximum_curve_output = 1'000'000'000.0L;
    return std::isfinite(value) && std::abs(value) <= maximum_curve_output &&
           (output != sv_recipe_output_t::speeds || value >= 0.0L);
}

auto sv_recipe_detail::recipe_position_for_row(const sv_recipe_row_range_t& range,
                                               std::uint64_t row) -> long double {
    return static_cast<long double>(row - range.begin) /
           static_cast<long double>(range.end - range.begin);
}

auto sv_recipe_detail::is_step_curve(sv_recipe_curve_t curve) -> bool {
    return curve == sv_recipe_curve_t::constant || curve == sv_recipe_curve_t::bump;
}

} // namespace wormedit
