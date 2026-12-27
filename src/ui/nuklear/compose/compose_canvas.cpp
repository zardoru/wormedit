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
#include <utility>

#include "ui/nuklear/compose/compose_canvas_internal.h"
#include "ui/nuklear/compose/compose_scroll_scope.h"
#include "ui/nuklear/compose/compose_bga_catalog_state.h"
#include "ui/frontend/compose_semantic_layers_view.h"
#include "ui/nuklear/compose/compose_layers_state.h"
#include "ui/frontend/compose_bga_event_view.h"

using wormedit::ui::theme::ComposeColor;
using wormedit::ui::theme::compose;
using wormedit::ui::compose_bgm_head_bounds;

using namespace compose_canvas_internal;

namespace {
static_assert(static_cast<unsigned>(wormedit::ui::compose_waveform_piece_kind_t::stem) ==
              static_cast<unsigned>(wormedit::ui::field::waveform_piece_kind_t::stem));

static_assert(static_cast<unsigned>(wormedit::ui::compose_waveform_piece_kind_t::packed_event) ==
              static_cast<unsigned>(wormedit::ui::field::waveform_piece_kind_t::packed_event));

}  // namespace
namespace compose_canvas_internal {
wormedit::ui::field::renderer_t* tile_renderer_override{};

}  // namespace compose_canvas_internal

namespace {
std::optional<wormedit::ui::testing_rect_view_t> last_compose_viewport_for_testing;

std::optional<wormedit::ui::testing_rect_view_t> quantize_overlay_viewport;

bool quantize_ghosts_drawn_this_frame{};

WormUiTestingComposeGhostDrawState quantize_ghost_draw_state{};

}  // namespace
namespace compose_canvas_internal {
auto paint_field(nk_context* context) -> wormedit::ui::field::renderer_t& {
    return tile_renderer_override ? *tile_renderer_override :
        wormedit::ui::nuklear::compose_field(context);
}

}  // namespace compose_canvas_internal

namespace {
// Source publication caps the total record count at 32768. Together these
// scalar/string-view records stay below 4.5 MiB; charge their retained capacity below.
// Hitsample payloads borrow the scene cache; filenames borrow the stamped document.
static_assert(sizeof(wormedit::ui::compose_note_view_t)<=144 && sizeof(wormedit::ui::compose_hold_view_t)<=96 &&
    sizeof(wormedit::ui::compose_timing_marker_view_t)<=112 && sizeof(wormedit::ui::compose_bgm_event_view_t)<=112 &&
    sizeof(wormedit::ui::compose_lane_view_t)<=96 && sizeof(wormedit::ui::compose_band_view_t)<=96 &&
    sizeof(wormedit::ui::compose_bgm_lane_view_t)<=104 && sizeof(wormedit::ui::compose_bga_event_view_t)<=112 &&
    sizeof(wormedit::ui::compose_grid_line_view_t)<=96);

}  // namespace
namespace compose_canvas_internal {
auto canvas_cache(nk_context* context) -> canvas_cache_state_t& {
    auto& owner = wormedit::ui::nuklear::compose_canvas_cache(context);
    if (!owner) owner = std::make_unique<canvas_cache_state_t>();
    return static_cast<canvas_cache_state_t&>(*owner);
}

auto paint_indices(nk_context* context) -> static_paint_indices_t& {
    return canvas_cache(context).indices;
}

void refresh_static_work(nk_context* context, const wormedit::ui::compose_view_t& view) {
    auto& cache = canvas_cache(context);
    const auto generation = cache.indices.generation;
    const auto style = cache.indices.style;
    const auto started = cache.measure_static_work ? SDL_GetTicksNS() : 0;
    cache.indices.refresh(view);
    if (!cache.measure_static_work) return;
    cache.static_work = {};
    cache.static_work.index_nanoseconds = SDL_GetTicksNS() - started;
    cache.static_work.source_index_rebuilds = generation != cache.indices.generation || style != cache.indices.style;
    if (view.static_scene) {
        const auto& source = *view.static_scene;
        cache.static_work.source_records = source.bands.size() + source.lanes.size() + source.bgm_lanes.size() +
            source.grid_lines.size() + source.timing_markers.size() + source.hold_bodies.size() +
            source.bgm_events.size() + source.bga_events.size() + source.note_endpoints.size();
    }
}

}  // namespace compose_canvas_internal

