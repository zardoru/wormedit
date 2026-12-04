#pragma once

#include <filesystem>
#include <optional>
#include <string_view>

namespace wormedit {

// The single rule for a path that names a file under a directory a format or the publication
// layer owns. This is the strictest of the historical copies: non-empty, already in normal form
// (no "." or empty components, no "..", no trailing separator), no root name, root directory or
// drive, and no control bytes or DEL in any component.
[[nodiscard]] auto is_safe_relative_path(const std::filesystem::path& path) -> bool;

// One file name: a safe relative path with a single component, a backslash-free spelling, and at
// most 240 bytes.
[[nodiscard]] auto is_safe_plain_filename(std::string_view name) -> bool;

// Writer and publication side: text that is about to be written out. Backslashes read as
// separators, a leading slash or a drive prefix rejects, and the result must pass
// is_safe_relative_path with a file name component. Text is not normalized: "./a" and "a//b"
// reject rather than being rewritten.
[[nodiscard]] auto safe_relative_path_from_text(std::string_view text)
    -> std::optional<std::filesystem::path>;

// Reader side: a resource name read from a chart file. Backslashes read as separators. Rejects
// empty text, NUL, a leading slash, a drive prefix, a root, any ".." component, and a name with no
// file component after normalization. Other bytes pass as they always did. The result is
// lexically normal, so "./song.ogg" reads as "song.ogg" and "sounds//kick.wav" as "sounds/kick.wav".
[[nodiscard]] auto relative_path_from_chart_text(std::string_view text)
    -> std::optional<std::filesystem::path>;

} // namespace wormedit
