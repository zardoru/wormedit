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

namespace compose_canvas_internal {
auto field_color(nk_color color) -> wormedit::ui::field::color_t {
    return {color.r, color.g, color.b, color.a};
}

void field_line(const ComposePaintContext& paint, float x0, float y0, float x1, float y1,
                       float width, nk_color color, wormedit::ui::field::layer_t layer) {
    paint_field(paint.context)
        .line(layer, {x0, y0}, {x1, y1}, width, field_color(color));
}

auto compose_document_viewport_origin(const wormedit::ui::compose_view_t& view) -> double {
    return view.downscroll ? -view.area_scroll_pixels-view.viewport_height_pixels : view.area_scroll_pixels;
}

auto compose_projection_y_scale(const wormedit::ui::compose_view_t& view, struct nk_rect viewport)
    -> float {
    return viewport.h/static_cast<float>(view.viewport_height_pixels);
}

struct nk_rect compose_unclipped_screen_rect(const wormedit::ui::compose_rect_t* source,
                                          const wormedit::ui::compose_view_t* view, struct nk_rect viewport) {
    const auto x_scale = wormedit::ui::screen_per_view_pixel_x(viewport, view->viewport_width_pixels);
    const auto y_scale = compose_projection_y_scale(*view,viewport);
    const auto left = viewport.x + static_cast<float>(source->left) * x_scale;
    const auto top = viewport.y + static_cast<float>(source->top) * y_scale;
    const auto right = viewport.x + static_cast<float>(source->right) * x_scale;
    const auto bottom = viewport.y + static_cast<float>(source->bottom) * y_scale;
    return nk_rect(left, top, right-left, bottom-top);
}

struct nk_rect compose_screen_rect(const wormedit::ui::compose_rect_t* source,
                                          const wormedit::ui::compose_view_t* view, struct nk_rect viewport) {
    const auto raw = compose_unclipped_screen_rect(source, view, viewport);
    const auto overlap = wormedit::ui::rect_intersection(
        {raw.x, raw.y, raw.w, raw.h}, {viewport.x, viewport.y, viewport.w, viewport.h});
    return nk_rect(overlap.x, overlap.y, overlap.w, overlap.h);
}

// Rounded shapes fade over their outline, so they stay sharp only with their sides between pixels.
static auto on_whole_pixels(struct nk_rect bounds, SDL_FPoint pixels) -> SDL_FRect {
    return {std::trunc(bounds.x * pixels.x) / pixels.x, std::trunc(bounds.y * pixels.y) / pixels.y,
            std::trunc(bounds.w * pixels.x) / pixels.x, std::trunc(bounds.h * pixels.y) / pixels.y};
}

void field_rect(const ComposePaintContext& paint, struct nk_rect bounds, float rounding,
                       nk_color color, wormedit::ui::field::layer_t layer) {
    auto& field = paint_field(paint.context);
    if (rounding >= 1) {
        const auto points = wormedit::ui::field::rounded_rectangle_points(
            on_whole_pixels(bounds, field.pixels_per_unit()), std::trunc(rounding));
        field.polygon(layer, points, field_color(color));
    } else {
        field.rect(layer, {bounds.x, bounds.y, bounds.w, bounds.h}, field_color(color));
    }
}

void field_stroke_rect(const ComposePaintContext& paint, struct nk_rect bounds, float rounding,
                              float width, nk_color color,
                              wormedit::ui::field::layer_t layer) {
    if (rounding >= 1) {
        const auto rounded = wormedit::ui::field::rounded_rectangle_points(
            on_whole_pixels(bounds, paint_field(paint.context).pixels_per_unit()), std::trunc(rounding));
        paint_field(paint.context).stroke_polygon(
            layer, rounded, width, field_color(color));
        return;
    }
    const std::array<SDL_FPoint, 4> points{{{bounds.x, bounds.y},
                                            {bounds.x + bounds.w, bounds.y},
                                            {bounds.x + bounds.w, bounds.y + bounds.h},
                                            {bounds.x, bounds.y + bounds.h}}};
    paint_field(paint.context).stroke_polygon(layer, points, width,
                                                                     field_color(color));
}

void field_text(const ComposePaintContext& paint, struct nk_rect bounds, const char* text,
                       int length, const nk_user_font* font, nk_color, nk_color foreground,
                       wormedit::ui::field::layer_t layer) {
    if (!tile_renderer_override) {
        wormedit::ui::nuklear::draw_compose_field_text(paint.context,layer,bounds,text,length,font,foreground);
        return;
    }
    if (!font || !text || length<=0 || bounds.w<=0 || bounds.h<=0) return;
    auto width=font->width(font->userdata,font->height,text,length);
    if (width>bounds.w) {
        int accepted{};
        while (accepted<length) {
            const auto decoded=wormedit::ui::field::decode_utf8(
                {text+accepted,static_cast<std::size_t>(length-accepted)});
            if (!decoded.bytes) break;
            const auto next=accepted+static_cast<int>(decoded.bytes);
            if (font->width(font->userdata,font->height,text,next)>bounds.w) break;
            accepted=next;
        }
        length=accepted;
    }
    paint_field(paint.context).text(layer,{std::trunc(bounds.x),std::trunc(bounds.y)},
        {text,static_cast<std::size_t>(length)},field_color(foreground),
        wormedit::ui::nuklear::compose_field_font(font));
}

// White-on-black-outline text stays legible on any lane color: the glyph run is drawn in black
// at the eight 1 px offsets, then in the text color.
void field_text_outlined(const ComposePaintContext& paint, struct nk_rect bounds,
                                const char* text, int length, const nk_user_font* font,
                                nk_color foreground,
                                wormedit::ui::field::layer_t layer) {
    static constexpr std::array<std::array<float, 2>, 8> offsets{{
        {-1.0f, -1.0f}, {0.0f, -1.0f}, {1.0f, -1.0f}, {-1.0f, 0.0f},
        {1.0f, 0.0f}, {-1.0f, 1.0f}, {0.0f, 1.0f}, {1.0f, 1.0f}}};
    for (const auto& offset : offsets)
        field_text(paint, nk_rect(bounds.x + offset[0], bounds.y + offset[1], bounds.w, bounds.h),
                   text, length, font, nk_rgba(0, 0, 0, 0), nk_rgb(0, 0, 0), layer);
    field_text(paint, bounds, text, length, font, nk_rgba(0, 0, 0, 0), foreground, layer);
}

}  // namespace compose_canvas_internal