namespace {
void finish_static_work(nk_context* context) {
    auto& owner = wormedit::ui::nuklear::compose_canvas_cache(context);
    if (!owner) return;
    auto& cache = static_cast<canvas_cache_state_t&>(*owner);
    if (!cache.measure_static_work) return;
    const auto& field = paint_field(context);
    const auto total = field.workload();
    const auto tiles = field.tile_work();
    auto& work = cache.static_work;
    work.scanned = cache.indices.scanned;
    work.extracted = cache.indices.extracted;
    work.vertices = total.vertices;
    work.indices = total.indices;
    work.draw_calls = total.draw_calls;
    work.tile_hits = tiles.hits;
    work.tile_misses = tiles.misses;
    work.tiles_prepared = tiles.prepared;
    work.tile_bytes = tiles.retained_bytes;
}

// The renderer's existing bounded tile geometry scratch still reserves 4 MiB.
// Owned view scratch is charged by its actual retained capacity, including prior charts.
auto canvas_cache_bytes(nk_context* context) -> std::size_t {
    const auto& cache = canvas_cache(context);
    return cache.indices.bytes + cache.scratch.accounted_bytes() +
        wormedit::ui::field::tile_geometry_scratch_budget;
}

}  // namespace
namespace compose_canvas_internal {
auto canvas_accounted_source_bytes(nk_context* context, const wormedit::ui::compose_view_t& view)
    -> std::size_t {
    return view.static_scene_accounted_bytes + canvas_cache_bytes(context) +
        wormedit::ui::field::chrome_cache_reservation;
}

}  // namespace compose_canvas_internal

void wormedit::ui::nuklear::measure_compose_static_work_for_testing(nk_context* context, bool enabled) {
    auto& cache = canvas_cache(context);
    cache.measure_static_work = enabled;
    cache.static_work = {};
}

auto wormedit::ui::nuklear::compose_static_work_for_testing(nk_context* context) -> compose_static_work_t {
    return canvas_cache(context).static_work;
}

void reset_compose_canvas_viewport_for_testing() {
    last_compose_viewport_for_testing.reset();
    quantize_overlay_viewport.reset();
    quantize_ghosts_drawn_this_frame = false;
    quantize_ghost_draw_state = {};
    reset_compose_quantize_section_visibility();
}

