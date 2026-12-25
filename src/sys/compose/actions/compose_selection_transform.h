#pragma once

#include <wormedit/core/vocabulary.h>
#include <cstdint>
#include <string>

namespace wormedit {
struct document_history_t;
struct editor_interaction_state_t;
struct selection_transform_t;
}

namespace wormedit::sys {

// Applies one Transform row to the selected notes and returns the status line. Shifts move by one
// active-snap step; `seed` decides a random row's draw. Failures keep the core message and leave
// the document untouched.
[[nodiscard]] auto apply_selection_transform(document_history_t& history,
                                             const editor_interaction_state_t& state,
                                             const selection_transform_t& transform,
                                             std::uint64_t seed,
                                             notification_severity_t* severity = nullptr) -> std::string;

} // namespace wormedit::sys
