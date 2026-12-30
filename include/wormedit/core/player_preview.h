#pragma once

#include <wormedit/core/vocabulary.h>
#include <wormedit/core/geometry.h>

#include <wormedit/core/bga_preview.h>
#include <wormedit/core/editor_scene.h>
#include <wormedit/core/storyboard_draw_instance.h>
#include <wormedit/core/snap.h>
#include <wormedit/core/timing.h>
#include <wormedit/core/video_preview.h>
#include <wormedit/core/visual_layout.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace wormedit {

class export_cut_axis_t;

enum class player_preview_scroll_direction_t : std::uint8_t {
    toward_top,
    toward_bottom,
};

struct player_preview_index_options_t {
    std::size_t maximum_notes{default_maximum_playable_notes};
    // The first implementation reuses the editor-field source compiler. Keep
    // its otherwise-unused BGM traversal bounded until the indexes diverge.
    std::size_t maximum_bgm_events{100'000};
    std::size_t maximum_layout_segments{4'096};
    std::size_t maximum_lane_definitions{100'000};
    // Compose's export-cut axis: cut rows take no room in the field and their notes are hidden,
    // so playback scrolls continuously across a cut as Compose does. Read only while building.
    const export_cut_axis_t* cut_axis{};
};

struct player_preview_note_source_t {
    [[nodiscard]] static auto displacement_less(const player_preview_note_source_t& left,
        const player_preview_note_source_t& right) -> bool;
    object_id_t note;
    lane_id_t lane;
    note_kind_t kind{note_kind_t::tap};
    double begin_displacement_beats{};
    double end_displacement_beats{};
    double minimum_displacement_beats{};
    double maximum_displacement_beats{};
    // Where the head and tail sit in the standard-measure grid, for snap colors.
    grid_phase_t begin_phase;
    grid_phase_t end_phase;
    std::optional<color_rgba_t> semantic_color;
};

struct player_preview_measure_source_t {
    std::uint32_t number{};
    double displacement_beats{};
};

// One export cut on the preview field: its source rows and the scroll displacement it removes.
struct player_preview_cut_t {
    long double begin_row{};
    long double end_row{};
    double begin_displacement_beats{};
    double removed_beats{};
    // Displacement removed by the cuts before this one.
    double removed_before_beats{};
};

// Immutable chart/revision-bound source data. The interval tree is keyed by
// each note's minimum visual displacement and stores subtree maximum ends, so
// a frame only visits notes intersecting its visible displacement window.
struct player_preview_index_t {
    [[nodiscard]] static auto from(const chart_document_t& chart, std::uint64_t document_revision,
        player_preview_index_options_t options = {})
        -> diagnosed_t<std::optional<player_preview_index_t>>;
    chart_id_t chart;
    std::uint64_t document_revision{};
    timing_index_t timing;
    scroll_speed_index_t scroll_speed;
    std::vector<editor_field_scene_layout_source_t> layouts;
    std::vector<player_preview_note_source_t> notes;
    std::vector<player_preview_measure_source_t> measures;
    // Sorted by row; note and measure displacements above are already collapsed by them.
    std::vector<player_preview_cut_t> cuts;
    // A source row's displacement on the collapsed field; a row inside a cut sits on its seam.
    [[nodiscard]] auto collapsed_displacement(long double row, double displacement) const -> double;
    // Most visible (non-autoplay, non-invisible) lanes of any layout segment.
    std::size_t visible_lane_count{};
    std::size_t note_tree_leaf_base{1};
    std::vector<double> note_tree_max_end;
};

using player_preview_index_outcome_t = diagnosed_t<std::optional<player_preview_index_t>>;

using player_preview_rect_t = rect_t;

struct player_preview_lane_geometry_t {
    lane_id_t lane;
    lane_role_t role{lane_role_t::playable};
    stage_group_t stage{stage_group_t::none};
    lane_glyph_t glyph{lane_glyph_t::bar};
    std::uint32_t display_order{};
    // The lane's key color with generic lanes resolved from their role (what Compose shows).
    lane_key_color_t key_color{lane_key_color_t::generic};
    player_preview_rect_t bounds;

    auto operator==(const player_preview_lane_geometry_t&) const -> bool = default;
};

struct player_preview_receptor_geometry_t {
    lane_id_t lane;
    lane_glyph_t glyph{lane_glyph_t::bar};
    player_preview_rect_t bounds;

    auto operator==(const player_preview_receptor_geometry_t&) const -> bool = default;
};

struct player_preview_note_geometry_t {
    object_id_t note;
    lane_id_t lane;
    note_kind_t kind{note_kind_t::tap};
    lane_glyph_t glyph{lane_glyph_t::bar};
    bool tail{};
    lane_key_color_t key_color{lane_key_color_t::generic};
    grid_phase_t phase;
    std::optional<color_rgba_t> semantic_color;
    player_preview_rect_t bounds;

    auto operator==(const player_preview_note_geometry_t&) const -> bool = default;
};

struct player_preview_hold_geometry_t {
    object_id_t note;
    lane_id_t lane;
    lane_key_color_t key_color{lane_key_color_t::generic};
    grid_phase_t phase;
    std::optional<color_rgba_t> semantic_color;
    player_preview_rect_t bounds;

    auto operator==(const player_preview_hold_geometry_t&) const -> bool = default;
};

struct player_preview_measure_geometry_t {
    std::uint32_t number{};
    double y_pixels{};

    auto operator==(const player_preview_measure_geometry_t&) const -> bool = default;
};

struct player_preview_scene_request_t {
    std::uint64_t sample_frame{};
    std::uint32_t sample_rate{44'100};
    double viewport_width_pixels{480.0};
    double viewport_height_pixels{720.0};
    double receptor_y_pixels{64.0};
    double pixels_per_beat{96.0};
    double split_stage_gutter_pixels{12.0};
    double note_head_height_pixels{14.0};
    double receptor_height_pixels{18.0};
    double hold_body_width_ratio{0.38};
    player_preview_skin_t skin{player_preview_skin_t::neutral};
    player_preview_scroll_direction_t direction{player_preview_scroll_direction_t::toward_top};
    visual_fit_policy_t visual_fit{visual_fit_policy_t::contain};
    // Resolved from the immutable visual schedule at this same sample frame.
    // Asset decoding and texture ownership remain renderer responsibilities.
    bga_layer_state_t visual_layers;
    std::span<const storyboard_draw_instance_t> storyboard_instances;
    // False skips composing notes (a BGA-only view): the visible-note cap cannot then discard the frame.
    bool include_notes{true};
    std::size_t maximum_visible_notes{4'096};
    std::size_t maximum_storyboard_instances{4'096};
    std::size_t maximum_composition_operations{100'000};
};

struct player_preview_scene_view_t {
    // Composes one deterministic visual frame from the shared sample-frame clock.
    // This contract deliberately contains no gameplay input, judgement, score,
    // combo, life, replay, or failure state.
    [[nodiscard]] static auto from(const player_preview_index_t& index,
                                   const player_preview_scene_request_t& request = {})
        -> diagnosed_t<std::optional<player_preview_scene_view_t>>;

    chart_id_t chart;
    std::uint64_t document_revision{};
    std::uint64_t sample_frame{};
    signed_rational_t absolute_row;
    player_preview_skin_t skin{player_preview_skin_t::neutral};
    player_preview_scroll_direction_t direction{player_preview_scroll_direction_t::toward_top};
    visual_fit_policy_t visual_fit{visual_fit_policy_t::contain};
    bool pre_zero{};
    bool split_stage{};
    bga_layer_state_t visual_layers;
    std::optional<video_preview_clock_t> video_clock;
    std::vector<storyboard_draw_instance_t> storyboard_instances;
    std::size_t composition_operations{};
    std::size_t visible_note_count{};
    std::vector<player_preview_lane_geometry_t> lanes;
    std::vector<player_preview_receptor_geometry_t> receptors;
    std::vector<player_preview_hold_geometry_t> hold_bodies;
    std::vector<player_preview_note_geometry_t> note_endpoints;
    std::vector<player_preview_measure_geometry_t> measure_lines;

    auto operator==(const player_preview_scene_view_t&) const -> bool = default;
};

using player_preview_scene_view_outcome_t = diagnosed_t<std::optional<player_preview_scene_view_t>>;

} // namespace wormedit
