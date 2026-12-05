#include <wormedit/core/rational.h>
#include <wormedit/core/numeric_text.h>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cmath>
#include <limits>
#include <optional>

using namespace wormedit;

TEST_CASE("Exact decimal text accepts signed scientific notation without rounding",
          "[unit][core][rational][numeric-text]") {
    const std::pair<std::string_view, signed_rational_t> cases[] = {
        {"1.00001E+07", {10'000'100, 1}}, {"25e-1", {5, 2}},
        {"-1.25E-1", {-1, 8}}, {"+.5e+1", {5, 1}}, {"1.e2", {100, 1}},
        {"0e2147483647", {0, 1}}, {"2e-19", {1, 5'000'000'000'000'000'000ULL}},
        {"92233720368547758070e-1", {INT64_MAX, 1}},
        {"-9223372036854775808e0", {INT64_MIN, 1}}, {"0.000", {0, 1}},
    };
    for (const auto& [text, expected] : cases) {
        INFO(text);
        CHECK(parse_exact_decimal(text) == expected);
    }
}

TEST_CASE("Exact decimal text rejects malformed exponents and unrepresentable values",
          "[unit][core][rational][numeric-text]") {
    for (const auto text : {"", ".", "e2", "1e", "1e+", "1e+-2", "1e--2", "1e++2",
                            "1e2e3", "1.2.0", "1/2", "NaN", "inf", " 1", "1 ",
                            "9223372036854775808", "-9223372036854775809",
                            "1e-20", "1e2147483647", "1e-2147483648", "1e2147483648"}) {
        INFO(text);
        CHECK_FALSE(parse_exact_decimal(text));
    }
}

TEST_CASE("IEEE-754 rationalization distinguishes exact and approximate values",
          "[unit][core][rational]") {
    const auto exact = rationalized_value_t::from(0.5);
    REQUIRE(exact);
    CHECK(exact->status == rationalization_phase_t::exact);
    CHECK((exact->value == rational_t{1, 2}));
    CHECK(exact->absolute_error_bound == 0.0L);
    CHECK(exact->iterations == 0);

    const auto approximate =
        rationalized_value_t::from(0.1, {.maximum_denominator = 100, .iteration_limit = 64});
    REQUIRE(approximate);
    CHECK(approximate->status == rationalization_phase_t::approximation);
    CHECK((approximate->value == rational_t{1, 10}));
    CHECK(approximate->absolute_error_bound > 0.0L);
}

TEST_CASE("IEEE-754 rationalization obeys denominator and iteration bounds",
          "[unit][core][rational]") {
    const auto denominator_bounded = rationalized_value_t::from(
        3.141592653589793, {.maximum_denominator = 1, .iteration_limit = 64});
    REQUIRE(denominator_bounded);
    CHECK(denominator_bounded->status == rationalization_phase_t::approximation);
    CHECK(denominator_bounded->value.denominator == 1);
    CHECK(denominator_bounded->iterations <= 64);

    const auto iteration_bounded = rationalized_value_t::from(
        3.141592653589793, {.maximum_denominator = 1'000'000, .iteration_limit = 1});
    REQUIRE(iteration_bounded);
    CHECK(iteration_bounded->status == rationalization_phase_t::approximation);
    CHECK(iteration_bounded->value.denominator == 1);
    CHECK(iteration_bounded->iterations == 1);

    const auto below_one_single_iteration =
        rationalized_value_t::from(0.9, {.maximum_denominator = 3, .iteration_limit = 1});
    REQUIRE(below_one_single_iteration);
    CHECK((below_one_single_iteration->value == rational_t{1, 1}));

    const auto small_positive =
        rationalized_value_t::from(std::numeric_limits<double>::denorm_min(),
                                    {.maximum_denominator = 100, .iteration_limit = 64});
    REQUIRE(small_positive);
    CHECK(small_positive->value.numerator > 0);
    CHECK(small_positive->value.denominator == 100);
}

