#pragma once

#include <string>
#include <string_view>

namespace wormedit {

// The filename to suggest for a project that has none: the song's title, without the characters
// that file systems refuse.
[[nodiscard]] auto suggested_native_project_filename(std::string_view song_title) -> std::string;

} // namespace wormedit
