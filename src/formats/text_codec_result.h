#pragma once

#include <wormedit/core/result.h>

#include <cstddef>
#include <string>
#include <string_view>

namespace wormedit {
enum class text_encoding_t;

// Both codec backends retain the first failing byte and distinguish an unavailable converter.
struct text_codec_error_t {
    std::size_t error_offset{};
    bool unsupported{};

    auto operator==(const text_codec_error_t&) const -> bool = default;
};

using text_codec_result_t = result_t<std::string, text_codec_error_t>;

// Shared by BMS import and byte-preserving source re-encoding during export.
[[nodiscard]] auto decode_bms_text(std::string_view input, text_encoding_t encoding)
    -> text_codec_result_t;

// Normalized BMS output is UTF-8 with a leading BOM; this re-encodes it for the selected output
// encoding, keeping the BOM only for UTF-8 output.
[[nodiscard]] auto encode_normalized_bms(std::string_view utf8_with_bom, text_encoding_t encoding)
    -> text_codec_result_t;

[[nodiscard]] inline auto has_unsupported_codec_error(const text_codec_result_t& result) -> bool {
    return !result && result.error().unsupported;
}

} // namespace wormedit