TEST_CASE("IEEE-754 rationalization rejects invalid values and excessive error",
          "[unit][core][rational][negative]") {
    CHECK(rationalized_value_t::from(0.0).error().code == failure_code_t::invalid_request);
    CHECK(rationalized_value_t::from(-0.25).error().code == failure_code_t::invalid_request);
    CHECK(rationalized_value_t::from(std::numeric_limits<double>::infinity()).error().code ==
          failure_code_t::invalid_data);
    CHECK(rationalized_value_t::from(std::numeric_limits<double>::quiet_NaN()).error().code ==
          failure_code_t::invalid_data);
    CHECK(
        rationalized_value_t::from(0.5, {.maximum_denominator = 0, .iteration_limit = 64}).error().code ==
        failure_code_t::invalid_request);

    const auto rejected = rationalized_value_t::from(
        0.1,
        {.maximum_denominator = 100, .iteration_limit = 64, .maximum_absolute_error = 1.0e-30L});
    CHECK_FALSE(rejected);
    CHECK_FALSE(rejected.has_value());
    CHECK(rejected.error().code == failure_code_t::capacity_exceeded);
    CHECK(rejected.error().absolute_error_bound > 1.0e-30L);
}

TEST_CASE("snap filtering preserves configured order and exact fallback", "[unit][core][snap]") {
    constexpr std::array<std::uint64_t, 18> configured{4,  8,   6,   12,  16,  24,  32, 48, 64,
                                                       96, 192, 240, 320, 480, 960, 7,  0,  8};
    const auto state = filter_snap_denominators(960, configured, 6);

    REQUIRE(state);
    CHECK(state.active_denominator == 6);
    CHECK_FALSE(state.active_was_fallback);
    CHECK_FALSE(state.inserted_resolution_fallback);
    CHECK(
        (state.supported_denominators ==
         std::vector<std::uint64_t>{4, 8, 6, 12, 16, 24, 32, 48, 64, 96, 192, 240, 320, 480, 960}));

    constexpr std::array<std::uint64_t, 4> coarse_snaps{4, 8, 6, 12};
    const auto omitted_fallback = filter_snap_denominators(192, coarse_snaps, 5);
    REQUIRE(omitted_fallback);
    CHECK(omitted_fallback.active_denominator == 4);
    CHECK(omitted_fallback.active_was_fallback);
    CHECK_FALSE(omitted_fallback.inserted_resolution_fallback);
    CHECK(omitted_fallback.supported_denominators.front() == 4);

    constexpr std::array<std::uint64_t, 2> unsupported_snaps{5, 7};
    const auto exact_only_fallback = filter_snap_denominators(192, unsupported_snaps, 5);
    REQUIRE(exact_only_fallback);
    CHECK(exact_only_fallback.active_denominator == 192);
    CHECK(exact_only_fallback.active_was_fallback);
    CHECK(exact_only_fallback.inserted_resolution_fallback);
    CHECK((exact_only_fallback.supported_denominators == std::vector<std::uint64_t>{192}));
}

TEST_CASE("snap filtering rejects zero resolution", "[unit][core][snap][negative]") {
    const auto state = filter_snap_denominators(0, std::span<const std::uint64_t>{}, 1);
    CHECK_FALSE(state);
    CHECK(state.error == failure_code_t::invalid_request);
}

#include "../../src/core/text_util.h"
#include "../../src/core/timing_arithmetic.h"
#include <wormedit/core/bms36.h>