namespace {
static auto clip_quantize_line(float& x0, float& y0, float& x1, float& y1,
                               struct nk_rect clip) -> bool {
    const auto dx = x1 - x0;
    const auto dy = y1 - y0;
    float low = 0.0f, high = 1.0f;
    const std::array<float, 4> p{-dx, dx, -dy, dy};
    const std::array<float, 4> q{x0 - clip.x, clip.x + clip.w - x0,
                                 y0 - clip.y, clip.y + clip.h - y0};
    for (std::size_t index = 0; index < p.size(); ++index) {
        if (std::abs(p[index]) < 0.0001f) {
            if (q[index] < 0.0f) return false;
            continue;
        }
        const auto ratio = q[index] / p[index];
        if (p[index] < 0.0f) low = std::max(low, ratio);
        else high = std::min(high, ratio);
        if (low > high) return false;
    }
    const auto start_x = x0, start_y = y0;
    x0 = start_x + low * dx; y0 = start_y + low * dy;
    x1 = start_x + high * dx; y1 = start_y + high * dy;
    return true;
}

static auto draw_quantize_dashed_connector(const ComposePaintContext& paint, float x0, float y0,
                                           float x1, float y1, nk_color color) -> bool {
    if (!clip_quantize_line(x0, y0, x1, y1, paint.viewport)) return false;
    const auto dx = x1 - x0, dy = y1 - y0;
    const auto length = std::hypot(dx, dy);
    if (!(length > 0.0f)) return false;
    constexpr float dash = 5.0f, gap = 4.0f;
    bool emitted{};
    for (float offset = 0.0f; offset < length; offset += dash + gap) {
        const auto end = std::min(length, offset + dash);
        field_line(paint, x0 + dx * offset / length, y0 + dy * offset / length,
                   x0 + dx * end / length, y0 + dy * end / length, 1.5f, color, 10);
        emitted = true;
        ++quantize_ghost_draw_state.emitted_segments;
        quantize_ghost_draw_state.red = color.r;
        quantize_ghost_draw_state.green = color.g;
        quantize_ghost_draw_state.blue = color.b;
        quantize_ghost_draw_state.alpha = color.a;
    }
    return emitted;
}

static auto quantize_ghost_color(const wormedit::ui::compose_quantize_ghost_view_t& ghost, bool tail)
    -> nk_color {
    if (ghost.collision) {
        auto color = compose(ComposeColor::conflict);
        color.a = 153;
        return color;
    }
    if ((tail && (ghost.tail_halfway || ghost.stationary_tail_annotation)) ||
        (!tail && ghost.head_halfway)) return nk_rgba(255, 190, 56, 190);
    return nk_rgba(112, 220, 255, 170);
}

static auto draw_quantize_endpoint(const ComposePaintContext& paint, const wormedit::ui::compose_rect_t& source,
                                   wormedit::lane_glyph_t glyph, nk_color color) -> bool {
    const auto scale_x = wormedit::ui::screen_per_view_pixel_x(paint.viewport, paint.view->viewport_width_pixels);
    const auto scale_y = wormedit::ui::screen_per_view_pixel_y(paint.viewport, paint.view->viewport_height_pixels);
    const auto rect = nk_rect(paint.viewport.x + static_cast<float>(source.left) * scale_x,
        paint.viewport.y + static_cast<float>(source.top) * scale_y,
        static_cast<float>(source.right - source.left) * scale_x,
        static_cast<float>(source.bottom - source.top) * scale_y);
    if (rect.w <= 0.0f || rect.h <= 0.0f) return false;
    bool emitted{};
    if (wormedit::ui::is_arrow_glyph(glyph) && rect.w >= 10.0f) {
        const auto tile_size = rect.w;
        const auto tile_x = rect.x;
        const auto tile_y = rect.y + (rect.h - tile_size) * 0.5f;
        const auto authored = wormedit::ui::arrow_polygon(glyph,
                                                           tile_x, tile_y, tile_size);
        for (std::size_t point = 0; point < authored.size(); ++point) {
            const auto& from = authored[point];
            const auto& to = authored[(point + 1) % authored.size()];
            emitted = draw_quantize_dashed_connector(paint, from.x, from.y, to.x, to.y, color) || emitted;
        }
    } else {
        emitted = draw_quantize_dashed_connector(paint, rect.x, rect.y, rect.x + rect.w, rect.y, color) || emitted;
        emitted = draw_quantize_dashed_connector(paint, rect.x + rect.w, rect.y,
            rect.x + rect.w, rect.y + rect.h, color) || emitted;
        emitted = draw_quantize_dashed_connector(paint, rect.x + rect.w, rect.y + rect.h,
            rect.x, rect.y + rect.h, color) || emitted;
        emitted = draw_quantize_dashed_connector(paint, rect.x, rect.y + rect.h,
            rect.x, rect.y, color) || emitted;
    }
    return emitted;
}

static auto quantize_screen_point(struct nk_rect viewport, const wormedit::ui::compose_view_t& view,
                                 double x, double y) -> std::pair<float, float> {
    return {viewport.x + static_cast<float>(x * viewport.w / view.viewport_width_pixels),
            viewport.y + static_cast<float>(y * viewport.h / view.viewport_height_pixels)};
}

static auto draw_quantize_head_ghost(const ComposePaintContext& paint,
    const wormedit::ui::compose_quantize_ghost_view_t& ghost, struct nk_rect viewport) -> bool {
    const auto color = quantize_ghost_color(ghost, false);
    bool emitted{};
    if (ghost.moved_head) {
        const auto [x0, y0] = quantize_screen_point(viewport, *paint.view,
            ghost.before_head_anchor_x, ghost.before_head_anchor_y);
        const auto [x1, y1] = quantize_screen_point(viewport, *paint.view,
            ghost.after_head_anchor_x, ghost.after_head_anchor_y);
        emitted = draw_quantize_dashed_connector(paint, x0, y0, x1, y1, color) || emitted;
    }
    emitted = draw_quantize_endpoint(paint, ghost.before_head, ghost.before_head_glyph, color) || emitted;
    emitted = draw_quantize_endpoint(paint, ghost.after_head, ghost.after_head_glyph, color) || emitted;
    return emitted;
}

static auto draw_quantize_tail_ghost(const ComposePaintContext& paint,
    const wormedit::ui::compose_quantize_ghost_view_t& ghost, struct nk_rect viewport) -> bool {
    const auto color = quantize_ghost_color(ghost, true);
    bool emitted{};
    if (ghost.moved_tail) {
        const auto [x0, y0] = quantize_screen_point(viewport, *paint.view,
            ghost.before_tail_anchor_x, ghost.before_tail_anchor_y);
        const auto [x1, y1] = quantize_screen_point(viewport, *paint.view,
            ghost.after_tail_anchor_x, ghost.after_tail_anchor_y);
        emitted = draw_quantize_dashed_connector(paint, x0, y0, x1, y1, color) || emitted;
    }
    const auto [head_x, head_y] = quantize_screen_point(viewport, *paint.view,
        ghost.after_head_anchor_x, ghost.after_head_anchor_y);
    const auto [tail_x, tail_y] = quantize_screen_point(viewport, *paint.view,
        ghost.after_tail_anchor_x, ghost.after_tail_anchor_y);
    auto x0 = head_x, y0 = head_y, x1 = tail_x, y1 = tail_y;
    if (clip_quantize_line(x0, y0, x1, y1, viewport)) {
        field_line(paint, x0, y0, x1, y1, 3.0f,
                   nk_rgba(color.r, color.g, color.b, 90), 9);
        emitted = true;
    }
    emitted = draw_quantize_endpoint(paint, ghost.before_tail, ghost.before_tail_glyph, color) || emitted;
    emitted = draw_quantize_endpoint(paint, ghost.after_tail, ghost.after_tail_glyph, color) || emitted;
    return emitted;
}

static auto draw_quantize_ghost_rows(const ComposePaintContext& paint,
                                    const wormedit::ui::compose_view_t& view, struct nk_rect viewport) -> bool {
    bool emitted{};
    for (std::size_t index = 0; index < view.quantize_ghosts.size(); ++index) {
        const auto& ghost = view.quantize_ghosts[index];
        emitted = draw_quantize_head_ghost(paint, ghost, viewport) || emitted;
        if (ghost.has_tail) emitted = draw_quantize_tail_ghost(paint, ghost, viewport) || emitted;
    }
    return emitted;
}

}  // namespace
void draw_compose_quantize_ghosts_after_docks(nk_context* context,
                                              const wormedit::ui::compose_view_t* view,
                                              bool /*section_visible*/) {
    if (!quantize_overlay_viewport) return;
    const auto saved = *quantize_overlay_viewport;
    quantize_overlay_viewport.reset();
    if (!context || !view || !view->quantize_preview_enabled || !view->quantize_ghosts_drawable ||
        !view->scene_available || view->quantize_ghosts.empty())
        return;
    const auto viewport = nk_rect(saved.x, saved.y, saved.width, saved.height);
    auto* canvas = nk_window_get_canvas(context);
    if (!canvas) return;
    wormedit::ui::nuklear::begin_compose_field(context, {viewport.x, viewport.y, viewport.w, viewport.h});
    const ComposePaintContext paint{context, view, canvas, viewport, viewport};
    quantize_ghosts_drawn_this_frame = draw_quantize_ghost_rows(paint, *view, viewport);
    wormedit::ui::nuklear::insert_compose_field(context, canvas, viewport);
}

