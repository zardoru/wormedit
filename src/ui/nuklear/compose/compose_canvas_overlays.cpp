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
#include "ui/nuklear/compose/compose_scroll_scope.h"
#include "ui/frontend/compose_semantic_layers_view.h"
#include "ui/frontend/compose_bga_event_view.h"

using wormedit::ui::theme::ComposeColor;
using wormedit::ui::theme::compose;
using wormedit::ui::compose_bgm_head_bounds;

using namespace compose_canvas_internal;

namespace {
static nk_color compose_dead_span_color(wormedit::timing_lane_kind_t kind, std::uint8_t alpha) {
    switch (kind) {
    case wormedit::timing_lane_kind_t::stop: return nk_rgba(226, 110, 84, alpha);  // stop
    case wormedit::timing_lane_kind_t::delay: return nk_rgba(232, 184, 82, alpha);  // delay
    default: return nk_rgba(168, 128, 232, alpha); // warp
    }
}

// Diagonal hatch clipped to the rectangle: a row of 45 degree strokes whose ends are cut at the
// rectangle edges, so time that cannot hold a note reads as struck out.
static void draw_compose_dead_span_hatch(const ComposePaintContext& paint, struct nk_rect rect,
                                         nk_color color) {
    constexpr float spacing = 12.0f;
    const auto reach = rect.h;
    for (float offset = -reach; offset < rect.w; offset += spacing) {
        const auto x0 = std::max(rect.x, rect.x + offset);
        const auto x1 = std::min(rect.x + rect.w, rect.x + offset + reach);
        if (x1 <= x0) continue;
        const auto y0 = rect.y + rect.h - (x0 - (rect.x + offset));
        const auto y1 = rect.y + rect.h - (x1 - (rect.x + offset));
        field_line(paint, x0, y0, x1, y1, 1.0f, color, 10);
    }
}

static void draw_compose_hatched_span(const ComposePaintContext& paint, struct nk_rect rect,
                                      nk_color color, std::string_view label) {
    field_rect(paint, rect, 0.0f, nk_rgba(14, 16, 22, 150), 10);
    color.a = 70;
    draw_compose_dead_span_hatch(paint, rect, color);
    color.a = 200;
    field_line(paint, rect.x, rect.y, rect.x + rect.w, rect.y, 1.0f, color, 10);
    field_line(paint, rect.x, rect.y + rect.h, rect.x + rect.w, rect.y + rect.h, 1.0f, color, 10);
    if (rect.h >= 12.0f && rect.w >= 60.0f) {
        const auto text = nk_rect(rect.x + rect.w - 120.0f, rect.y, 116.0f, std::min(rect.h, 16.0f));
        color.a = 255;
        field_text(paint, text, label.data(), static_cast<int>(label.size()), paint.context->style.font,
                   compose(ComposeColor::timing_title_bg), color, 10);
    }
}

}  // namespace
namespace compose_canvas_internal {
void draw_compose_dead_spans(const ComposePaintContext& paint) {
    for (const auto& span : paint.view->dead_spans) {
        const auto rect = compose_screen_rect(&span.bounds, paint.view, paint.viewport);
        if (rect.w <= 0.0f || rect.h <= 0.0f) continue;
        draw_compose_hatched_span(paint, rect, compose_dead_span_color(span.kind, 255), span.label);
    }
}

}  // namespace compose_canvas_internal

namespace {
static void draw_compose_export_cut_handle(const ComposePaintContext& paint,
    const wormedit::ui::compose_export_cut_handle_t& handle) {
    const auto rect = compose_screen_rect(&handle.bounds, paint.view, paint.viewport);
    const auto hovered = wormedit::ui::nuklear::tooltip::hovered(paint.context, rect);
    const auto active = state.audio_span_drag.candidate_active &&
        state.audio_span_drag.export_cut_id == handle.cut && state.audio_span_drag.edge == handle.edge;
    const auto color = hovered || active ? compose(ComposeColor::timing_hover)
                                        : compose(ComposeColor::export_cut);
    field_rect(paint, rect, 2.0f, nk_rgb(24, 27, 36), 10);
    field_stroke_rect(paint, rect, 2.0f, hovered || active ? 2.0f : 1.0f, color, 10);
    for (const auto offset : {-2.0f, 2.0f})
        field_line(paint, rect.x + 4, rect.y + rect.h / 2 + offset,
            rect.x + 12, rect.y + rect.h / 2 + offset, 1.0f, color, 10);
    const auto begin = handle.edge == wormedit::span_handle_t::begin;
    const auto label = begin ? "Cut start" : "Cut end";
    field_text(paint, nk_rect(rect.x + 17, rect.y + 1, std::max(0.0f, rect.w - 19), rect.h - 2),
        label, static_cast<int>(std::strlen(label)), paint.context->style.font, {}, color, 10);
    if (hovered && !active)
        wormedit::ui::nuklear::tooltip::text(paint.context,
            begin ? "Drag to resize the export cut start on the active grid."
                  : "Drag to resize the export cut end on the active grid.");
}

}  // namespace
namespace compose_canvas_internal {
void draw_compose_export_cuts(const ComposePaintContext& paint) {
    if (!wormedit::ui::compose_export_cuts_visible(compose_mode_of(*paint.view))) return;
    const auto color = compose(ComposeColor::export_cut);
    for (const auto& cut : paint.view->export_cuts) {
        if (!cut.span.span_projection_visible) continue;
        const auto top = compose_projected_y(paint, cut.span.projected_span_top_y_pixels);
        const auto bottom = compose_projected_y(paint, cut.span.projected_span_bottom_y_pixels);
        const auto rect = nk_rect(paint.viewport.x, top, paint.viewport.w, std::max(1.0f, bottom - top));
        draw_compose_hatched_span(paint, rect, color, cut.label.empty() ? std::string_view{"EXPORT CUT"}
                                                                   : std::string_view{cut.label});
    }
    for (const auto& cut : paint.view->export_cuts)
        for (const auto edge : {wormedit::span_handle_t::begin, wormedit::span_handle_t::end})
            if (const auto handle = wormedit::ui::compose_export_cut_handle_t::from(*paint.view, cut, edge))
                draw_compose_export_cut_handle(paint, *handle);
    if (state.audio_span_drag.export_cut_id.value) draw_compose_audio_span_drag_ghost(paint);
}

void draw_compose_foreground_markers(const ComposePaintContext& paint) {
    draw_compose_timing_preview_rects(paint);
    draw_compose_playhead(paint);
    draw_compose_cursor(paint);
}

}  // namespace compose_canvas_internal