namespace {
static void append_hover_hole(std::vector<SDL_FRect>& holes,SDL_FRect bounds,
                               const ComposePaintContext& paint) {
    const auto left=std::max(paint.viewport.x,std::floor(bounds.x));
    const auto top=std::max(paint.viewport.y,std::floor(bounds.y));
    const auto right=std::min(paint.viewport.x+paint.viewport.w,std::ceil(bounds.x+bounds.w));
    const auto bottom=std::min(paint.viewport.y+paint.viewport.h,std::ceil(bounds.y+bounds.h));
    if (right<=left || bottom<=top) return;
    const auto unique=wormedit::ui::field::subtract_rectangles({left,top,right-left,bottom-top},holes);
    holes.insert(holes.end(),unique.begin(),unique.end());
}

static auto hover_source_rect(const ComposePaintContext& paint,wormedit::ui::compose_rect_t bounds)
    -> struct nk_rect {
    const auto origin=compose_document_viewport_origin(*paint.view);
    const auto offset=paint.view->static_scene_world_origin_pixels-origin;
    bounds.top+=offset; bounds.bottom+=offset;
    return compose_screen_rect(&bounds,paint.view,paint.viewport);
}

}  // namespace
namespace compose_canvas_internal {
auto compose_note_artwork_rect(struct nk_rect rect, wormedit::lane_glyph_t glyph)
    -> struct nk_rect {
    if (wormedit::ui::is_arrow_glyph(glyph)) {
        const auto width=std::max(1.0f,rect.w-2);
        const auto top=rect.y+(std::max(2.0f,rect.h)-width)*.5f;
        const auto bottom=std::max(rect.y+rect.h,top+width);
        rect.y=std::min(rect.y,top); rect.h=bottom-rect.y;
    }
    return nk_rect(rect.x-6,rect.y-6,rect.w+12,rect.h+12);
}

}  // namespace compose_canvas_internal

