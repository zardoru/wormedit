#include "stepmania_text.h"

#include "../core/text_util.h"
#include "../core/timing_arithmetic.h"
#include <wormedit/core/lane_profiles.h>
#include <wormedit/core/numeric_text.h>

#include <limits>

namespace wormedit::stepmania_detail {

auto trim(std::string_view text) -> std::string_view {
    return text_util::trim(text, " \t\r\n");
}

auto parse_unsigned(std::string_view text, std::uint64_t& value) -> bool {
    return wormedit::parse_integer(trim(text), value);
}

auto decimal_rational(std::string_view text) -> std::optional<signed_rational_t> {
    const auto parsed = parse_exact_decimal(trim(text));
    // Offset and legacy timing conversions negate values; keep the signed range symmetric.
    return parsed && parsed->numerator != std::numeric_limits<std::int64_t>::min()
        ? parsed : std::nullopt;
}

auto split(std::string_view value, char delimiter) -> std::vector<std::string_view> {
    std::vector<std::string_view> result;
    while (true) {
        const auto at = value.find(delimiter);
        if (at == std::string_view::npos) {
            result.push_back(value);
            return result;
        }
        result.push_back(value.substr(0, at));
        value.remove_prefix(at + 1);
    }
}

auto note_column_count(std::string_view step_type) -> std::optional<std::uint32_t> {
    return stepmania_key_count(trim(step_type));
}

// StepMania's 7-key step type. Wormedit 1.0.0-rc6 and earlier wrote the game's name, "kb7", and
// projects keep the name a chart was imported with.
auto canonical_step_type(std::string_view step_type) -> std::string {
    return std::string(step_type == "kb7" ? "kb7-single" : step_type);
}

namespace {

auto format_scaled_decimal(std::uint64_t scaled, std::uint64_t scale,
                           std::uint32_t digits) -> std::string {
    if (digits == 0) return std::to_string(scaled);
    const auto whole = scaled / scale;
    auto fraction = std::to_string(scaled % scale);
    if (fraction.size() < digits) fraction.insert(0, digits - fraction.size(), '0');
    while (!fraction.empty() && fraction.back() == '0') fraction.pop_back();
    auto result = std::to_string(whole);
    if (!fraction.empty()) result += "." + fraction;
    return result;
}

auto signed_decimal(std::uint64_t magnitude, bool negative, std::uint64_t scale,
                    std::uint32_t digits) -> std::optional<std::string> {
    auto result = format_scaled_decimal(magnitude, scale, digits);
    if (negative && magnitude != 0) result.insert(result.begin(), '-');
    return result;
}

} // namespace

auto rational_decimal(signed_rational_t value, bool allow_rounding) -> std::optional<std::string> {
    if (value.denominator == 0) return std::nullopt;
    const auto magnitude = value.numerator < 0
                               ? static_cast<std::uint64_t>(-(value.numerator + 1)) + 1
                               : static_cast<std::uint64_t>(value.numerator);
    constexpr std::size_t maximum_fraction_digits = 18;
    if (auto exact = format_terminating_decimal(value, maximum_fraction_digits))
        return exact;
    if (!allow_rounding) return std::nullopt;
    constexpr std::uint64_t decimal_scale = 1'000'000;
    const auto rounded = timing_arithmetic::rounded_factor_ratio(
        {magnitude, decimal_scale, 1, 1}, {value.denominator, 1, 1});
    return rounded ? signed_decimal(*rounded, value.numerator < 0, decimal_scale, 6) : std::nullopt;
}

} // namespace wormedit::stepmania_detail