namespace {
static auto compose_bgm_event_fill(const wormedit::ui::compose_bgm_event_view_t& event) -> nk_color {
    auto fill = event.has_sound ? wormedit::ui::theme::compose_bgm_color().note : wormedit::ui::theme::compose_bgm_color().hold_body;
    if (worm_ui_nuklear_compose_state().input_queue.color_view ==
        worm_ui_nuklear_compose_color_view_t::layer) {
        fill = event.semantic_color_visible
            ? nk_rgba(event.semantic_red, event.semantic_green,
                      event.semantic_blue, event.semantic_alpha)
            : wormedit::ui::theme::compose(
                  wormedit::ui::theme::ComposeColor::semantic_layer_none);
    }
    if (event.proposal_ghost) fill = event.move_conflict ? nk_rgb(230, 70, 65) : nk_rgb(238, 176, 65);
    return fill;
}

static void draw_compose_bgm_event(const ComposePaintContext& paint,
                                  const wormedit::ui::compose_bgm_event_view_t& event,
                                  ComposeHoveredBgm& hovered) {
    auto head = event.bounds;
    if (event.has_tail) {
        head.top = event.head_top_pixels;
        head.bottom = event.head_bottom_pixels;
    }
    const auto rect = compose_screen_rect(&head, paint.view, paint.viewport);
    const auto fill = compose_bgm_event_fill(event);
    if (event.has_tail) {
        auto body = compose_screen_rect(&event.bounds, paint.view, paint.viewport);
        const auto inset = body.w * 0.325f;
        body.x += inset;
        body.w -= inset * 2.0f;
        field_rect(paint, body, 0.0f, fill, 3);
        if (event.selected) field_stroke_rect(paint, body, 0.0f, 1.0f, compose(ComposeColor::bgm_selected), 3);
    }
    if (rect.w <= 0.0f || rect.h <= 0.0f) return;
    field_rect(paint, rect, 1.5f, fill, 3);
    field_stroke_rect(paint, rect, 1.5f, event.selected ? 2.0f : 1.0f,
                   event.selected ? compose(ComposeColor::bgm_selected) : compose(ComposeColor::bgm_border), 3);
    if (event.bmson_slice) {
        const auto color = event.bmson_restart ? nk_rgb(255, 188, 94) : nk_rgb(119, 231, 226);
        field_line(paint, rect.x + 3.0f, rect.y + 2.0f, rect.x + 3.0f,
                       rect.y + rect.h - 2.0f, 2.0f, color, 3);
    }
    if (!event.sound_label.empty() && rect.w >= 18.0f && rect.h >= 13.0f) {
        const auto text_rect = nk_rect(rect.x + (event.bmson_slice ? 6.0f : 3.0f), rect.y + 2.0f,
                                       std::max(1.0f, rect.w - (event.bmson_slice ? 8.0f : 5.0f)),
                                       std::min(15.0f, rect.h - 3.0f));
        field_text(paint, text_rect, event.sound_label.data(),
                     static_cast<int>(event.sound_label.size()), paint.context->style.font, fill,
                     wormedit::ui::theme::compose_bgm_color().label.value_or(compose(ComposeColor::bgm_label)), 3);
    }
    if (!event.proposal_ghost && !event.sound_detail.empty() && nk_input_is_mouse_hovering_rect(&paint.context->input, rect)) {
        hovered = {event.sound_detail, event.bmson_restart, event.bmson_slice};
    }
}

}  // namespace
namespace compose_canvas_internal {
void draw_compose_bgm_events(const ComposePaintContext& paint,
                                   ComposeHoveredBgm& hovered) {
    for (size_t index = 0; index < paint.view->bgm_events.size(); ++index) {
        draw_compose_bgm_event(paint, paint.view->bgm_events[index], hovered);
    }
}

}  // namespace compose_canvas_internal

namespace {
static void draw_compose_bmson_marker_drafts(const ComposePaintContext& paint) {
    for (size_t index = 0; index < paint.view->bmson_marker_drafts.size(); ++index) {
        const auto& marker = paint.view->bmson_marker_drafts[index];
        const auto rect = compose_screen_rect(&marker.bounds, paint.view, paint.viewport);
        if (rect.w <= 0.0f || rect.h <= 0.0f) {
            continue;
        }
        field_rect(paint, rect, 1.5f,
                     marker.playable ? nk_rgba(85, 184, 245, 106) : nk_rgba(240, 171, 71, 94), 3);
        field_stroke_rect(paint, rect, 1.5f, 2.0f,
                       marker.restart ? nk_rgb(255, 188, 94) : nk_rgb(119, 231, 226), 3);
    }
}

static void draw_compose_bmson_move_preview(const ComposePaintContext& paint) {
    if (!paint.view->bmson_marker_move_preview) {
        return;
    }
    const auto& marker = *paint.view->bmson_marker_move_preview;
    const auto rect = compose_screen_rect(&marker.bounds, paint.view, paint.viewport);
    if (rect.w <= 0.0f || rect.h <= 0.0f) {
        return;
    }
    field_rect(paint, rect, 1.5f,
                 marker.valid ? nk_rgba(240, 171, 71, 112) : nk_rgba(239, 82, 96, 112), 3);
    field_stroke_rect(paint, rect, 1.5f, 2.0f,
                   marker.valid ? nk_rgb(255, 224, 156) : nk_rgb(255, 132, 144), 3);
}

// A BGM drag over the playfield: the note it becomes keeps its row and takes the hovered lane.
static void draw_compose_bgm_drop_preview(const ComposePaintContext& paint) {
    const auto& input = state.bmson_input;
    if (!input.bmson_marker_move_active || input.bmson_marker_drop_lane == 0) return;
    const auto events = std::span(paint.view->bgm_events);
    const auto event = std::ranges::find(events, input.bmson_marker_move_event_id,
                                         [](const auto& candidate) { return candidate.event_id.value; });
    const auto lanes = std::span(paint.view->lanes);
    const auto lane = std::ranges::find(lanes, input.bmson_marker_drop_lane,
                                        [](const auto& candidate) { return candidate.lane_id.value; });
    if (event == events.end() || lane == lanes.end()) return;
    auto bounds = compose_bgm_head_bounds(*event);
    bounds.left = lane->bounds.left;
    bounds.right = lane->bounds.right;
    const auto rect = compose_screen_rect(&bounds, paint.view, paint.viewport);
    if (rect.w <= 0.0f || rect.h <= 0.0f) return;
    field_rect(paint, rect, 1.5f, nk_rgba(240, 171, 71, 112), 3);
    field_stroke_rect(paint, rect, 1.5f, 2.0f, nk_rgb(255, 224, 156), 3);
}

// The events a click with Draw would add, the first one as strong as a start.
static void draw_bgm_draw_ghost(const ComposePaintContext& paint) {
    if (!paint.view->bgm_draw_ghost) return;
    const auto& ghost = *paint.view->bgm_draw_ghost;
    for (std::size_t index = 0; index < ghost.pieces.size(); ++index) {
        const auto rect = compose_screen_rect(&ghost.pieces[index], paint.view, paint.viewport);
        if (rect.w <= 0.0f || rect.h <= 0.0f) continue;
        const bool is_start = index == 0 && !ghost.continues;
        field_rect(paint, rect, 1.5f, is_start ? nk_rgba(240, 171, 71, 130) : nk_rgba(119, 231, 226, 80), 3);
        field_stroke_rect(paint, rect, 1.5f, 1.0f, is_start ? nk_rgb(255, 224, 156) : nk_rgb(119, 231, 226), 3);
    }
}

static void draw_compose_stem_filename(const ComposePaintContext& paint,
    std::string_view filename, struct nk_rect rect) {
    const auto* font = paint.context->style.font;
    auto label = std::string{filename};
    const auto title = nk_rect(rect.x + 2, paint.viewport.y + 2,
                               std::max(1.0f, rect.w - 4), 14);
    if (font->width(font->userdata, font->height, label.c_str(), static_cast<int>(label.size())) > title.w) {
        const auto keep = fit_label_prefix(font, label.c_str(), static_cast<int>(label.size()), title.w);
        label = keep < 0 ? "\xE2\x80\xA6" : label.substr(0, static_cast<std::size_t>(keep)) + "\xE2\x80\xA6";
    }
    field_text(paint, title, label.c_str(), static_cast<int>(label.size()), font,
               nk_rgba(31, 25, 38, 215), nk_rgb(211, 175, 226), 3);
}

static auto hovered_compose_stem_header(const ComposePaintContext& paint,
    const wormedit::ui::compose_bgm_lane_view_t& lane, struct nk_rect rect) -> std::string_view {
    if (!lane.stem || lane.filename.empty() || wormedit::ui::nuklear::frontend::is_compose_input_occluded(*paint.view) || rect.w <= 0) return {};
    if (wormedit::ui::nuklear::tooltip::hovered(paint.context,
            compose_bgm_mix_button_rect(lane, *paint.view, paint.viewport, false)) ||
        wormedit::ui::nuklear::tooltip::hovered(paint.context,
            compose_bgm_mix_button_rect(lane, *paint.view, paint.viewport, true))) return {};
    const auto header = nk_rect(rect.x, paint.viewport.y, rect.w, 18);
    return wormedit::ui::nuklear::tooltip::hovered(paint.context, header) ? lane.filename : std::string_view{};
}

}  // namespace
auto compose_bgm_mix_button_rect(const wormedit::ui::compose_bgm_lane_view_t& lane,
    const wormedit::ui::compose_view_t& view, struct nk_rect viewport, bool solo) -> struct nk_rect {
    const auto lane_rect = compose_screen_rect(&lane.bounds, &view, viewport);
    if (lane_rect.w < 24.0f || lane_rect.h <= 0.0f) return nk_rect(0, 0, 0, 0);
    const auto width = std::clamp((lane_rect.w - 11.0f) / 2.0f, 10.0f, 16.0f);
    const auto left = lane_rect.x + lane_rect.w - 1.0f - width;
    return nk_rect(solo ? left : left - width - 1.0f, viewport.y + 2.0f, width, 14.0f);
}

