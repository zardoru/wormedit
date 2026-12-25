#include <wormedit/formats/bms.h>
#include <wormedit/formats/bms_encoding_guess.h>

#include "fixture_encoding.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>

using namespace wormedit;

namespace {

auto guess(std::string_view bytes) -> bms_encoding_guess_t {
    return bms_encoding_guess_t::from(std::as_bytes(std::span{bytes.data(), bytes.size()}));
}

auto sample(const bms_encoding_guess_t& guess, text_encoding_t encoding) -> std::string {
    const auto found = std::ranges::find(guess.samples, encoding, &bms_encoding_sample_t::encoding);
    REQUIRE(found != guess.samples.end());
    return found->text;
}

} // namespace

TEST_CASE("BMS text is recognised by the bytes it is made of", "[unit][formats][bms][encoding]") {
    if (!is_bms_text_encoding_supported(text_encoding_t::cp932)) SKIP("no text conversion in this build");
    const auto [encoding, line] = GENERATE(table<text_encoding_t, std::string>({
        {text_encoding_t::utf8, "#TITLE \xE9\x9F\xB3"},
        {text_encoding_t::cp932, "#TITLE \x93\xFA\x96\x7B \x83\x73\x83\x41\x83\x6D"},
        // Half-width kana alone also decode as Korean, but not as Hangul throughout.
        {text_encoding_t::cp932, "#TITLE \xCB\xDF\xB1\xC9 \xC4\xDE\xD7\xD1"},
        {text_encoding_t::cp949, "#TITLE \xC7\xD1\xB1\xB9\xBE\xEE \xB3\xEB\xB7\xA1"},
        {text_encoding_t::cp949, "#BMP78 \xA4\xBE\xA4\xBE.png"},
        // Kana written in a Korean encoding, which Japanese has no such bytes for.
        {text_encoding_t::cp949, "#TITLE CROWNED ~ \xAB\xC0\xAB\xEC\xAB\xAC\xAB\xDC\xAB\xAF"},
        {text_encoding_t::windows_1252, "#TITLE Caf\xE9 del Mar"},
    }));
    CHECK(guess(line + "\n").encoding == encoding);
}

TEST_CASE("Each encoding shows how the chart would read", "[unit][formats][bms][encoding]") {
    if (!is_bms_text_encoding_supported(text_encoding_t::cp932)) SKIP("no text conversion in this build");
    const auto result = guess("#WAV01 \x92\xE1.wav\r\n#PLAYER 1\r\n#ARTIST \x96\x7B\r\n#TITLE \x93\xFA\r\n");
    CHECK(sample(result, text_encoding_t::cp932) == "#TITLE 日\n#ARTIST 本\n#WAV01 低.wav");
    CHECK(sample(result, text_encoding_t::utf8).empty());
}

TEST_CASE("The encoding fixtures are guessed as what they are", "[unit][formats][bms][encoding]") {
    if (!is_bms_text_encoding_supported(text_encoding_t::cp932)) SKIP("no text conversion in this build");
    std::size_t checked{};
    for (const auto& entry : std::filesystem::recursive_directory_iterator(WORMEDIT_FIXTURE_DIR)) {
        const auto expected = test::explicit_fixture_encoding(entry.path());
        if (!expected) continue;
        std::ifstream input(entry.path(), std::ios::binary);
        const std::string bytes{std::istreambuf_iterator<char>{input}, {}};
        INFO(entry.path());
        // CP949 contains EUC-KR.
        CHECK(guess(bytes).encoding == (*expected == text_encoding_t::euc_kr ? text_encoding_t::cp949 : *expected));
        ++checked;
    }
    CHECK(checked >= 4);
}
