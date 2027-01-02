#include "stepmania_source.h"

#include "../core/text_util.h"
#include "format_failure.h"
#include <wormedit/formats/stepmania.h>

#include <algorithm>
#include <cctype>
#include <utility>

namespace wormedit::stepmania_detail {

[[noreturn]] auto fail(stepmania_parse_diagnostic_code_t code, std::string message,
                       std::size_t order, std::optional<std::size_t> offset) -> void {
    format_detail::throw_format_failure(stepmania_parse_diagnostic_t{
        .code = code, .message = std::move(message), .location = {order, offset}});
}

auto fields_for_key(const std::vector<field_t>& fields, std::string_view key)
    -> std::vector<const field_t*> {
    std::vector<const field_t*> found;
    for (const auto& field : fields)
        if (text_util::ascii_upper(std::string(field.key)) == key)
            found.push_back(&field);
    return found;
}

auto last_field(const std::vector<field_t>& fields, std::string_view key) -> const field_t* {
    const auto found = fields_for_key(fields, key);
    return found.empty() ? nullptr : found.back();
}

namespace {

auto end_of_comment(std::string_view source, std::size_t at) -> std::size_t {
    return std::min(source.find('\n', at), source.size());
}

void skip_source_space_and_comments(std::string_view source, std::size_t& at) {
    while (at < source.size()) {
        if (std::isspace(static_cast<unsigned char>(source[at]))) {
            ++at;
        } else if (source.substr(at, 2) == "//") {
            at = end_of_comment(source, at);
        } else {
            return;
        }
    }
}

// Reads a tag value up to its ';', which stays unread. Note data has comments on
// any line ("," is often followed by "// measure 5"); other values may hold a URL.
auto read_tag_value(std::string_view source, std::size_t& at, bool has_comments)
    -> std::optional<std::string> {
    std::string value;
    while (true) {
        const auto terminator = source.find(';', at);
        const auto comment = has_comments ? source.find("//", at) : std::string_view::npos;
        if (std::min(terminator, comment) == std::string_view::npos) return std::nullopt;
        const auto end = std::min(terminator, comment);
        value.append(source.substr(at, end - at));
        at = end;
        if (end == terminator) return value;
        at = end_of_comment(source, comment);
    }
}

} // namespace

auto parse_source(std::string_view source, std::size_t max_fields) -> std::vector<field_t> {
    std::vector<field_t> fields;
    std::size_t at{};
    while (at < source.size()) {
        skip_source_space_and_comments(source, at);
        if (at == source.size())
            break;
        if (source[at] != '#')
            fail(stepmania_parse_diagnostic_code_t::malformed_tag, "Expected a #TAG declaration",
                 fields.size(), at);
        const auto tag_offset = at++;
        const auto key_begin = at;
        while (at < source.size() && source[at] != ':' && source[at] != ';' &&
               !std::isspace(static_cast<unsigned char>(source[at])))
            ++at;
        if (at == key_begin || at >= source.size() || source[at] != ':')
            fail(stepmania_parse_diagnostic_code_t::malformed_tag,
                 "Tag name must be followed by ':'", fields.size(), tag_offset);
        std::string key(source.substr(key_begin, at - key_begin));
        ++at;
        const auto name = text_util::ascii_upper(std::string_view{key});
        auto value = read_tag_value(source, at, name == "NOTES" || name == "NOTES2");
        if (!value)
            fail(stepmania_parse_diagnostic_code_t::malformed_tag,
                 "Tag value is missing its terminating semicolon", fields.size(), tag_offset);
        fields.push_back({std::move(key), std::move(*value), fields.size(), tag_offset});
        if (fields.size() > max_fields)
            fail(stepmania_parse_diagnostic_code_t::source_limit,
                 "StepMania source exceeds the configured tag limit", fields.size(), tag_offset);
        ++at;
    }
    return fields;
}

} // namespace wormedit::stepmania_detail
