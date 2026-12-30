#include "embedded_payload.h"

#include "../core/fork_join.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

namespace wormedit {
namespace {
// Threads share the string in sections of this many bytes.
constexpr std::size_t section_bytes = 4 * 1024 * 1024;

constexpr auto byte_of(char character) -> std::uint8_t { return static_cast<std::uint8_t>(character); }

struct escape_t {
    char character;
    char letter;
};
constexpr std::array escapes{escape_t{'"', '"'},  escape_t{'\\', '\\'}, escape_t{'\b', 'b'}, escape_t{'\f', 'f'},
                             escape_t{'\n', 'n'}, escape_t{'\r', 'r'},  escape_t{'\t', 't'}};

// The letter after the backslash, 'u' for the other control characters, or 0 for no escape.
constexpr auto escape_letters = [] {
    std::array<char, 256> letters{};
    std::ranges::fill_n(letters.begin(), 0x20, 'u');
    for (const auto& escape : escapes) letters[byte_of(escape.character)] = escape.letter;
    return letters;
}();
// The character an escape letter stands for, or 0 for a letter the writer does not use.
constexpr auto escaped_characters = [] {
    std::array<char, 256> characters{};
    for (const auto& escape : escapes) characters[byte_of(escape.letter)] = escape.character;
    return characters;
}();

auto escaped_size(std::string_view text) -> std::size_t {
    auto size = text.size();
    for (const auto character : text) {
        const auto letter = escape_letters[byte_of(character)];
        size += letter == 0 ? 0 : letter == 'u' ? 5 : 1;
    }
    return size;
}

void write_escaped(std::string_view text, char* output) {
    constexpr std::string_view digits = "0123456789abcdef";
    for (const auto character : text) {
        const auto letter = escape_letters[byte_of(character)];
        if (letter == 0) {
            *output++ = character;
            continue;
        }
        *output++ = '\\';
        *output++ = letter;
        if (letter != 'u') continue;
        *output++ = '0';
        *output++ = '0';
        *output++ = digits[byte_of(character) >> 4U];
        *output++ = digits[byte_of(character) & 0xfU];
    }
}

// Where the payload's opening quote is. This text cannot appear inside another JSON string,
// where its first quote would be escaped.
auto find_payload(std::string_view text) -> std::size_t {
    constexpr std::string_view key = R"("payload":)";
    auto found = text.find(key);
    while (found != std::string_view::npos && found != 0 && text[found - 1] == '\\') found = text.find(key, found + 1);
    if (found == std::string_view::npos) return found;
    const auto value = text.find_first_not_of(" \t\r\n", found + key.size());
    return value != std::string_view::npos && text[value] == '"' ? value : std::string_view::npos;
}

// One section of an escaped string that has no end mark but its closing quote.
struct section_t {
    enum class state_t { open, closed, unreadable };
    std::size_t begin{};
    std::size_t end{};
    std::size_t decoded_bytes{};
    state_t state{state_t::open};

    static auto from(std::string_view text, std::size_t begin, std::size_t limit) -> section_t {
        section_t section{.begin = begin, .end = begin, .state = state_t::unreadable};
        // An odd run of backslashes leaves this section's first character to the one before.
        constexpr std::size_t longest_run = 4096;
        std::size_t run{};
        while (run < begin && text[begin - run - 1] == '\\')
            if (++run > longest_run) return section;
        section.end = section.begin += run % 2;
        while (section.end < limit) {
            const auto character = text[section.end];
            if (character == '"') {
                section.state = state_t::closed;
                return section;
            }
            if (character == '\\') {
                if (section.end + 1 == text.size() || !escaped_characters[byte_of(text[section.end + 1])]) return section;
                ++section.end;
            } else if (byte_of(character) < 0x20) {
                return section;
            }
            ++section.end;
            ++section.decoded_bytes;
        }
        section.state = state_t::open;
        return section;
    }

    void decode(std::string_view text, char* output) const {
        for (auto i = begin; i < end; ++i)
            *output++ = text[i] == '\\' ? escaped_characters[byte_of(text[++i])] : text[i];
    }
};
} // namespace

auto embed_payload(std::string_view object, std::string_view payload) -> std::string {
    const auto start = find_payload(object) + 1;
    std::vector<std::size_t> starts(payload.size() / section_bytes + 2);
    const auto count = starts.size() - 1;
    const auto section = [&](std::size_t i) { return payload.substr(i * section_bytes, section_bytes); };
    fork_join(count, [&](std::size_t i) { starts[i + 1] = escaped_size(section(i)); }, maximum_codec_workers);
    starts.front() = start;
    for (std::size_t i = 0; i < count; ++i) starts[i + 1] += starts[i];
    std::string result(starts.back() + object.size() - start, '\0');
    std::ranges::copy(object.substr(0, start), result.begin());
    fork_join(count, [&](std::size_t i) { write_escaped(section(i), result.data() + starts[i]); }, maximum_codec_workers);
    std::ranges::copy(object.substr(start), result.data() + starts.back());
    return result;
}

auto embedded_payload_t::from(std::string_view text, std::size_t maximum_bytes) -> std::optional<embedded_payload_t> {
    const auto position = find_payload(text);
    if (position == std::string_view::npos) return {};
    const auto escaped = text.substr(position + 1);
    std::vector<section_t> sections(escaped.size() / section_bytes + 1);
    fork_join(sections.size(), [&](std::size_t i) {
        sections[i] = section_t::from(escaped, i * section_bytes, std::min(escaped.size(), (i + 1) * section_bytes));
    }, maximum_codec_workers);
    // What follows the first section that is not open is outside the string, or unreadable.
    const auto last = std::ranges::find_if(sections, [](const auto& section) { return section.state != section_t::state_t::open; });
    if (last == sections.end() || last->state != section_t::state_t::closed) return {};
    const auto end = last->end;
    sections.erase(last + 1, sections.end());
    std::vector<std::size_t> starts{0};
    for (const auto& section : sections) starts.push_back(starts.back() + section.decoded_bytes);
    if (starts.back() > maximum_bytes) return {};
    embedded_payload_t result{.object = std::string{text.substr(0, position + 1)}, .position = position,
                              .payload = std::string(starts.back(), '\0')};
    result.object += escaped.substr(end);
    fork_join(sections.size(), [&](std::size_t i) { sections[i].decode(escaped, result.payload.data() + starts[i]); },
              maximum_codec_workers);
    return result;
}

} // namespace wormedit
