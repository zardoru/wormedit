#pragma once

// Internal to the field-scene projection (editor_scene*.cpp): shared geometry helpers, the
// composition budgets and contexts, and the validation and visible-row queries the window
// path reuses.
#include <wormedit/core/rational.h>
#include "interaction_geometry.h"
#include "lane_occupancy.h"
#include <wormedit/core/editor_scene.h>
#include <wormedit/core/editor_axis.h>
#include <wormedit/core/command.h>
#include <wormedit/core/virtual_canvas.h>
#include <wormedit/core/interaction_cursor_pose.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <functional>
#include <limits>
#include <ranges>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace wormedit::editor_scene_detail {

inline auto layout_at_row(const editor_field_scene_index_t& index, std::uint64_t row)
    -> const editor_field_scene_layout_source_t* {
    const auto after = std::ranges::upper_bound(index.layouts, row, {},
                                                &editor_field_scene_layout_source_t::begin_row);
    if (after == index.layouts.begin()) {
        return nullptr;
    }
    const auto found = std::prev(after);
    return row < found->end_row ? &*found : nullptr;
}

inline auto has_lane(const editor_field_scene_layout_source_t* layout, lane_id_t lane) -> bool {
    return layout != nullptr && std::ranges::any_of(layout->layout.lanes, [&](const auto& entry) {
               return entry.id == lane && entry.is_editable();
           });
}

inline auto is_finite_nonnegative(double value) -> bool {
    return std::isfinite(value) && value >= 0.0;
}

inline auto is_viewport_scroll_in_range(double scroll, double height, long double maximum,
                              double minimum_fraction) -> bool {
    return std::isfinite(scroll) && scroll >= -height * minimum_fraction &&
           static_cast<long double>(scroll) <= maximum;
}

inline auto ordered_vertical_bounds(double first, double second) -> std::pair<double, double> {
    return std::minmax(first, second);
}

inline auto endpoint_vertical_bounds(double snap_y, double height, lane_glyph_t glyph,
                              editor_field_scroll_direction_t direction)
    -> std::pair<double, double> {
    return editor_note_head_bounds(snap_y, height, glyph,
        direction == editor_field_scroll_direction_t::down);
}

inline auto is_rect_intersecting_viewport(const editor_field_rect_t& rect, double height) -> bool {
    return rect.bottom >= 0.0 && rect.top <= height;
}

struct lane_bounds_t {
    lane_id_t lane;
    lane_glyph_t glyph{lane_glyph_t::bar};
    double left{};
    double right{};
};

struct visible_band_t {
    std::uint64_t begin_row{};
    std::uint64_t end_row{};
    long double clipped_begin_row{};
    long double clipped_end_row{};
    std::size_t scene_band{};
    const lane_layout_t* layout{};
    std::vector<lane_bounds_t> lanes;
};

inline auto lane_bounds(const visible_band_t& band, lane_id_t lane) -> const lane_bounds_t* {
    const auto found = std::ranges::find(band.lanes, lane, &lane_bounds_t::lane);
    return found == band.lanes.end() ? nullptr : &*found;
}

struct scene_budget_t {
    std::size_t capacity{};
    std::size_t used{};
    [[nodiscard]] static auto from(std::size_t capacity) -> scene_budget_t { return {.capacity = capacity}; }
    auto operator()(std::size_t count = 1) -> bool {
        if (count > capacity - used) return false;
        used += count;
        return true;
    }
};
struct unbounded_scene_budget_t {
    auto operator()(std::size_t = 1) const -> bool { return true; }
};

struct scene_visible_rows_t {
    std::uint64_t canvas_rows{};
    std::uint64_t begin{};
    std::uint64_t end{};
    long double query_low{};
    long double query_high{};
};

auto scene_y_for_row(const chart_document_t& chart, const editor_interaction_view_model_t& view,
                     editor_field_scroll_direction_t direction, long double row) -> double;
auto is_valid_scene_index(const chart_document_t& chart, const editor_field_scene_index_t& index,
                       const editor_interaction_view_model_t& view) -> bool;
auto is_valid_scene_request_geometry(const editor_field_scene_request_t& request,
                                  double viewport_height) -> bool;
auto is_valid_scene_view(const editor_interaction_view_model_t& view) -> bool;
auto scene_canvas_rows(const chart_document_t& chart, const editor_field_scene_index_t& index,
                       const editor_field_scene_request_t& request, diagnostic_list_t& diagnostics)
    -> std::optional<std::uint64_t>;
auto visible_scene_rows(const chart_document_t& chart, const editor_interaction_view_model_t& view,
                        const editor_field_scene_request_t& request, std::uint64_t canvas_rows)
    -> scene_visible_rows_t;
auto visible_band_at_row(const std::vector<visible_band_t>& bands, std::uint64_t row)
    -> const visible_band_t*;

struct scene_geometry_context_t {
    const chart_document_t& chart;
    const editor_field_scene_index_t& index;
    const editor_interaction_view_model_t& view;
    const editor_field_scene_request_t& request;
    editor_field_scene_view_t& scene;
    diagnostic_list_t& diagnostics;
    long double query_low{};
    long double query_high{};
    std::uint64_t canvas_rows{};
};

struct visible_paint_target_t {
    paint_cell_key_t cell;
    lane_glyph_t glyph{lane_glyph_t::bar};
    editor_field_rect_t bounds;
};

struct scene_paint_preview_t {
    std::vector<visible_paint_target_t> visible_targets;
    std::unordered_set<paint_cell_key_t, paint_cell_hash_t> target_cells;
    std::unordered_set<paint_cell_key_t, paint_cell_hash_t> visible_cells;
    std::unordered_set<paint_cell_key_t, paint_cell_hash_t> consumed_cells;
    std::unordered_set<paint_cell_key_t, paint_cell_hash_t> invalid_cells;
    std::unordered_map<paint_cell_key_t, std::size_t, paint_cell_hash_t> overlap_counts;
    std::unordered_map<std::uint64_t, std::vector<std::uint64_t>> visible_rows_by_lane;
};

struct note_render_context_t {
    scene_geometry_context_t& geometry;
    const std::vector<visible_band_t>& visible_bands;
    bool selected{};
    bool proposal_origin{};
};

struct proposal_geometry_t {
    object_id_t note;
    lane_id_t lane;
    std::optional<resource_id_t> sound;
    note_kind_t kind{note_kind_t::tap};
    std::uint64_t begin_row{};
    std::optional<std::uint64_t> end_row;
    bool selected{};
    std::optional<color_rgba_t> semantic_color;
    note_move_conflict_t conflict{note_move_conflict_t::none};
    std::optional<std::int64_t> display_column;
    std::size_t display_columns{};
    std::optional<long double> display_begin_row;
    std::optional<long double> display_end_row;
};

struct proposal_render_context_t {
    scene_geometry_context_t& geometry;
    const std::vector<visible_band_t>& visible_bands;
};

struct duration_proposal_t {
    const editor_field_scene_note_source_t* source{};
    const note_duration_preview_t* preview{};
    std::optional<std::uint64_t> end_row;
};

struct duration_proposals_t {
    std::vector<duration_proposal_t> proposals;
    std::unordered_set<std::uint64_t> origin_notes;
};

} // namespace wormedit::editor_scene_detail
