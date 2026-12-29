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

using wormedit::ui::theme::ComposeColor;
using wormedit::ui::theme::compose;
using wormedit::ui::compose_bgm_head_bounds;

using namespace compose_canvas_internal;

namespace {
static void draw_compose_grid_tick(const ComposePaintContext& paint,
                                   const wormedit::ui::compose_grid_line_view_t& line, float y) {
    const auto& view = *paint.view;
    auto& field = paint_field(paint.context);
    if ((view.has_waveform_geometry || !view.waveform_rows.empty()) && !view.waveform_timing_locked && worm_ui_nuklear_beat_fit_line(line)) {
        const auto color = line.chart_row == view.beat_fit_chart_row && view.beat_fit_drag_active
                               ? wormedit::ui::field::color_t{255, 207, 104}
                               : wormedit::ui::field::color_t{165, 177, 195};
        field.rect(1, {paint.rail.x + paint.rail.w - 13.0f, y - 3.0f, 7.0f, 6.0f}, color);
    }
    if (line.measure_number == 0 || y + 15.0f > paint.viewport.y + paint.viewport.h) {
        return;
    }
    char label[20]{};
    const auto length = view.bms_measure_labels
                            ? snprintf(label, sizeof(label), "#%03u", line.measure_number - 1)
                            : snprintf(label, sizeof(label), "M%u", line.measure_number);
    if (length <= 0) {
        return;
    }
    const auto label_bounds = nk_rect(paint.rail.x + 3.0f, y + 2.0f,
                                      std::max(1.0f, paint.rail.w - 6.0f), 14.0f);
    if (view.selected_bms_measure_number_plus_one == line.measure_number) {
        field.rect(1, {label_bounds.x, label_bounds.y, label_bounds.w, label_bounds.h},
                   {67, 93, 135});
    }
    // Retain the serialized text origin used by the pinned canvas adapter.
    field.text(1, {std::trunc(label_bounds.x), std::trunc(label_bounds.y)}, label,
               {174, 185, 203},
               wormedit::ui::nuklear::compose_field_font(paint.context->style.font));
}

static void draw_compose_grid_line(const ComposePaintContext& paint,
                                   const wormedit::ui::compose_grid_line_view_t& line) {
    const auto& view = *paint.view;
    auto& field = paint_field(paint.context);
    if (!std::isfinite(line.y_pixels) || line.y_pixels < 0.0 ||
        line.y_pixels > view.viewport_height_pixels)
        return;
    const auto y = paint.viewport.y + wormedit::ui::view_length_to_screen(line.y_pixels, paint.viewport.h, view.viewport_height_pixels);
    const auto style = wormedit::ui::theme::compose_grid_line_style(line.kind, line.emphasis, line.snap_class);
    const auto color = style.color;
    field.hline(1, paint.viewport.x, paint.viewport.x + paint.viewport.w, y, style.thickness,
                {color.r, color.g, color.b, color.a});
    draw_compose_grid_tick(paint, line, y);
}

}  // namespace
namespace compose_canvas_internal {
void draw_compose_grid_lines(const ComposePaintContext& paint) {
    for (size_t index = 0; index < paint.view->grid_lines.size(); ++index) {
        draw_compose_grid_line(paint, paint.view->grid_lines[index]);
    }
}

void draw_compose_lane_layout_segments(const ComposePaintContext& paint) {
    for (size_t index = 0; index < paint.view->lane_layout_segments.size(); ++index) {
        const auto& segment = paint.view->lane_layout_segments[index];
        const auto y = paint.viewport.y + wormedit::ui::view_length_to_screen(segment.y_pixels, paint.viewport.h, paint.view->viewport_height_pixels);
        if (std::isfinite(y) && y >= paint.viewport.y && y <= paint.viewport.y + paint.viewport.h)
            paint_field(paint.context).rect(
                1, {paint.rail.x + paint.rail.w - 7.0f, y - 3.0f, 5.0f, 6.0f}, {126, 190, 255});
    }
}

float compose_projected_y(const ComposePaintContext& paint, double y_pixels) {
    return paint.viewport.y + wormedit::ui::view_length_to_screen(y_pixels, paint.viewport.h, paint.view->viewport_height_pixels);
}

// Bar-line handles in the measure lane. Drawn every frame (not in the cached grid pass) because
// they follow the selection; the grid line itself stays the one bar-line projection.
void draw_compose_measure_lane(const ComposePaintContext& paint) {
    const auto& view = *paint.view;
    if (!view.measure_lane.visible) return;
    auto& field = paint_field(paint.context);
    for (size_t index = 0; index < view.grid_lines.size(); ++index) {
        const auto& line = view.grid_lines[index];
        const auto bounds = wormedit::ui::compose_bar_line_bounds(view, line);
        if (!bounds) continue;
        const auto y = compose_projected_y(paint, line.y_pixels);
        if (y < paint.viewport.y || y > paint.viewport.y + paint.viewport.h) continue;
        const bool selected = view.measure_lane.is_selected(line.measure_id);
        const auto height = selected ? 5.0f : 3.0f;
        const auto color = selected ? wormedit::ui::field::color_t{255, 207, 104}
                                    : wormedit::ui::field::color_t{120, 140, 170};
        field.rect(1, {paint.rail.x + 2.0f, y - height * 0.5f, paint.rail.w - 4.0f, height}, color);
    }
    if (state.bar_line_move.active) {
        const auto y = compose_projected_y(paint, state.bar_line_move.current_y);
        if (y >= paint.viewport.y && y <= paint.viewport.y + paint.viewport.h)
            field.rect(1, {paint.rail.x + 1.0f, y - 3.0f, paint.rail.w - 2.0f, 6.0f},
                       {255, 207, 104, 180});
    }
}

void draw_compose_beat_sections(const ComposePaintContext& paint) {
    for (size_t index = 0; index < paint.view->beat_sections.size(); ++index) {
        const auto& section = paint.view->beat_sections[index];
        if (section.proposed_span_projection_visible) {
            const auto top = compose_projected_y(paint, section.proposed_span_top_y_pixels);
            const auto bottom = compose_projected_y(paint, section.proposed_span_bottom_y_pixels);
            field_rect(paint,
                         nk_rect(paint.viewport.x, top, paint.viewport.w,
                                 std::max(1.0f, bottom - top)),
                         0.0f, nk_rgba(255, 207, 104, 25), 4);
        }
        if (section.span_projection_visible) {
            const auto top = compose_projected_y(paint, section.projected_span_top_y_pixels);
            const auto bottom = compose_projected_y(paint, section.projected_span_bottom_y_pixels);
            field_rect(paint,
                         nk_rect(paint.viewport.x, top, paint.viewport.w,
                                 std::max(1.0f, bottom - top)),
                         0.0f, nk_rgba(87, 198, 177, 20), 4);
        }
        if (section.begin_projection_visible) {
            const auto y = compose_projected_y(paint, section.projected_begin_y_pixels);
            field_line(paint, paint.viewport.x, y, paint.viewport.x + paint.viewport.w,
                           y, 1.0f, nk_rgba(98, 206, 185, 160), 4);
        }
        if (section.end_projection_visible) {
            const auto y = compose_projected_y(paint, section.projected_end_y_pixels);
            field_line(paint, paint.viewport.x, y, paint.viewport.x + paint.viewport.w,
                           y, 1.0f, nk_rgba(98, 206, 185, 160), 4);
        }
        if (section.proposed_begin_projection_visible) {
            const auto y = compose_projected_y(paint, section.proposed_begin_y_pixels);
            field_line(paint, paint.viewport.x, y, paint.viewport.x + paint.viewport.w,
                           y, 1.4f, nk_rgba(255, 207, 104, 185), 4);
        }
        if (section.proposed_end_projection_visible) {
            const auto y = compose_projected_y(paint, section.proposed_end_y_pixels);
            field_line(paint, paint.viewport.x, y, paint.viewport.x + paint.viewport.w,
                           y, 1.4f, nk_rgba(255, 207, 104, 185), 4);
        }
    }
}

}  // namespace compose_canvas_internal

