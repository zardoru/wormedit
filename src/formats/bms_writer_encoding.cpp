#include <wormedit/core/bms_slot.h>
#include "bms_timing_directive.h"
#include "bms_writer_internal.h"
#include <wormedit/core/catalogs.h>
#include "text_codec_result.h"
#include "../core/checked_math.h"
#include "../core/text_util.h"
#include <wormedit/formats/bms_writer.h>

#include <wormedit/core/resource_assignment.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <limits>
#include <numeric>
#include <string_view>
#include <utility>

namespace wormedit {
namespace bms_writer_detail {
using text_util::ascii_upper;
using checked_math::checked_lcm;
[[noreturn]] auto fail(bms_write_diagnostic_code_t code, std::string message, std::string path)
    -> void {
    throw write_failure_t{code, std::move(message), std::move(path)};
}

auto warn(std::vector<bms_write_diagnostic_t>& diagnostics, bms_write_diagnostic_code_t code,
          std::string message, std::string path) -> void {
    diagnostics.push_back(
        {diagnostic_severity_t::warning, code, std::move(message), std::move(path)});
}

auto has_line_break_or_nul(std::string_view value) -> bool {
    return std::ranges::any_of(value, [](char character) {
        return character == '\r' || character == '\n' || character == '\0';
    });
}

auto has_edge_whitespace(std::string_view value) -> bool {
    return !value.empty() && (std::isspace(static_cast<unsigned char>(value.front())) != 0 ||
                              std::isspace(static_cast<unsigned char>(value.back())) != 0);
}

auto generated_or_channel_token(std::string_view token) -> bool {
    const auto upper = ascii_upper(std::string(token));
    if (upper == "PLAYER" || upper == "BPM" || upper == "STOP" || upper == "WAV" ||
        upper == "BMP" || upper == "RANDOM" || upper == "SETRANDOM" || upper == "SWITCH" ||
        upper == "SETSWITCH" || upper == "IF" || upper == "ELSEIF" || upper == "ELSE" ||
        upper == "ENDIF" || upper == "ENDSW" || upper == "CASE" || upper == "SKIP" ||
        upper == "DEF") {
        return true;
    }
    if (bms_timing_directive_t::from(upper)) return true;
    if (upper.size() != 5 || !bms_slot_t::from(std::string_view(upper).substr(3))) return false;
    return upper.starts_with("WAV") || upper.starts_with("BMP") ||
           std::ranges::all_of(std::string_view(upper).substr(0, 3),
                              [](char digit) { return digit >= '0' && digit <= '9'; });
}

constexpr std::string_view utf8_bom = "\xef\xbb\xbf";

// The line of `text` that holds the byte at `offset`.
auto line_around(std::string_view text, std::size_t offset) -> std::string_view {
    const auto before = text.substr(0, offset).find_last_of("\r\n");
    const auto line = text.substr(before == std::string_view::npos ? 0 : before + 1);
    return line.substr(0, line.find_first_of("\r\n"));
}

auto encode_bms_text(std::string_view utf8, text_encoding_t encoding) -> std::string {
    auto encoded = encode_normalized_bms(utf8, encoding);
    if (has_unsupported_codec_error(encoded))
        fail(bms_write_diagnostic_code_t::unsupported_encoding,
             "requested " + std::string(text_encoding_label(encoding)) + " output encoding is unavailable",
             "$.output_encoding");
    if (!encoded)
        fail(bms_write_diagnostic_code_t::unrepresentable_text,
             std::string(text_encoding_label(encoding)) + " has no character for some of this text: " +
             std::string(line_around(utf8.substr(utf8_bom.size()), encoded.error().error_offset)) +
             ". Choose another text encoding, such as UTF-8.", "$.output_encoding");
    return std::move(*encoded);
}

auto write_retained_bms_source(const bms_source_t& source, const bms_write_options_t& options)
    -> std::string {
    const auto raw = std::string_view(reinterpret_cast<const char*>(source.bytes->data()), source.bytes->size());
    const bool modern = options.profile == bms_export_profile_t::beatoraja;
    if ((modern && (!options.convert_untouched_source_to_utf8 || source.encoding == text_encoding_t::ascii ||
                    source.encoding == text_encoding_t::utf8)) ||
        (!modern && (source.encoding == text_encoding_t::ascii || source.encoding == text_encoding_t::cp932)))
        return std::string(raw);
    auto decoded = decode_bms_text(raw, source.encoding);
    if (!decoded)
        fail(bms_write_diagnostic_code_t::unrepresentable_text,
             "retained BMS source could not be decoded for the selected profile", "$.source");
    if (!decoded->starts_with(utf8_bom)) decoded->insert(0, utf8_bom);
    return encode_bms_text(*decoded, modern ? text_encoding_t::utf8 : text_encoding_t::cp932);
}

auto is_lr2_command(std::string_view command) -> bool {
    if (command.empty()) return true; // blank/comment source lines
    if (command.front() >= '0' && command.front() <= '9' && generated_or_channel_token(command)) {
        const auto channel = command.substr(3);
        return channel == "01" || channel == "02" || channel == "03" || channel == "04" ||
            channel == "06" || channel == "07" || channel == "08" || channel == "09" ||
            channel == "0A" || (((channel[0] >= '1' && channel[0] <= '6') ||
                                channel[0] == 'D' || channel[0] == 'E') &&
                               channel[1] >= '1' && channel[1] <= '9');
    }
    if (const auto* directive = bms_timing_directive_t::from(command))
        return directive->name != "SCROLL";
    if ((command.starts_with("WAV") || command.starts_with("BMP")) && command.size() == 5 &&
        generated_or_channel_token(command)) return true;
    constexpr std::array classic{"PLAYER", "TITLE", "SUBTITLE", "ARTIST", "SUBARTIST", "GENRE",
        "BPM", "PLAYLEVEL", "RANK", "DEFEXRANK", "TOTAL", "VOLWAV", "STAGEFILE", "BANNER",
        "BACKBMP", "COMMENT", "DIFFICULTY", "LNTYPE", "LNOBJ", "BGA", "PATH_WAV", "MIDIFILE"};
    return std::ranges::find(classic, command) != classic.end();
}

auto exact_decimal(std::uint64_t numerator, std::uint64_t denominator, std::string path)
    -> std::string {
    if (numerator == 0 || denominator == 0) {
        fail(bms_write_diagnostic_code_t::unrepresentable_number,
             "BMS numeric values must be positive exact rationals", std::move(path));
    }
    const auto divisor = std::gcd(numerator, denominator);
    numerator /= divisor;
    denominator /= divisor;
    auto remainder_denominator = denominator;
    while (remainder_denominator % 2 == 0)
        remainder_denominator /= 2;
    while (remainder_denominator % 5 == 0)
        remainder_denominator /= 5;
    if (remainder_denominator != 1) {
        fail(bms_write_diagnostic_code_t::unrepresentable_number,
             "BMS text cannot represent this rational as an exact terminating decimal",
             std::move(path));
    }

    auto output = std::to_string(numerator / denominator);
    auto remainder = numerator % denominator;
    if (remainder == 0)
        return output;
    output.push_back('.');
    // Compute (remainder * 10) / denominator without overflowing uint64_t.
    // Each decimal digit needs only ten bounded modular additions.
    while (remainder != 0) {
        unsigned digit{};
        std::uint64_t next_remainder{};
        for (unsigned iteration = 0; iteration < 10; ++iteration) {
            if (next_remainder >= denominator - remainder) {
                next_remainder -= denominator - remainder;
                ++digit;
            } else {
                next_remainder += remainder;
            }
        }
        output.push_back(static_cast<char>('0' + digit));
        remainder = next_remainder;
    }
    return output;
}

auto exact_signed_decimal(signed_rational_t value, std::string path) -> std::string {
    if (value.denominator == 0) {
        fail(bms_write_diagnostic_code_t::unrepresentable_number,
             "BMS decimal has an invalid denominator", std::string(path));
    }
    if (value.numerator == 0) return "0";
    const bool negative = value.numerator < 0;
    const auto magnitude = negative
                               ? static_cast<std::uint64_t>(-(value.numerator + 1)) + 1
                               : static_cast<std::uint64_t>(value.numerator);
    auto decimal = exact_decimal(magnitude, value.denominator, std::string(path));
    if (negative) decimal.insert(decimal.begin(), '-');
    return decimal;
}

auto exact_decimal(signed_rational_t value, std::string path) -> std::string {
    if (value.numerator <= 0) {
        fail(bms_write_diagnostic_code_t::unrepresentable_number,
             "BMS timing values must be positive exact rationals", std::move(path));
    }
    return exact_decimal(static_cast<std::uint64_t>(value.numerator), value.denominator,
                         std::move(path));
}

auto encode_bms_channel_line(const channel_line_t& line,
                             const bms_write_options_t& options) -> std::string {
    std::uint64_t slot_count = std::max<std::uint64_t>(line.minimum_slots, 1);
    for (const auto& note : line.notes) {
        const auto slots = checked_lcm(slot_count, note.denominator);
        if (!slots || *slots > options.max_slots_per_line || *slots > maximum_bms_channel_slots)
            fail(bms_write_diagnostic_code_t::resource_limit,
                 "exact note positions require too many BMS subdivision slots",
                 "$.charts[].measures[].notes");
        slot_count = *slots;
    }
    if (slot_count == 0 || slot_count > options.max_slots_per_line || slot_count > maximum_bms_channel_slots)
        fail(bms_write_diagnostic_code_t::resource_limit,
             "BMS channel line exceeds the configured subdivision limit",
             "$.charts[].measures[].notes");
    std::vector<std::string> cells(static_cast<std::size_t>(slot_count), "00");
    std::vector<bool> occupied(static_cast<std::size_t>(slot_count), false);
    for (const auto& note : line.notes) {
        const auto multiplier = slot_count / note.denominator;
        if (note.numerator > std::numeric_limits<std::uint64_t>::max() / multiplier)
            fail(bms_write_diagnostic_code_t::unrepresentable_number,
                 "note subdivision index overflows the BMS channel grid", note.path);
        const auto slot = note.numerator * multiplier;
        if (slot >= slot_count || occupied[static_cast<std::size_t>(slot)])
            fail(bms_write_diagnostic_code_t::duplicate_event,
                 "two events occupy the same BMS channel slot", note.path);
        occupied[static_cast<std::size_t>(slot)] = true;
        cells[static_cast<std::size_t>(slot)] = note.object_id;
    }
    std::string payload;
    payload.reserve(cells.size() * 2);
    for (const auto& cell : cells) payload += cell;
    const auto prefix = line.measure < 10 ? std::string("00")
                         : line.measure < 100 ? std::string("0")
                                              : std::string();
    return "#" + prefix + std::to_string(line.measure) + line.channel + ":" + payload;
}

} // namespace bms_writer_detail

} // namespace wormedit
