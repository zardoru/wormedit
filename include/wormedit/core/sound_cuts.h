#pragma once

#include <wormedit/core/command.h>

#include <cstdint>
#include <span>
#include <vector>

namespace wormedit {

// Replaces the cut points stored on one sound. An empty list takes them all away.
struct set_sound_cuts_action_t {
    resource_id_t sound;
    // Frames at sound_cut_rate, in any order; repeated frames and 0 are dropped.
    std::vector<std::uint64_t> cut_frames;
};

[[nodiscard]] auto stage_sound_cuts(document_command_transaction_t& transaction, set_sound_cuts_action_t action)
    -> attempt_t<document_edit_effect_t>;
[[nodiscard]] auto apply_sound_cuts(document_history_t& history, set_sound_cuts_action_t action)
    -> document_command_result_t;

// Whether cuts are in the order documents keep them: rising, unique, none at 0, not too many.
[[nodiscard]] auto is_valid_sound_cuts(std::span<const std::uint64_t> cut_frames) -> bool;

} // namespace wormedit
