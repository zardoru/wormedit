#pragma once

#include <wormedit/core/vocabulary.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace wormedit::stepmania_detail {

// Text rules the StepMania reader and writer share.
auto trim(std::string_view text) -> std::string_view;
auto split(std::string_view value, char delimiter) -> std::vector<std::string_view>;
auto parse_unsigned(std::string_view text, std::uint64_t& value) -> bool;
auto decimal_rational(std::string_view text) -> std::optional<signed_rational_t>;
// Exact text, or nothing; `allow_rounding` falls back to six decimal places.
auto rational_decimal(signed_rational_t value, bool allow_rounding = false) -> std::optional<std::string>;
auto note_column_count(std::string_view step_type) -> std::optional<std::uint32_t>;
auto canonical_step_type(std::string_view step_type) -> std::string;

} // namespace wormedit::stepmania_detail
