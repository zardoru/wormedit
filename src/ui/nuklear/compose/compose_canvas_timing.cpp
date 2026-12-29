#include "ui/nuklear/app/frontend_compose_input.h"
#include "ui/field/rect.h"
#include "ui/hitsound_icons.h"
#include "ui/compose_draw_source_labels.h"

#include <wormedit/core/rational.h>
#include "core/text_util.h"
#include "ui/nuklear/chrome/text_fit.h"
#include "ui/nuklear/compose/compose_state.h"
#include "ui/nuklear/compose/compose_screen_point.h"
#include "ui/nuklear/compose/compose_canvas.h"
#include "ui/nuklear/compose/compose_export_cuts.h"
#include "ui/nuklear/compose/compose_spectrogram_texture.h"
#include "ui/compose_timing_geometry.h"
#include "ui/step_curve.h"
#include "ui/nuklear/compose/compose_timing_input.h"
#include "ui/nuklear/compose/compose_input_queries.h"
#include "ui/nuklear/compose/compose_inspector.h"
#include "ui/nuklear/chrome/chrome.h"
#include "ui/nuklear/compose/compose_waveform_gaps.h"
#include "ui/nuklear/chrome/tooltip.h"
#include "ui/nuklear/render/arrow_glyph.h"
#include "ui/nuklear/compose/compose_area_menu.h"
#include "ui/nuklear/compose/compose_bookmark_label.h"
#include "ui/nuklear/compose/compose_bookmark_rename.h"
#include "ui/nuklear/compose/compose_input_internal.h"
#include "ui/nuklear/compose/compose_panel_internal.h"
#include "ui/nuklear/render/theme.h"
#include "ui/nuklear/render/waveform_rows.h"
#include "ui/nuklear/app/sdl_backend.h"

#include "wormedit/nuklear_config.h"
#include <wormedit/core/vocabulary.h>

#include <SDL3/SDL_timer.h>

#include <algorithm>
#include <span>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <optional>
#include <ranges>
#include <string>
#include <unordered_map>

#include "ui/nuklear/compose/compose_canvas_internal.h"
#include "ui/nuklear/compose/compose_scroll_scope.h"

using wormedit::ui::theme::ComposeColor;
using wormedit::ui::theme::compose;
using wormedit::ui::compose_bgm_head_bounds;

using namespace compose_canvas_internal;

namespace compose_canvas_internal {
auto compose_timing_marker_document_rect(const wormedit::ui::compose_view_t& view,
                                                const wormedit::ui::compose_timing_marker_view_t& marker)
    -> wormedit::ui::compose_rect_t {
    return wormedit::ui::compose_timing_marker_bounds(view, marker);
}

auto compose_timing_marker_screen_rect(const ComposePaintContext& paint,
                                               const wormedit::ui::compose_timing_marker_view_t& marker)
    -> struct nk_rect {
    const auto bounds = compose_timing_marker_document_rect(*paint.view, marker);
    return compose_screen_rect(&bounds, paint.view, paint.viewport);
}

auto compose_hovered_timing_marker(const ComposePaintContext& paint)
    -> const wormedit::ui::compose_timing_marker_view_t* {
    const wormedit::ui::compose_timing_marker_view_t* hovered = nullptr;
    for (size_t index = 0; index < paint.view->timing_markers.size(); ++index) {
        const auto& marker = paint.view->timing_markers[index];
        const auto bounds = compose_timing_marker_screen_rect(paint, marker);
        if (bounds.w > 0.0f && bounds.h > 0.0f &&
            nk_input_is_mouse_hovering_rect(&paint.context->input, bounds)) hovered = &marker;
    }
    return hovered;
}

}  // namespace compose_canvas_internal

auto compose_timing_marker_at(const wormedit::ui::compose_view_t& view, double x, double y)
    -> const wormedit::ui::compose_timing_marker_view_t* {
    const wormedit::ui::compose_timing_marker_view_t* hit = nullptr;
    for (size_t index = 0; index < view.timing_markers.size(); ++index) {
        const auto& marker = view.timing_markers[index];
        const auto bounds = compose_timing_marker_document_rect(view, marker);
        if (bounds.right > bounds.left && bounds.bottom > bounds.top &&
            x >= bounds.left && x < bounds.right && y >= bounds.top && y <= bounds.bottom)
            hit = &marker;
    }
    return hit;
}

namespace compose_canvas_internal {
void compose_timing_lane_layout(const ComposePaintContext& paint, ComposeTimingLaneLayout& layout) {
    for (size_t index = 0; index < layout.colors.size(); ++index) {
        const auto colors = wormedit::ui::theme::compose_timing_color(index);
        layout.colors[index] = colors.label.value_or(colors.note);
    }
    for (size_t index = 0; index < layout.lanes.size(); ++index) {
        const auto extent = wormedit::ui::compose_timing_lane_extent(
            *paint.view, static_cast<wormedit::timing_lane_kind_t>(index));
        if (!extent) continue;
        const wormedit::ui::compose_rect_t bounds{extent->first, 0, extent->second,
                                       paint.view->viewport_height_pixels};
        layout.lanes[index] = compose_screen_rect(&bounds, paint.view, paint.viewport);
    }
}

}  // namespace compose_canvas_internal