auto compose_canvas_viewport_for_testing() -> std::optional<wormedit::ui::testing_rect_view_t> {
    return last_compose_viewport_for_testing;
}

auto compose_quantize_ghosts_drawn_for_testing() -> bool {
    return quantize_ghosts_drawn_this_frame;
}

auto compose_quantize_ghost_draw_state_for_testing() -> WormUiTestingComposeGhostDrawState {
    return quantize_ghost_draw_state;
}

namespace {
auto track_compose_scroll(nk_context* context, const wormedit::ui::compose_view_t& view, struct nk_rect viewport)
    -> float {
    const auto& field = paint_field(context);
    // Compare's panes cannot move either, and must not get a canvas cache here.
    if (!field.can_move()) return 0;
    const bool moving = canvas_cache(context).scroll_motion.update(
        {view.chart_id.value, view.pixels_per_standard_measure, view.area_scroll_pixels});
    return moving ? compose_scroll_shift(view, viewport, field.pixels_per_unit().y) : 0.0f;
}

// Everything that scrolls with the chart above the lane backgrounds and the waveforms.
auto draw_compose_scrolling_content(const ComposePaintContext& still, const ComposeTimingLaneLayout& layout)
    -> ComposeHoveredBgm {
    const compose_scroll_scope_t scroll(still);
    const auto& paint = scroll.paint();
    draw_compose_cached_pass(paint,5,true,paint.view->beat_fit_drag_active ||
        !wormedit::ui::nuklear::can_retain_compose_grid(paint.context) ||
        paint.view->selected_bms_measure_number_plus_one!=0,[&](const ComposePaintContext& cached) { draw_compose_grid_lines(cached); });
    draw_compose_lane_layout_segments(paint);
    draw_compose_measure_lane(paint);
    draw_compose_dead_spans(paint);
    draw_compose_export_cuts(paint);
    draw_compose_area_band(paint);
    draw_compose_timing_layer(paint, layout);
    const bool active_notes=compose_notes_require_direct(*paint.view);
    const bool active_bgm=std::ranges::any_of(std::span(paint.view->bgm_events),
        [](const auto& event) { return event.selected || event.proposal_ghost; });
    const auto hold_holes=compose_hover_holes(paint,7);
    const auto note_holes=compose_note_holes(paint);
    const bool grouped=!active_notes && !active_bgm && hold_holes.has_value();
    draw_compose_cached_pass(paint,7,true,!grouped,[&](const ComposePaintContext& cached) {
        draw_compose_hold_bodies(cached);
        if (grouped) {
            ComposeHoveredBgm ignored{};
            draw_compose_bgm_events(cached,ignored);
        }
    },hold_holes ? std::span<const SDL_FRect>(*hold_holes) : std::span<const SDL_FRect>{});
    const auto hovered_bgm = draw_compose_audio_markers(paint,!grouped);
    draw_compose_cached_pass(paint,9,true,active_notes || !note_holes ||
        !wormedit::ui::nuklear::can_retain_compose_glyphs(paint.context),
        [&](const ComposePaintContext& cached) { draw_compose_notes(cached); },
        note_holes ? std::span<const SDL_FRect>(*note_holes) : std::span<const SDL_FRect>{});
    if (wormedit::ui::compose_notes_dimmed(compose_mode_of(*paint.view)))
        draw_compose_notes_veil(paint);
    draw_compose_paint_ghost(paint);
    return hovered_bgm;
}
}  // namespace

