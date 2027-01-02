#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace wormedit {
enum class stepmania_parse_diagnostic_code_t;
}

namespace wormedit::stepmania_detail {

struct field_t {
    std::string key;
    std::string value;
    std::size_t order{};
    std::size_t offset{};
};

struct chart_source_t {
    std::vector<field_t> fields;
};

[[noreturn]] auto fail(stepmania_parse_diagnostic_code_t code, std::string message,
                       std::size_t order, std::optional<std::size_t> offset = {}) -> void;
// Keys are matched in upper case; `key` must already be upper case.
auto fields_for_key(const std::vector<field_t>& fields, std::string_view key)
    -> std::vector<const field_t*>;
auto last_field(const std::vector<field_t>& fields, std::string_view key) -> const field_t*;
// Splits a source into its `#TAG:value;` fields without interpreting them.
auto parse_source(std::string_view source, std::size_t max_fields) -> std::vector<field_t>;

} // namespace wormedit::stepmania_detail