constexpr std::array<wormedit::ui::lucide::Glyph, wormedit::timing_lane_kind_count> timing_lane_icons{
    wormedit::ui::lucide::Glyph::metronome, wormedit::ui::lucide::Glyph::waves_horizontal,
    wormedit::ui::lucide::Glyph::gauge, wormedit::ui::lucide::Glyph::pause,
    wormedit::ui::lucide::Glyph::hourglass, wormedit::ui::lucide::Glyph::fast_forward,
    wormedit::ui::lucide::Glyph::flame, wormedit::ui::lucide::Glyph::anchor,
    wormedit::ui::lucide::Glyph::audio_lines, wormedit::ui::lucide::Glyph::music_2};

namespace {
static void draw_compose_timing_header(const ComposePaintContext& paint, std::size_t index,
                                        struct nk_rect lane, nk_color tint) {
    if (lane.w < 17.0f) return;
    const auto* caption = paint.view->timing_lane_captions.label(static_cast<wormedit::timing_lane_kind_t>(static_cast<std::uint32_t>(index)), "");
    const auto* font = paint.context->style.font;
    const auto length = static_cast<int>(strlen(caption));
    const auto caption_width = font->width(font->userdata, font->height, caption, length);
    auto* texture = wormedit::ui::lucide::texture(timing_lane_icons[index]);
    const bool label_fits = lane.w >= caption_width + 26;
    if (texture) {
        const auto x = label_fits ? lane.x + 2 : lane.x + (lane.w - 16) * .5f;
        paint_field(paint.context).image(0, {x, paint.viewport.y + 2, 16, 16}, texture, field_color(tint));
    }
    if (!texture || label_fits) {
        const auto offset = texture ? 22.0f : 2.0f;
        const auto title = nk_rect(lane.x + offset, paint.viewport.y + 2,
                                   std::max(1.0f, lane.w - offset - 2), 14);
        field_text(paint, title, caption, length, font, compose(ComposeColor::timing_title_bg), tint);
    }
}

}  // namespace
namespace compose_canvas_internal {
void draw_compose_timing_lanes(const ComposePaintContext& paint,
                                      ComposeTimingLaneLayout& layout) {
    for (size_t index = 0; index < layout.lanes.size(); ++index) {
        const auto& lane = layout.lanes[index];
        if (lane.w <= 0) continue;
        field_rect(paint, lane, 0, wormedit::ui::theme::compose_timing_color(index).lane);
        field_line(paint, lane.x, paint.viewport.y, lane.x, paint.viewport.y + paint.viewport.h,
                   1, compose(ComposeColor::grid));
        draw_compose_timing_header(paint, index, lane, layout.colors[index]);
    }
}

void draw_compose_timing_header_tooltip(const ComposePaintContext& paint,
                                               const ComposeTimingLaneLayout& layout) {
    if (wormedit::ui::nuklear::frontend::is_compose_input_occluded(*paint.view)) return;
    for (size_t index = 0; index < layout.lanes.size(); ++index) {
        const auto& lane = layout.lanes[index];
        if (lane.w <= 0) continue;
        if (wormedit::ui::nuklear::tooltip::hovered(paint.context,
                nk_rect(lane.x, paint.viewport.y, lane.w, 20))) {
            wormedit::ui::nuklear::tooltip::text(paint.context, paint.view->timing_lanes.label(static_cast<wormedit::timing_lane_kind_t>(static_cast<std::uint32_t>(index)), ""));
            return;
        }
    }
}

}  // namespace compose_canvas_internal

