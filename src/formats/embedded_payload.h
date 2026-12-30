#pragma once

// Recovery files and journal records are small JSON objects that hold a whole native project as
// the string "payload". These write and read that one string directly, because a project can be
// over a gigabyte. The JSON library still handles the rest of the object.
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace wormedit {

// Writes `payload` into JSON text whose "payload" is an empty string. The result is exactly what
// the JSON library writes for valid UTF-8, which every native project is.
[[nodiscard]] auto embed_payload(std::string_view object, std::string_view payload) -> std::string;

struct embedded_payload_t {
    // Empty for text without a payload string, for a larger payload than the limit and for
    // escapes the library does not write. The caller then parses the original text, which also
    // decides whether it is an error. UTF-8 is not checked here.
    [[nodiscard]] static auto from(std::string_view text, std::size_t maximum_bytes)
        -> std::optional<embedded_payload_t>;

    std::string object;       // The text with an empty payload in place of this one.
    std::size_t position{};   // Of that empty string.
    std::string payload;
};

} // namespace wormedit