void draw_compose_scene_canvas(nk_context* context, const wormedit::ui::compose_view_t* view,
                                      nk_command_buffer* canvas, struct nk_rect viewport) {
    last_compose_viewport_for_testing = wormedit::ui::testing_rect_view_t{
        viewport.x, viewport.y, viewport.w, viewport.h};
    quantize_overlay_viewport = last_compose_viewport_for_testing;
    if (!wormedit::ui::nuklear::can_draw_compose_field(context)) {
        auto& owner = wormedit::ui::nuklear::compose_canvas_cache(context);
        if (owner) static_cast<canvas_cache_state_t&>(*owner).static_work = {};
        return;
    }
    begin_compose_scene_field(context,*view,viewport);
    const auto parent_clip = canvas->clip;
    nk_push_scissor(canvas, viewport);
    const ComposePaintContext background{context, view, canvas, viewport, viewport};
    field_rect(background, viewport, 0.0f,
                 wormedit::ui::theme::compose(wormedit::ui::theme::ComposeColor::viewport));
    if (!view->scene_available) {
        const auto* status = view->status_text.data() ? view->status_text.data() : "Chart field is unavailable.";
        field_text(background, viewport, status, static_cast<int>(strlen(status)),
                     context->style.font,
                     wormedit::ui::theme::compose(wormedit::ui::theme::ComposeColor::viewport),
                     wormedit::ui::theme::compose(wormedit::ui::theme::ComposeColor::label));
    } else {
        const auto rail_width = static_cast<float>(compose_measure_rail_width * viewport.w / view->viewport_width_pixels);
        const auto rail = nk_rect(viewport.x, viewport.y, rail_width, viewport.h);
        const auto field_left =
            viewport.x + static_cast<float>(view->playable_field_left_pixels) * viewport.w /
                             static_cast<float>(view->viewport_width_pixels);
        const ComposePaintContext paint{context, view, canvas, viewport, rail,
                                        track_compose_scroll(context, *view, viewport)};
        ComposeTimingLaneLayout timing_layout{};
        timing_layout.field_left = view->bga_lane_visible
            ? viewport.x + static_cast<float>(view->bga_lane_bounds.left) * viewport.w /
                               static_cast<float>(view->viewport_width_pixels)
            : field_left;
        draw_compose_scene_background(paint, timing_layout);
        draw_compose_waveform_layer(paint, timing_layout);
        const auto hovered_bgm = draw_compose_scrolling_content(paint, timing_layout);
        draw_compose_foreground_markers(paint);
        draw_compose_editor_overlays(paint, hovered_bgm);
    }
    finish_static_work(context);
    wormedit::ui::nuklear::insert_compose_field(context, canvas, viewport);
    nk_push_scissor(canvas, parent_clip);
}

