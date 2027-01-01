#pragma once

#include "sys/compose/views/compose_view.h"

#if defined(WORMEDIT_HAS_AUDIO_DECODER)
#include <wormedit/audio/waveform.h>

namespace wormedit::sys {

struct audio_offset_gesture_t;

// Adds the audio-offset and beat-fit drag previews to an already projected
// Compose waveform overview.
void populate_compose_waveform_overlays(
    bool overview_available, frontend_workspace_view_t& flattened,
    document_history_t& history, const workspace_controller_t& workspace,
    compose_scene_cache_t& cache, editor_interaction_state_t* interaction,
    const std::optional<audio_offset_gesture_t>& audio_offset_drag,
    const audio::waveform_analysis_result_t* waveform_analysis);

} // namespace wormedit::sys
#endif