namespace {
// Draws a bookmark name above its line; `previous` keeps earlier labels from being covered.
static void draw_compose_bookmark_label(const ComposePaintContext& paint, const char* label,
                                        float line_y, nk_color color,
                                        std::optional<wormedit::ui::bookmark_label_box_t>& previous) {
    const auto* font = paint.context->style.font;
    if (!label || !label[0] || !font) return;
    const auto width_of = [font](std::string_view text) {
        return font->width(font->userdata, font->height, text.data(), static_cast<int>(text.size()));
    };
    const auto scale = wormedit::ui::screen_per_view_pixel_x(paint.viewport, paint.view->viewport_width_pixels);
    const auto left = paint.viewport.x +
        static_cast<float>(paint.view->playable_field_left_pixels) * scale;
    const auto width = static_cast<float>(paint.view->playable_field_right_pixels -
                                         paint.view->playable_field_left_pixels) * scale;
    const auto box = wormedit::ui::layout_bookmark_label(
        label, width_of, font->height, line_y,
        {left, paint.viewport.y, width, paint.viewport.h}, previous);
    if (!box) return;
    previous = box;
    field_text(paint, nk_rect(box->x, box->y, box->w, box->h), box->text.c_str(),
               static_cast<int>(box->text.size()), font, nk_rgba(0, 0, 0, 0), color, 4);
}

// The bookmark under the pointer, using the same full-width band that double-click rename
// uses. A note under the pointer wins, as it does for the click.
static auto compose_hovered_bookmark_id(const ComposePaintContext& paint) -> std::uint64_t {
    const auto& view = *paint.view;
    const auto& mouse = paint.context->input.mouse.pos;
    if (!view.visible || wormedit::ui::nuklear::frontend::is_compose_input_occluded(view) || view.viewport_width_pixels <= 0.0 ||
        view.viewport_height_pixels <= 0.0 || !nk_input_is_mouse_hovering_rect(
            &paint.context->input, paint.viewport)) return 0;
    const auto [x, y] = wormedit::ui::screen_point_to_view_pixels(paint.viewport, view.viewport_width_pixels,
        view.viewport_height_pixels, static_cast<double>(mouse.x), static_cast<double>(mouse.y));
    if (compose_point_hits_note(&view, x, y)) return 0;
    return compose_bookmark_at(view, x, y).value_or(0);
}

// A faint band over the hit area, so the double-click target is visible before clicking.
static void draw_compose_bookmark_hover(const ComposePaintContext& paint, float y,
                                        bool labelled, nk_color color) {
    const wormedit::ui::bookmark_rename_line_t line{.labelled = labelled};
    const auto [top, bottom] = line.hit_extent(wormedit::ui::compose_bookmark_label_zone_height);
    const auto scale = wormedit::ui::screen_per_view_pixel_y(paint.viewport, paint.view->viewport_height_pixels);
    const auto above = -static_cast<float>(top) * scale;
    const auto below = static_cast<float>(bottom) * scale;
    color.a = 36;
    field_rect(paint, nk_rect(paint.viewport.x, y - above, paint.viewport.w, above + below),
               0.0f, color, 4);
}

// While a bookmark is dragged, a dashed-looking ghost line follows the pointer; the bookmark
// itself moves to the snapped row on release.
static void draw_compose_bookmark_move_ghost(const ComposePaintContext& paint) {
    if (!state.bookmark_ui.bookmark_move_active || state.bookmark_ui.bookmark_move_chart_id != paint.view->chart_id.value) return;
    const auto scale = wormedit::ui::screen_per_view_pixel_y(paint.viewport, paint.view->viewport_height_pixels);
    const auto y = paint.viewport.y + static_cast<float>(state.bookmark_ui.bookmark_move_current_y_pixels) * scale;
    field_line(paint, paint.viewport.x, y, paint.viewport.x + paint.viewport.w, y, 1.6f,
               nk_rgb(255, 218, 139), 4);
}

}  // namespace
namespace compose_canvas_internal {
void draw_compose_beat_bookmarks(const ComposePaintContext& paint,
    std::optional<wormedit::ui::bookmark_label_box_t>& previous) {
    draw_compose_bookmark_move_ghost(paint);
    const auto hovered = state.bookmark_ui.bookmark_move_active ? state.bookmark_ui.bookmark_move_id
                                                    : compose_hovered_bookmark_id(paint);
    for (size_t index = 0; index < paint.view->beat_bookmarks.size(); ++index) {
        const auto& bookmark = paint.view->beat_bookmarks[index];
        if (bookmark.projection_visible) {
            const auto y = compose_projected_y(paint, bookmark.projected_y_pixels);
            const auto hover = bookmark.bookmark_id.value == hovered;
            if (hover) draw_compose_bookmark_hover(paint, y, bookmark.label.data() && bookmark.label.data()[0],
                                                   nk_rgb(111, 224, 201));
            field_line(paint, paint.viewport.x, y, paint.viewport.x + paint.viewport.w,
                           y, hover ? 2.2f : 1.3f, nk_rgb(111, 224, 201), 4);
            draw_compose_bookmark_label(paint, bookmark.label.data(), y, nk_rgb(111, 224, 201), previous);
        }
        if (bookmark.proposed_projection_visible) {
            const auto y = compose_projected_y(paint, bookmark.proposed_y_pixels);
            field_line(paint, paint.viewport.x, y, paint.viewport.x + paint.viewport.w,
                           y, 1.6f, nk_rgb(255, 218, 139), 4);
        }
    }
}

void draw_compose_audio_sections(const ComposePaintContext& paint) {
    for (size_t index = 0; index < paint.view->audio_sections.size(); ++index) {
        const auto& section = paint.view->audio_sections[index];
        if (section.span_projection_visible) {
            const auto top = compose_projected_y(paint, section.projected_span_top_y_pixels);
            const auto bottom = compose_projected_y(paint, section.projected_span_bottom_y_pixels);
            field_rect(paint,
                         nk_rect(paint.viewport.x, top, paint.viewport.w,
                                 std::max(1.0f, bottom - top)),
                         0.0f, nk_rgba(188, 111, 235, 24), 4);
        }
        if (section.begin_projection_visible) {
            const auto y = compose_projected_y(paint, section.projected_begin_y_pixels);
            field_line(paint, paint.viewport.x, y, paint.viewport.x + paint.viewport.w,
                           y, 1.1f, nk_rgb(205, 139, 242), 4);
        }
        if (section.end_projection_visible) {
            const auto y = compose_projected_y(paint, section.projected_end_y_pixels);
            field_line(paint, paint.viewport.x, y, paint.viewport.x + paint.viewport.w,
                           y, 1.1f, nk_rgb(205, 139, 242), 4);
        }
    }
}

// The song preview band. A point-only preview ends at the audition default, drawn fainter
// because no length is stored.
// While a preview edge or label is dragged, a ghost line follows the pointer; the preview moves to
// the snapped row on release.
void draw_compose_audio_span_drag_ghost(const ComposePaintContext& paint) {
    const auto& drag = state.audio_span_drag;
    if (!drag.active || drag.chart_id != paint.view->chart_id.value) return;
    const auto scale = wormedit::ui::screen_per_view_pixel_y(paint.viewport, paint.view->viewport_height_pixels);
    const auto y = paint.viewport.y + static_cast<float>(drag.current_y_pixels) * scale;
    const auto color = drag.export_cut_id.value
        ? wormedit::ui::theme::compose(wormedit::ui::theme::ComposeColor::export_cut) : nk_rgb(150, 240, 180);
    field_line(paint, paint.viewport.x, y, paint.viewport.x + paint.viewport.w, y, 1.6f, color, drag.export_cut_id.value ? 10 : 4);
}

void draw_compose_preview_span(const ComposePaintContext& paint,
    std::optional<wormedit::ui::bookmark_label_box_t>& previous) {
    const auto& span = paint.view->preview_span;
    if (!span.available) return;
    if (!state.audio_span_drag.export_cut_id.value) draw_compose_audio_span_drag_ghost(paint);
    const auto line = nk_rgb(110, 224, 150);
    const auto end_line = span.has_length ? line : nk_rgba(110, 224, 150, 110);
    if (span.span_projection_visible) {
        const auto top = compose_projected_y(paint, span.projected_span_top_y_pixels);
        const auto bottom = compose_projected_y(paint, span.projected_span_bottom_y_pixels);
        field_rect(paint, nk_rect(paint.viewport.x, top, paint.viewport.w, std::max(1.0f, bottom - top)),
                   0.0f, nk_rgba(96, 214, 140, span.has_length ? 26 : 14), 4);
    }
    if (span.begin_projection_visible) {
        const auto y = compose_projected_y(paint, span.projected_begin_y_pixels);
        field_line(paint, paint.viewport.x, y, paint.viewport.x + paint.viewport.w, y, 1.4f, line, 4);
        draw_compose_bookmark_label(paint, span.chart_override ? "Preview (this chart)" : "Preview",
                                    y, line, previous);
    }
    if (span.end_projection_visible) {
        const auto y = compose_projected_y(paint, span.projected_end_y_pixels);
        field_line(paint, paint.viewport.x, y, paint.viewport.x + paint.viewport.w, y,
                   span.has_length ? 1.4f : 1.0f, end_line, 4);
    }
}

void draw_compose_audio_bookmarks(const ComposePaintContext& paint,
    std::optional<wormedit::ui::bookmark_label_box_t>& previous) {
    const auto hovered = compose_hovered_bookmark_id(paint);
    for (size_t index = 0; index < paint.view->audio_bookmarks.size(); ++index) {
        const auto& bookmark = paint.view->audio_bookmarks[index];
        if (!bookmark.projection_visible) {
            continue;
        }
        const auto y = compose_projected_y(paint, bookmark.projected_y_pixels);
        const auto hover = bookmark.bookmark_id.value == hovered;
        if (hover) draw_compose_bookmark_hover(paint, y, bookmark.label.data() && bookmark.label.data()[0],
                                               nk_rgb(232, 166, 255));
        field_line(paint, paint.viewport.x, y, paint.viewport.x + paint.viewport.w, y,
                       hover ? 2.3f : 1.4f, nk_rgb(232, 166, 255), 4);
        draw_compose_bookmark_label(paint, bookmark.label.data(), y, nk_rgb(232, 166, 255), previous);
    }
}

}  // namespace compose_canvas_internal