namespace {
struct ToolChip {
    struct nk_rect bounds{}, source_bounds{};
    std::array<char, 516> source{};
    std::string prefix;
    std::string suffix;
    bool layer{}, warning{};
};

auto chip_text_width(const nk_user_font* font, const char* text) -> float {
    return font->width(font->userdata, font->height, text, static_cast<int>(std::strlen(text)));
}

void fit_chip_source(ToolChip& chip, const nk_user_font* font, const char* text, float width) {
    int length{};
    while (length < 512 && text[length]) ++length;
    length = static_cast<int>(wormedit::text_util::truncate_utf8(
        std::string_view(text, static_cast<std::size_t>(length) + (text[length] ? 1 : 0)),
        static_cast<std::size_t>(length)).size());
    if (font->width(font->userdata, font->height, text, length) <= width) {
        std::memcpy(chip.source.data(), text, static_cast<std::size_t>(length));
        return;
    }
    const auto prefix = fit_label_prefix(font, text, length, width);
    if (prefix < 0) return;
    std::memcpy(chip.source.data(), text, static_cast<std::size_t>(prefix));
    std::memcpy(chip.source.data() + prefix, "…", 3);
}

void set_paint_chip_source(ToolChip& chip, const wormedit::ui::compose_view_t& view,
                           const char*& source) {
    if (!view.resource_paint_mode_active) return;
    chip.prefix = view.resource_paint_has_sample
        ? (view.hitsounds.visible ? "Keysound + osu! · " : "Keysound · ") : "Hitsounds · ";
    chip.suffix = " · paint existing notes";
    if (!view.resource_paint_has_sample) { source = "osu! hitsound palette"; chip.warning = false; }
}

// Over a BGM column the chip says what a click does there: a stem's lane draws that stem, whatever is armed.
void describe_bgm_draw(ToolChip& chip, const wormedit::ui::bgm_draw_ghost_t& ghost, const char*& source) {
    if (!ghost.stem_name.empty()) source = ghost.stem_name.c_str();
    if (ghost.continues) {
        chip.prefix = "Cut the playing stem · ";
        chip.suffix = " · Shift+click starts it again";
        if (ghost.restart_piece_count > 1) chip.suffix += " in " + std::to_string(ghost.restart_piece_count) + " slices";
    } else if (ghost.piece_count > 1) chip.prefix = "Draw " + std::to_string(ghost.piece_count) + " slices · ";
}

auto tool_chip(nk_context* context, const wormedit::ui::compose_view_t& view, struct nk_rect field) -> ToolChip {
    ToolChip chip;
    const auto* font = context->style.font;
    const auto available = field.w - 24.0f;
    if (!font || available < 64 || field.h < 54 || (!view.note_paint_mode_active && !view.semantic_layers->paint_mode_active && !view.resource_paint_mode_active))
        return chip;
    chip.layer = view.semantic_layers->paint_mode_active;
    chip.prefix = chip.layer ? "Layer · "
        : view.draw_source.is_sound() && view.bmson_tools_available
            ? (view.draw_source_is_stem ? "Draw stem · " : "Draw packed keysound · ")
            : "Draw · ";
    chip.suffix = available < 360 || (!chip.layer && view.draw_source.is_none()) ? ""
        : chip.layer ? " · Alt+drag removes" : " · right-drag erases";
    if (!chip.layer && view.draw_source_piece_count > 1)
        chip.prefix = "Draw " + std::to_string(view.draw_source_piece_count) + " slices · ";
    chip.warning = !chip.layer && view.draw_source_missing;
    const auto* source = chip.layer ? view.semantic_layers->target.name.data() : view.draw_source_label.c_str();
    set_paint_chip_source(chip, view, source);
    if (!chip.layer && view.bgm_draw_ghost) describe_bgm_draw(chip, *view.bgm_draw_ghost, source);
    if (!source) source = chip.layer ? "Pick a layer" : wormedit::ui::no_draw_sound_resource_label;
    const auto prefix_width = chip_text_width(font, chip.prefix.c_str());
    const auto suffix_width = chip_text_width(font, chip.suffix.c_str());
    const auto source_width = std::max(0.0f, available - 40 - prefix_width - suffix_width);
    fit_chip_source(chip, font, source, source_width);
    const auto shown = chip_text_width(font, chip.source.data());
    chip.bounds = nk_rect(field.x + 12, field.y + 12,
        std::min(available, 40 + prefix_width + shown + suffix_width), 30);
    chip.source_bounds = nk_rect(chip.bounds.x + 32 + prefix_width, chip.bounds.y,
                                shown, chip.bounds.h);
    return chip;
}

void reveal_chip_source(const wormedit::ui::compose_view_t& view, bool layer) {
    if (view.resource_paint_mode_active && !view.resource_paint_has_sample) return;
    state.bga_catalog->chip_reveal.reset();
    state.clear_sound_reveal();
    state.layer_editor->chip_reveal.reset();
    state.bga_catalog->bga_reveal_primary = false;
    state.pointer_capture.chip_reveal_project = view.project_id.value;
    state.pointer_capture.chip_reveal_chart = view.chart_id.value;
    if (layer) {
        if (!view.semantic_layers->target.layer_id.value) return;
        state.dock_layout.layout.show(wormedit::dock_panel_t::layers, true);
        state.layer_editor->chip_reveal = compose_layer_chip_reveal_t{
            view.project_id.value, view.chart_id.value, view.semantic_layers->target.layer_id.value};
        return;
    }
    if (!view.draw_source.id.value || view.draw_source_missing) return;
    if (view.draw_source.is_sound()) state.reveal_draw_sound(view.project_id, view.chart_id, view.draw_source.id);
    else if (view.draw_source.is_bga()) {
        state.bga_catalog->chip_reveal = compose_bga_chip_reveal_t{view.project_id, view.chart_id, view.draw_source.id};
        state.dock_layout.layout.show(wormedit::dock_panel_t::images, true);
        state.bga_catalog->bga_search.fill(0);
        state.bga_catalog->bga_selection.primary = view.draw_source.id.value;
        state.bga_catalog->bga_selection.selected = {view.draw_source.id.value};
        state.bga_catalog->bga_reveal_primary = true;
    }
}

}  // namespace
void draw_compose_tool_chip(nk_context* context, const wormedit::ui::compose_view_t& view,
                           nk_command_buffer* canvas, struct nk_rect field) {
    const auto chip = tool_chip(context, view, field);
    if (chip.bounds.w <= 0) return;
    const auto clip = canvas->clip;
    wormedit::ui::chrome::paint_surface(canvas, chip.bounds, 1, field);
    nk_push_scissor(canvas, field);
    const auto text = wormedit::ui::theme::ui(wormedit::ui::theme::UiColor::text);
    wormedit::ui::lucide::draw(context, nk_rect(chip.bounds.x + 4, chip.bounds.y + 3, 24, 24),
        chip.layer ? wormedit::ui::lucide::Glyph::layers
                   : view.resource_paint_mode_active ? wormedit::ui::lucide::Glyph::music_2
                                                     : wormedit::ui::lucide::Glyph::paintbrush, text);
    auto bounds = nk_rect(chip.bounds.x + 32, chip.bounds.y + 7, chip.bounds.w - 36, 16);
    nk_draw_text(canvas, bounds, chip.prefix.c_str(), static_cast<int>(chip.prefix.size()),
                 context->style.font, nk_rgba(0,0,0,0), text);
    bounds.x = chip.source_bounds.x;
    bounds.w = chip.source_bounds.w;
    nk_draw_text(canvas, bounds, chip.source.data(), static_cast<int>(std::strlen(chip.source.data())),
                 context->style.font, nk_rgba(0,0,0,0), chip.warning
                    ? wormedit::ui::theme::ui(wormedit::ui::theme::UiColor::text_bright) : text);
    bounds.x += bounds.w;
    bounds.w = std::max(0.0f, chip.bounds.x + chip.bounds.w - bounds.x - 4);
    nk_draw_text(canvas, bounds, chip.suffix.c_str(), static_cast<int>(chip.suffix.size()),
                 context->style.font, nk_rgba(0,0,0,0), text);
    nk_push_scissor(canvas, clip);
}