namespace {
void check_rational_conversions() {
    CHECK(to_long_double(rational_t{1, 0}) == 0);
    CHECK(to_double(signed_rational_t{0, 0}) == 0);
    CHECK(to_double(signed_rational_t{-3, 2}) == -1.5);
}
void check_row_clamp_policies() {
    CHECK(nearest_row(-2, 10, row_clamp_policy_t::both_ends) == 0);
    CHECK_FALSE(nearest_row(-2, 10, row_clamp_policy_t::upper_only));
    CHECK(nearest_row(12, 10, row_clamp_policy_t::upper_only) == 9);
    CHECK(nearest_row(4.5L, 10, row_clamp_policy_t::upper_only) == 5);
}
void check_row_end_policies() {
    CHECK(nearest_row(9.5L, 10, row_clamp_policy_t::upper_only) == 9);
    CHECK_FALSE(nearest_row(9.5L, 10, row_clamp_policy_t::reject_outside));
    CHECK(nearest_row(9.4L, 10, row_clamp_policy_t::reject_outside) == 9);
}
void check_explicit_trim_policy() {
    CHECK(text_util::trim("\v\f value\r\n", text_util::ascii_whitespace) == "value");
    CHECK(text_util::trim("\v value\t", " \t") == "\v value");
}
void check_bounded_utf8_validation() {
    CHECK(text_util::is_valid_bounded_text("é", 2));
    CHECK_FALSE(text_util::is_valid_bounded_text("é", 1));
    CHECK_FALSE(text_util::is_valid_bounded_text(std::string_view{"a\0b", 3}, 4));
    CHECK_FALSE(text_util::is_valid_bounded_text("\xc0\x80", 4));
}
void check_utf8_truncation_and_base36_policy() {
    CHECK(text_util::truncate_utf8("aéz", 2) == "a");
    CHECK(text_util::truncate_utf8("aéz", 3) == "aé");
    CHECK(bms36_value('a') == 10);
    CHECK(bms36_value('a', bms36_case_policy_t::uppercase_only) == -1);
}
} // namespace

TEST_CASE("shared helpers guard invalid rationals and preserve row clamp policies", "[unit][core][helpers]") {
    check_rational_conversions();
    check_row_clamp_policies();
    check_row_end_policies();
}

