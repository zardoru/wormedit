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
static struct nk_color compose_selection_outline_color() {
    return wormedit::ui::theme::compose(wormedit::ui::theme::ComposeColor::selection_outline);
}

static auto compose_move_conflict_color(bool ghost = false) -> nk_color {
    auto color = compose(ComposeColor::conflict);
    color.a = ghost ? 153 : 255;
    return color;
}

static void draw_compose_hold_ghost(const ComposePaintContext& paint,
                                    const wormedit::ui::compose_hold_view_t& hold, const struct nk_rect& rect) {
    const auto fill =
        (hold.move_conflict != wormedit::note_move_conflict_t::none) ? compose_move_conflict_color(true) : nk_rgba(240, 171, 71, 74);
    const auto border = (hold.move_conflict != wormedit::note_move_conflict_t::none) ? fill : nk_rgb(255, 224, 156);
    field_rect(paint, rect, 0.0f, fill, 2);
    field_stroke_rect(paint, rect, 0.0f, 1.4f, border, 2);
}

}  // namespace
namespace compose_canvas_internal {
void draw_compose_hold_bodies(const ComposePaintContext& paint) {
    for (size_t index = 0; index < paint.view->hold_bodies.size(); ++index) {
        const auto& hold = paint.view->hold_bodies[index];
        const auto rect = compose_screen_rect(&hold.bounds, paint.view, paint.viewport);
        if (rect.w <= 0.0f || rect.h <= 0.0f) {
            continue;
        }
        if (hold.proposal_ghost) {
            draw_compose_hold_ghost(paint, hold, rect);
            continue;
        }
        const auto color = hold.read_only ? nk_rgb(80, 85, 100) : hold.proposal_origin
                               ? nk_rgb(51, 82, 100)
                               : compose_note_base_fill(
                                     worm_ui_nuklear_compose_state().input_queue.color_view, hold);
        field_rect(paint, rect, 0.0f, color, 2);
        if (hold.selected) {
            field_stroke_rect(paint, rect, 0.0f, 2.0f, compose_selection_outline_color(), 2);
        }
        if (paint.view->hover_note_visible && hold.note_id.value == paint.view->hover_note_id.value) {
            field_stroke_rect(paint, rect, 0.0f, 2.0f, compose(ComposeColor::hold_hover), 2);
        }
        if (hold.move_conflict_occupant)
            field_stroke_rect(paint, rect, 0.0f, 2.0f, compose_move_conflict_color(), 2);
    }
}

}  // namespace compose_canvas_internal

struct ComposeNoteStyle {
    struct nk_color fill;
    struct nk_color border;
    float border_width;
};