namespace {
static void draw_compose_timing_markers(const ComposePaintContext& paint,
                                        const ComposeTimingLaneLayout& layout) {
    const auto* hovered = tile_renderer_override ? nullptr : compose_hovered_timing_marker(paint);
    for (size_t index = 0; index < paint.view->timing_markers.size(); ++index) {
        const auto& marker = paint.view->timing_markers[index];
        const auto marker_lane_ordinal = static_cast<size_t>(marker.lane);
        if (marker_lane_ordinal >= layout.lanes.size() ||
            layout.lanes[marker_lane_ordinal].w <= 0.0f) {
            continue;
        }
        const auto bounds = compose_timing_marker_screen_rect(paint, marker);
        field_rect(paint, bounds, 1.0f, wormedit::ui::theme::compose_timing_color(marker_lane_ordinal).hold_body, 4);
        const auto selected = marker.selected ||
                              (marker.fixed_initial && marker.object_id.value == 0 &&
                               state.timing_marker.timing_missing_initial_selected);
        const auto outline = hovered == &marker ? compose(ComposeColor::timing_hover)
                             : selected ? compose(ComposeColor::timing_selected)
                                        : compose(ComposeColor::timing_border);
        field_stroke_rect(paint, bounds, 1.0f, hovered == &marker ? 2.0f : 1.5f,
                       outline, 4);
        if (marker.sample_set) {
            const auto side = std::min(bounds.h - 2, bounds.w - 4);
            field_hitsound_stroke_t stroke{.paint = paint,
                .bounds = nk_rect(bounds.x + (bounds.w-side)*.5f, bounds.y + (bounds.h-side)*.5f, side, side),
                .tint = layout.colors[marker_lane_ordinal], .layer = 4};
            wormedit::ui::hitsound_icons::draw(stroke, wormedit::ui::hitsound_icons::sample_set_shape(*marker.sample_set));
            continue;
        }
        if (marker.short_label.empty()) continue;
        const auto* font = paint.context->style.font;
        const auto length = static_cast<int>(marker.short_label.size());
        const auto text_bounds = nk_rect(bounds.x + 2.0f, bounds.y + (bounds.h - font->height) * 0.5f,
                                         std::max(0.0f, bounds.w - 4.0f), font->height);
        field_text(paint, text_bounds, marker.short_label.data(), length, font,
                     nk_rgba(18, 22, 31, 0), layout.colors[marker_lane_ordinal], 4);
    }
    draw_compose_timing_marker_drag_ghosts(paint);
}

static void draw_compose_timing_preview_markers(const ComposePaintContext& paint,
                                                const ComposeTimingLaneLayout& layout) {
    for (size_t index = 0; index < paint.view->timing_preview_markers.size(); ++index) {
        const auto& marker = paint.view->timing_preview_markers[index];
        const auto marker_lane_ordinal = static_cast<size_t>(marker.lane);
        if (marker_lane_ordinal >= layout.lanes.size() ||
            layout.lanes[marker_lane_ordinal].w <= 0.0f) {
            continue;
        }
        const auto& lane = layout.lanes[marker_lane_ordinal];
        const auto y = compose_projected_y(paint, marker.marker_y_pixels);
        field_line(paint, lane.x + 2.0f, y, lane.x + lane.w - 2.0f, y, 2.0f,
                       nk_rgba(255, 207, 104, 215), 4);
    }
}

static void draw_compose_timing_stage_marker(const ComposePaintContext& paint,
                                             const ComposeTimingLaneLayout& layout) {
    if (!paint.view->timing_stage_active) {
        return;
    }
    const auto staged_timing_lane_ordinal = static_cast<size_t>(paint.view->timing_stage_lane);
    if (staged_timing_lane_ordinal >= layout.lanes.size()) {
        return;
    }
    const auto& lane = layout.lanes[staged_timing_lane_ordinal];
    const auto y = compose_projected_y(paint, paint.view->timing_stage_y_pixels);
    const auto bounds = nk_rect(lane.x + 2.0f, y - 5.0f,
                                std::max(1.0f, lane.w - 4.0f), 10.0f);
    const auto color = paint.view->timing_stage_valid ? nk_rgb(255, 221, 108)
                                                      : nk_rgb(238, 96, 88);
    field_rect(paint, bounds, 1.0f, nk_rgba(color.r, color.g, color.b, 105), 4);
    field_stroke_rect(paint, bounds, 1.0f, 2.0f, color, 4);
}

static void draw_compose_unbound_lane_keys_hint(const ComposePaintContext& paint) {
    if (!paint.view->lane_keys_unbound) return;
    constexpr const char* label = "No lane keys are bound for this chart";
    const auto bounds = nk_rect(paint.viewport.x + paint.rail.w + 4.0f,
        paint.viewport.y + 22.0f, std::min(380.0f, paint.viewport.w - paint.rail.w - 8.0f), 17.0f);
    field_text(paint, bounds, label, static_cast<int>(strlen(label)),
        paint.context->style.font, nk_rgba(18, 21, 29, 255), nk_rgb(255, 221, 108), 4);
}

}  // namespace
// The inner horizontal extent of a visible timing lane in document pixels; empty when the lane is
// hidden. Same slot arithmetic as the marker rectangles.
auto compose_timing_lane_inner_extent(const wormedit::ui::compose_view_t& view, wormedit::timing_lane_kind_t lane)
    -> std::optional<std::pair<double, double>> {
    return wormedit::ui::compose_timing_inner_extent(view, lane);
}

