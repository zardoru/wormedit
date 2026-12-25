#pragma once

#include <wormedit/core/document.h>

#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <unordered_set>
#include <vector>

namespace wormedit {

enum class lane_shuffle_t;

// Picks a new lane for each selected note, in `notes` order; notes outside the playable lanes keep
// theirs. Notes stay on their side of a split layout. A lane is only offered to a note when it
// exists at the note's head and tail and no unselected note occupies it there.
[[nodiscard]] auto shuffled_lanes(const chart_document_t& chart, const measure_index_t& index,
                                  std::span<note_t* const> notes, lane_shuffle_t scope,
                                  std::uint64_t seed)
    -> std::expected<std::vector<lane_id_t>, std::string>;

} // namespace wormedit
