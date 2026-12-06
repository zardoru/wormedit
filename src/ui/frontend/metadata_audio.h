#pragma once
#include <wormedit/core/vocabulary.h>
#include <cstdint>

namespace wormedit::ui {
struct audio_waveform_viewport_request_t {
    asset_id_t asset_id;
    uint64_t total_frames;
    uint64_t begin_frame;
    double frames_per_pixel;
    uint32_t pixel_width;
    bool valid;
    auto operator==(const audio_waveform_viewport_request_t&) const -> bool = default;
};
} // namespace wormedit::ui

namespace wormedit::ui {
struct sound_usage_request_t {
    song_id_t selected_project_id;
    resource_id_t selected_resource_id;
    object_id_t selected_channel_id;
    clip_id_t selected_clip_id;
    bool find_uses_open;
    auto operator==(const sound_usage_request_t&) const -> bool = default;
};
} // namespace wormedit::ui
