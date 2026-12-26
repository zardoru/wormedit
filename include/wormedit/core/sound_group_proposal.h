#pragma once

#include <wormedit/core/vocabulary.h>

#include <optional>
#include <span>
#include <string>
#include <vector>

namespace wormedit {

struct proposed_sound_group_t {
    std::string name;
    std::optional<sound_group_id_t> existing_group;
    std::vector<std::string> members;
    auto operator==(const proposed_sound_group_t&) const -> bool = default;
};

struct sound_group_proposals_t {
    std::vector<proposed_sound_group_t> groups;
    std::vector<std::string> ungrouped_names;
};

// Suggests a flat group for the sounds of one instrument, from what their file names have in common before
// a number, pitch, take letter or mid2bms note. Inputs and existing groups are not modified; returned members
// and groups use natural name order.
[[nodiscard]] auto propose_sound_groups(
    const std::vector<std::string>& names,
    std::span<const sound_group_t> existing_groups) -> sound_group_proposals_t;

} // namespace wormedit
