#pragma once
#include "catalog.h"
#include "metadata_drop_target.h"
#include "timing_links.h"
#include "waveform_row_view.h"
#include <wormedit/core/metadata_inheritance_types.h>
#include <wormedit/core/metadata_limits.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace wormedit::ui { struct compose_output_group_view_t; }

namespace wormedit::ui {
inline constexpr std::size_t metadata_channel_map_lane_limit = 256;
} // namespace wormedit::ui

namespace wormedit::ui {
struct metadata_format_field_view_t {
    bool chart_scoped;
    format_family_t family;
    bool first_group_for_family;
    size_t group_index;
    size_t field_index;
    size_t group_field_count{};
    std::string name;
    std::string value;
    bool has_source_order;
    size_t source_order;
    auto operator==(const metadata_format_field_view_t&) const -> bool = default;
};
} // namespace wormedit::ui

namespace wormedit::ui {
struct metadata_format_target_view_t {
    bool chart_scoped;
    format_family_t family;
    bool group_exists;
    size_t group_index;
    size_t field_count{};
    auto operator==(const metadata_format_target_view_t&) const -> bool = default;
};
} // namespace wormedit::ui

// One lane of the active layout segment on a BMS-family chart. channels is ordered visible,
// invisible, long_note, mine; an unset channel is the empty string.
namespace wormedit::ui {
struct metadata_channel_map_lane_view_t {
    lane_id_t lane_id;
    std::string name;
    std::array<std::string, 4> channels;
    auto operator==(const metadata_channel_map_lane_view_t&) const -> bool = default;
};
} // namespace wormedit::ui

// One key-count profile offered for the chart's family. Custom is listed disabled with its reason.
namespace wormedit::ui {
struct metadata_lane_profile_choice_view_t {
    std::string label;
    bool enabled;
    std::string reason;
    auto operator==(const metadata_lane_profile_choice_view_t&) const -> bool = default;
};
} // namespace wormedit::ui

// One difficulty offered by the Metadata multi-select; name is valid for the frame.
namespace wormedit::ui {
struct metadata_chart_choice_view_t {
    chart_id_t chart_id;
    std::string name;
    auto operator==(const metadata_chart_choice_view_t&) const -> bool = default;
};
} // namespace wormedit::ui

namespace wormedit::ui {
struct metadata_inheritance_field_view_t {
    inherited_metadata_field_t field;
    std::string label;
    std::string inherited;
    std::optional<std::string> override_value;
    auto operator==(const metadata_inheritance_field_view_t&) const -> bool = default;
};
struct metadata_view_t {
    timing_link_context_t timing_link_context;
    std::vector<timing_link_category_view_t> timing_links;
    wormedit::ui::kind_catalog_view_t<wormedit::format_family_t> format_families;
    bool visible;
    bool song_fields_editable;
    bool chart_fields_editable;
    bool audio_offset_editable;
    bool audio_offset_locked;
    bool search_tags_editable;
    uint64_t document_revision;
    bool has_chart;
    chart_id_t chart_id;
    format_family_t selected_chart_source_family;
    // An osu! chart, or one that an osu! export target includes.
    bool offers_osu_fields{};
    std::string title;
    std::string artist;
    std::string chart_name;
    std::string chart_author;
    std::vector<metadata_inheritance_field_view_t> inheritance;
    bool has_chart_rating;
    int64_t chart_rating_numerator;
    uint64_t chart_rating_denominator;
    uint64_t chart_divisions_per_standard_measure;
    bool timing_locked;
    int64_t audio_offset_numerator;
    uint64_t audio_offset_denominator;
    bool audio_waveform_has_selected_asset;
    asset_id_t audio_waveform_selected_asset_id;
    bool audio_waveform_analysis_pending;
    bool audio_waveform_available;
    uint64_t audio_waveform_total_frames;
    uint32_t audio_waveform_sample_rate;
    uint64_t audio_waveform_begin_frame;
    uint64_t audio_waveform_end_frame;
    uint32_t audio_waveform_pixel_width;
    std::vector<wormedit::ui::waveform_row_view_t> audio_waveform_rows;
    bool audio_offset_drag_active;
    int64_t audio_offset_drag_delta_frames;
    int64_t proposed_audio_offset_numerator;
    uint64_t proposed_audio_offset_denominator;
    std::vector<std::string> search_tags;
    std::vector<wormedit::ui::metadata_format_field_view_t> format_fields;
    size_t format_field_total_count{};
    std::vector<wormedit::ui::metadata_format_target_view_t> format_targets;
    std::string project_directory;
    std::string selected_music_source;
    asset_id_t selected_music_asset_id;
    asset_id_t next_import_asset_id;
    bool import_copy_pending;
    size_t selected_music_resource_count{};
    size_t selected_music_channel_count{};
    std::vector<wormedit::ui::compose_output_group_view_t> output_groups;
    std::string dropped_music_path;
    wormedit::ui::metadata_drop_target_t dropped_music_target;
    std::string dropped_output_relative_path;
    size_t dropped_output_group_index;
    std::string copy_preview_text;
    bool copy_preview_pending;
    bool copy_preview_export;
    bool copy_preview_import;
    size_t copy_preview_group_index;
    asset_id_t copy_preview_asset_id;
    std::string copy_preview_source;
    object_id_t channel_map_layout_segment_id;
    std::vector<wormedit::ui::metadata_channel_map_lane_view_t> channel_map_lanes;
    // Preview state of the sealed proposal from the last Preview action; Apply needs it valid,
    // present and conflict-free.
    bool channel_map_preview_present;
    bool channel_map_preview_valid;
    size_t channel_map_preview_affected_note_count{};
    size_t channel_map_preview_conflict_count{};
    std::string channel_map_preview_message;
    bool channel_map_apply_enabled;
    bool channel_map_editable;
    // Key-count selector: the chart's family profiles, then Custom. current is the chart's own index.
    std::vector<wormedit::ui::metadata_lane_profile_choice_view_t> lane_profile_choices;
    size_t lane_profile_current;
    bool lane_profile_preview_present;
    bool lane_profile_preview_valid;
    size_t lane_profile_mapped_note_count{};
    size_t lane_profile_dropped_note_count{};
    size_t lane_profile_collision_count{};
    std::string lane_profile_preview_message;
    bool lane_profile_apply_enabled;
    std::vector<wormedit::ui::metadata_chart_choice_view_t> chart_choices;
    [[nodiscard]] auto find_format_field(format_family_t family, bool chart_scoped,
                                          std::size_t field_index) const
        -> const metadata_format_field_view_t* {
        for (const auto& field : format_fields)
            if (field.family == family && field.chart_scoped == chart_scoped &&
                field.first_group_for_family && field.field_index == field_index) return &field;
        return nullptr;
    }
    [[nodiscard]] auto find_song_format_target(format_family_t family) const
        -> const metadata_format_target_view_t* {
        for (const auto& target : format_targets)
            if (!target.chart_scoped && target.family == family) return &target;
        return nullptr;
    }
    void reset();
};
} // namespace wormedit::ui
