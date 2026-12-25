#include <wormedit/formats/bms_encoding_guess.h>

#include "../core/text_util.h"
#include "text_codec_result.h"

#include <wormedit/core/catalogs.h>

#include <algorithm>
#include <array>
#include <ranges>
#include <string_view>

namespace wormedit {
namespace {

constexpr std::size_t maximum_sample_lines = 3;
constexpr std::size_t maximum_sample_line_bytes = 160;

auto has_non_ascii(std::string_view text) -> bool {
    return std::ranges::any_of(text, [](char byte) { return static_cast<unsigned char>(byte) > 0x7f; });
}

// Lower is shown earlier: what the user knows best about the song, then any other text.
auto sample_priority(std::string_view line) -> std::size_t {
    static constexpr std::array<std::string_view, 6> headers{"#TITLE", "#SUBTITLE", "#ARTIST", "#SUBARTIST",
                                                             "#GENRE", "#WAV"};
    const auto found = std::ranges::find_if(headers, [&](std::string_view header) { return line.starts_with(header); });
    return static_cast<std::size_t>(found - headers.begin());
}

// The most telling lines, still in the file's own bytes. No encoding offered here uses a line break
// inside a character.
auto sample_lines(std::string_view source) -> std::string {
    std::vector<std::string_view> lines;
    while (!source.empty()) {
        const auto end = std::min(source.find('\n'), source.size());
        auto line = source.substr(0, end);
        source.remove_prefix(std::min(end + 1, source.size()));
        if (line.ends_with('\r')) line.remove_suffix(1);
        if (line.size() <= maximum_sample_line_bytes && has_non_ascii(line)) lines.push_back(line);
    }
    std::ranges::stable_sort(lines, {}, sample_priority);
    std::string sample;
    for (const auto line : lines | std::views::take(maximum_sample_lines)) {
        if (!sample.empty()) sample += '\n';
        sample += line;
    }
    return sample;
}

// What the non-ASCII characters of decoded text are.
struct character_counts_t {
    std::size_t all{};
    std::size_t hangul{}; // syllables and the single letters of "ㅎㅎ"
    std::size_t half_width_kana{}, private_use{};

    [[nodiscard]] static auto from(std::string_view utf8) -> character_counts_t {
        character_counts_t counts;
        for (std::size_t index = 0; index < utf8.size();) {
            const auto lead = static_cast<unsigned char>(utf8[index]);
            const std::size_t length = lead < 0x80 ? 1 : lead < 0xe0 ? 2 : lead < 0xf0 ? 3 : 4;
            if (length == 3 && index + 2 < utf8.size()) {
                const auto unit = (static_cast<char32_t>(lead & 0x0f) << 12) |
                    (static_cast<char32_t>(static_cast<unsigned char>(utf8[index + 1]) & 0x3f) << 6) |
                    static_cast<char32_t>(static_cast<unsigned char>(utf8[index + 2]) & 0x3f);
                counts.hangul += (unit >= 0xac00 && unit <= 0xd7a3) || (unit >= 0x3131 && unit <= 0x318e);
                counts.half_width_kana += unit >= 0xff61 && unit <= 0xff9f;
                counts.private_use += unit >= 0xe000 && unit <= 0xf8ff;
            }
            counts.all += length > 1;
            index += length;
        }
        return counts;
    }
};

// Korean bytes are usually valid Japanese ones too, where they read as runs of half-width kana.
// Western accents are single bytes between ASCII ones, which neither of the two allows.
auto likeliest(std::string_view source) -> text_encoding_t {
    if (!text_util::invalid_utf8_offset(source)) return text_encoding_t::utf8;
    const auto japanese = decode_bms_text(source, text_encoding_t::cp932);
    const auto korean = decode_bms_text(source, text_encoding_t::cp949);
    const auto as_japanese = japanese ? character_counts_t::from(*japanese) : character_counts_t{};
    const auto as_korean = korean ? character_counts_t::from(*korean) : character_counts_t{};
    const bool reads_as_japanese = japanese && as_japanese.private_use == 0;
    const bool mostly_hangul = as_korean.hangul * 5 > as_korean.all * 4;
    const bool gibberish_in_japanese = as_japanese.half_width_kana * 2 > as_japanese.all;
    if (korean && (!reads_as_japanese || (mostly_hangul && gibberish_in_japanese))) return text_encoding_t::cp949;
    if (!reads_as_japanese && decode_bms_text(source, text_encoding_t::windows_1252))
        return text_encoding_t::windows_1252;
    return text_encoding_t::cp932;
}

} // namespace

auto bms_encoding_guess_t::from(std::span<const std::byte> bytes) -> bms_encoding_guess_t {
    const std::string_view source{reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    bms_encoding_guess_t guess{.encoding = likeliest(source)};
    const auto lines = sample_lines(source);
    if (lines.empty()) return guess;
    for (const auto& entry : bms_text_encodings) {
        if (!entry.offered) continue;
        const bool valid = decode_bms_text(source, entry.kind).has_value();
        guess.samples.push_back({entry.kind, valid ? decode_bms_text(lines, entry.kind).value_or("") : ""});
    }
    return guess;
}

} // namespace wormedit