namespace {
static auto bgm_mix_tooltip(bool solo, bool active) -> const char* {
    if (solo) return active ? "Remove BGM lane from solo mix" : "Solo BGM lane (additive)";
    return active ? "Unmute BGM lane" : "Mute BGM lane";
}

static void show_bgm_mix_tooltip(nk_context* context, const wormedit::ui::compose_bgm_lane_view_t& lane,
                                  bool solo, bool active) {
    auto text = std::string{bgm_mix_tooltip(solo, active)};
    if (!lane.filename.empty()) text += "\n" + std::string{lane.filename};
    wormedit::ui::nuklear::tooltip::text(context, text.c_str());
}

static void draw_compose_bgm_mix_controls(const ComposePaintContext& paint,
                                         const wormedit::ui::compose_bgm_lane_view_t& lane) {
    for (const auto solo : {false, true}) {
        const auto rect = compose_bgm_mix_button_rect(lane, *paint.view, paint.viewport, solo);
        if (rect.w <= 0) continue;
        const auto active = solo ? lane.solo : lane.muted;
        const auto fill = wormedit::ui::chrome::mix_toggle_fill(
            solo ? wormedit::ui::chrome::MixToggleKind::solo : wormedit::ui::chrome::MixToggleKind::mute, active);
        const auto text = !paint.view->bgm_mix_available ? nk_rgb(90, 94, 105)
            : lane.mix_silent && !active ? wormedit::ui::theme::ui(wormedit::ui::theme::UiColor::text_muted)
            : active ? nk_rgb(255, 255, 255) : wormedit::ui::theme::ui(wormedit::ui::theme::UiColor::text);
        field_rect(paint, rect, 2, fill, 5);
        field_text(paint, rect, solo ? "S" : "M", 1, paint.context->style.font, fill, text, 5);
        if (wormedit::ui::nuklear::tooltip::hovered(paint.context, rect))
            show_bgm_mix_tooltip(paint.context, lane, solo, active);
    }
}

static auto bgm_mix_controls_visible(const ComposePaintContext& paint,
    const wormedit::ui::compose_bgm_lane_view_t& lane, struct nk_rect rect) -> bool {
    if (!lane.stem || lane.filename.empty() || rect.w >= 64 || lane.muted || lane.solo)
        return true;
    return nk_input_is_mouse_hovering_rect(&paint.context->input,
        nk_rect(rect.x, paint.viewport.y, rect.w, 18));
}

static auto bgm_header_label_rect(const ComposePaintContext& paint,
    const wormedit::ui::compose_bgm_lane_view_t& lane, struct nk_rect rect, bool controls) -> struct nk_rect {
    if (!controls) return rect;
    const auto button = compose_bgm_mix_button_rect(lane, *paint.view, paint.viewport, false);
    if (button.w > 0) rect.w = std::max(0.0f, button.x - rect.x - 1.0f);
    return rect;
}

static auto draw_compose_bgm_lane_labels(const ComposePaintContext& paint) -> std::string_view {
    std::string_view hovered_filename{};
    for (size_t index = 0; index < paint.view->bgm_lanes.size(); ++index) {
        const auto& lane = paint.view->bgm_lanes[index];
        const auto rect = compose_screen_rect(&lane.bounds, paint.view, paint.viewport);
        if (const auto name = hovered_compose_stem_header(paint, lane, rect); !name.empty()) hovered_filename = name;
        if (rect.w < 18.0f || rect.h <= 0.0f) {
            continue;
        }
        const auto controls = bgm_mix_controls_visible(paint, lane, rect);
        if (controls) draw_compose_bgm_mix_controls(paint, lane);
        const auto label_rect = bgm_header_label_rect(paint, lane, rect, controls);
        if (label_rect.w < 8.0f) continue;
        if (lane.stem && !lane.filename.empty()) {
            draw_compose_stem_filename(paint, lane.filename, label_rect);
            continue;
        }
        char label[20]{};
        const auto length = snprintf(label, sizeof(label), "%zu", lane.source_order + 1);
        if (length > 0) {
            const auto title = nk_rect(label_rect.x + 2.0f, paint.viewport.y + 2.0f,
                                       std::max(1.0f, label_rect.w - 4.0f), 14.0f);
            field_text(paint, title, label, static_cast<int>(strlen(label)),
                         paint.context->style.font, nk_rgba(31, 25, 38, 215),
                         nk_rgb(211, 175, 226), 3);
        }
    }
    return hovered_filename;
}

static void draw_compose_bga_stack(const ComposePaintContext& paint,
                                   const wormedit::ui::compose_bga_event_view_t& event) {
    const auto rect = compose_screen_rect(&event.bounds, paint.view, paint.viewport);
    if (rect.w <= 0.0f || rect.h <= 0.0f) return;
    field_rect(paint, rect, 1.0f, nk_rgb(95, 74, 132), 4);
    field_stroke_rect(paint, rect, 1.0f, 2.0f, nk_rgb(228, 206, 255), 4);
    char label[32];
    std::snprintf(label, sizeof(label), "%zu events", event.overlap_count);
    field_text(paint, rect, label, static_cast<int>(std::strlen(label)),
               paint.context->style.font, nk_rgb(95, 74, 132), nk_rgb(255, 255, 255), 4);
    if (wormedit::ui::nuklear::tooltip::hovered(paint.context, rect))
        wormedit::ui::nuklear::tooltip::text(paint.context,
            "Choose a BGA event at this measure");
}

static void draw_compose_bga_move_ghost(const ComposePaintContext& paint,
                                        const wormedit::ui::compose_bga_event_view_t& event,
                                        const struct nk_rect& original) {
    if (!paint.view->bga_move_preview_valid ||
        paint.view->bga_move_preview_event_id.value != event.event_id.value) return;
    const auto y = compose_projected_y(paint, paint.view->bga_move_preview_y_pixels);
    const auto ghost = nk_rect(original.x, y, original.w, original.h);
    field_rect(paint, ghost, 1.0f, nk_rgba(145, 206, 255, 135), 4);
    field_stroke_rect(paint, ghost, 1.0f, 2.0f, nk_rgb(195, 234, 255), 4);
}

static bool is_first_bga_stack_event(const wormedit::ui::compose_view_t& view, size_t index) {
    const auto row = view.bga_events[index].canvas_row;
    const auto lane = wormedit::editor_bga_lane_index(
        static_cast<wormedit::visual_event_kind_t>(view.bga_events[index].kind));
    return !std::ranges::any_of(std::span(view.bga_events).first(index),
        [row, lane](const auto& previous) {
            return previous.canvas_row == row && wormedit::editor_bga_lane_index(
                static_cast<wormedit::visual_event_kind_t>(previous.kind)) == lane;
        });
}

static void draw_compose_bga_event(const ComposePaintContext& paint, size_t index) {
    const auto& event = paint.view->bga_events[index];
    if (event.overlap_count > WORM_UI_COMPOSE_BGA_OVERLAP_STACK_THRESHOLD) {
        if (is_first_bga_stack_event(*paint.view, index)) draw_compose_bga_stack(paint, event);
        return;
    }
    const auto rect = compose_screen_rect(&event.bounds, paint.view, paint.viewport);
    if (rect.w <= 0.0f || rect.h <= 0.0f) return;
    const bool video = event.kind == wormedit::visual_event_kind_t::video;
    const auto fill = event.missing ? nk_rgb(123, 58, 65)
            : video ? nk_rgb(74, 126, 151) : nk_rgb(104, 133, 78);
    field_rect(paint, rect, 1.0f, fill, 4);
    field_stroke_rect(paint, rect, 1.0f, event.selected ? 2.0f : 1.0f,
                          event.selected ? nk_rgb(255, 240, 173) : nk_rgb(34, 39, 32), 4);
    const char* label = !event.bmp_id.empty() ? event.bmp_id.data() : event.name.data();
    if (label && rect.w >= 18.0f && rect.h >= 13.0f) {
        const auto text_rect = nk_rect(rect.x + 1.0f, rect.y + 1.0f,
                                           std::max(1.0f, rect.w - 2.0f),
                                           std::min(14.0f, rect.h - 2.0f));
        field_text(paint, text_rect, label, static_cast<int>(strlen(label)),
                       paint.context->style.font, fill, nk_rgb(255, 255, 245), 4);
    }
    if (wormedit::ui::nuklear::tooltip::hovered(paint.context, rect))
        wormedit::ui::nuklear::tooltip::text(paint.context,
            event.missing ? "Missing BGA resource" : event.name.data());
}

static void draw_compose_bga_events(const ComposePaintContext& paint) {
    for (size_t index = 0; index < paint.view->bga_events.size(); ++index)
        draw_compose_bga_event(paint, index);
}

static void draw_compose_bga_move_preview(const ComposePaintContext& paint) {
    if (!state.bga_interaction.bga_event_move_active) return;
    const auto events = std::span(paint.view->bga_events);
    const auto event = std::ranges::find(events, wormedit::object_id_t{state.bga_interaction.bga_event_move_object_id}, &wormedit::ui::compose_bga_event_view_t::event_id);
    if (event == events.end()) return;
    auto rect = compose_screen_rect(&event->bounds, paint.view, paint.viewport);
    const auto target = paint.view->bga_lane_at(
        state.bga_interaction.bga_event_move_current_x_pixels, state.bga_interaction.bga_event_move_current_y_pixels);
    for (const auto& entry : paint.view->bga_lanes.entries()) {
        if (entry.kind != target) continue;
        const auto lane = compose_screen_rect(&entry.bounds, paint.view, paint.viewport);
        rect.x = lane.x;
        rect.w = lane.w;
        break;
    }
    draw_compose_bga_move_ghost(paint, *event, rect);
}

static void draw_compose_bga_lane(const ComposePaintContext& paint,
                                 const wormedit::ui::compose_rect_t& rect,
                                 wormedit::visual_event_kind_t kind) {
    const auto bounds = compose_screen_rect(&rect, paint.view, paint.viewport);
    if (bounds.w <= 0.0f || bounds.h <= 0.0f) return;
    field_rect(paint, bounds, 0.0f, nk_rgba(25, 30, 39, 225), 1);
    field_stroke_rect(paint, bounds, 0.0f, 1.0f, nk_rgb(76, 86, 101), 1);
    const auto title = nk_rect(bounds.x + 1.0f, paint.viewport.y + 2.0f,
                               std::max(1.0f, bounds.w - 2.0f), 14.0f);
    const auto label = paint.view->bga_lane_label(kind);
    field_text(paint, title, label.data(), static_cast<int>(label.size()), paint.context->style.font,
               nk_rgba(25, 30, 39, 225), nk_rgb(192, 204, 221), 3);
}

static void draw_compose_bga_lanes(const ComposePaintContext& paint) {
    const auto lanes = paint.view->bga_lanes.entries();
    if (lanes.empty())
        draw_compose_bga_lane(paint, paint.view->bga_lane_bounds, wormedit::visual_event_kind_t::background);
    for (const auto& lane : lanes)
        draw_compose_bga_lane(paint, lane.bounds, lane.kind);
}

static void draw_compose_bga(const ComposePaintContext& paint) {
    if (!paint.view->bga_lane_visible) return;
    {
        const compose_still_scope_t still(paint);
        draw_compose_bga_lanes(still.paint());
    }
    const bool selected = std::ranges::any_of(
        std::span(paint.view->bga_events),
        [](const auto& event) { return event.selected; });
    draw_compose_cached_pass(paint, 10, true, selected,
        [&](const ComposePaintContext& cached) { draw_compose_bga_events(cached); });
    draw_compose_bga_move_preview(paint);
}

// Highlights the right edge of the stem lane that the pointer would resize.
static void draw_compose_stem_resize_edge(const ComposePaintContext& paint) {
    const auto hovered = worm_ui_nuklear_compose_state().stem_lanes.stem_lane_resize_hover_lane;
    if (!hovered) return;
    for (const auto& lane : std::span(paint.view->bgm_lanes)) {
        if (lane.source_lane_id.value != hovered || !lane.stem ||
            lane.resize_edge_pixels > lane.bounds.right + 1e-6) continue;
        const auto rect = compose_screen_rect(&lane.bounds, paint.view, paint.viewport);
        const auto scale = wormedit::ui::screen_per_view_pixel_x(paint.viewport, paint.view->viewport_width_pixels);
        const auto x = paint.viewport.x + static_cast<float>(lane.resize_edge_pixels) * scale;
        field_line(paint, x, rect.y, x, rect.y + rect.h, 2.0f,
                   wormedit::ui::theme::ui(wormedit::ui::theme::UiColor::accent), 4);
    }
}

// Highlights the right edge of the timing region while its resize handle is hovered or dragged.
static void draw_compose_timing_resize_edge(const ComposePaintContext& paint) {
    if (!worm_ui_nuklear_compose_state().timing_region.hovered ||
        paint.view->timing_lane_visibility_mask == 0) return;
    const auto scale = wormedit::ui::screen_per_view_pixel_x(paint.viewport, paint.view->viewport_width_pixels);
    const auto x = paint.viewport.x + static_cast<float>(wormedit::ui::compose_timing_right(*paint.view)) * scale;
    field_line(paint, x, paint.viewport.y, x, paint.viewport.y + paint.viewport.h, 2.0f,
               wormedit::ui::theme::ui(wormedit::ui::theme::UiColor::accent), 4);
}

}  // namespace
namespace compose_canvas_internal {
ComposeHoveredBgm draw_compose_audio_markers(const ComposePaintContext& paint,
                                                   bool draw_events) {
    ComposeHoveredBgm hovered{};
    const bool selected=std::ranges::any_of(
        std::span(paint.view->bgm_events),
        [](const auto& event) { return event.selected || event.proposal_ghost; });
    if (draw_events)
        draw_compose_cached_pass(paint,8,true,selected,[&](const ComposePaintContext& cached) { draw_compose_bgm_events(cached,hovered); });
    // Hover details are independent of the retained visual pass.
    for (size_t index=0; index<paint.view->bgm_events.size(); ++index) {
        const auto& event=paint.view->bgm_events[index];
        const auto head = compose_bgm_head_bounds(event);
        if (!event.proposal_ghost && !event.sound_detail.empty() && nk_input_is_mouse_hovering_rect(&paint.context->input,
            compose_screen_rect(&head,paint.view,paint.viewport)))
            hovered={event.sound_detail,event.bmson_restart,event.bmson_slice};
    }
    draw_compose_bmson_marker_drafts(paint);
    draw_compose_bmson_move_preview(paint);
    draw_compose_bgm_drop_preview(paint);
    draw_bgm_draw_ghost(paint);
    draw_compose_stem_resize_edge(paint);
    draw_compose_timing_resize_edge(paint);
    const auto filename = [&] {
        const compose_still_scope_t still(paint);
        return draw_compose_bgm_lane_labels(still.paint());
    }();
    if (!filename.empty()) {
        hovered = {};
        wormedit::ui::nuklear::tooltip::text(paint.context, filename);
    }
    draw_compose_bga(paint);
    return hovered;
}

void draw_compose_area_band(const ComposePaintContext& paint) {
    const auto& view = *paint.view;
    if (!view.area_range_available || view.area_rows_per_measure == 0) return;
    const auto rect = compose_area_band_rect(view, paint.viewport);
    field_rect(paint, rect, 0, nk_rgba(75,149,215,static_cast<nk_byte>(std::min(255U,paint.view->area_band_alpha))), 5);
    for (const auto y : {rect.y, rect.y + rect.h}) {
        const auto edge = nk_rect(rect.x, y - 4, rect.w, 8);
        const auto hover = nk_input_is_mouse_hovering_rect(&paint.context->input, edge);
        field_line(paint, rect.x, y, rect.x + rect.w, y, hover ? 3.0f : 1.0f,
                   hover ? nk_rgb(164, 218, 255) : nk_rgba(92, 176, 242, 180), 5);
    }
}

}  // namespace compose_canvas_internal