namespace {
static void append_note_artwork_hole(std::vector<SDL_FRect>& holes, struct nk_rect rect,
                                     wormedit::lane_glyph_t glyph, const ComposePaintContext& paint) {
    if (rect.w<=0 || rect.h<=0) return;
    const auto artwork=compose_note_artwork_rect(rect,glyph);
    append_hover_hole(holes,{artwork.x,artwork.y,artwork.w,artwork.h},paint);
}

static void append_hover_note_holes(const ComposePaintContext& paint,
                                   const static_hover_records_t& records,
                                   std::vector<SDL_FRect>& holes) {
    for (const auto index:records.notes) {
        const auto& note=paint.view->static_scene->note_endpoints[index];
        append_note_artwork_hole(holes,hover_source_rect(paint,note.bounds),note.glyph,paint);
        if (holes.size()>32) return;
    }
}

static void append_hover_hold_holes(const ComposePaintContext& paint,
                                   const static_hover_records_t& records,
                                   std::vector<SDL_FRect>& holes) {
    for (const auto index:records.holds) {
        const auto rect=hover_source_rect(paint,paint.view->static_scene->hold_bodies[index].bounds);
        if (rect.w<=0 || rect.h<=0) continue;
        for (const auto border:std::array<SDL_FRect,4>{{
            {rect.x-3,rect.y-3,rect.w+6,6},{rect.x-3,rect.y+rect.h-3,rect.w+6,6},
            {rect.x-3,rect.y-3,6,rect.h+6},{rect.x+rect.w-3,rect.y-3,6,rect.h+6}}})
            append_hover_hole(holes,border,paint);
        if (holes.size()>32) return;
    }
}

}  // namespace
namespace compose_canvas_internal {
auto compose_hover_holes(const ComposePaintContext& paint,unsigned pass)
    -> std::optional<std::vector<SDL_FRect>> {
    if (!paint_field(paint.context).can_retain_tiles()) return std::nullopt;
    if (!paint.view->hover_note_visible) return std::vector<SDL_FRect>{};
    if (!paint.view->static_scene) return std::nullopt;
    const auto found=paint_indices(paint.context).notes_by_id.find(paint.view->hover_note_id.value);
    if (found==paint_indices(paint.context).notes_by_id.end()) return std::nullopt;
    std::vector<SDL_FRect> holes;
    if (pass==9) append_hover_note_holes(paint,found->second,holes);
    else append_hover_hold_holes(paint,found->second,holes);
    if (holes.size()>32) return std::nullopt;
    return holes;
}

}  // namespace compose_canvas_internal

namespace {
static void include_note_edge_artwork(std::pair<float,float>& span, struct nk_rect rect,
                                       wormedit::lane_glyph_t glyph) {
    if (rect.w<=0 || rect.h<=0) return;
    const auto artwork=compose_note_artwork_rect(rect,glyph);
    span.first=std::min(span.first,artwork.y);
    span.second=std::max(span.second,artwork.y+artwork.h);
}

// Clipping a head changes the authored arrow center. Repair only artwork from
// heads that cross an edge; fully contained heads remain in the retained tile.
static auto append_note_edge_holes(const ComposePaintContext& paint, double edge,
                                   std::vector<SDL_FRect>& holes) -> bool {
    auto& indices=paint_indices(paint.context);
    const auto offset=paint.view->static_scene_world_origin_pixels-
        compose_document_viewport_origin(*paint.view);
    const auto query=indices.passes[9].query_into(
        edge-offset-indices.glyph_guard,edge-offset+indices.glyph_guard,indices.query_scratch);
    indices.scanned+=query.scanned;
    indices.extracted+=query.count;
    if (query.overflow) return false;
    std::pair<float,float> span{paint.viewport.y+paint.viewport.h,paint.viewport.y};
    for (const auto index:std::span<const std::size_t>(indices.query_scratch).first(query.count)) {
        const auto& note=paint.view->static_scene->note_endpoints[index];
        auto bounds=note.bounds;
        bounds.top+=offset; bounds.bottom+=offset;
        if (bounds.top>=0 && bounds.bottom<=paint.view->viewport_height_pixels) continue;
        auto raw=compose_unclipped_screen_rect(&bounds,paint.view,paint.viewport);
        const auto right=std::min(raw.x+raw.w,paint.viewport.x+paint.viewport.w);
        raw.x=std::max(raw.x,paint.viewport.x); raw.w=right-raw.x;
        include_note_edge_artwork(span,raw,note.glyph);
        include_note_edge_artwork(span,compose_screen_rect(&bounds,paint.view,paint.viewport),note.glyph);
    }
    // One coherent strip per edge avoids redrawing the same neighboring heads
    // for every lane and for overlapping canonical/clipped artwork rectangles.
    append_hover_hole(holes,{paint.viewport.x,span.first,paint.viewport.w,span.second-span.first},paint);
    return holes.size()<=32;
}

// Full tiles are admitted only inside the retained source coverage. Artwork
// crossing its boundary must be painted once, rather than split between two
// raster phases from a retained tile and the original direct path.
static auto append_note_coverage_edge_hole(const ComposePaintContext& paint,double edge,
                                            std::vector<SDL_FRect>& holes) -> bool {
    auto& indices=paint_indices(paint.context);
    const auto offset=paint.view->static_scene_world_origin_pixels-
        compose_document_viewport_origin(*paint.view);
    const auto query=indices.passes[9].query_into(
        edge-offset-indices.glyph_guard,edge-offset+indices.glyph_guard,indices.query_scratch);
    indices.scanned+=query.scanned;
    indices.extracted+=query.count;
    if (query.overflow) return false;
    const auto screen_edge=paint.viewport.y+edge*compose_projection_y_scale(*paint.view,paint.viewport);
    std::pair<float,float> span{paint.viewport.y+paint.viewport.h,paint.viewport.y};
    for (const auto index:std::span<const std::size_t>(indices.query_scratch).first(query.count)) {
        const auto& note=paint.view->static_scene->note_endpoints[index];
        auto bounds=note.bounds;
        bounds.top+=offset; bounds.bottom+=offset;
        const auto raw=compose_unclipped_screen_rect(&bounds,paint.view,paint.viewport);
        const auto artwork=compose_note_artwork_rect(raw,note.glyph);
        if (artwork.y>=screen_edge || artwork.y+artwork.h<=screen_edge) continue;
        include_note_edge_artwork(span,raw,note.glyph);
        include_note_edge_artwork(span,compose_screen_rect(&bounds,paint.view,paint.viewport),note.glyph);
    }
    append_hover_hole(holes,{paint.viewport.x,span.first,paint.viewport.w,span.second-span.first},paint);
    return holes.size()<=32;
}

}  // namespace
template<class AppendEdge>
static auto append_retained_coverage_holes(const ComposePaintContext& paint,
                                           std::vector<SDL_FRect>& holes,AppendEdge append) -> bool {
    const double scale=compose_projection_y_scale(*paint.view,paint.viewport);
    const auto begin=std::ceil(paint.view->static_scene_covered_begin_pixels*scale/512)*512;
    const auto end=std::floor(paint.view->static_scene_covered_end_pixels*scale/512)*512;
    if (begin>=end) return true;
    const auto origin=compose_document_viewport_origin(*paint.view);
    for (const auto boundary:std::array{begin,end}) {
        const auto edge=boundary/scale-origin;
        if (edge<=0 || edge>=paint.view->viewport_height_pixels) continue;
        if (!append(paint,edge,holes)) return false;
    }
    return true;
}