namespace {
// While an edge or a new area is dragged, the area it would become follows the pointer.
static void draw_compose_kiai_drag_preview(const ComposePaintContext& paint,
                                           const std::pair<double, double>& extent) {
    if (!state.timing_drag.kiai_drag_active || !state.timing_drag.kiai_drag_moved || state.timing_drag.kiai_drag_speed) return;
    double fixed_y = state.timing_drag.kiai_drag_anchor_y;
    if (state.timing_drag.kiai_drag_edge == wormedit::span_handle_t::body) {
        // The whole area follows the pointer's travel.
        const std::span spans(paint.view->kiai_spans);
        const auto found = std::ranges::find_if(
            spans, [](const auto& value) { return value.head_object_id.value == state.timing_drag.kiai_drag_head_id; });
        if (found == spans.end()) return;
        const auto travel = state.timing_drag.kiai_drag_current_y - state.timing_drag.kiai_drag_anchor_y;
        const wormedit::ui::compose_rect_t moved{extent.first, found->bounds.top + travel, extent.second,
                                      found->bounds.bottom + travel};
        const auto rect = compose_screen_rect(&moved, paint.view, paint.viewport);
        if (rect.w <= 0.0f || rect.h <= 0.0f) return;
        field_rect(paint, rect, 0.0f, nk_rgba(255, 236, 170, 70), 10);
        field_stroke_rect(paint, rect, 0.0f, 1.5f, nk_rgb(255, 236, 170), 10);
        return;
    }
    if (state.timing_drag.kiai_drag_edge) {
        const std::span spans(paint.view->kiai_spans);
        const auto found = std::ranges::find_if(
            spans, [](const auto& value) { return value.head_object_id.value == state.timing_drag.kiai_drag_head_id; });
        if (found == spans.end()) return;
        const auto* span = &*found;
        const bool head_is_top = !paint.view->downscroll;
        const bool fixed_is_top = state.timing_drag.kiai_drag_edge == wormedit::span_handle_t::begin ? !head_is_top : head_is_top;
        fixed_y = fixed_is_top ? span->bounds.top : span->bounds.bottom;
    }
    const wormedit::ui::compose_rect_t bounds{extent.first, std::min(fixed_y, state.timing_drag.kiai_drag_current_y),
                                   extent.second, std::max(fixed_y, state.timing_drag.kiai_drag_current_y)};
    const auto rect = compose_screen_rect(&bounds, paint.view, paint.viewport);
    if (rect.w <= 0.0f || rect.h <= 0.0f) return;
    field_rect(paint, rect, 0.0f, nk_rgba(255, 236, 170, 70), 10);
    field_stroke_rect(paint, rect, 0.0f, 1.5f, nk_rgb(255, 236, 170), 10);
}

// The captured endpoint stays lit even after the pointer leaves its original hit band.
static auto compose_span_feedback_target(const ComposePaintContext& paint)
    -> std::optional<compose_span_target_t> {
    if (state.timing_drag.recipe_drag_active)
        return compose_span_target_t{.family = compose_span_family_t::recipe,
            .id = state.timing_drag.recipe_drag_id, .edge = state.timing_drag.recipe_drag_edge};
    if (state.timing_drag.kiai_drag_active) {
        if (!state.timing_drag.kiai_drag_edge) return std::nullopt;
        return compose_span_target_t{.family = state.timing_drag.kiai_drag_speed
                ? compose_span_family_t::speed : compose_span_family_t::kiai,
            .id = state.timing_drag.kiai_drag_head_id, .edge = *state.timing_drag.kiai_drag_edge};
    }
    const auto& view = *paint.view;
    if (wormedit::ui::nuklear::frontend::is_compose_input_occluded(view) || view.y_lock || view.waveform_timing_locked ||
        state.inline_timing.inline_timing_open || view.timing_stage_active ||
        compose_input_queries_t{state}.is_canvas_hover_blocked() ||
        !nk_input_is_mouse_hovering_rect(&paint.context->input, paint.viewport)) return std::nullopt;
    const auto& mouse = paint.context->input.mouse.pos;
    const auto [x, y] = wormedit::ui::screen_point_to_view_pixels(paint.viewport, view.viewport_width_pixels,
        view.viewport_height_pixels, mouse.x, mouse.y);
    return compose_span_target_t::from(view, x, y,
        wormedit::ui::screen_length_to_view(compose_drag_capture_t::edge_tolerance_pixels, view.viewport_height_pixels, paint.viewport.h));
}

}  // namespace
struct compose_span_feedback_t {
    bool selected{};
    std::optional<wormedit::span_handle_t> hot_edge;

    static auto from(compose_span_family_t family, std::uint64_t id, bool selected,
                     const std::optional<compose_span_target_t>& target) -> compose_span_feedback_t {
        compose_span_feedback_t feedback{.selected = selected};
        if (target && target->family == family && target->id == id) feedback.hot_edge = target->edge;
        return feedback;
    }
    auto is_lit() const -> bool { return selected || hot_edge.has_value(); }
    auto operator==(const compose_span_feedback_t&) const -> bool = default;
};

