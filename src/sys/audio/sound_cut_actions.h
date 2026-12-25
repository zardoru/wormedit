#pragma once

#include <wormedit/core/notifications.h>
#include <wormedit/core/workspace.h>

namespace wormedit::ui { struct audio_cuts_edit_t; }

namespace wormedit::sys {

// Stores the cuts drawn on a waveform as one undoable edit. The waveform shows the result, so
// only a refusal posts a message.
void apply_sound_cut_edit(document_history_t& history, workspace_controller_t& workspace,
                          const ui::audio_cuts_edit_t& edit, notification_sink_t notifications);

} // namespace wormedit::sys