namespace {
static void draw_compose_selection_preview(const ComposePaintContext& paint,
                                           const wormedit::ui::compose_rect_t& bounds,
                                           wormedit::editor_area_selection_mode_t mode) {
    const auto rect = compose_screen_rect(&bounds, paint.view, paint.viewport);
    if (rect.w <= 0.0f || rect.h <= 0.0f) {
        return;
    }
    const auto fill = mode == wormedit::editor_area_selection_mode_t::add ? compose(ComposeColor::selection_add)
                     : mode == wormedit::editor_area_selection_mode_t::toggle ? compose(ComposeColor::selection_toggle)
                                                               : compose(ComposeColor::selection_box);
    const auto border = mode == wormedit::editor_area_selection_mode_t::add ? compose(ComposeColor::selection_add_border)
                        : mode == wormedit::editor_area_selection_mode_t::toggle ? compose(ComposeColor::selection_toggle_border)
                                                                  : compose(ComposeColor::selection_box_border);
    field_rect(paint, rect, 0.0f, fill, 5);
    field_stroke_rect(paint, rect, 0.0f, 1.2f, border, 5);
}

static void draw_compose_space_range_preview(const ComposePaintContext& paint) {
    const auto& view = *paint.view;
    if (!view.space_range_preview_visible) {
        return;
    }
    draw_compose_selection_preview(paint, view.space_range_preview_bounds,
                                   view.space_range_preview_mode);
    const auto anchor_bright = (SDL_GetTicks() / 350U) % 2U == 0U;
    const auto anchor_color = anchor_bright ? nk_rgb(255, 224, 122) : nk_rgb(185, 142, 72);
    const auto draw_row = [&](double y_pixels, struct nk_color color) {
        const auto y = compose_projected_y(paint, y_pixels);
        field_line(paint, paint.viewport.x, y, paint.viewport.x + paint.viewport.w, y,
                       2.4f, color, 5);
    };
    draw_row(view.space_range_anchor_y_pixels, anchor_color);
    if (std::abs(view.space_range_anchor_y_pixels - view.space_range_tail_y_pixels) >= 0.01) {
        draw_row(view.space_range_tail_y_pixels,
                 anchor_bright ? nk_rgb(97, 201, 255) : nk_rgb(63, 125, 176));
    }
}

static void draw_compose_autoscroll_preview(const ComposePaintContext& paint) {
    const auto& view = *paint.view;
    if (!view.viewport_autoscroll_active ||
        !std::isfinite(view.viewport_autoscroll_anchor_x_pixels) ||
        !std::isfinite(view.viewport_autoscroll_anchor_y_pixels)) {
        return;
    }
    const auto anchor_x = paint.viewport.x + static_cast<float>(
        std::clamp(view.viewport_autoscroll_anchor_x_pixels, 0.0, view.viewport_width_pixels) *
        paint.viewport.w / view.viewport_width_pixels);
    const auto anchor_y = paint.viewport.y + static_cast<float>(
        std::clamp(view.viewport_autoscroll_anchor_y_pixels, 0.0, view.viewport_height_pixels) *
        paint.viewport.h / view.viewport_height_pixels);
    field_line(paint, anchor_x - 9.0f, anchor_y, anchor_x + 9.0f, anchor_y, 2.0f,
                   nk_rgb(255, 211, 103), 5);
    field_line(paint, anchor_x, anchor_y - 9.0f, anchor_x, anchor_y + 9.0f, 2.0f,
                   nk_rgb(255, 211, 103), 5);
    const auto indicator = nk_rect(paint.viewport.x + 8.0f, paint.viewport.y + paint.viewport.h - 26.0f,
                                   std::min(250.0f, std::max(150.0f, paint.viewport.w - 16.0f)),
                                   18.0f);
    field_rect(paint, indicator, 3.0f, nk_rgba(12, 16, 24, 235), 5);
    constexpr const char* text = "Auto-scroll latched - middle-click to cancel";
    field_text(paint, indicator, text, static_cast<int>(strlen(text)),
                 paint.context->style.font, nk_rgb(12, 16, 24), nk_rgb(255, 231, 157), 5);
}

static auto compose_pointer_tooltip_bounds(const ComposePaintContext& paint,
                                           float text_width, float height) -> struct nk_rect {
    const auto max_width = std::max(1.0f, paint.viewport.w - 16.0f);
    const auto width = std::clamp(text_width + 16.0f,
                                  std::min(120.0f, max_width), max_width);
    const auto mouse = paint.context->input.mouse.pos;
    const auto left = paint.viewport.x + 8.0f;
    const auto top = paint.viewport.y + 8.0f;
    const auto x = std::clamp(mouse.x + 12.0f, left,
                              std::max(left, paint.viewport.x + paint.viewport.w - width - 8.0f));
    const auto preferred_y = mouse.y - height - 8.0f < top
                                 ? mouse.y + 18.0f : mouse.y - height - 8.0f;
    const auto y = std::clamp(preferred_y, top,
                              std::max(top, paint.viewport.y + paint.viewport.h - height - 8.0f));
    return nk_rect(x, y, width, height);
}

static auto compose_hover_display_lane_number(const wormedit::ui::compose_view_t& view) -> uint32_t {
    for (size_t index = 0; index < view.note_endpoints.size(); ++index) {
        const auto& note = view.note_endpoints[index];
        if (note.note_id.value == view.hover_note_id.value && note.display_lane_number != 0) {
            return note.display_lane_number;
        }
    }
    for (size_t index = 0; index < view.hold_bodies.size(); ++index) {
        const auto& hold = view.hold_bodies[index];
        if (hold.note_id.value == view.hover_note_id.value && hold.display_lane_number != 0) {
            return hold.display_lane_number;
        }
    }
    return 0;
}

static auto compose_note_tooltip_title(const wormedit::ui::compose_view_t& view) -> std::string {
    std::string title = view.hover_tooltip.c_str();
    const auto display_lane_number = compose_hover_display_lane_number(view);
    const auto lane = title.find("lane ");
    if (display_lane_number != 0 && lane != std::string::npos) {
        const auto begin = lane + 5;
        const auto end = title.find_first_not_of("0123456789", begin);
        title.replace(begin, end == std::string::npos ? title.size() - begin : end - begin,
                      std::to_string(display_lane_number));
    }
    return title;
}

static auto compose_note_tooltip_lines(const wormedit::ui::compose_view_t& view) -> std::vector<std::string> {
    std::vector<std::string> lines{compose_note_tooltip_title(view)};
    for (size_t index = 0; index < view.note_endpoints.size(); ++index) {
        const auto& note = view.note_endpoints[index];
        if (note.note_id.value != view.hover_note_id.value) continue;
        if (!note.sound_detail.empty()) {
            auto resource_text = std::string{note.sound_detail};
            if (!note.sound_label.empty() && resource_text != note.sound_label)
                resource_text += std::string{"  (ID "} + std::string{note.sound_label} + ")";
            lines.push_back(std::move(resource_text));
        }
        if (note.hitsound) {
            const auto details = note.hitsound->details();
            lines.insert(lines.end(), details.begin(), details.end());
        }
        break;
    }
    return lines;
}

static void draw_compose_note_tooltip(const ComposePaintContext& paint) {
    const auto& view = *paint.view;
    if (!view.hover_note_visible || !view.hover_tooltip.c_str() || view.hover_tooltip.c_str()[0] == '\0') return;
    const auto lines = compose_note_tooltip_lines(view);
    const auto* font = paint.context->style.font;
    float text_width{};
    for (const auto& line : lines)
        text_width = std::max(text_width, font->width(font->userdata, font->height,
            line.c_str(), static_cast<int>(line.size())));
    const auto bounds = compose_pointer_tooltip_bounds(
        paint, text_width, static_cast<float>(lines.size())*26-2);
    field_rect(paint, bounds, 3.0f, nk_rgba(12, 16, 24, 235), 5);
    field_stroke_rect(paint, bounds, 3.0f, 1.0f, compose(ComposeColor::hold_hover), 5);
    for (std::size_t index = 0; index < lines.size(); ++index) {
        const auto& line = lines[index];
        field_text(paint, nk_rect(bounds.x + 8, bounds.y+26*static_cast<float>(index), bounds.w-16, 24),
            line.c_str(), static_cast<int>(line.size()), font, nk_rgb(12, 16, 24),
            index == 0 ? nk_rgb(255, 244, 192) : nk_rgb(245, 227, 255), 5);
    }
}

static void draw_compose_timing_tooltip(const ComposePaintContext& paint) {
    const auto* marker = compose_hovered_timing_marker(paint);
    if (!marker || marker->detail.empty()) return;
    const auto* font = paint.context->style.font;
    const auto length = static_cast<int>(marker->detail.size());
    const auto text_width = font->width(font->userdata, font->height, marker->detail.data(), length);
    const auto width = std::max(1.0f, std::min(paint.viewport.w - 16.0f,
                                              text_width + 16.0f));
    const auto mouse = paint.context->input.mouse.pos;
    const auto x = std::clamp(mouse.x + 10.0f, paint.viewport.x + 8.0f,
                              std::max(paint.viewport.x + 8.0f,
                                       paint.viewport.x + paint.viewport.w - width - 8.0f));
    const auto y = std::clamp(mouse.y - 32.0f, paint.viewport.y + 8.0f,
                              std::max(paint.viewport.y + 8.0f,
                                       paint.viewport.y + paint.viewport.h - 28.0f));
    const auto bounds = nk_rect(x, y, width, 24.0f);
    field_rect(paint, bounds, 3.0f, nk_rgba(12, 16, 24, 245), 5);
    field_stroke_rect(paint, bounds, 3.0f, 1.0f, compose(ComposeColor::timing_hover), 5);
    field_text(paint, bounds, marker->detail.data(), length, font,
                 nk_rgb(12, 16, 24), nk_rgb(255, 244, 192), 5);
}

static void draw_compose_bgm_tooltip(const ComposePaintContext& paint,
                                     const ComposeHoveredBgm& hovered) {
    if (hovered.detail.empty()) return;
    const auto* font = paint.context->style.font;
    const auto length = static_cast<int>(hovered.detail.size());
    const auto detail_width = font->width(font->userdata, font->height,
                                          hovered.detail.data(), length);
    const auto mode_width = hovered.slice ? 76.0f : 0.0f;
    const auto bounds = compose_pointer_tooltip_bounds(
        paint, detail_width + mode_width, 24.0f);
    field_rect(paint, bounds, 3.0f, nk_rgba(12, 16, 24, 235), 5);
    field_stroke_rect(paint, bounds, 3.0f, 1.0f, nk_rgb(232, 190, 247), 5);
    auto name_bounds = nk_rect(bounds.x + 8.0f, bounds.y, bounds.w - 16.0f, bounds.h);
    if (hovered.slice) {
        const auto* mode = hovered.restart ? "Restart" : "Continue";
        field_text(paint, nk_rect(name_bounds.x, bounds.y, mode_width, bounds.h), mode,
                     static_cast<int>(strlen(mode)), font, nk_rgb(12, 16, 24),
                     hovered.restart ? nk_rgb(255, 205, 138) : nk_rgb(155, 243, 237), 5);
        name_bounds.x += mode_width;
        name_bounds.w = std::max(1.0f, name_bounds.w - mode_width);
    }
    field_text(paint, name_bounds, hovered.detail.data(), length, font,
                 nk_rgb(12, 16, 24), nk_rgb(245, 227, 255), 5);
}

static bool draw_compose_paste_arrow(const ComposePaintContext& paint,
                                     const wormedit::ui::compose_paste_ghost_view_t& ghost,
                                     struct nk_rect tile, nk_color color) {
    if (ghost.kind != wormedit::ui::compose_paste_ghost_kind_t::note_endpoint || !wormedit::ui::is_arrow_glyph(ghost.glyph) || tile.w < 10.0f) return false;
    const auto authored = wormedit::ui::arrow_polygon(
        ghost.glyph, tile.x, tile.y + (tile.h - tile.w) * .5f, tile.w);
    std::array<SDL_FPoint, 7> points{};
    for (std::size_t index = 0; index < authored.size(); ++index)
        points[index] = {std::trunc(authored[index].x), std::trunc(authored[index].y)};
    auto& field = wormedit::ui::nuklear::compose_field(paint.context);
    field.polygon(5, points, field_color(color), 1);
    color.a = 255;
    field.stroke_polygon(5, points, 2.0f, field_color(color), 1);
    return true;
}

// A pasted timing object fills its lane slot; a warp keeps its full span, other objects use the
// usual marker height.
static auto compose_timing_ghost_rect(const ComposePaintContext& paint,
                                      const wormedit::ui::compose_paste_ghost_view_t& ghost) -> struct nk_rect {
    wormedit::ui::compose_timing_marker_view_t marker{};
    marker.lane = ghost.timing_lane;
    marker.marker_y_pixels = (ghost.bounds.top + ghost.bounds.bottom) * 0.5;
    marker.marker_left_fraction = 0.0;
    marker.marker_right_fraction = 1.0;
    auto bounds = compose_timing_marker_document_rect(*paint.view, marker);
    if (ghost.bounds.bottom - ghost.bounds.top > bounds.bottom - bounds.top) {
        bounds.top = ghost.bounds.top;
        bounds.bottom = ghost.bounds.bottom;
    }
    return compose_screen_rect(&bounds, paint.view, paint.viewport);
}

static void draw_compose_ghosts(const ComposePaintContext& paint,
    std::span<const wormedit::ui::compose_paste_ghost_view_t> ghosts, struct nk_color color) {
    const auto& view = *paint.view;
    for (const auto& ghost : ghosts) {
        const auto rect = ghost.kind == wormedit::ui::compose_paste_ghost_kind_t::timing_object
            ? compose_timing_ghost_rect(paint, ghost) : compose_screen_rect(&ghost.bounds, &view, paint.viewport);
        if (draw_compose_paste_arrow(paint, ghost, rect, color)) continue;
        field_rect(paint, rect, 0.0f, color, 5);
        field_stroke_rect(paint, rect, 0.0f, 2.0f, color, 5);
    }
}

static void draw_compose_paste_ghosts(const ComposePaintContext& paint) {
    const auto& view = *paint.view;
    draw_compose_ghosts(paint, view.paste_ghosts,
        view.paste_valid ? nk_rgba(240, 171, 71, 130) : nk_rgba(242, 70, 83, 155));
    draw_compose_ghosts(paint, view.generator_ghosts, nk_rgba(100, 210, 170, 150));
}

}  // namespace
namespace compose_canvas_internal {
void draw_compose_editor_overlays(const ComposePaintContext& paint,
                                         const ComposeHoveredBgm& hovered) {
    const auto& view = *paint.view;
    draw_compose_paste_ghosts(paint);
    draw_compose_space_range_preview(paint);
    if (view.area_selection_preview_visible) {
        draw_compose_selection_preview(paint, view.area_selection_preview_bounds,
                                       view.area_selection_preview_mode);
    }
    draw_compose_autoscroll_preview(paint);
    draw_compose_note_tooltip(paint);
    draw_compose_bgm_tooltip(paint, hovered);
    draw_compose_timing_tooltip(paint);
}

}  // namespace compose_canvas_internal

