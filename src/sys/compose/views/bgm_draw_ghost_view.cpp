#include "sys/compose/views/compose_view_internal.h"

#include "sys/compose/views/compose_draw_source_view.h"
#include "ui/compose_screen_axis.h"

#include <wormedit/core/interaction_queries.h>
#include <wormedit/core/snap.h>
#include <wormedit/core/sound_pieces.h>

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <utility>

namespace wormedit::sys::compose_projection_detail {
namespace {
using drawn_pieces_result_t = wormedit::result_t<wormedit::drawn_pieces_t, std::string>;

// The place in the chart that a click at the hovered height draws at.
auto hovered_position(const compose_projection_context_t<wormedit::editor_interaction_view_model_t>& input, double y)
    -> std::optional<wormedit::local_position_t> {
    const auto& [chart, measures] = input.scope.chart_scope;
    const auto& view = input.scope.interaction_view;
    const auto raw = wormedit::editor_position_at_y_pixels(chart, measures, view,
        ui::compose_source_y(y, view.viewport_height_pixels, input.scope.downscroll));
    return raw ? wormedit::snap_position_or_exact(chart, measures, *raw,
                                                  wormedit::edit_snap_grid(chart, *input.frame.retained_state))
               : std::nullopt;
}

auto drawn_pieces_at(const compose_projection_context_t<wormedit::editor_interaction_view_model_t>& input,
                     const wormedit::bgm_source_lane_t& lane, wormedit::local_position_t position)
    -> const drawn_pieces_result_t& {
    const auto& document = input.frame.history.document;
    const auto& chart = input.scope.chart_scope.chart;
    auto& frame = input.frame.cache.frame;
    const auto channel = lane.stem_channel
        ? std::ranges::find(chart.sound_channels, *lane.stem_channel, &wormedit::sound_channel_t::id)
        : chart.sound_channels.end();
    const bool is_stem = channel != chart.sound_channels.end();
    const compose_scene_cache_t::frame_state_t::bgm_draw_key_t key{
        .stamp = {.document = {.project = document.id, .revision = document.revision}, .chart = chart.id},
        .lane = lane.id, .sound = is_stem ? wormedit::resource_id_t{} : input.frame.view().draw_source.id,
        .position = position, .restarts = frame.bgm_draw_hover->restarts,
        .geometry = is_stem ? retained_bmson_source_geometry(input.frame.history, input.frame.cache, chart,
                                                             channel->source_clip.source) : std::nullopt};
    const auto build = [&]() -> drawn_pieces_result_t {
        if (is_stem)
            return wormedit::drawn_pieces_t::of_stem(document, chart.id, channel->id, position, key.restarts, key.geometry);
        const auto row = input.scope.chart_scope.measures.row_of(position);
        if (!row) return std::unexpected("There is no such place in the chart.");
        // In a BMSON column every click is one sound.
        return chart.source_family == wormedit::format_family_t::bmson
            ? drawn_pieces_result_t{wormedit::drawn_pieces_t{.rows = {*row}}}
            : wormedit::drawn_pieces_t::of_sound(document, chart, key.sound, *row);
    };
    return *frame.drawn_pieces.get_or_build(key, [&] { return std::make_shared<const drawn_pieces_result_t>(build()); });
}
} // namespace

void populate_bgm_draw_ghost(const compose_projection_context_t<wormedit::editor_interaction_view_model_t>& input) {
    auto& view = input.frame.view();
    auto& frame = input.frame.cache.frame;
    view.bgm_draw_ghost.reset();
    if (!frame.bgm_draw_hover || !input.frame.retained_state || input.frame.retained_state->is_pending()) return;
    const auto [x, y, restarts] = *frame.bgm_draw_hover;
    const auto column = std::ranges::find_if(view.bgm_lanes, [&](const auto& lane) {
        return x >= lane.bounds.left && x < lane.bounds.right;
    });
    const auto& chart = input.scope.chart_scope.chart;
    const auto position = hovered_position(input, y);
    if (column == view.bgm_lanes.end() || !position) return;
    const auto lane = std::ranges::find(chart.bgm_source_lanes, column->source_lane_id, &wormedit::bgm_source_lane_t::id);
    if (lane == chart.bgm_source_lanes.end()) return;
    const auto& drawn = drawn_pieces_at(input, *lane, *position);
    if (!drawn) return;
    ui::bgm_draw_ghost_t ghost{.piece_count = drawn->rows.size(), .continues = drawn->continues,
                               .stem_name = std::string{column->filename}};
    const auto axis = wormedit::editor_axis_projection_t::from(input.scope.interaction_view, chart.divisions_per_standard_measure);
    const auto height = frame.preview_scene_request.note_head_height_pixels;
    for (const auto row : drawn->rows) {
        const auto source_y = static_cast<double>(axis.y_for_row(row));
        const auto top = input.scope.downscroll ? view.viewport_height_pixels - source_y - height : source_y;
        if (top + height >= column->bounds.top && top <= column->bounds.bottom)
            ghost.pieces.push_back({column->bounds.left, top, column->bounds.right, top + height});
    }
    if (ghost.continues) {
        const auto& sources = input.frame.cache.stems.draw_stem_sources.value();
        for (const auto& [resource, index] : sources.resource_lanes)
            if (chart.bgm_source_lanes[index].id == lane->id)
                ghost.restart_piece_count =
                    input.frame.history.document.resources[sources.resource_indices.at(resource)].cut_frames.size() + 1;
    }
    view.bgm_draw_ghost = std::move(ghost);
}

} // namespace wormedit::sys::compose_projection_detail