namespace {
// Selection keeps the active view fill and adds a green outline (iBMSC style), unless a
// ghost, hover, or paint preview already owns the border.
static bool compose_note_shows_selection_outline(const wormedit::ui::compose_view_t& view,
                                                 const wormedit::ui::compose_note_view_t& note) {
    const bool hovered = view.hover_note_visible && note.note_id.value == view.hover_note_id.value;
    const bool preview = note.proposal_ghost || note.paint_invalid_preview ||
                         note.paint_erase_preview || note.paint_preview;
    return note.selected && !hovered && !preview;
}

static auto compose_move_note_style(const wormedit::ui::compose_note_view_t& note, ComposeNoteStyle style)
    -> ComposeNoteStyle {
    if (note.proposal_ghost && (note.move_conflict != wormedit::note_move_conflict_t::none))
        return {compose_move_conflict_color(true), compose_move_conflict_color(true), 2.0f};
    if (note.move_conflict_occupant) {
        style.border = compose_move_conflict_color();
        style.border_width = 2.0f;
    }
    return style;
}

static ComposeNoteStyle compose_note_style(const wormedit::ui::compose_view_t& view,
                                           const wormedit::ui::compose_note_view_t& note) {
    auto fill = note.proposal_origin
                    ? nk_rgb(73, 101, 120)
                    : compose_note_base_fill(
                          worm_ui_nuklear_compose_state().input_queue.color_view, note);
    auto border = compose(ComposeColor::note_border);
    auto border_width = 1.0f;
    if (note.proposal_ghost) {
        fill = nk_rgba(240, 171, 71, 132);
        border = nk_rgb(255, 224, 156);
        border_width = 2.0f;
    } else if (view.hover_note_visible && note.note_id.value == view.hover_note_id.value) {
        fill = compose(ComposeColor::hover_fill);
        border = compose(ComposeColor::hover_border);
        border_width = 2.0f;
    } else if (note.paint_invalid_preview) {
        fill = nk_rgba(245, 178, 65, 210);
        border = nk_rgb(255, 229, 166);
        border_width = 2.0f;
    } else if (note.paint_erase_preview) {
        fill = compose(ComposeColor::erase_fill);
        border = compose(ComposeColor::erase_border);
        border_width = 2.0f;
    } else if (note.paint_preview) {
        fill = nk_rgba(81, 218, 145, 210);
        border = nk_rgb(185, 255, 216);
        border_width = 2.0f;
    } else if (note.kind == wormedit::note_kind_t::mine) {
        fill = nk_rgb(214, 91, 104);
    } else if (note.kind == wormedit::note_kind_t::lift) {
        fill = nk_rgb(236, 194, 112);
    } else if (note.tail) {
        fill = wormedit::ui::theme::compose_key_color(note.key_color, note.lane_id).long_note.value_or(compose(ComposeColor::tail));
    }
    if (compose_note_shows_selection_outline(view, note)) {
        border = compose_selection_outline_color();
        border_width = 2.0f;
    }
    if (note.read_only) {
        fill = nk_rgb(105, 110, 125);
        border = nk_rgb(155, 160, 175);
    }
    return compose_move_note_style(note, {fill, border, border_width});
}

static void draw_compose_arrow_outline(const ComposePaintContext& paint,
                                        const wormedit::ui::compose_note_view_t& note,
                                        const std::array<SDL_FPoint, 7>& points) {
    if (compose_arrow_layer_outline_visible(
            worm_ui_nuklear_compose_state().input_queue.color_view, *paint.view, note)) {
        paint_field(paint.context).stroke_polygon(
            2, points, 4.0f,
            {note.semantic_red, note.semantic_green, note.semantic_blue, note.semantic_alpha}, 1);
    }
    const auto style = compose_note_style(*paint.view, note);
    if (note.selected || note.proposal_ghost || note.paint_preview || note.paint_erase_preview ||
        note.paint_invalid_preview ||
        (paint.view->hover_note_visible && note.note_id.value == paint.view->hover_note_id.value) ||
        note.move_conflict_occupant) {
        auto border = note.selected && note.move_conflict == wormedit::note_move_conflict_t::none && !note.move_conflict_occupant
                          ? compose(ComposeColor::arrow_selection)
                          : style.border;
        if (note.proposal_ghost && note.move_conflict == wormedit::note_move_conflict_t::none)
            border.a = 170;
        paint_field(paint.context).stroke_polygon(2, points, 2.0f, field_color(border), 1);
    }
}

static bool draw_compose_note_glyph(const ComposePaintContext& paint,
                                    const wormedit::ui::compose_note_view_t& note, struct nk_rect tile) {
    if (!wormedit::ui::is_arrow_glyph(note.glyph) || tile.w < 10.0f) return false;
    // Artwork alone becomes square; retained scene bounds still govern hit testing.
    const auto authored = wormedit::ui::arrow_polygon(
        note.glyph, tile.x, tile.y + (tile.h - tile.w) * .5f, tile.w);
    std::array<SDL_FPoint, 7> points{};
    for (std::size_t index = 0; index < authored.size(); ++index)
        points[index] = {std::trunc(authored[index].x), std::trunc(authored[index].y)};
    // Preserve the existing snap-colored arrow artwork for transient previews.
    const auto transient = compose_note_is_transient(*paint.view, note);
    const auto color =
        note.proposal_ghost && (note.move_conflict != wormedit::note_move_conflict_t::none)
            ? compose_move_conflict_color(true)
            : compose_note_base_fill(transient ? worm_ui_nuklear_compose_color_view_t::snap
                                               : worm_ui_nuklear_compose_state().input_queue.color_view,
                                     note);
    auto& field = paint_field(paint.context);
    // Proposal ghosts stay translucent so they do not read as materialized notes.
    const auto alpha =
        static_cast<std::uint8_t>(note.proposal_ghost ? ((note.move_conflict != wormedit::note_move_conflict_t::none) ? 153 : 120) : 255);
    field.polygon(
        2, points,
        field_color(nk_rgba(color.r, color.g, color.b, note.proposal_ghost ? alpha : color.a)), 1);
    field.stroke_polygon(2, points, 1, field_color(nk_rgba(17, 24, 34, alpha)), 1);
    draw_compose_arrow_outline(paint, note, points);
    return true;
}

static auto note_label_is_light(struct nk_color fill) -> bool {
    return (fill.r * 299 + fill.g * 587 + fill.b * 114) / 1000 >= 150;
}

}  // namespace
namespace compose_canvas_internal {
// Longest UTF-8 prefix of text that, followed by an ellipsis, fits in max_width.
// Returns -1 when not even one character plus the ellipsis fits.
auto fit_label_prefix(const nk_user_font* font, const char* text, int length,
                             float max_width) -> int {
    const auto prefix = wormedit::ui::chrome::fit_text_prefix(
        std::string_view(text, static_cast<std::size_t>(length)),
        wormedit::ui::chrome::font_text_width_t{font}, max_width,
        wormedit::ui::chrome::text_ellipsis, 1);
    return prefix ? static_cast<int>(*prefix) : -1;
}

}  // namespace compose_canvas_internal