namespace {
static auto compose_move_status_hint(const wormedit::ui::compose_view_t* view) -> const char* {
    static std::string message;
    if (!view) return nullptr;
    if (view->move_conflict_count) message = view->selected_bgm_event_count
        ? "Selected objects cannot move here"
        : std::to_string(view->move_conflict_count) + " notes would overlap";
    else if (view->move_to_bgm_count) message = std::to_string(view->move_to_bgm_count) + " notes will move to BGM";
    else return nullptr;
    return message.c_str();
}

static auto compose_idle_bgm_move_hint(const wormedit::ui::compose_view_t& view) -> const char* {
    if (view.bms_measure_labels) return "drag BMS BGM to move";
    if (view.bmson_tools_available) return "drag BMSON BGM to move";
    return "drag BGM to move";
}

static auto compose_range_status_hint(const wormedit::ui::compose_view_t& view) -> const char* {
    if (!state.range_selection.space_range_latched) return nullptr;
    return view.inline_playback_active
        ? "Range follows playback · Esc: stop, then cancel · Ctrl+Space: select"
        : "Range latched · Esc/outside lanes: cancel · Ctrl+Space: select · Space: play";
}

}  // namespace
auto compose_editor_status_hint(const wormedit::ui::compose_view_t* view, const wormedit::ui::timing_view_t* timing_view)
    -> const char* {
    if (const auto* conflict = compose_move_status_hint(view))
        return conflict;
    if (view && view->paste_active)
        return view->paste_valid ? "Paste preview · click or Enter commits · Esc cancels"
                                : (view->paste_diagnostic.data() ? view->paste_diagnostic.data() : "Paste collision");
    if (const auto* range = compose_range_status_hint(*view))
        return range;
    if (state.timing_drag.timing_stage_drag_active)
        return "Move timing event · release to keep staged position · Apply to commit";
    if (state.waveform_drag.beat_fit_drag_active)
        return "Fit beat to waveform · Ctrl snaps BPM · Ctrl+Alt snaps onsets · release to commit "
               "· Esc cancels";
    if (state.waveform_drag.offset_fit_drag_active)
        return "Shift offset to waveform · release to commit · Esc cancels";
    if (state.waveform_drag.waveform_beat_zero_drag_active)
        return "Move beat zero on waveform overview · release to commit · Esc cancels";
    if (state.bmson_input.bmson_marker_move_active)
        return "Move BGM event · drop on a playfield lane to make it a note · hold Ctrl to keep its row · Esc cancels";
    if (state.resource_picker.resource_pointer_mode == worm_ui_nuklear_compose_resource_pointer_mode_t::place)
        return "Resource placement armed · click a chart lane · Esc disarms";
    if (state.resource_picker.resource_pointer_mode == worm_ui_nuklear_compose_resource_pointer_mode_t::replace)
        return "Resource replacement armed · click an existing object · Esc disarms";
    if (state.bmson_input.bmson_razor_mode != worm_ui_nuklear_bmson_razor_mode_t::off)
        return "BMSON razor armed · click/drag in selected BGM lane · Esc disarms";
    if (timing_view->stage_active && bool(timing_view->stage_existing_object_id))
        return "Drag outlined timing marker to resnap · edit/apply in side inspector";
    if (view->semantic_layers->paint_mode_active)
        return "";
    if (view->semantic_layers->solo_active)
        return "Layer solo active · only selected-layer notes shown";
    if (view->note_paint_mode_active)
        return "Draw: click or use lane keys · Alt-drag holds · double-click a sound to arm · Space plays";
    if (view->waveform_overview_rows.size() != 0 && !view->waveform_timing_locked)
        return "Drag beat squares in rail to fit BPM · Shift+drag to shift offset · drag beat zero in song overview";
    static std::string message;
    message = "Draw: Alt+2 · ↑/↓ move · drag selects/moves · Space plays · ";
    message += compose_idle_bgm_move_hint(*view);
    return message.c_str();
}

