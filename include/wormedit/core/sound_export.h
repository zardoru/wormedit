#pragma once

#include <wormedit/core/document.h>
#include <wormedit/core/result.h>

#include <string>

namespace wormedit {

// The song as its charts are exported. Two kinds of sounds stay in the project:
// - Sounds that are not exported (resource_entry_t::is_exported), with the BGM events that play them.
//   A sound that a note of the chart plays is written all the same.
// - Slices, and recordings with slices, that nothing plays.
[[nodiscard]] auto song_for_export(song_document_t song) -> result_t<song_document_t, std::string>;

} // namespace wormedit
