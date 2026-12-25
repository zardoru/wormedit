#pragma once
#include "audio_slicer.h"
#include "catalog.h"
#include "waveform_row_view.h"
#include <wormedit/core/vocabulary.h>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace wormedit::ui {
struct sound_row_view_t {
    resource_id_t resource_id;
    asset_id_t asset_id;
    std::string name;
    std::string tags_text;
    std::vector<std::string> tags;
    std::string source_path;
    // 0 unspecified, 1 stem, 2 keysound, 3 sample (sound_kind_t, effective kind).
    sound_kind_t kind;
    uint64_t use_count{};
    uint64_t duration_frames;
    uint32_t sample_rate;
    bool missing;
    object_id_t bmson_channel_id;
    bool bmson_channel_continues;
    bool is_exported{true};
    // The song's music, which charts are always exported with.
    bool is_music{};
    auto operator==(const sound_row_view_t&) const -> bool = default;
};
} // namespace wormedit::ui

namespace wormedit::ui {
struct sound_usage_row_view_t {
    chart_id_t chart_id;
    measure_id_t measure_id;
    uint64_t row;
    object_id_t object_id;
    object_id_t channel_id;
    clip_id_t clip_id;
    resource_id_t referenced_resource_id;
    asset_id_t referenced_asset_id;
    sound_usage_kind_t kind;
    sound_usage_scope_t scope;
    bool position_valid;
    std::string chart_label;
    std::string position_label;
    auto operator==(const sound_usage_row_view_t&) const -> bool = default;
};
} // namespace wormedit::ui

namespace wormedit::ui {
// The stretch of the shown sound that is playing, and where it is.
struct audio_playhead_view_t {
    uint64_t begin_frame{};
    uint64_t end_frame{};
    uint64_t frame{};
    auto operator==(const audio_playhead_view_t&) const -> bool = default;
};

struct audio_slices_view_t {
    audio_slicer_view_t slicer;
    std::optional<audio_playhead_view_t> playhead;
    std::vector<wormedit::ui::sound_row_view_t> sound_rows;
    resource_id_t selected_resource_id;
    object_id_t selected_channel_id;
    clip_id_t selected_clip_id;
    std::vector<wormedit::ui::sound_usage_row_view_t> usage_rows;
    size_t usage_total_count{};
    bool usage_rows_truncated;
    bool usage_valid;
    song_id_t usage_song_id;
    uint64_t usage_document_revision;
    resource_id_t usage_resource_id;
    asset_id_t usage_asset_id;
    bool visible;
    std::vector<asset_id_t> asset_ids;
    bool has_selected_asset;
    asset_id_t selected_asset_id;
    // The beat-zero offset aligns the song audio, so only its waveform can be dragged to align.
    bool selected_asset_is_song{true};
    bool analysis_pending;
    bool waveform_available;
    uint64_t total_frames;
    uint64_t waveform_begin_frame;
    uint64_t waveform_end_frame;
    uint32_t sample_rate;
    // The rows' pixels: the waveform is drawn scaled from this width to its widget's.
    uint32_t waveform_pixel_width;
    std::vector<wormedit::ui::waveform_row_view_t> waveform_rows;
    // The loudest sample, 0 to 1, of equal stretches of the whole sound, whatever the waveform shows.
    std::vector<float> overview_peaks;
    bool has_chart;
    chart_id_t chart_id;
    uint64_t document_revision;
    bool timing_locked;
    int64_t offset_numerator;
    uint64_t offset_denominator;
    bool offset_drag_active;
    int64_t offset_drag_delta_frames;
    int64_t proposed_offset_numerator;
    uint64_t proposed_offset_denominator;
    wormedit::ui::kind_catalog_view_t<wormedit::sound_kind_t> sound_kinds;
    void reset();
};
} // namespace wormedit::ui
