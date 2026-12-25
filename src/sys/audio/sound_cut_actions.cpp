#include "sys/audio/sound_cut_actions.h"

#include "sys/commands/document_edit_feedback.h"
#include "ui/frontend/audio_slicer.h"

#include <wormedit/core/sound_cuts.h>

#include <string>

namespace wormedit::sys {

void apply_sound_cut_edit(document_history_t& history, workspace_controller_t& workspace,
                          const ui::audio_cuts_edit_t& edit, notification_sink_t notifications) {
    const auto refuse = [&](std::string_view message) {
        notifications.post(notification_severity_t::warning, notification_source_t::edit, std::string{message});
    };
    if (edit.document_revision != history.document.revision) {
        refuse("The project changed meanwhile, so the cut was not placed.");
        return;
    }
    const auto result = apply_sound_cuts(history, {.sound = edit.resource, .cut_frames = edit.cut_frames, .start_frame = edit.start_frame});
    if (!result.diagnostics.empty()) refuse(result.diagnostics.front().message);
    if (!result.applied) return;
    const auto feedback = rebind_document_edit(workspace, history,
        {.success = "Sound cut.", .rebind_failure = "Sound cut, but workspace rebinding failed.",
         .source = notification_source_t::edit});
    if (!feedback.accepted) notifications.post(feedback.severity, feedback.source, std::string{feedback.message_text()});
}

} // namespace wormedit::sys
