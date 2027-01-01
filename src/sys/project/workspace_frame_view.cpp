#include "sys/project/workspace_frame_view.h"
#include "sys/audio/audio_offset_actions.h"
#include "sys/audio/player_preview_presenter.h"

#include "sys/compose/views/compose_view.h"
#include "ui/frontend/metadata_view.h"
#include "ui/frontend/audio_slices_view.h"

#include <algorithm>
#include <ranges>

namespace wormedit::sys {

void populate_workspace_frame_view(frontend_workspace_view_t& flattened,
                                   const workspace_frame_view_args_t& args) {
    flattened.view.metadata->timing_locked = args.timing_locked;
    flattened.view.metadata->audio_waveform_has_selected_asset =
        args.workspace.transport.audio_asset.has_value();
    flattened.view.metadata->audio_waveform_selected_asset_id =
        args.workspace.transport.audio_asset.value_or(asset_id_t{});

    auto& audio_view = *flattened.view.audio_slices;
    audio_view.document_revision = args.history.document.revision;
    audio_view.timing_locked = args.timing_locked;
    if (args.selected_chart) {
        const auto selected = args.history.read_chart(*args.selected_chart);
        if (selected != nullptr) {
            audio_view.has_chart = true;
            audio_view.chart_id = selected->id;
            audio_view.offset_numerator =
                selected->beat_zero_audio_offset_seconds.numerator;
            audio_view.offset_denominator =
                selected->beat_zero_audio_offset_seconds.denominator;
        }
    }
    if (args.audio_offset_drag) {
        const auto& drag = args.audio_offset_drag->proposal.payload;
        audio_view.offset_drag_active = true;
        audio_view.offset_drag_delta_frames = drag.delta_frames;
        audio_view.proposed_offset_numerator = drag.proposed_offset_seconds.numerator;
        audio_view.proposed_offset_denominator = drag.proposed_offset_seconds.denominator;
        flattened.view.metadata->audio_offset_drag_active = true;
        flattened.view.metadata->audio_offset_drag_delta_frames = drag.delta_frames;
        flattened.view.metadata->proposed_audio_offset_numerator =
            drag.proposed_offset_seconds.numerator;
        flattened.view.metadata->proposed_audio_offset_denominator =
            drag.proposed_offset_seconds.denominator;
    }

    flattened.view.transport_available = args.transport.available;
    flattened.view.transport_playing = args.transport.playing;
    flattened.view.transport_paused = args.transport.paused;
    flattened.view.sound_playing = args.transport.sound_playing;
    flattened.view.transport_frame = args.transport.frame;
    flattened.view.transport_end_frame = args.transport.end_frame;
    flattened.view.transport_sample_rate = args.transport.sample_rate;
    flattened.view.transport_source_clock_frame = args.transport.source_clock_frame;
    flattened.view.transport_compose_clock_frame = args.transport.compose_clock_frame;
    flattened.view.transport_clocks_differ = args.transport.clocks_differ;
    flattened.view.transport_time_is_source = args.transport.time_is_source;

    auto player_preview_settings = args.player_preview_settings;
    if (args.selected_chart && args.editor_preferences) {
        if (const auto* chart = args.history.read_chart(*args.selected_chart))
            player_preview_settings.downscroll = compose_field_downscroll(*chart, *args.editor_preferences);
    }
    args.player_preview_presenter.populate(
        flattened.view.player_preview, args.history, args.selected_chart,
        args.player_preview_visible, player_preview_settings,
        args.transport.playhead_source_frame.value_or(args.transport.source_frame()),
        flattened.view.transport_sample_rate, args.asset_base
#if defined(WORMEDIT_HAS_IMAGE_DECODER)
        , args.player_image_job
#endif
#if defined(WORMEDIT_HAS_VIDEO_DECODER)
        , args.player_video_job
#endif
        , args.player_preview_cut_axis
    );
}

} // namespace wormedit::sys
