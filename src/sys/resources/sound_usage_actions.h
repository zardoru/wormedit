#pragma once

#include "sys/resources/sound_usage_view.h"

#include <wormedit/core/interaction_state.h>
#include <wormedit/core/workspace.h>

#include <optional>
#include <string>

namespace wormedit::ui {
struct request_stamp_t;
struct sound_usage_locate_request_t;
struct sound_usage_request_t;
}

namespace wormedit::sys {

struct sound_usage_source_selection_t {
    std::uint64_t project_id{};
    std::uint64_t resource_id{};
    std::uint64_t channel_id{};
    std::uint64_t clip_id{};
};

struct sound_usage_action_result_t {
    bool accepted{};
    std::string message;
    std::optional<sound_usage_source_selection_t> source_selection;
};

// Validates a projected row against the current document and applies its navigation
// transactionally. Source rows return a UI selection payload without moving the cursor.
[[nodiscard]] auto dispatch_sound_usage_action(
    const wormedit::ui::request_stamp_t& stamp, const wormedit::ui::sound_usage_locate_request_t& usage,
    const wormedit::ui::sound_usage_request_t& request,
    document_history_t& history, workspace_controller_t& workspace,
    std::optional<editor_interaction_state_t>& interaction) -> sound_usage_action_result_t;

} // namespace wormedit::sys