auto process_compose_tool_chip(nk_context* context, const wormedit::ui::compose_view_t& view,
                              struct nk_rect field, bool focused) -> bool {
    const auto chip = tool_chip(context, view, field);
    const auto& button = context->input.mouse.buttons[NK_BUTTON_LEFT];
    using source_t = worm_ui_nuklear_compose_state_t::tool_chip_stamp_t::source_t;
    const auto source = chip.layer ? source_t{view.semantic_layers->target.layer_id}
        : view.note_paint_mode_active ? source_t{view.draw_source} : source_t{view.draw_source.id};
    if (state.pointer_capture.tool_chip_pointer_active) {
        const auto& stamp = state.pointer_capture.tool_chip_stamp;
        state.pointer_capture.tool_chip_pointer_canceled |= !focused || wormedit::ui::nuklear::frontend::is_compose_input_occluded(view) ||
            stamp.project != view.project_id.value || stamp.chart != view.chart_id.value ||
            stamp.revision != view.document_revision || stamp.source != source;
        if (!button.down) state.pointer_capture.tool_chip_pointer_active = false;
        return true;
    }
    if (!focused || wormedit::ui::nuklear::frontend::is_compose_input_occluded(view)) return false;
    if (chip.bounds.w <= 0 || !button.clicked ||
        !nk_input_has_mouse_click_in_rect(&context->input, NK_BUTTON_LEFT, chip.bounds)) return false;
    state.pointer_capture.tool_chip_pointer_active = button.down != 0;
    state.pointer_capture.tool_chip_pointer_canceled = false;
    state.pointer_capture.tool_chip_stamp = {view.project_id.value, view.chart_id.value, view.document_revision, source};
    if (nk_input_has_mouse_click_in_rect(&context->input, NK_BUTTON_LEFT, chip.source_bounds))
        reveal_chip_source(view, chip.layer);
    return true;
}