namespace compose_canvas_internal {
auto compose_notes_require_direct(const wormedit::ui::compose_view_t& view) -> bool {
    if (view.selected_note_count || view.note_paint_mode_active || view.semantic_layers->paint_mode_active)
        return true;
    // A published reusable source cannot contain transient note proposals;
    // the core window policy rejects those previews before source publication.
    if (view.static_scene) return false;
    return std::ranges::any_of(std::span(view.note_endpoints),
        [](const auto& note) { return note.selected || note.proposal_ghost || note.proposal_origin; }) ||
        std::ranges::any_of(std::span(view.hold_bodies),
        [](const auto& hold) { return hold.selected || hold.proposal_ghost || hold.proposal_origin; });
}

}  // namespace compose_canvas_internal

namespace {
static void bind_compose_field_layout(const wormedit::ui::compose_view_t& view) {
    if (!wormedit::ui::theme::field_uses_positions()) return;
    const auto& lanes = view.lanes;
    const auto count = view.lanes.size();
    std::vector<wormedit::ui::theme::field_lane_t> field_lanes;
    field_lanes.reserve(count);
    for (const auto& lane : std::span(lanes))
        field_lanes.push_back({lane.display_order, static_cast<std::uint8_t>(lane.stage),
            static_cast<std::uint8_t>(lane.key_color), static_cast<std::uint8_t>(lane.role), lane.lane_id.value});
    wormedit::ui::theme::bind_field_layout(field_lanes);
}

}  // namespace
namespace compose_canvas_internal {
void begin_compose_scene_field(nk_context* context, const wormedit::ui::compose_view_t& view,
                                      struct nk_rect viewport) {
    bind_compose_field_layout(view);
    auto& field=wormedit::ui::nuklear::begin_compose_field(context,
        {viewport.x,viewport.y,viewport.w,viewport.h});
    if (!field.can_retain_tiles()) return;
    refresh_static_work(context,view);
    field.account_tile_source(canvas_accounted_source_bytes(context,view));
}

}  // namespace compose_canvas_internal
