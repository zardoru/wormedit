#pragma once

// Reads and writes the one spelling a native save gives a note, without building a JSON tree.
// This is not a JSON parser. It recognizes only text this writer can produce, so whatever it
// accepts already has the saved shape, and every other spelling is left to nlohmann::json.
#include <wormedit/core/document.h>

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace wormedit::native_project_internal {

// Container levels inside a note array: each note, and the objects and arrays it holds.
inline constexpr std::size_t native_note_levels = 2;

// Appends the note and returns how many JSON values it holds, counting itself.
auto append_native_note(std::string& output, const note_t& note) -> std::size_t;

struct native_note_array_t {
    // Reads the array at the start of `text`. Empty when it is spelled any other way, or holds
    // more values than a project may keep as JSON.
    [[nodiscard]] static auto from(std::string_view text) -> std::optional<native_note_array_t>;

    std::size_t bytes{};
    std::size_t json_nodes{};
    measure_notes_t notes;
};

} // namespace wormedit::native_project_internal
