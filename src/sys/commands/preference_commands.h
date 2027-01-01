#pragma once

#include <wormedit/core/result.h>

#include <optional>

namespace wormedit {
struct editor_preferences_t;
class notification_sink_t;
namespace sys {
enum class application_command_kind_t;
struct options_runtime_t;
struct program_preferences_runtime_t;

// The registered commands that open Options or switch one saved editor preference. `active` is the
// copy of the preferences the editor reads. Returns nothing when the command is not one of them.
auto invoke_preference_command(application_command_kind_t command, options_runtime_t& options,
                               program_preferences_runtime_t& program, editor_preferences_t& active,
                               notification_sink_t& notifications) -> std::optional<dispatch_outcome_t>;

} // namespace sys
} // namespace wormedit
