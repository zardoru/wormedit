#pragma once

#include "sys/compose/views/compose_view.h"

#if defined(WORMEDIT_HAS_AUDIO_DECODER)
#include <wormedit/audio/waveform.h>
#include <wormedit/audio/aligned_waveform.h>

namespace wormedit::ui { struct audio_waveform_viewport_request_t; }

namespace wormedit::sys {

namespace runtime { class waveform_analysis_t; }

// Populate the audio-slices and metadata views from the current waveform job result, through
// the layered reader Compose uses. With `waveform_runtime`, asks it for the detail layer of
// `asset` (the shown sound) across the visible frames, and reads that layer once it exists.
void populate_audio_waveform_views(
    frontend_workspace_view_t& flattened,
    const wormedit::audio::waveform_analysis_result_t* analysis, bool analysis_pending,
    int window_width, const wormedit::ui::audio_waveform_viewport_request_t* viewport_request = nullptr,
    runtime::waveform_analysis_t* waveform_runtime = nullptr, std::optional<asset_id_t> asset = std::nullopt);

// Populate the compose waveform and overview rows. The caller handles waveform offset and
// beat-fit interaction overlays separately.
[[nodiscard]] auto populate_compose_waveform_projection(
    frontend_workspace_view_t& flattened, compose_scene_cache_t& cache,
    const wormedit::audio::waveform_analysis_result_t* analysis, bool analysis_pending,
    bool has_selected_audio_asset,
    const wormedit::editor_interaction_state_t* interaction_state,
    const audio::waveform_analysis_result_t* detail_analysis = nullptr,
    audio::decoded_block_cache_t* decoded_blocks = nullptr,
    const audio::aligned_waveform_style_t* stable_style = nullptr,
    bgm_bar_range_t bgm_bar_range = {},
    std::optional<bgm_bar_pan_override_t>* bgm_bar_pan_override = nullptr,
    std::optional<bgm_bar_window_capture_t>* bgm_bar_window_capture = nullptr,
    runtime::waveform_analysis_t* waveform_runtime = nullptr) -> bool;

// Use the same timeline as the song bar, or derive it from the chart before a song waveform exists.
void populate_compose_minimap_density(frontend_workspace_view_t& flattened, compose_scene_cache_t& cache,
    const editor_interaction_state_t& interaction,
    bgm_bar_range_t requested, std::optional<bgm_bar_pan_override_t>* pan_override,
    std::optional<bgm_bar_window_capture_t>* window_capture);

} // namespace wormedit::sys
#endif
