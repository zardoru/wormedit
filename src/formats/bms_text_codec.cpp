// The BMS text codec: legacy encodings to UTF-8 for import, and normalized UTF-8 back to the
// selected output encoding for export. iconv where available, the Win32 NLS API on Windows.

#include "text_codec_result.h"

#include "../core/text_util.h"
#include <wormedit/core/catalogs.h>
#include <wormedit/formats/bms.h>

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <limits>
#include <optional>
#include <string>
#include <string_view>

#if defined(WORMEDIT_HAS_ICONV)
#include <iconv.h>
#elif defined(_WIN32)
#include "win32_codepage.h"
#endif

namespace wormedit {
namespace {

auto first_non_ascii_offset(std::string_view text) -> std::optional<std::size_t> {
    const auto found = std::ranges::find_if(
        text, [](char byte) { return static_cast<unsigned char>(byte) > 0x7fU; });
    if (found == text.end())
        return std::nullopt;
    return static_cast<std::size_t>(found - text.begin());
}

#if defined(WORMEDIT_HAS_ICONV)

struct iconv_converter_t {
    iconv_t handle;

    explicit iconv_converter_t(iconv_t value) : handle(value) {}
    iconv_converter_t(const iconv_converter_t&) = delete;
    auto operator=(const iconv_converter_t&) -> iconv_converter_t& = delete;
    ~iconv_converter_t() {
        iconv_close(handle);
    }
};

enum class iconv_pass_t { complete, invalid_input, output_limit };

// One conversion pass over the remaining input, or with a null source the shift-state flush,
// doubling the output while iconv asks for room.
auto run_iconv_pass(iconv_t converter, char** source, std::size_t* source_remaining,
                    std::string& output, std::size_t& written) -> iconv_pass_t {
    while (true) {
        auto* destination = output.data() + written;
        auto destination_remaining = output.size() - written;
        errno = 0;
        const auto status =
            iconv(converter, source, source_remaining, &destination, &destination_remaining);
        written = output.size() - destination_remaining;
        if (status != static_cast<std::size_t>(-1))
            return iconv_pass_t::complete;
        if (errno != E2BIG)
            return iconv_pass_t::invalid_input;
        if (output.size() > std::numeric_limits<std::size_t>::max() / 2U)
            return iconv_pass_t::output_limit;
        output.resize(output.size() * 2U);
    }
}

// Converts all of `input`; a failure carries the offset of the first byte iconv rejected, or the
// input size when the output or the flush cannot finish.
auto convert_with_iconv(std::string_view to, std::string_view from, std::string_view input,
                        std::size_t expected_growth) -> text_codec_result_t {
    const auto handle = iconv_open(std::string(to).c_str(), std::string(from).c_str());
    if (handle == reinterpret_cast<iconv_t>(-1))
        return std::unexpected(text_codec_error_t{.unsupported = true});
    const iconv_converter_t converter{handle};
    constexpr std::size_t slack = 32;
    if (input.size() > (std::numeric_limits<std::size_t>::max() - slack) / expected_growth)
        return std::unexpected(text_codec_error_t{.error_offset = input.size()});
    std::string output(input.size() * expected_growth + slack, '\0');
    auto* source = const_cast<char*>(input.data());
    auto source_remaining = input.size();
    std::size_t written{};
    const auto pass = run_iconv_pass(handle, &source, &source_remaining, output, written);
    if (pass == iconv_pass_t::invalid_input)
        return std::unexpected(text_codec_error_t{.error_offset = input.size() - source_remaining});
    if (pass == iconv_pass_t::output_limit ||
        run_iconv_pass(handle, nullptr, nullptr, output, written) != iconv_pass_t::complete)
        return std::unexpected(text_codec_error_t{.error_offset = input.size()});
    output.resize(written);
    return output;
}

#endif

} // namespace

auto decode_bms_text(std::string_view input, text_encoding_t encoding) -> text_codec_result_t {
    if (encoding == text_encoding_t::ascii) {
        if (const auto error = first_non_ascii_offset(input))
            return std::unexpected(text_codec_error_t{.error_offset = *error});
        return std::string(input);
    }
    if (encoding == text_encoding_t::utf8) {
        if (const auto error = text_util::invalid_utf8_offset(input))
            return std::unexpected(text_codec_error_t{.error_offset = *error});
        return std::string(input);
    }
    const auto source_name = text_encoding_iconv_name(encoding);
    if (!source_name)
        return std::unexpected(text_codec_error_t{.unsupported = true});
#if defined(WORMEDIT_HAS_ICONV)
    return convert_with_iconv("UTF-8", *source_name, input, 4);
#elif defined(_WIN32)
    const auto code_page = win32_codepage::code_page_for(encoding);
    if (!code_page)
        return std::unexpected(text_codec_error_t{.unsupported = true});
    return win32_codepage::to_utf8(*code_page, input);
#else
    return std::unexpected(text_codec_error_t{.unsupported = true});
#endif
}

auto encode_normalized_bms(std::string_view utf8_with_bom, text_encoding_t encoding)
    -> text_codec_result_t {
    constexpr std::string_view utf8_bom = "\xef\xbb\xbf";
    if (!utf8_with_bom.starts_with(utf8_bom))
        return std::unexpected(text_codec_error_t{.error_offset = 0});
    if (encoding == text_encoding_t::utf8)
        return std::string(utf8_with_bom);
    const auto utf8 = utf8_with_bom.substr(utf8_bom.size());
    if (encoding == text_encoding_t::ascii) {
        if (const auto error = first_non_ascii_offset(utf8))
            return std::unexpected(text_codec_error_t{.error_offset = *error});
        return std::string(utf8);
    }
    const auto destination_name = text_encoding_iconv_name(encoding);
    if (!destination_name)
        return std::unexpected(text_codec_error_t{.unsupported = true});
#if defined(WORMEDIT_HAS_ICONV)
    return convert_with_iconv(*destination_name, "UTF-8", utf8, 2);
#elif defined(_WIN32)
    const auto code_page = win32_codepage::code_page_for(encoding);
    if (!code_page)
        return std::unexpected(text_codec_error_t{.unsupported = true});
    return win32_codepage::from_utf8(*code_page, utf8);
#else
    return std::unexpected(text_codec_error_t{.unsupported = true});
#endif
}

auto is_bms_text_encoding_supported(text_encoding_t encoding) -> bool {
    if (encoding == text_encoding_t::ascii || encoding == text_encoding_t::utf8)
        return true;
    const auto source_name = text_encoding_iconv_name(encoding);
    if (!source_name)
        return false;
#if defined(WORMEDIT_HAS_ICONV)
    const auto handle = iconv_open("UTF-8", std::string(*source_name).c_str());
    if (handle == reinterpret_cast<iconv_t>(-1))
        return false;
    iconv_close(handle);
    return true;
#elif defined(_WIN32)
    return win32_codepage::code_page_for(encoding).has_value();
#else
    return false;
#endif
}

} // namespace wormedit
