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
    // Those that share a row go to a column each, in this order.
    std::span<const sound_event_t> events;
    // The first column to use. Any that has events between the first and the last new one is
    // skipped. Without a preference they go to columns with no events at all.
    std::optional<object_id_t> preferred_lane;
    std::span<const object_id_t> replaced_events;
    // The sound that the events play slices of. A BMSON chart gives them its stem's column when nothing
    // else plays there.
    std::optional<resource_id_t> sliced_sound;
    std::string label;
};

// Places the events in the BGM area of a chart, which grows as far as the last one, and returns their
// IDs. Without shared rows they stay in one column. In a BMSON chart that is an ordinary one, and a
// sound starts once on a row.
[[nodiscard]] auto stage_sound_events(document_command_transaction_t& transaction, sound_events_request_t request)
    -> attempt_t<std::vector<object_id_t>>;

} // namespace wormedit
