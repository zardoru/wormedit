#include <wormedit/core/relative_path.h>

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace {

struct text_case_t {
    std::string text;
    std::optional<std::u8string> accepted_as;
};

// Each row is one rule from the shared policy: traversal, absolute and drive forms, control
// bytes, backslashes, and the empty and trailing-separator shapes.
const std::array text_cases{
    text_case_t{"sound/kick.wav", u8"sound/kick.wav"},
    text_case_t{"sub dir/kick 1.wav", u8"sub dir/kick 1.wav"},
    text_case_t{"ü/kick.wav", u8"ü/kick.wav"},
    text_case_t{"音/kick.wav", u8"音/kick.wav"},
    text_case_t{"sound\\kick.wav", u8"sound/kick.wav"},
    text_case_t{"sound\\drums/kick.wav", u8"sound/drums/kick.wav"},
    text_case_t{".", std::nullopt},
    text_case_t{"..", std::nullopt},
    text_case_t{"../kick.wav", std::nullopt},
    text_case_t{"sound/../kick.wav", std::nullopt},
    text_case_t{"..\\kick.wav", std::nullopt},
    text_case_t{"./kick.wav", std::nullopt},
    text_case_t{"sound/./kick.wav", std::nullopt},
    text_case_t{"sound//kick.wav", std::nullopt},
    text_case_t{"sound\\/kick.wav", std::nullopt},
    text_case_t{"sound/", std::nullopt},
    text_case_t{"", std::nullopt},
    text_case_t{"/etc/kick.wav", std::nullopt},
    text_case_t{"\\etc\\kick.wav", std::nullopt},
    text_case_t{"C:/kick.wav", std::nullopt},
    text_case_t{"c:kick.wav", std::nullopt},
    text_case_t{"C:\\kick.wav", std::nullopt},
    text_case_t{std::string("kick\0.wav", 9), std::nullopt},
    text_case_t{"kick\t.wav", std::nullopt},
    text_case_t{"kick\n.wav", std::nullopt},
    text_case_t{"kick\x7f.wav", std::nullopt},
};

} // namespace

TEST_CASE("text form of a chart resource path accepts only safe file paths", "[formats][relative_path]") {
    for (const auto& row : text_cases) {
        INFO("input bytes: " << row.text.size() << " text: " << row.text);
        const auto result = wormedit::safe_relative_path_from_text(row.text);
        if (!row.accepted_as) {
            CHECK_FALSE(result.has_value());
            continue;
        }
        REQUIRE(result.has_value());
        CHECK(result->generic_u8string() == *row.accepted_as);
    }
}

TEST_CASE("path rule matches the publication policy for normal and degenerate paths", "[formats][relative_path]") {
    struct path_case_t {
        std::filesystem::path path;
        bool accepted;
    };
    const std::array path_cases{
        path_case_t{"out/kick.wav", true},
        path_case_t{std::filesystem::path{"out"} / "kick.wav", true},
        path_case_t{"out//kick.wav", false},
        path_case_t{"out", true},
        path_case_t{".", false},
        path_case_t{"..", false},
        path_case_t{"out/..", false},
        path_case_t{"out/./kick.wav", false},
        path_case_t{"", false},
        path_case_t{"/out/kick.wav", false},
        path_case_t{std::string("out/\x01kick.wav"), false},
    };
    for (const auto& row : path_cases) {
        INFO("path: " << row.path.string());
        CHECK(wormedit::is_safe_relative_path(row.path) == row.accepted);
    }
}

TEST_CASE("plain filename rule allows one component without separators or control bytes", "[formats][relative_path]") {
    struct name_case_t {
        std::string name;
        bool accepted;
    };
    const std::array name_cases{
        name_case_t{"span_0001.ogg", true},
        name_case_t{"span 1.ogg", true},
        name_case_t{std::string(240, 'a'), true},
        name_case_t{std::string(241, 'a'), false},
        name_case_t{"a/b.ogg", false},
        name_case_t{"a\\b.ogg", false},
        name_case_t{".", false},
        name_case_t{"..", false},
        name_case_t{"", false},
        name_case_t{"bad\x01name.ogg", false},
    };
    for (const auto& row : name_cases) {
        INFO("name size: " << row.name.size());
        CHECK(wormedit::is_safe_plain_filename(row.name) == row.accepted);
    }
}
