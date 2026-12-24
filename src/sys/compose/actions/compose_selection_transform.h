#pragma once

#include "ui/frontend/compose_request.h"
#include <wormedit/core/vocabulary.h>
#include <string>
#include <string_view>

namespace wormedit {
struct document_history_t;
struct editor_interaction_state_t;
}

namespace wormedit::sys {

// Applies one Transform menu entry to the selected notes and returns the status line. Shifts move
// by one active-snap step; failures keep the core message and leave the document untouched.
[[nodiscard]] auto apply_selection_transform(document_history_t& history,
                                             const editor_interaction_state_t& state,
                                             WormUiComposeActionKind transform,
                                             std::string_view move_id = {},
                                             notification_severity_t* severity = nullptr) -> std::string;

} // namespace wormedit::sys
