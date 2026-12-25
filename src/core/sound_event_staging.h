#pragma once

#include <wormedit/core/command.h>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace wormedit {

// Plays a catalog sound in the BGM area at an absolute chart row.
struct sound_event_t {
    std::uint64_t row{};
    resource_id_t sound;
};

struct sound_events_request_t {
    chart_id_t chart;
    std::span<const sound_event_t> events; // at most one per row
    // Used when it has no events between the first and the last new one, and otherwise the next
    // column that has none. Without a preference they go to a column with no events at all.
    std::optional<object_id_t> preferred_lane;
    std::optional<object_id_t> replaced_event;
    std::string label;
};

// Places the events in one BGM column of a chart other than BMSON, which grows as far as the last
// one, and returns their IDs.
[[nodiscard]] auto stage_sound_events(document_command_transaction_t& transaction, const sound_events_request_t& request)
    -> attempt_t<std::vector<object_id_t>>;

} // namespace wormedit