namespace {
static auto append_note_coverage_holes(const ComposePaintContext& paint,
                                       std::vector<SDL_FRect>& holes) -> bool {
    return append_retained_coverage_holes(paint,holes,append_note_coverage_edge_hole);
}

static auto append_timing_coverage_edge_hole(const ComposePaintContext& paint,double edge,
                                             std::vector<SDL_FRect>& holes) -> bool {
    auto& indices=paint_indices(paint.context);
    const auto offset=paint.view->static_scene_world_origin_pixels-
        compose_document_viewport_origin(*paint.view);
    const auto radius=std::max(indices.glyph_guard,double(paint.context->style.font->height+12));
    const auto query=indices.passes[6].query_into(edge-offset-radius,edge-offset+radius,indices.query_scratch);
    indices.scanned+=query.scanned;
    indices.extracted+=query.count;
    if (query.overflow) return false;
    const auto screen_edge=paint.viewport.y+edge*compose_projection_y_scale(*paint.view,paint.viewport);
    std::pair<float,float> span{paint.viewport.y+paint.viewport.h,paint.viewport.y};
    for (const auto index:std::span<const std::size_t>(indices.query_scratch).first(query.count)) {
        auto marker=paint.view->static_scene->timing_markers[index];
        marker.marker_y_pixels+=offset;
        const auto bounds=wormedit::ui::compose_timing_marker_bounds(*paint.view,marker);
        auto artwork=compose_unclipped_screen_rect(&bounds,paint.view,paint.viewport);
        if (artwork.w<=0 || artwork.h<=0) continue;
        const auto height=std::max(artwork.h,paint.context->style.font->height);
        artwork.y-=(height-artwork.h)*.5f+6; artwork.h=height+12;
        if (artwork.y>=screen_edge || artwork.y+artwork.h<=screen_edge) continue;
        span.first=std::min(span.first,artwork.y);
        span.second=std::max(span.second,artwork.y+artwork.h);
    }
    append_hover_hole(holes,{paint.viewport.x,span.first,paint.viewport.w,span.second-span.first},paint);
    return holes.size()<=32;
}

}  // namespace
namespace compose_canvas_internal {
auto compose_timing_coverage_holes(const ComposePaintContext& paint)
    -> std::optional<std::vector<SDL_FRect>> {
    if (!paint_field(paint.context).can_retain_tiles()) return std::nullopt;
    std::vector<SDL_FRect> holes;
    if (paint.view->static_scene &&
        !append_retained_coverage_holes(paint,holes,append_timing_coverage_edge_hole)) return std::nullopt;
    return holes;
}

auto compose_note_holes(const ComposePaintContext& paint)
    -> std::optional<std::vector<SDL_FRect>> {
    auto holes=compose_hover_holes(paint,9);
    if (!holes || !paint.view->static_scene) return holes;
    if (!append_note_edge_holes(paint,0,*holes) ||
        !append_note_edge_holes(paint,paint.view->viewport_height_pixels,*holes) ||
        !append_note_coverage_holes(paint,*holes)) return std::nullopt;
    return holes;
}

}  // namespace compose_canvas_internal
