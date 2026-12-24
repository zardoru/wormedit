#pragma once

#include <span>
#include <string_view>

namespace wormedit {

struct lane_move_messages_t {
    const char* applied = "Selection remapped.";
    const char* unchanged = "Remapping moved no notes.";
    const char* too_few = "The layout has too few lanes to remap.";
};

using key_destination_t = int(int key, int count);

struct lane_move_t {
    std::string_view id;
    const char* title;
    key_destination_t& destination;
    lane_move_messages_t messages{};
};

using lane_moves_t = std::span<const lane_move_t>;
[[nodiscard]] lane_moves_t lane_moves();

} // namespace wormedit