namespace {
static void draw_compose_bands(const ComposePaintContext& paint) {
    for (size_t index = 0; index < paint.view->bands.size(); ++index) {
        const auto& band = paint.view->bands[index];
        field_rect(paint, compose_screen_rect(&band.bounds, paint.view, paint.viewport), 0,
                   band.split_stage ? compose(ComposeColor::band_split) : compose(ComposeColor::band));
        const auto top = compose_projected_y(paint, band.bounds.top);
        const auto bottom = compose_projected_y(paint, band.bounds.bottom);
        field_line(paint, paint.viewport.x, top, paint.viewport.x + paint.viewport.w,
                       top, 1.0f, compose(ComposeColor::band_top));
        field_line(paint, paint.viewport.x, bottom, paint.viewport.x + paint.viewport.w,
                       bottom, 1.0f, compose(ComposeColor::band_bottom));
    }
}

static void draw_compose_play_lanes(const ComposePaintContext& paint) {
    for (size_t index = 0; index < paint.view->lanes.size(); ++index) {
        const auto& lane = paint.view->lanes[index];
        const auto bounds = lane.background_bounds(paint.view->viewport_height_pixels);
        const auto rect = compose_screen_rect(&bounds, paint.view, paint.viewport);
        if (rect.w <= 0.0f || rect.h <= 0.0f) {
            continue;
        }
        const auto key = wormedit::ui::theme::compose_key_color(
            wormedit::resolved_lane_key_color(lane.key_color, lane.role), lane.lane_id);
        field_rect(paint, rect, 0.0f, (lane.display_order & 1U) ? key.lane_alternate : key.lane);
        field_line(paint, rect.x, rect.y, rect.x, rect.y + rect.h, 1.0f,
                       compose(ComposeColor::lane_line));

    }
}

static void draw_compose_play_lane_titles(const ComposePaintContext& paint) {
    for (size_t index=0; index<paint.view->lanes.size(); ++index) {
        const auto& lane=paint.view->lanes[index];
        const auto bounds = lane.background_bounds(paint.view->viewport_height_pixels);
        const auto rect=compose_screen_rect(&bounds,paint.view,paint.viewport);
        if (paint.view->lane_key_legend_visible && rect.w >= 28.0f &&
            rect.y <= paint.viewport.y && rect.h > 0.0f && paint.viewport.h >= 18.0f) {
            char label[16]{};
            const auto label_length = snprintf(label, sizeof(label), "%u", lane.display_order + 1U);
            if (label_length > 0) {
                const auto label_bounds = nk_rect(rect.x + 2.0f, paint.viewport.y + 2.0f,
                                                  std::min(28.0f, rect.w - 4.0f), 15.0f);
                field_text_outlined(paint, label_bounds, label, static_cast<int>(strlen(label)),
                                    paint.context->style.font, wormedit::ui::theme::compose_key_color(lane.key_color, lane.lane_id).lane_label);
            }
        }
    }
}

static void draw_compose_bgm_lanes(const ComposePaintContext& paint) {
    for (size_t index = 0; index < paint.view->bgm_lanes.size(); ++index) {
        const auto& lane = paint.view->bgm_lanes[index];
        const auto rect = compose_screen_rect(&lane.bounds, paint.view, paint.viewport);
        if (rect.w <= 0.0f || rect.h <= 0.0f) {
            continue;
        }
        const auto alternate = (lane.source_order & 1U) != 0;
        field_rect(paint, rect, 0.0f,
                     alternate ? wormedit::ui::theme::compose_bgm_color().lane_alternate : wormedit::ui::theme::compose_bgm_color().lane);
        field_line(paint, rect.x, rect.y, rect.x, rect.y + rect.h, 1.0f,
                       compose(ComposeColor::bgm_line));
    }
}

}  // namespace
namespace compose_canvas_internal {
void draw_compose_scene_background(const ComposePaintContext& paint,
                                          ComposeTimingLaneLayout& layout) {
    field_rect(paint, paint.rail, 0.0f,
                 wormedit::ui::theme::compose(wormedit::ui::theme::ComposeColor::rail));
    field_line(paint, paint.rail.x + paint.rail.w, paint.rail.y,
                   paint.rail.x + paint.rail.w, paint.rail.y + paint.rail.h, 1.0f,
                   compose(ComposeColor::band_top));
    compose_timing_lane_layout(paint,layout);
    draw_compose_cached_pass(paint,1,false,false,[&](const ComposePaintContext& cached) { draw_compose_timing_lanes(cached,layout); });
    draw_compose_timing_header_tooltip(paint, layout);
    // The original bodies keep their order. Titles stay live inside their
    // own lane margins, disjoint from the subsequent BGM background bodies.
    draw_compose_cached_pass(paint,2,true,false,[&](const ComposePaintContext& cached) {
        draw_compose_bands(cached); draw_compose_play_lanes(cached); draw_compose_bgm_lanes(cached);
    });
    draw_compose_play_lane_titles(paint);
}

void draw_compose_timing_preview_rects(const ComposePaintContext& paint) {
    for (size_t index = 0; index < paint.view->timing_preview_rects.size(); ++index) {
        const auto& preview = paint.view->timing_preview_rects[index];
        const auto rect = compose_screen_rect(&preview.bounds, paint.view, paint.viewport);
        if (rect.w <= 0.0f || rect.h <= 0.0f) {
            continue;
        }
        const auto color = preview.kind == wormedit::ui::compose_timing_preview_kind_t::bgm_event ? nk_rgba(220, 164, 244, 200)
                                             : nk_rgba(110, 222, 236, 195);
        const auto fill = preview.kind == wormedit::ui::compose_timing_preview_kind_t::bgm_event ? nk_rgba(220, 164, 244, 38)
                                            : nk_rgba(110, 222, 236, 34);
        field_rect(paint, rect, 0.0f, fill, 5);
        field_stroke_rect(paint, rect, 0.0f, 1.5f, color, 5);
    }
}

auto compose_head_y(const ComposePaintContext& paint) -> std::optional<float> {
    const auto& view = *paint.view;
    if (view.playhead_visible) return compose_projected_y(paint, view.playhead_y_pixels);
    if (!view.cursor) return std::nullopt;
    const auto cursor = compose_screen_rect(&view.cursor->bounds, paint.view, paint.viewport);
    if (cursor.w <= 0.0f || cursor.h <= 0.0f) return std::nullopt;
    return cursor.y + cursor.h * 0.5f;
}

void draw_compose_playhead(const ComposePaintContext& paint) {
    if (!paint.view->playhead_visible) {
        return;
    }
    const auto y = compose_projected_y(paint, paint.view->playhead_y_pixels);
    field_line(paint, paint.viewport.x, y, paint.viewport.x + paint.viewport.w, y, 2.0f,
                   nk_rgb(93, 231, 190), 5);
}

void draw_compose_cursor(const ComposePaintContext& paint) {
    if (!paint.view->cursor) {
        return;
    }
    const auto rect = compose_screen_rect(&paint.view->cursor->bounds, paint.view, paint.viewport);
    if (rect.w <= 0.0f || rect.h <= 0.0f) {
        return;
    }
    // During preview the edit position remains snapped for note placement, but
    // its full-width guide follows the continuous transport position.
    const auto head_y = *compose_head_y(paint);
    field_line(paint, paint.viewport.x, head_y, paint.viewport.x + paint.viewport.w,
                   head_y, 1.4f, nk_rgb(255, 223, 108), 5);
    field_rect(paint, rect, 0.0f, nk_rgb(248, 226, 115), 5);
    field_line(paint, rect.x, rect.y, rect.x + rect.w, rect.y, 1.0f,
                   nk_rgb(255, 243, 174), 5);
    field_line(paint, rect.x, rect.y + rect.h, rect.x + rect.w, rect.y + rect.h, 1.0f,
                   nk_rgb(255, 243, 174), 5);
}

}  // namespace compose_canvas_internal