namespace {
// Marker for "this note has a sound" when no readable label fits the tile.
static void draw_compose_note_sound_dot(const ComposePaintContext& paint, struct nk_rect tile,
                                        struct nk_color fill) {
    const auto size = std::min(4.0f, std::min(tile.w, tile.h) - 2.0f);
    if (size < 2.0f) return;
    const auto light = note_label_is_light(fill);
    field_rect(paint, nk_rect(tile.x + (tile.w - size) * 0.5f, tile.y + (tile.h - size) * 0.5f,
                              size, size),
               size * 0.5f, light ? nk_rgb(16, 24, 36) : nk_rgb(248, 251, 255), 2);
}

void draw_compose_note_hitsound(const ComposePaintContext& paint, const wormedit::ui::compose_note_view_t& note,
                                struct nk_rect tile, struct nk_color fill) {
    using wormedit::ui::hitsound_icons::shape_t;
    if (note.tail || !note.hitsound) return;
    const auto& sample = *note.hitsound;
    std::array<shape_t, 5> icons{};
    std::size_t count{};
    icons[count++] = wormedit::ui::hitsound_icons::sample_set_shape(sample.resolved_normal_set);
    if (sample.additions != 0 && sample.resolved_addition_set != sample.resolved_normal_set)
        icons[count++] = wormedit::ui::hitsound_icons::sample_set_shape(sample.resolved_addition_set);
    if (sample.additions & 2) icons[count++] = shape_t::whistle;
    if (sample.additions & 4) icons[count++] = shape_t::cymbal;
    if (sample.additions & 8) icons[count++] = shape_t::clap;
    const auto side = std::min({14.0f, tile.h-2, (tile.w-4)/static_cast<float>(count)});
    if (side < 6) { draw_compose_note_sound_dot(paint, tile, fill); return; }
    const auto tint = note_label_is_light(fill) ? nk_rgb(16, 24, 36) : nk_rgb(248, 251, 255);
    auto x = tile.x + (tile.w-side*static_cast<float>(count))*.5f;
    for (std::size_t index = 0; index < count; ++index) {
        field_hitsound_stroke_t stroke{.paint = paint,
            .bounds = nk_rect(x, tile.y+(tile.h-side)*.5f, side, side), .tint = tint};
        wormedit::ui::hitsound_icons::draw(stroke, icons[index]);
        x += side;
    }
}

static void draw_compose_note_sound_label(const ComposePaintContext& paint,
                                          const wormedit::ui::compose_note_view_t& note,
                                          struct nk_rect tile, struct nk_color fill) {
    if (note.hitsound) {
        draw_compose_note_hitsound(paint, note, tile, fill);
        return;
    }
    if ((note.glyph != wormedit::lane_glyph_t::bar && note.glyph != wormedit::lane_glyph_t::square) || note.tail || note.sound_label.empty()) return;
    const auto* font = paint.context->style.font;
    if (tile.h < font->height) {
        draw_compose_note_sound_dot(paint, tile, fill);
        return;
    }
    auto text = std::string{note.sound_label};
    auto text_width = font->width(font->userdata, font->height, text.c_str(),
                                  static_cast<int>(text.size()));
    if (tile.w < text_width + 4.0f) {
        const auto keep = fit_label_prefix(font, text.c_str(), static_cast<int>(text.size()),
                                           tile.w - 4.0f);
        if (keep < 0) {
            draw_compose_note_sound_dot(paint, tile, fill);
            return;
        }
        text = text.substr(0, static_cast<std::size_t>(keep)) + "\xE2\x80\xA6";
        text_width = font->width(font->userdata, font->height, text.c_str(),
                                 static_cast<int>(text.size()));
    }
    const auto text_bounds = nk_rect(tile.x + (tile.w - text_width) * 0.5f,
                                     tile.y + (tile.h - font->height) * 0.5f,
                                     text_width, font->height);
    const auto light_fill = note_label_is_light(fill);
    field_text(paint, text_bounds, text.c_str(), static_cast<int>(text.size()), font,
                 light_fill ? nk_rgba(0, 0, 0, 0) : nk_rgba(13, 21, 31, 220),
                 (note.kind == wormedit::note_kind_t::hold || note.kind == wormedit::note_kind_t::roll
                     ? wormedit::ui::theme::compose_key_color(note.key_color, note.lane_id).long_label
                     : wormedit::ui::theme::compose_key_color(note.key_color, note.lane_id).label).value_or(
                     light_fill ? nk_rgb(16, 24, 36) : nk_rgb(248, 251, 255)), 2);
}

// Semantic layer color as a 3 px stripe inside the left edge; the Layer view already fills with it.
static void draw_compose_note_layer_stripe(const ComposePaintContext& paint,
                                           const wormedit::ui::compose_note_view_t& note, struct nk_rect tile) {
    if (!note.semantic_color_visible || tile.w < 6.0f ||
        worm_ui_nuklear_compose_state().input_queue.color_view == worm_ui_nuklear_compose_color_view_t::layer ||
        compose_note_is_transient(*paint.view, note)) return;
    field_rect(paint, nk_rect(tile.x + 1.0f, tile.y, 3.0f, tile.h), 0.0f,
               nk_rgba(note.semantic_red, note.semantic_green, note.semantic_blue,
                       note.semantic_alpha), 2);
}

// Selected tiles keep their fill and get a 2 px green ring just outside the tile.
static void draw_compose_note_border(const ComposePaintContext& paint,
                                     const wormedit::ui::compose_note_view_t& note,
                                     const ComposeNoteStyle& style, struct nk_rect tile) {
    if (compose_note_shows_selection_outline(*paint.view, note)) {
        field_stroke_rect(paint, tile, 0.0f, 1.0f, compose(ComposeColor::note_border), 2);
        field_stroke_rect(paint, nk_rect(tile.x - 1.0f, tile.y - 1.0f, tile.w + 2.0f, tile.h + 2.0f),
                          0.0f, 2.0f, compose_selection_outline_color(), 2);
        return;
    }
    auto border = style.border;
    if (note.proposal_ghost && note.move_conflict == wormedit::note_move_conflict_t::none) border.a = 170;
    field_stroke_rect(paint, tile, 0.0f, style.border_width, border, 2);
}

static void draw_compose_note(const ComposePaintContext& paint,
                              const wormedit::ui::compose_note_view_t& note) {
    const auto style = compose_note_style(*paint.view, note);
    const auto rect = compose_screen_rect(&note.bounds, paint.view, paint.viewport);
    if (rect.w <= 0.0f || rect.h <= 0.0f) {
        return;
    }
    const auto tile = nk_rect(rect.x + 1.0f, rect.y, std::max(1.0f, rect.w - 2.0f),
                              std::max(2.0f, rect.h));
    // Artwork (arrow, hitsound icons, sound label) is sized and centered on the unclipped note so it
    // does not shrink or slide while the note scrolls in at the view edge; the clip cuts it instead.
    const auto raw = compose_unclipped_screen_rect(&note.bounds, paint.view, paint.viewport);
    const auto full = nk_rect(raw.x + 1.0f, raw.y, std::max(1.0f, raw.w - 2.0f),
                              std::max(2.0f, raw.h));
    auto& field = paint_field(paint.context);
    const auto clipped_artwork = [&](struct nk_rect clip, auto&& draw) {
        const auto previous = field.push_clip({clip.x, clip.y, clip.w, clip.h});
        draw();
        field.pop_clip(previous);
    };
    // Arrows are square, so they overhang a short note; cut them at the view edge only.
    const auto artwork = compose_note_artwork_rect(raw, note.glyph);
    const auto arrow_clip = wormedit::ui::rect_intersection(
        {artwork.x, artwork.y, artwork.w, artwork.h},
        {paint.viewport.x, paint.viewport.y, paint.viewport.w, paint.viewport.h});
    const auto arrow_bounds = nk_rect(arrow_clip.x, arrow_clip.y, arrow_clip.w, arrow_clip.h);
    auto arrow = false;
    clipped_artwork(arrow_bounds, [&] { arrow = draw_compose_note_glyph(paint, note, full); });
    if (arrow) {
        if (!note.proposal_ghost)
            clipped_artwork(arrow_bounds, [&] { draw_compose_note_hitsound(paint, note, full, style.fill); });
        return;
    }
    field_rect(paint, tile, 0.0f, style.fill, 2);
    draw_compose_note_border(paint, note, style, tile);
    if (note.proposal_ghost) return;
    draw_compose_note_layer_stripe(paint, note, tile);
    field_line(paint, tile.x + 1.0f, tile.y + 1.0f,
                   tile.x + tile.w - 1.0f, tile.y + 1.0f, 1.0f,
                   nk_rgba(255, 255, 255, 105), 2);
    clipped_artwork(tile, [&] { draw_compose_note_sound_label(paint, note, full, style.fill); });
}

}  // namespace
namespace compose_canvas_internal {
void draw_compose_paint_ghost(const ComposePaintContext& paint) {
    if (!paint.view->paint_ghost_visible) return;
    const auto& note = paint.view->paint_ghost;
    auto fill = compose_note_base_fill(worm_ui_nuklear_compose_state().input_queue.color_view, note);
    if (note.paint_invalid_preview) fill = nk_rgb(245, 178, 65);
    else if (note.paint_erase_preview) fill = nk_rgb(244, 94, 111);
    fill.a = 115;
    const auto rect = compose_screen_rect(&note.bounds, paint.view, paint.viewport);
    const auto tile = nk_rect(rect.x + 1, rect.y, std::max(1.0f, rect.w - 2), std::max(2.0f, rect.h));
    if (!wormedit::ui::is_arrow_glyph(note.glyph) || tile.w < 10) {
        field_rect(paint, tile, 0, fill, 2);
        return;
    }
    const auto authored = wormedit::ui::arrow_polygon(
        note.glyph, tile.x, tile.y + (tile.h - tile.w) * .5f, tile.w);
    std::array<SDL_FPoint, 7> points{};
    for (std::size_t index = 0; index < authored.size(); ++index)
        points[index] = {std::trunc(authored[index].x), std::trunc(authored[index].y)};
    paint_field(paint.context).polygon(2, points, field_color(fill), 1);
}

void draw_compose_notes(const ComposePaintContext& paint) {
    for (size_t index = 0; index < paint.view->note_endpoints.size(); ++index) {
        draw_compose_note(paint, paint.view->note_endpoints[index]);
    }
}

// Timing focus mutes each note without touching what lies behind it, so the
// waveform stays fully opaque.
void draw_compose_notes_veil(const ComposePaintContext& paint) {
    for (size_t index = 0; index < paint.view->note_endpoints.size(); ++index) {
        const auto rect = compose_screen_rect(&paint.view->note_endpoints[index].bounds,
                                              paint.view, paint.viewport);
        if (rect.w <= 0.0f || rect.h <= 0.0f) continue;
        field_rect(paint, rect, 0.0f, nk_rgba(22, 25, 33, 150), 10);
    }
}

}  // namespace compose_canvas_internal