TEST_CASE("Rational display conversion rounds exact 64-bit ratios once to binary64",
          "[unit][core][rational][shared-arithmetic]") {
    struct case_t {
        rational_t value;
        double expected;
    };
    const case_t cases[] = {
        {{9'007'199'254'740'993ULL, 3}, 0x1.5555555555556p51},
        {{9'007'199'254'740'995ULL, 9'007'199'254'740'993ULL}, 0x1.0000000000001p0},
        {{UINT64_MAX, 3}, 0x1.5555555555555p62},
        {{1, UINT64_MAX}, 0x1p-64},
        {{UINT64_MAX, UINT64_MAX - 1}, 1.0},
        {{UINT64_MAX, 1}, 0x1p64},
        // Exact halfway values choose the even significand, including a carry into the exponent.
        {{(std::uint64_t{1} << 53) + 1, std::uint64_t{1} << 53}, 1.0},
        {{(std::uint64_t{1} << 53) + 3, std::uint64_t{1} << 53}, 0x1.0000000000002p0},
        {{(std::uint64_t{1} << 54) - 1, std::uint64_t{1} << 53}, 2.0},
    };
    for (const auto& [value, expected] : cases) {
        CAPTURE(value.numerator, value.denominator);
        CHECK(to_double(value) == expected);
    }
    CHECK(to_double(signed_rational_t{INT64_MIN, 3}) == -0x1.5555555555555p61);
    CHECK(to_double(signed_rational_t{-9'007'199'254'740'993LL, 3}) == -0x1.5555555555556p51);
    CHECK(to_long_double(rational_t{9'007'199'254'740'993ULL, 3}) == 3'002'399'751'580'331.0L);
}

TEST_CASE("exact subtraction reduces wide intermediates before rejecting overflow", "[unit][core][helpers]") {
    const auto value = timing_arithmetic::subtract_exact({INT64_MAX, 2}, {INT64_MAX, 3});
    REQUIRE(value);
    CHECK((*value == signed_rational_t{INT64_MAX, 6}));
    CHECK_FALSE(timing_arithmetic::subtract_exact({INT64_MIN, 1}, {1, 1}));
    CHECK_FALSE(timing_arithmetic::subtract_exact({1, 0}, {1, 1}));
}

TEST_CASE("text helpers use explicit whitespace and validate bounded UTF-8", "[unit][core][helpers]") {
    check_explicit_trim_policy();
    check_bounded_utf8_validation();
    check_utf8_truncation_and_base36_policy();
}

TEST_CASE("decimal exponent policy accepts careful reduction within the caller limit", "[unit][core][helpers]") {
    CHECK_FALSE(parse_exact_decimal("0e19", 18));
    CHECK(parse_exact_decimal("0e18", 18));
    CHECK((parse_exact_decimal("92233720368547758070e-1", 18) == signed_rational_t{INT64_MAX, 1}));
    CHECK((parse_exact_decimal("-9223372036854775808", 18) == signed_rational_t{INT64_MIN, 1}));
}

TEST_CASE("wide arithmetic and row fractions reduce without intermediate overflow", "[unit][core][helpers]") {
    const auto maximum = UINT64_MAX;
    CHECK((timing_arithmetic::rows_to_beat_fraction(maximum, maximum) == signed_rational_t{4, 1}));
    CHECK_FALSE(timing_arithmetic::rows_to_beat_fraction(1, 0));
    CHECK_FALSE(timing_arithmetic::rows_to_beat_fraction(1, 1, 0));
    CHECK((checked_math::gcd(wide_math::u128_t{2, 0}, wide_math::u128_t{3, 0}) == wide_math::u128_t{1, 0}));
    CHECK_FALSE(checked_math::checked_multiply(wide_math::u128_t{maximum, maximum}, 2));
}

TEST_CASE("multiply-divide is exact only when the quotient is integral and fits",
          "[unit][core][helpers]") {
    const auto maximum = UINT64_MAX;
    CHECK(checked_math::multiply_divide_exact(6, 2, 3) == std::optional<std::uint64_t>{4});
    CHECK(checked_math::multiply_divide_exact(0, 5, 3) == std::optional<std::uint64_t>{0});
    CHECK(checked_math::multiply_divide_exact(7, 0, 1) == std::optional<std::uint64_t>{0});
    CHECK_FALSE(checked_math::multiply_divide_exact(5, 1, 2));
    CHECK_FALSE(checked_math::multiply_divide_exact(1, 1, 0));
    CHECK_FALSE(checked_math::multiply_divide_exact(maximum, 2, 1));
}

TEST_CASE("rationalization rejection retains preview error bounds and iterations",
          "[unit][core][rational][result]") {
    const auto rejected = rationalized_value_t::from(0.1,
        {.maximum_denominator = 100, .iteration_limit = 64, .maximum_absolute_error = 1.0e-30L});
    REQUIRE_FALSE(rejected.has_value());
    const auto preview = rationalized_value_t::from(0.1,
        {.maximum_denominator = 100, .iteration_limit = 64});
    REQUIRE(preview.has_value());
    CHECK(preview->iterations > 0);
    CHECK(rejected.error().absolute_error_bound == preview->absolute_error_bound);
    CHECK(rejected.error().iterations == preview->iterations);
}
TEST_CASE("exact subtraction retains the unsigned duration range", "[core][helpers]") {
    const auto value = timing_arithmetic::subtract_exact<rational_t>({INT64_MAX, 1}, {INT64_MIN, 1});
    REQUIRE(value);
    CHECK(value->numerator == UINT64_MAX);
    CHECK(value->denominator == 1);
}
TEST_CASE("unsigned exact subtraction rejects negatives and malformed fractions but retains zero", "[core][helpers]") {
    CHECK_FALSE(timing_arithmetic::subtract_exact<rational_t>({1, 1}, {2, 1}));
    CHECK_FALSE(timing_arithmetic::subtract_exact<rational_t>({1, 0}, {1, 1}));
    const auto zero = timing_arithmetic::subtract_exact<rational_t>({1, 1}, {1, 1});
    REQUIRE(zero);
    CHECK(zero->numerator == 0);
}

TEST_CASE("Exact rational text reads decimals and signed fractions",
          "[unit][core][rational][numeric-text]") {
    const std::pair<std::string_view, signed_rational_t> accepted[] = {
        {" -3/6 ", {-1, 2}}, {"0.25", {1, 4}}, {"2", {2, 1}}};
    for (const auto& [text, expected] : accepted) {
        INFO(text);
        CHECK(parse_exact_rational(text) == expected);
    }
    for (const auto text : {"", "1/", "/2", "1/0", "1/-2", "1/+2", "a", "1//2", "0.5/2"}) {
        INFO(text);
        CHECK_FALSE(parse_exact_rational(text));
    }
}

TEST_CASE("Exact rational text writes short decimals or fractions that read back",
          "[unit][core][rational][numeric-text]") {
    struct case_t {
        signed_rational_t value;
        std::string_view text;
        signed_rational_t reduced;
    };
    const case_t cases[] = {{{-1, 4}, "-0.25", {-1, 4}}, {{6, 3}, "2", {2, 1}}, {{1, 3}, "1/3", {1, 3}},
                            {{-2, 6}, "-1/3", {-1, 3}}, {{0, 1}, "0", {0, 1}}};
    for (const auto& [value, text, reduced] : cases) {
        INFO(text);
        CHECK(format_exact_rational(value) == text);
        CHECK(parse_exact_rational(text) == reduced);
    }
}

TEST_CASE("Terminating decimals are exact, unrounded and bounded only by their digit cap",
          "[unit][core][rational][numeric-text]") {
    struct case_t {
        signed_rational_t value;
        std::size_t maximum_fraction_digits{std::numeric_limits<std::size_t>::max()};
        std::optional<std::string_view> text;
    };
    const case_t cases[] = {
        {.value = {-1, 4}, .text = "-0.25"},
        {.value = {300, 2}, .text = "150"},
        {.value = {0, 7}, .text = "0"},
        {.value = {1, 1ULL << 63},
         .text = "0.000000000000000000108420217248550443400745280086994171142578125"},
        {.value = {INT64_MAX, 2}, .text = "4611686018427387903.5"},
        {.value = {1, 1024}, .maximum_fraction_digits = 10, .text = "0.0009765625"},
        {.value = {1, 1024}, .maximum_fraction_digits = 9},
        {.value = {1, 3}},
        {.value = {1, 0}},
    };
    for (const auto& [value, maximum_fraction_digits, text] : cases) {
        INFO(value.numerator << "/" << value.denominator);
        CHECK(format_terminating_decimal(value, maximum_fraction_digits) == text);
    }
}

TEST_CASE("Numeric text parses whole finite doubles and integers in a chosen base",
          "[unit][core][numeric-text]") {
    CHECK(parse_finite_double("-1.5e2") == -150.0);
    for (const auto text : {"", " 1", "1 ", "inf", "nan", "1e999", "0x10", "1,5"}) {
        INFO(text);
        CHECK_FALSE(parse_finite_double(text));
    }
    std::uint64_t value{};
    CHECK(parse_integer("ff", value, 16));
    CHECK(value == 255);
    CHECK_FALSE(parse_integer("fg", value, 16));
}

TEST_CASE("Exact steps add whole multiples of a step without leaving the exact domain",
          "[unit][core][rational]") {
    CHECK((offset_by_steps({1, 1}, {1, 10}, 3) == signed_rational_t{13, 10}));
    CHECK((offset_by_steps({1, 4}, {1, 16}, -5) == signed_rational_t{-1, 16}));
    CHECK_FALSE(offset_by_steps({INT64_MAX, 1}, {1, 1}, 1));
    CHECK_FALSE(offset_by_steps({0, 1}, {1, 0}, 1));
}
