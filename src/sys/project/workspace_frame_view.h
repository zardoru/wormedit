#pragma once

#include "sys/project/workspace_view.h"

#include <wormedit/core/audio_offset_editor.h>
#include <wormedit/core/command.h>
#include <wormedit/core/export_cut_frames.h>
#include <wormedit/core/workspace.h>

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>

#if defined(WORMEDIT_HAS_IMAGE_DECODER)
#include <wormedit/visual/image_job.h>
#endif
#if defined(WORMEDIT_HAS_VIDEO_DECODER)
#include <wormedit/visual/video_job.h>
#endif

namespace wormedit {
struct editor_preferences_t;
}

namespace wormedit::sys {

class player_preview_presenter_t;

struct workspace_frame_transport_t {
    bool available{};
    bool playing{};
    bool paused{};
    bool sound_playing{}; // an audition; it has a playhead of its own
    std::uint64_t frame{};
    std::uint64_t end_frame{};
    std::uint32_t sample_rate{44'100};
    const export_cut_frame_timeline_t* cut_frames{};
    // The playhead on both clocks for the time readout: the source clock and the compose clock
    // (export cuts removed). `time_is_source` picks the one shown: source in timing focus,
    // compose in normal Compose (playing, paused or stopped). `frame` keeps its own per-state
    // meaning for the seek bar.
    std::uint64_t source_clock_frame{};
    std::uint64_t compose_clock_frame{};
    bool clocks_differ{};
    bool time_is_source{};
    // The source frame of the playhead Compose draws while playing or paused; the player
    // preview follows it so both views agree (held scrolls and pauses included).
    std::optional<std::uint64_t> playhead_source_frame;

    [[nodiscard]] auto source_frame() const -> std::uint64_t {
        return cut_frames ? cut_frames->source_frame(frame) : frame;
    }
};

struct workspace_frame_view_args_t {
    const document_history_t& history;
    const workspace_view_t& workspace;
    std::optional<chart_id_t> selected_chart;
    bool timing_locked{};
    const std::optional<proposal_t<audio_offset_drag_t>>& audio_offset_drag;
    workspace_frame_transport_t transport;
    player_preview_presenter_t& player_preview_presenter;
    bool player_preview_visible{};
    player_preview_settings_t player_preview_settings{};
    std::shared_ptr<const export_cut_axis_t> player_preview_cut_axis;
    const editor_preferences_t* editor_preferences{};
    const std::filesystem::path& asset_base;
#if defined(WORMEDIT_HAS_IMAGE_DECODER)
    visual::image_job_t& player_image_job;
#endif
#if defined(WORMEDIT_HAS_VIDEO_DECODER)
    visual::video_frame_job_t& player_video_job;
#endif
};

void populate_workspace_frame_view(frontend_workspace_view_t& flattened,
                                   const workspace_frame_view_args_t& args);

} // namespace wormedit::sys
