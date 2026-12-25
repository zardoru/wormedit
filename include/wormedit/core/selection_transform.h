#pragma once

#include <wormedit/core/lane_order.h>

#include <span>
#include <string_view>

namespace wormedit {

enum class selection_transform_kind_t {
    mirror_lanes,
    move_lanes, // One rule from src/edits/move_notes.cpp.
    random_lanes,
    s_random_lanes,
    mirror_time,
    shift_earlier,
    shift_later,
};

// One row of Compose → Inspector → Transform. Each row is also a command, so it can be run from
// the command menu and given a shortcut.
struct selection_transform_t {
    std::string_view id;
    const char* title;
    selection_transform_kind_t kind;
    const lane_move_t* move{}; // Set only for move_lanes.
};

// The command ID is this prefix and the row's ID.
inline constexpr std::string_view selection_transform_command_prefix = "transform.";

[[nodiscard]] auto selection_transforms() -> std::span<const selection_transform_t>;

} // namespace wormedit