namespace {
// A broad edge with a small contrasting grip reads as a resize target before it is grabbed.
static void draw_compose_span_handle(const ComposePaintContext& paint, struct nk_rect rect, float y,
                                     nk_color base, const compose_span_feedback_t& feedback, bool begin) {
    const auto edge = begin ? wormedit::span_handle_t::begin : wormedit::span_handle_t::end;
    const bool hot = feedback.hot_edge == edge;
    const bool selected = feedback.selected;
    const auto color = hot ? compose(ComposeColor::timing_hover)
                          : selected ? compose(ComposeColor::selection_outline) : base;
    field_line(paint, rect.x, y, rect.x + rect.w, y, hot ? 5.0f : 3.0f, color, 10);
    const auto width = std::min(18.0f, rect.w - 2.0f);
    if (width < 4.0f) return;
    const auto height = hot ? 9.0f : 7.0f;
    const auto grip = nk_rect(rect.x + (rect.w - width) * .5f, y - height * .5f, width, height);
    field_rect(paint, grip, 2.0f, color, 10);
    field_line(paint, grip.x + 2, y - 1, grip.x + grip.w - 2, y - 1, 1, nk_rgb(24, 29, 39), 10);
    field_line(paint, grip.x + 2, y + 1, grip.x + grip.w - 2, y + 1, 1, nk_rgb(24, 29, 39), 10);
}

static void draw_compose_kiai_spans(const ComposePaintContext& paint,
                                    const std::optional<compose_span_target_t>& target) {
    const auto extent = compose_timing_lane_inner_extent(*paint.view, wormedit::timing_lane_kind_t::kiai);
    if (!extent) return;
    draw_compose_kiai_drag_preview(paint, *extent);
    for (size_t index = 0; index < paint.view->kiai_spans.size(); ++index) {
        const auto& span = paint.view->kiai_spans[index];
        const wormedit::ui::compose_rect_t bounds{extent->first, span.bounds.top, extent->second, span.bounds.bottom};
        const auto rect = compose_screen_rect(&bounds, paint.view, paint.viewport);
        if (rect.w <= 0.0f || rect.h <= 0.0f) continue;
        const auto feedback = compose_span_feedback_t::from(compose_span_family_t::kiai,
            span.head_object_id.value, span.selected, target);
        field_rect(paint, rect, 0.0f, nk_rgba(250, 204, 92, feedback.is_lit() ? 96 : 60), 10);
        field_stroke_rect(paint, rect, 0.0f, feedback.is_lit() ? 2.0f : 1.0f,
                          feedback.is_lit() ? nk_rgb(255, 236, 170) : nk_rgba(250, 204, 92, 170), 10);
        // Head (opening edge) and tail (closing edge) handles, solid so they read as grabbable.
        const auto head_y = paint.view->downscroll ? rect.y + rect.h : rect.y;
        const auto tail_y = paint.view->downscroll ? rect.y : rect.y + rect.h;
        if (span.head_visible)
            draw_compose_span_handle(paint, rect, head_y, nk_rgb(250, 204, 92), feedback, true);
        if (span.tail_visible)
            draw_compose_span_handle(paint, rect, tail_y, nk_rgb(214, 160, 46), feedback, false);
    }
}

// A dashed straight line along the pixel grid, for guides.
static void draw_dashed_guide(const ComposePaintContext& paint, SDL_FPoint from, SDL_FPoint to, float width,
                              nk_color color) {
    static std::vector<SDL_FPoint> piece;
    wormedit::ui::for_each_dash(std::array{from, to}, piece, [&](std::span<const SDL_FPoint> dash) {
        field_line(paint, dash.front().x, dash.front().y, dash.back().x, dash.back().y, width, color, 10);
    });
}

struct recipe_line_style_t {
    nk_color color;
    float width{1.5f};
    bool is_dashed{};
};

static auto recipe_graph_x(struct nk_rect rect, double fraction) -> float {
    return rect.x + 2.0f + static_cast<float>(fraction) * std::max(0.0f, rect.w - 4.0f);
}

static void draw_recipe_curve(const ComposePaintContext& paint, std::span<const SDL_FPoint> path,
                              const recipe_line_style_t& style) {
    static std::vector<SDL_FPoint> piece;
    const auto draw = [&](std::span<const SDL_FPoint> points) {
        paint_field(paint.context).polyline(10, points, style.width, field_color(style.color));
    };
    if (style.is_dashed) wormedit::ui::for_each_dash(path, piece, draw);
    else draw(path);
}

// A recipe or stack graph inside its lane rectangle.
static void draw_compose_recipe_graph(const ComposePaintContext& paint, std::size_t first, std::size_t count,
                                      struct nk_rect rect, const recipe_line_style_t& style) {
    static std::vector<SDL_FPoint> path;
    path.clear();
    for (const auto& point : std::span{paint.view->recipe_graph_points}.subspan(first, count))
        path.push_back({recipe_graph_x(rect, point.x_fraction), compose_projected_y(paint, point.y_pixels)});
    wormedit::ui::blend_small_steps(path, wormedit::ui::curve_time_axis_t::vertical);
    draw_recipe_curve(paint, path, style);
}

// On its own a recipe is one bright line. In a stack the result takes that role: the selected
// recipe is green and the others are dashed behind it.
static auto recipe_line_style(const wormedit::ui::compose_recipe_area_view_t& area) -> recipe_line_style_t {
    if (area.previewing) return {.color = nk_rgb(255, 196, 98)};
    if (!area.enabled) return {.color = nk_rgb(150, 156, 170), .is_dashed = area.stacked};
    if (!area.stacked) return {.color = nk_rgb(214, 226, 255)};
    if (area.selected) return {.color = nk_rgb(74, 222, 128)};
    return {.color = nk_rgb(132, 147, 200), .is_dashed = true};
}

// The value a recipe stays at after its end, up to where something else sets the speed.
static void draw_compose_recipe_kept_value(const ComposePaintContext& paint,
                                           const wormedit::ui::compose_recipe_area_view_t& area, struct nk_rect rect) {
    if (!area.kept_until_y) return;
    const auto height = paint.view->viewport_height_pixels;
    const auto end_y = paint.view->downscroll ? area.bounds.top : area.bounds.bottom;
    const auto from = std::clamp(end_y, 0.0, height), to = std::clamp(*area.kept_until_y, 0.0, height);
    if (from == to) return;
    const auto x = recipe_graph_x(rect, area.kept_fraction);
    draw_recipe_curve(paint, std::array<SDL_FPoint, 2>{{{x, compose_projected_y(paint, from)},
                                                        {x, compose_projected_y(paint, to)}}},
                      {.color = recipe_line_style(area).color, .is_dashed = true});
}

// Area fill, outline and the grabbable begin and end edges of one recipe.
static void draw_compose_recipe_frame(const ComposePaintContext& paint,
                                      const wormedit::ui::compose_recipe_area_view_t& area, struct nk_rect rect,
                                      const std::optional<compose_span_target_t>& target) {
    const auto feedback = compose_span_feedback_t::from(compose_span_family_t::recipe,
        area.recipe_id.value, area.selected, target);
    const auto base = area.enabled ? nk_rgb(150, 170, 255) : nk_rgb(120, 126, 142);
    field_rect(paint, rect, 0.0f, nk_rgba(base.r, base.g, base.b, feedback.is_lit() ? 70 : 38), 10);
    field_stroke_rect(paint, rect, 0.0f, feedback.is_lit() ? 2.0f : 1.0f,
                      nk_rgba(base.r, base.g, base.b, area.enabled ? 210 : 140), 10);
    const auto begin_y = paint.view->downscroll ? rect.y + rect.h : rect.y;
    const auto end_y = paint.view->downscroll ? rect.y : rect.y + rect.h;
    if (area.begin_visible) draw_compose_span_handle(paint, rect, begin_y, base, feedback, true);
    if (area.end_visible) draw_compose_span_handle(paint, rect, end_y, base, feedback, false);
    if (!area.evaluable) {
        // No graph to draw (a Lua expression, for now): a diagonal says "not evaluated".
        field_line(paint, rect.x, rect.y, rect.x + rect.w, rect.y + rect.h, 1.0f,
                   nk_rgba(base.r, base.g, base.b, 120), 10);
    }
}

static auto recipe_lane_rect(const ComposePaintContext& paint, wormedit::timing_lane_kind_t lane,
                             const wormedit::ui::compose_rect_t& rows) -> std::optional<struct nk_rect> {
    const auto extent = compose_timing_lane_inner_extent(*paint.view, lane);
    if (!extent) return std::nullopt;
    const wormedit::ui::compose_rect_t bounds{extent->first, rows.top, extent->second, rows.bottom};
    const auto rect = compose_screen_rect(&bounds, paint.view, paint.viewport);
    if (rect.w <= 0.0f) return std::nullopt;
    return rect;
}

// What a stack multiplies to, with a reference line where the speed is 1.
static void draw_compose_recipe_stack(const ComposePaintContext& paint,
                                      const wormedit::ui::compose_recipe_stack_view_t& stack) {
    const auto rect = recipe_lane_rect(paint, stack.lane, stack.bounds);
    if (!rect || rect->h <= 0.0f) return;
    const auto one_x = recipe_graph_x(*rect, stack.one_fraction);
    draw_dashed_guide(paint, {one_x, rect->y}, {one_x, rect->y + rect->h}, 1.0f, nk_rgba(140, 146, 170, 130));
    draw_compose_recipe_graph(paint, stack.graph_first, stack.graph_count, *rect,
                              {.color = nk_rgb(255, 255, 255), .width = 2.5f});
}

// Stored SV recipes: a translucent area over the recipe's rows with its relative value as a
// continuous line, grabbable begin and end edges, and a muted look when disabled. A drag shows the
// recipe where it would land.
static void draw_compose_recipe_areas(const ComposePaintContext& paint,
                                      const std::optional<compose_span_target_t>& target) {
    for (const auto& area : paint.view->recipe_areas) {
        const auto rect = recipe_lane_rect(paint, area.lane, area.bounds);
        if (!rect) continue;
        if (rect->h > 0.0f) {
            draw_compose_recipe_frame(paint, area, *rect, target);
            if (area.evaluable)
                draw_compose_recipe_graph(paint, area.graph_first, area.graph_count, *rect, recipe_line_style(area));
        }
        draw_compose_recipe_kept_value(paint, area, *rect);
    }
    for (const auto& stack : paint.view->recipe_stacks) draw_compose_recipe_stack(paint, stack);
    if (!paint.view->recipe_snap_y_pixels || !state.timing_drag.recipe_drag_active) return;
    for (const auto& area : paint.view->recipe_areas) {
        if (area.recipe_id.value != state.timing_drag.recipe_drag_id) continue;
        const auto rect = recipe_lane_rect(paint, area.lane, area.bounds);
        const auto y = compose_projected_y(paint, *paint.view->recipe_snap_y_pixels);
        if (rect) draw_dashed_guide(paint, {rect->x, y}, {rect->x + rect->w, y}, 2.0f, nk_rgb(240, 198, 116));
    }
}

// SPEEDS transitions: a faint band over the span a SPEEDS event interpolates across, stronger
// under the pointer, with its target and length written next to it when there is room.
// While a Speed edge is dragged, the span it would become follows the pointer.
static void draw_compose_speed_drag_preview(const ComposePaintContext& paint,
                                            const std::pair<double, double>& extent) {
    if (!state.timing_drag.kiai_drag_active || !state.timing_drag.kiai_drag_moved || !state.timing_drag.kiai_drag_speed) return;
    const std::span spans(paint.view->speed_spans);
    const auto found = std::ranges::find_if(
        spans, [](const auto& value) { return value.object_id.value == state.timing_drag.kiai_drag_head_id; });
    if (found == spans.end()) return;
    if (state.timing_drag.kiai_drag_edge == wormedit::span_handle_t::body) {
        // The whole span follows the pointer's travel.
        const auto travel = state.timing_drag.kiai_drag_current_y - state.timing_drag.kiai_drag_anchor_y;
        const wormedit::ui::compose_rect_t moved{extent.first, found->bounds.top + travel, extent.second,
                                      found->bounds.bottom + travel};
        const auto rect = compose_screen_rect(&moved, paint.view, paint.viewport);
        if (rect.w <= 0.0f || rect.h <= 0.0f) return;
        field_rect(paint, rect, 0.0f, nk_rgba(136, 203, 238, 70), 10);
        field_stroke_rect(paint, rect, 0.0f, 1.5f, nk_rgb(137, 207, 239), 10);
        return;
    }
    // The edge that is not dragged stays; an instant Speed grows from its single edge.
    const bool head_is_top = !paint.view->downscroll;
    const bool fixed_is_top = state.timing_drag.kiai_drag_edge == wormedit::span_handle_t::begin ? !head_is_top : head_is_top;
    const auto fixed_y = fixed_is_top ? found->bounds.top : found->bounds.bottom;
    const wormedit::ui::compose_rect_t bounds{extent.first, std::min(fixed_y, state.timing_drag.kiai_drag_current_y),
                                   extent.second, std::max(fixed_y, state.timing_drag.kiai_drag_current_y)};
    const auto rect = compose_screen_rect(&bounds, paint.view, paint.viewport);
    if (rect.w <= 0.0f || rect.h <= 0.0f) return;
    field_rect(paint, rect, 0.0f, nk_rgba(136, 203, 238, 70), 10);
    field_stroke_rect(paint, rect, 0.0f, 1.5f, nk_rgb(137, 207, 239), 10);
}

static void draw_compose_speed_span_frame(const ComposePaintContext& paint,
                                           const wormedit::ui::compose_speed_span_view_t& span,
                                           struct nk_rect rect, const compose_span_feedback_t& feedback) {
    field_rect(paint, rect, 0.0f, nk_rgba(136, 203, 238, feedback.is_lit() ? 84 : 34), 10);
    field_stroke_rect(paint, rect, 0.0f, feedback.is_lit() ? 2.0f : 1.0f,
                      nk_rgba(137, 207, 239, feedback.is_lit() ? 230 : 120), 10);
    const auto begin_y = paint.view->downscroll ? rect.y + rect.h : rect.y;
    const auto end_y = paint.view->downscroll ? rect.y : rect.y + rect.h;
    const auto head_y = paint.view->downscroll ? span.bounds.bottom : span.bounds.top;
    const auto tail_y = paint.view->downscroll ? span.bounds.top : span.bounds.bottom;
    if (head_y >= 0 && head_y <= paint.view->viewport_height_pixels)
        draw_compose_span_handle(paint, rect, begin_y, nk_rgb(137, 207, 239), feedback, true);
    if (tail_y >= 0 && tail_y <= paint.view->viewport_height_pixels)
        draw_compose_span_handle(paint, rect, end_y, nk_rgb(91, 145, 177), feedback, false);
}

static void draw_compose_speed_spans(const ComposePaintContext& paint,
                                     const std::optional<compose_span_target_t>& target) {
    const auto extent = compose_timing_lane_inner_extent(*paint.view, wormedit::timing_lane_kind_t::speed);
    if (!extent) return;
    draw_compose_speed_drag_preview(paint, *extent);
    for (size_t index = 0; index < paint.view->speed_spans.size(); ++index) {
        const auto& span = paint.view->speed_spans[index];
        const wormedit::ui::compose_rect_t bounds{extent->first, span.bounds.top, extent->second, span.bounds.bottom};
        auto rect = compose_screen_rect(&bounds, paint.view, paint.viewport);
        if (rect.w <= 0.0f) continue;
        if (rect.h < 3.0f) rect.h = 3.0f;
        const auto feedback = compose_span_feedback_t::from(compose_span_family_t::speed,
            span.object_id.value, span.selected, target);
        draw_compose_speed_span_frame(paint, span, rect, feedback);
    }
}

// A value curve inside one timing lane: a faint 1.0x reference line, then the polyline.
static void draw_compose_value_graph(const ComposePaintContext& paint, wormedit::timing_lane_kind_t lane,
                                     const wormedit::ui::compose_sv_graph_point_view_t* points, size_t count,
                                     double one_fraction, struct nk_color color) {
    const auto extent = compose_timing_lane_inner_extent(*paint.view, lane);
    if (!extent || count < 2) return;
    const auto x_of = [&](double fraction) {
        const wormedit::ui::compose_rect_t probe{extent->first + (extent->second - extent->first) * fraction, 0.0,
                                      extent->first + (extent->second - extent->first) * fraction, 1.0};
        return compose_screen_rect(&probe, paint.view, paint.viewport).x;
    };
    if (one_fraction >= 0.0) {
        const auto x = x_of(one_fraction);
        field_line(paint, x, paint.viewport.y, x, paint.viewport.y + paint.viewport.h, 1.0f,
                   nk_rgba(160, 170, 190, 70), 10);
    }
    for (size_t index = 1; index < count; ++index) {
        const auto& from = points[index - 1];
        const auto& to = points[index];
        field_line(paint, x_of(from.x_fraction), compose_projected_y(paint, from.y_pixels),
                   x_of(to.x_fraction), compose_projected_y(paint, to.y_pixels), 1.5f, color, 10);
    }
}

static void draw_compose_sv_graph(const ComposePaintContext& paint) {
    draw_compose_value_graph(paint, wormedit::timing_lane_kind_t::scroll, paint.view->sv_graph_points.data(),
                             paint.view->sv_graph_points.size(), paint.view->sv_graph_one_fraction,
                             nk_rgb(110, 222, 236));
}

static void draw_compose_speed_graph(const ComposePaintContext& paint) {
    draw_compose_value_graph(paint, wormedit::timing_lane_kind_t::speed, paint.view->speed_graph_points.data(),
                             paint.view->speed_graph_points.size(),
                             paint.view->speed_graph_one_fraction, nk_rgb(137, 207, 239));
}

static auto has_event_on_line(const ComposePaintContext& paint, wormedit::timing_lane_kind_t lane, float line_y) -> bool {
    return std::ranges::any_of(paint.view->timing_markers, [&](const auto& marker) {
        if (marker.lane != lane) return false;
        const auto box = compose_timing_marker_screen_rect(paint, marker);
        return line_y >= box.y && line_y <= box.y + box.h;
    });
}

// The value in force on the lanes that keep one, as faint text hanging on the head line. Only events
// have a box and a border, so this does not look like something to grab; events are drawn over it.
static void draw_compose_timing_readouts(const ComposePaintContext& paint, const ComposeTimingLaneLayout& layout) {
    constexpr float height = 16.0f;
    const auto head_y = compose_head_y(paint);
    if (!head_y) return;
    // On the side that has played, clear of the events still to come.
    const bool fits_below = *head_y + height <= paint.viewport.y + paint.viewport.h;
    const bool fits_above = *head_y - height >= paint.viewport.y;
    const auto y = (paint.view->downscroll ? fits_below : !fits_above) ? *head_y : *head_y - height;
    const auto* font = paint.context->style.font;
    for (const auto& readout : paint.view->timing_readouts) {
        const auto index = static_cast<std::size_t>(readout.lane);
        const auto lane = layout.lanes[index];
        // An event on the line shows the value itself, and would cover half of this.
        if (lane.w <= 4.0f || has_event_on_line(paint, readout.lane, *head_y)) continue;
        const auto length = static_cast<int>(readout.text.size());
        const auto text_width = font->width(font->userdata, font->height, readout.text.c_str(), length);
        // Dims the graphs and spans behind the digits.
        auto plate = wormedit::ui::theme::compose_timing_color(index).lane;
        plate.a = 150;
        field_rect(paint, nk_rect(lane.x + 1.0f, y, std::min(text_width + 4.0f, lane.w - 2.0f), height), 0.0f, plate);
        auto tint = layout.colors[index];
        tint.a = 200;
        field_text(paint, nk_rect(lane.x + 3.0f, y + (height - font->height) * 0.5f, lane.w - 4.0f, font->height),
                   readout.text.c_str(), length, font, plate, tint);
    }
}

}  // namespace
namespace compose_canvas_internal {
void draw_compose_timing_layer(const ComposePaintContext& paint,
                                      const ComposeTimingLaneLayout& layout) {
    const auto span_target = compose_span_feedback_target(paint);
    draw_compose_kiai_spans(paint, span_target);
    draw_compose_speed_spans(paint, span_target);
    draw_compose_recipe_areas(paint, span_target);
    draw_compose_sv_graph(paint);
    draw_compose_speed_graph(paint);
    draw_compose_proposed_grid(paint);
    draw_compose_beat_fit_overlay(paint);
    draw_compose_measure_resize_affordance(paint);
    draw_compose_measure_resize_overlay(paint);
    draw_compose_offset_fit_overlay(paint);
    {
        const compose_still_scope_t still(paint);
        draw_compose_timing_readouts(still.paint(), layout);
        draw_compose_timing_preview_legend(still.paint());
        draw_compose_unbound_lane_keys_hint(still.paint());
    }
    const bool active_marker=state.timing_marker.timing_marker_drag_active || state.timing_marker.timing_missing_initial_selected ||
        compose_hovered_timing_marker(paint)!=nullptr ||
        std::ranges::any_of(std::span(paint.view->timing_markers),
                           [](const auto& marker) { return marker.selected; });
    const auto holes=compose_timing_coverage_holes(paint);
    draw_compose_cached_pass(paint,6,true,active_marker || !holes,
        [&](const ComposePaintContext& cached) { draw_compose_timing_markers(cached,layout); },
        holes ? std::span<const SDL_FRect>(*holes) : std::span<const SDL_FRect>{});
    draw_compose_timing_preview_markers(paint, layout);
    draw_compose_timing_stage_marker(paint, layout);
    draw_compose_beat_sections(paint);
    std::optional<wormedit::ui::bookmark_label_box_t> previous_bookmark_label;
    draw_compose_beat_bookmarks(paint, previous_bookmark_label);
    draw_compose_audio_sections(paint);
    draw_compose_preview_span(paint, previous_bookmark_label);
    draw_compose_audio_bookmarks(paint, previous_bookmark_label);
}

}  // namespace compose_canvas_internal
