#pragma once

#include <wormedit/core/vocabulary.h>

#include <cstddef>
#include <span>
#include <string>
#include <vector>

namespace wormedit {

// The same few lines of a BMS file, read in one encoding.
struct bms_encoding_sample_t {
    text_encoding_t encoding{};
    // One header per line, the title first. Empty when the file is not valid in this encoding.
    std::string text;
    auto operator==(const bms_encoding_sample_t&) const -> bool = default;
};

// BMS files do not name their text encoding, so opening one with non-ASCII text asks the user. This
// is what the bytes themselves say: the likeliest answer, and how each answer would read.
struct bms_encoding_guess_t {
    text_encoding_t encoding{text_encoding_t::cp932};
    // One for every encoding the import dialog offers; none when there is nothing telling to show.
    std::vector<bms_encoding_sample_t> samples;

    [[nodiscard]] static auto from(std::span<const std::byte> bytes) -> bms_encoding_guess_t;
};

} // namespace wormedit
