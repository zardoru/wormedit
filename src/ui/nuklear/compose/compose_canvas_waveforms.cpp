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

using wormedit::ui::theme::ComposeColor;
using wormedit::ui::theme::compose;
using wormedit::ui::compose_bgm_head_bounds;

using namespace compose_canvas_internal;

namespace {
static auto finite_envelope_row(const wormedit::ui::waveform_row_view_t& row) -> bool {
    return std::isfinite(row.y_pixels) && std::isfinite(row.rms[0]) && std::isfinite(row.rms[1]) &&
           std::isfinite(row.absolute_peak[0]) && std::isfinite(row.absolute_peak[1]);
}

static void draw_compose_retained_gaps(const ComposePaintContext& paint,
        const wormedit::ui::waveform_row_view_t* source, size_t count, float center,
        float half_width, nk_color color, SDL_FRect coverage) {
    for (size_t index = 0; index < count; ++index) {
        const auto& row = source[index];
        if (!finite_envelope_row(row)) continue;
        const auto y = compose_projected_y(paint, row.y_pixels);
        if (y >= coverage.y && y < coverage.y + coverage.h) continue;
        field_line(paint, center - std::clamp(row.absolute_peak[0], 0.0f, 1.0f) * half_width, y,
            center + std::clamp(row.absolute_peak[1], 0.0f, 1.0f) * half_width, y, 1.0f, color, 6);
    }
}

// The texture the field renderer keeps of an envelope, or its rows drawn directly when it has
// none to give (budget, device).
static void draw_compose_envelope(const ComposePaintContext& paint,
        std::span<const wormedit::ui::waveform_row_view_t> source, float center, float half_width,
        size_t slot, nk_color rms, nk_color peak, bool joined, uint64_t lane_key = 0,
        std::optional<wormedit::ui::field::waveform_piece_key_t> stem_key = std::nullopt) {
    const auto& view = *paint.view;
    const auto y_scale = wormedit::ui::screen_per_view_pixel_y(paint.viewport, view.viewport_height_pixels);
    if (!std::isfinite(y_scale) || y_scale <= 0) return;
    // Envelope texels describe whole world pixels. PCM points keep their exact
    // projected coordinates in draw_compose_waveform_samples.
    const auto scroll = std::floor(view.area_scroll_pixels);
    const auto origin = view.downscroll
        ? -scroll - view.viewport_height_pixels : scroll;
    auto key = view.document_revision ^ (view.project_id.value * 1099511628211ULL);
    key ^= view.chart_id.value * 1469598103934665603ULL;
    if (!stem_key) {
        key ^= view.selected_audio_asset_id.value * 1099511628211ULL;
        key ^= view.channel_waveform_source_lane_id.value * static_cast<uint64_t>(slot);
    }
    key ^= lane_key * 0x9E3779B97F4A7C15ULL;
    if (!stem_key) key ^= std::bit_cast<uint64_t>(view.pixels_per_standard_measure);
    key ^= std::bit_cast<uint64_t>(view.waveform_audio_offset_numerator);
    key ^= view.waveform_audio_offset_denominator;
    const SDL_FRect bounds{center - half_width, paint.viewport.y, half_width * 2, paint.viewport.h};
    auto& renderer = paint_field(paint.context);
    const wormedit::ui::field::envelope_style_t style{field_color(rms), field_color(peak), joined};
    SDL_FRect coverage{};
    if (stem_key && renderer.retain_piece_envelope(*stem_key, 6, bounds,
            origin, key, style, y_scale, coverage)) {
        if (coverage.y > paint.viewport.y || coverage.y + coverage.h < paint.viewport.y + paint.viewport.h)
            draw_compose_retained_gaps(paint, source.data(), source.size(), center, half_width, peak, coverage);
        return;
    }
    static std::vector<wormedit::ui::field::envelope_row_t> rows;
    wormedit::ui::nuklear::collect_envelope_rows(source, origin, 1.0, rows);
    const bool cached = stem_key ? renderer.piece_envelope(*stem_key, 6, rows, bounds, origin, key, style, y_scale)
                                 : renderer.envelope(slot, 6, rows, bounds, origin, key, style, y_scale);
    if (!cached) wormedit::ui::field::draw_envelope_rows(renderer, 6, rows, bounds, origin, style, y_scale);
}

static void draw_compose_waveform_samples(const ComposePaintContext& paint,
        std::span<const wormedit::ui::waveform_row_view_t> source, float center, float half_width) {
    const auto y_scale = wormedit::ui::screen_per_view_pixel_y(paint.viewport, paint.view->viewport_height_pixels);
    if (!std::isfinite(y_scale) || y_scale <= 0) return;
    static std::vector<wormedit::ui::field::sample_row_t> rows;
    wormedit::ui::nuklear::collect_sample_rows(source, 0.0, 1.0, rows);
    const std::array colors{field_color(wormedit::ui::theme::field_waveform_color(wormedit::ui::theme::waveform_sample_color(0))),
                            field_color(wormedit::ui::theme::field_waveform_color(wormedit::ui::theme::waveform_sample_color(1)))};
    wormedit::ui::field::draw_sample_rows(paint_field(paint.context), 6, rows,
        {center - half_width, paint.viewport.y, half_width * 2, paint.viewport.h}, 0.0, colors, y_scale);
}

// The spectrogram fills the song's field: low frequencies on the left, one texture row per
// viewport row, stretched (and smoothed) to the field's width.
static void draw_compose_spectrum(const ComposePaintContext& paint, float left, float right) {
    auto* texture = compose_spectrogram_texture(paint.view->spectrum_rows,
                                                static_cast<int>(std::lround(paint.view->viewport_height_pixels)),
                                                paint.view->spectrum_reference);
    if (!texture) return;
    paint_field(paint.context).image(6, {left, paint.viewport.y, right - left, paint.viewport.h}, texture,
                                     field_color(nk_rgba(255, 255, 255, 255)));
}

// Onsets: a faint line across the song's field, with solid ticks at both edges so they read over
// a dense waveform or spectrum without hiding it.
static void draw_compose_onsets(const ComposePaintContext& paint) {
    const auto& view = *paint.view;
    if (view.audio_onset_y_pixels.empty()) return;
    const auto scale = wormedit::ui::screen_per_view_pixel_x(paint.viewport, view.viewport_width_pixels);
    const auto left = paint.viewport.x + static_cast<float>(view.playable_field_left_pixels) * scale;
    const auto right = paint.viewport.x + static_cast<float>(view.playable_field_right_pixels) * scale;
    const auto tick = std::min(10.0f, (right - left) * .08f);
    const auto line = wormedit::ui::theme::field_waveform_color(nk_rgba(255, 196, 92, 70));
    const auto mark = wormedit::ui::theme::field_waveform_color(nk_rgba(255, 196, 92, 230));
    for (const auto y_pixels : view.audio_onset_y_pixels) {
        const auto y = compose_projected_y(paint, y_pixels);
        field_line(paint, left + tick, y, right - tick, y, 1.0f, line, 6);
        field_line(paint, left, y, left + tick, y, 2.0f, mark, 6);
        field_line(paint, right - tick, y, right, y, 2.0f, mark, 6);
    }
}

static void draw_compose_waveform(const ComposePaintContext& paint) {
    const auto& view = *paint.view;
    const auto& rows = view.audio_analysis_mode == wormedit::ui::compose_audio_analysis_mode_t::waveform
        ? view.waveform_rows : view.filtered_waveform_rows;
    if (rows.empty() && view.spectrum_rows.empty()) return;
    const auto scale = wormedit::ui::screen_per_view_pixel_x(paint.viewport, view.viewport_width_pixels);
    const auto left = paint.viewport.x + static_cast<float>(view.playable_field_left_pixels) * scale;
    const auto right = paint.viewport.x + static_cast<float>(view.playable_field_right_pixels) * scale;
    if (!view.spectrum_rows.empty()) {
        draw_compose_spectrum(paint, left, right);
        return;
    }
    const auto center = (left + right) * 0.5f;
    const auto half_width = std::max(0.0f, (right - left) * 0.47f);
    if (rows[0].sample_point) {
        draw_compose_waveform_samples(paint, rows, center, half_width);
        return;
    }
    const auto band_key = view.filtered_waveform_rows.empty() ? 0U : static_cast<unsigned>(view.audio_analysis_mode);
    draw_compose_envelope(paint, rows, center, half_width, 0,
        wormedit::ui::theme::field_waveform_color(nk_rgba(57, 137, 167, 96)),
        wormedit::ui::theme::field_waveform_color(nk_rgba(114, 222, 239, 142)), false, band_key);
}

static auto compose_waveform_lane_rect(const ComposePaintContext& paint,
                                      const wormedit::ui::compose_bgm_lane_view_t& lane) -> struct nk_rect {
    auto rect = compose_screen_rect(&lane.bounds, paint.view, paint.viewport);
    if (lane.stem && lane.width_pixels > 36.0) {
        const auto scale = wormedit::ui::screen_per_view_pixel_x(paint.viewport, paint.view->viewport_width_pixels);
        rect.x = paint.viewport.x + static_cast<float>(lane.resize_edge_pixels - lane.width_pixels) * scale;
        rect.w = static_cast<float>(lane.width_pixels) * scale;
    }
    return rect;
}

}  // namespace
class compose_waveform_lane_clip_t {
  public:
    compose_waveform_lane_clip_t(const ComposePaintContext& paint, const wormedit::ui::compose_bgm_lane_view_t& lane)
        : field_(paint_field(paint.context)) {
        if (lane.stem && lane.width_pixels > 36.0) {
            const auto rect = compose_screen_rect(&lane.bounds, paint.view, paint.viewport);
            previous_ = field_.push_clip({rect.x, rect.y, rect.w, rect.h});
        }
    }
    ~compose_waveform_lane_clip_t() { if (previous_) field_.pop_clip(*previous_); }
  private:
    wormedit::ui::field::renderer_t& field_;
    std::optional<SDL_FRect> previous_;
};

namespace {
static void draw_compose_channel_waveform(const ComposePaintContext& paint) {
    const auto& view = *paint.view;
    if (view.channel_waveform_rows.size() == 0) {
        return;
    }
    const auto selected_lane = std::find_if(
        view.bgm_lanes.begin(), view.bgm_lanes.end(), [&](const auto& lane) {
            return lane.source_lane_id == view.channel_waveform_source_lane_id;
        });
    if (selected_lane == view.bgm_lanes.end()) {
        return;
    }
    const auto rect = compose_waveform_lane_rect(paint, *selected_lane);
    const compose_waveform_lane_clip_t clip(paint, *selected_lane);
    if (rect.w <= 1.0f || rect.h <= 0.0f) {
        return;
    }
    const auto center = rect.x + rect.w * 0.5f;
    const auto half_width = rect.w * 0.43f;
    draw_compose_envelope(paint, view.channel_waveform_rows, center, half_width, 1,
        wormedit::ui::theme::field_waveform_color(nk_rgba(87, 157, 196, 126)),
        wormedit::ui::theme::field_waveform_color(nk_rgba(146, 230, 251, 224)), true);
}

// The BGM lane column a stem piece or cut sits in, in screen coordinates; nullopt when that lane
// is not on screen (scrolled out of the BGM pane).
static auto compose_stem_lane_rect(const ComposePaintContext& paint, wormedit::object_id_t lane_id)
    -> std::optional<struct nk_rect> {
    const auto& view = *paint.view;
    const auto lanes = std::span(view.bgm_lanes);
    const auto found = std::find_if(lanes.begin(), lanes.end(),
        [&](const auto& lane) { return lane.source_lane_id == lane_id; });
    if (found == lanes.end()) return std::nullopt;
    const wormedit::ui::compose_rect_t* bounds = &found->bounds;
    const auto rect = compose_screen_rect(bounds, &view, paint.viewport);
    if (rect.w <= 1.0f || rect.h <= 0.0f) return std::nullopt;
    return rect;
}

static auto compose_pending_piece_rect(const ComposePaintContext& paint,
        const wormedit::ui::compose_stem_waveform_view_t& piece, struct nk_rect rect) -> struct nk_rect {
    if (!piece.bounded) return rect;
    const auto first = compose_projected_y(paint, piece.begin_y_pixels);
    const auto last = compose_projected_y(paint, piece.end_y_pixels);
    const auto low = std::clamp(std::min(first, last), rect.y, rect.y + rect.h);
    const auto high = std::clamp(std::max(first, last), rect.y, rect.y + rect.h);
    return nk_rect(rect.x, low, rect.w, high - low);
}

// One stem piece: the waveform of the slices that sit in one lane.
static void draw_compose_stem_piece(const ComposePaintContext& paint, const wormedit::ui::compose_stem_waveform_view_t& stem) {
    const auto rect = compose_stem_lane_rect(paint, stem.source_lane_id);
    if (!rect) return;
    if (stem.pending || stem.rows.size() == 0) {
        field_rect(paint, compose_pending_piece_rect(paint, stem, *rect), 0.0f,
            wormedit::ui::theme::field_waveform_color(nk_rgba(146, 230, 251, stem.pending ? 22 : 0)), 6);
        return;
    }
    const auto lanes = std::span(paint.view->bgm_lanes);
    const auto lane = std::find_if(lanes.begin(), lanes.end(),
        [&](const auto& value) { return value.source_lane_id == stem.source_lane_id; });
    const auto waveform_rect = compose_waveform_lane_rect(paint, *lane);
    const compose_waveform_lane_clip_t clip(paint, *lane);
    const auto center = waveform_rect.x + waveform_rect.w * 0.5f;
    const auto half_width = waveform_rect.w * 0.43f;
    draw_compose_envelope(paint, stem.rows, center, half_width, 0,
        wormedit::ui::theme::field_waveform_color(nk_rgba(87, 157, 196, 96)),
        wormedit::ui::theme::field_waveform_color(nk_rgba(146, 230, 251, 190)), true,
        stem.source_lane_id.value, wormedit::ui::field::waveform_piece_key_t{
            static_cast<wormedit::ui::field::waveform_piece_kind_t>(stem.piece_kind), stem.stem_key});
}

static auto compose_stem_point_tile(const ComposePaintContext& paint, wormedit::object_id_t object_id, bool playable)
    -> std::optional<std::pair<struct nk_rect, bool>> {
    const auto& view = *paint.view;
    if (playable) {
        for (size_t index = 0; index < view.note_endpoints.size(); ++index) {
            const auto& note = view.note_endpoints[index];
            if (note.note_id != object_id || note.proposal_ghost) continue;
            return std::pair{compose_screen_rect(&note.bounds, &view, paint.viewport), note.selected};
        }
        return std::nullopt;
    }
    for (size_t index = 0; index < view.bgm_events.size(); ++index) {
        const auto& event = view.bgm_events[index];
        if (event.event_id == object_id) {
            const auto head = compose_bgm_head_bounds(event);
            return std::pair{compose_screen_rect(&head, &view, paint.viewport), event.selected};
        }
    }
    return std::nullopt;
}

// Cut lines at the slice points of every stem: green for a continue point, orange for a restart,
// bright while the pointer is on the point's tile or the tile is selected.
static void draw_compose_stem_cuts(const ComposePaintContext& paint) {
    const auto& view = *paint.view;
    const auto& mouse = paint.context->input.mouse.pos;
    for (size_t index = 0; index < view.stem_cuts.size(); ++index) {
        const auto& cut = view.stem_cuts[index];
        const auto rect = compose_stem_lane_rect(paint, cut.bgm_lane_id);
        if (!rect) continue;
        const auto tile = compose_stem_point_tile(paint, cut.object_id, cut.object_is_note);
        const auto hovered = tile && !wormedit::ui::nuklear::frontend::is_compose_input_occluded(view) && wormedit::ui::is_point_in_rect(
            {tile->first.x, tile->first.y, tile->first.w, tile->first.h}, mouse.x, mouse.y);
        const auto lit = hovered || (tile && tile->second);
        auto color = cut.restart ? nk_rgb(255, 164, 64) : nk_rgb(96, 214, 120);
        color.a = lit ? 255 : 120;
        const auto y = compose_projected_y(paint, cut.y_pixels);
        field_line(paint, rect->x, y, rect->x + rect->w, y, lit ? 3.0f : 2.0f, color, 9);
    }
}

// Every stem, in the lanes of its slices, with its cut lines on top.
static void draw_compose_stem_waveforms(const ComposePaintContext& paint) {
    const auto& view = *paint.view;
    for (size_t index = 0; index < view.stem_waveforms.size(); ++index)
        draw_compose_stem_piece(paint, view.stem_waveforms[index]);
    draw_compose_stem_cuts(paint);
}

static void draw_compose_beat_fit_region(const ComposePaintContext& paint,
                                         const ComposeTimingLaneLayout& layout) {
    const auto& view = *paint.view;
    if (!view.beat_fit_drag_active) {
        return;
    }
    const auto anchor_y = std::clamp(compose_projected_y(paint, view.beat_fit_anchor_y_pixels),
                                     paint.viewport.y, paint.viewport.y + paint.viewport.h);
    const auto beat_y = std::clamp(compose_projected_y(paint, view.beat_fit_beat_y_pixels),
                                   paint.viewport.y, paint.viewport.y + paint.viewport.h);
    const auto top = std::min(anchor_y, beat_y);
    const auto bottom = std::max(anchor_y, beat_y);
    if (bottom <= top) {
        return;
    }
    const auto right = paint.viewport.x +
                       wormedit::ui::view_length_to_screen(view.playable_field_right_pixels, paint.viewport.w, view.viewport_width_pixels);
    field_rect(paint,
                 nk_rect(layout.field_left, top, right - layout.field_left, bottom - top), 0.0f,
                 nk_rgba(255, 207, 104, 22), 6);
}

static void draw_compose_differences(const ComposePaintContext& paint) {
    for (size_t index = 0; index < paint.view->differences.size(); ++index) {
        field_rect(paint, compose_screen_rect(&paint.view->differences[index].bounds,
                                              paint.view, paint.viewport),
                   0.0f, nk_rgba(229, 190, 58, 74), 6);
    }
}

static void reserve_compose_song_envelope(const ComposePaintContext& paint) {
    const auto& view = *paint.view;
    if (view.waveform_rows.size() == 0 || view.waveform_rows[0].sample_point) return;
    const auto scale = wormedit::ui::screen_per_view_pixel_x(paint.viewport, view.viewport_width_pixels);
    const auto left = paint.viewport.x + static_cast<float>(view.playable_field_left_pixels) * scale;
    const auto right = paint.viewport.x + static_cast<float>(view.playable_field_right_pixels) * scale;
    const auto center = (left + right) * 0.5f;
    const auto half_width = std::max(0.0f, (right - left) * 0.47f);
    const auto y_scale = wormedit::ui::screen_per_view_pixel_y(paint.viewport, view.viewport_height_pixels);
    paint_field(paint.context).reserve_envelope(0,
        {center - half_width, paint.viewport.y, half_width * 2, paint.viewport.h}, y_scale);
}

static void reserve_compose_channel_envelope(const ComposePaintContext& paint) {
    const auto& view = *paint.view;
    if (view.channel_waveform_rows.size() == 0) return;
    const auto rect = compose_stem_lane_rect(paint, wormedit::object_id_t{view.channel_waveform_source_lane_id});
    if (!rect) return;
    const auto y_scale = wormedit::ui::screen_per_view_pixel_y(paint.viewport, view.viewport_height_pixels);
    const auto center = rect->x + rect->w * 0.5f;
    const auto half_width = rect->w * 0.43f;
    paint_field(paint.context).reserve_envelope(1,
        {center - half_width, paint.viewport.y, half_width * 2, paint.viewport.h}, y_scale);
}

static void pin_compose_stem_envelopes(const ComposePaintContext& paint) {
    using piece_key_t = wormedit::ui::field::waveform_piece_key_t;
    std::vector<std::pair<float, piece_key_t>> ordered;
    const auto& view = *paint.view;
    ordered.reserve(view.stem_waveforms.size());
    for (size_t index = 0; index < view.stem_waveforms.size(); ++index) {
        const auto& stem = view.stem_waveforms[index];
        if (stem.pending || stem.rows.size() == 0) continue;
        if (const auto rect = compose_stem_lane_rect(paint, stem.source_lane_id))
            ordered.emplace_back(rect->x, piece_key_t{
                static_cast<wormedit::ui::field::waveform_piece_kind_t>(stem.piece_kind), stem.stem_key});
    }
    // Schedule left-to-right without changing painter order for overlapping stems.
    std::stable_sort(ordered.begin(), ordered.end(), [](const auto& left, const auto& right) {
        return left.first < right.first;
    });
    std::vector<piece_key_t> keys;
    keys.reserve(ordered.size());
    for (const auto& entry : ordered) keys.push_back(entry.second);
    auto& renderer = paint_field(paint.context);
    renderer.pin_piece_envelopes(keys);
    renderer.prepare_piece_zoom(view.pixels_per_standard_measure, keys);
}

// The song, stem and channel waveforms skip Stop and Delay bands: that time takes no rows.
static void draw_compose_waveforms_outside_pauses(const ComposePaintContext& paint,
                                                  const ComposePaintContext& scrolling) {
    std::vector<std::pair<float, float>> bands;
    for (size_t index = 0; index < paint.view->dead_spans.size(); ++index) {
        const auto& span = paint.view->dead_spans[index];
        if (span.kind != wormedit::timing_lane_kind_t::stop &&
            span.kind != wormedit::timing_lane_kind_t::delay) continue;
        const auto rect = compose_screen_rect(&span.bounds, scrolling.view, scrolling.viewport);
        if (rect.h > 0.0f) bands.emplace_back(rect.y, rect.y + rect.h);
    }
    auto& field = paint_field(paint.context);
    for (const auto& strip : compose_waveform_strips(
             paint.viewport.y, paint.viewport.y + paint.viewport.h, std::move(bands))) {
        const auto previous = field.push_clip(
            {paint.viewport.x, strip.top, paint.viewport.w, strip.bottom - strip.top});
        draw_compose_waveform(paint);
        draw_compose_onsets(paint);
        draw_compose_stem_waveforms(paint);
        draw_compose_channel_waveform(paint);
        field.pop_clip(previous);
    }
}

}  // namespace
namespace compose_canvas_internal {
void draw_compose_waveform_layer(const ComposePaintContext& paint,
                                        const ComposeTimingLaneLayout& layout) {
    pin_compose_stem_envelopes(paint);
    reserve_compose_song_envelope(paint);
    reserve_compose_channel_envelope(paint);
    const compose_scroll_scope_t scroll(paint);
    draw_compose_waveforms_outside_pauses(compose_waveform_paint(paint), scroll.paint());
    draw_compose_beat_fit_region(scroll.paint(), layout);
    draw_compose_differences(scroll.paint());
}

void draw_compose_proposed_grid(const ComposePaintContext& paint) {
    for (size_t index = 0; index < paint.view->proposed_grid_lines.size(); ++index) {
        const auto& line = paint.view->proposed_grid_lines[index];
        const auto y = compose_projected_y(paint, line.y_pixels);
        const auto color = line.kind == wormedit::editor_grid_line_kind_t::measure                     ? nk_rgba(255, 207, 104, 230)
                           : line.kind == wormedit::editor_grid_line_kind_t::beat || line.kind == wormedit::editor_grid_line_kind_t::group ? nk_rgba(255, 207, 104, 155)
                                                              : nk_rgba(255, 207, 104, 75);
        field_line(paint, paint.viewport.x, y, paint.viewport.x + paint.viewport.w, y,
                       line.kind == wormedit::editor_grid_line_kind_t::measure ? 1.6f : 1.0f, color, 4);
    }
}

}  // namespace compose_canvas_internal

namespace {
static void format_beat_fit_bpm(double bpm, char* text, std::size_t capacity) {
    const auto length = snprintf(text, capacity, "%.3f", bpm);
    if (length <= 0) return;
    auto end = static_cast<std::size_t>(std::min<int>(length, static_cast<int>(capacity - 1)));
    while (end > 0 && text[end - 1] == '0') text[--end] = '\0';
    if (end > 0 && text[end - 1] == '.') text[--end] = '\0';
}

}  // namespace
namespace compose_canvas_internal {
void draw_compose_beat_fit_overlay(const ComposePaintContext& paint) {
    const auto& view = *paint.view;
    if (!view.beat_fit_drag_active) {
        return;
    }
    const auto y = compose_projected_y(paint, view.beat_fit_target_y_pixels);
    if (view.beat_fit_onset_snap_active && y >= paint.viewport.y &&
        y <= paint.viewport.y + paint.viewport.h) {
        field_line(paint, paint.viewport.x + paint.rail.w - 7.0f, y - 6.0f,
                   paint.viewport.x + paint.rail.w - 7.0f, y + 6.0f,
                   3.0f, nk_rgb(110, 222, 236), 4);
    }
    if (y >= paint.viewport.y && y <= paint.viewport.y + paint.viewport.h) {
        field_line(paint, paint.viewport.x, y, paint.viewport.x + paint.viewport.w, y,
                       1.3f, nk_rgba(110, 222, 236, 215), 4);
    }
    char label[140]{};
    const auto original = wormedit::to_double(wormedit::signed_rational_t{view.beat_fit_original_bpm_numerator,
                          view.beat_fit_original_bpm_denominator});
    const auto proposed = wormedit::to_double(wormedit::signed_rational_t{view.beat_fit_proposed_bpm_numerator,
                          view.beat_fit_proposed_bpm_denominator});
    char original_text[32]{};
    char proposed_text[32]{};
    format_beat_fit_bpm(original, original_text, sizeof(original_text));
    format_beat_fit_bpm(proposed, proposed_text, sizeof(proposed_text));
    auto length = snprintf(label, sizeof(label), "Fit %s -> %s BPM", original_text, proposed_text);
    if (view.beat_fit_snap_active && view.beat_fit_snap_step_denominator != 0) {
        const auto step = wormedit::to_double(wormedit::signed_rational_t{view.beat_fit_snap_step_numerator,
                          view.beat_fit_snap_step_denominator});
        char step_text[24]{};
        format_beat_fit_bpm(step, step_text, sizeof(step_text));
        length += snprintf(label + length, sizeof(label) - static_cast<std::size_t>(length),
                           " · snap %s", step_text);
    }
    if (length > 0) {
        const auto bounds = nk_rect(paint.viewport.x + paint.rail.w + 4.0f,
                                    paint.viewport.y + 18.0f,
                                    std::min(310.0f, paint.viewport.w - paint.rail.w - 8.0f), 18.0f);
        field_text(paint, bounds, label, static_cast<int>(strlen(label)),
                     paint.context->style.font, nk_rgba(18, 21, 29, 235), nk_rgb(255, 219, 148), 4);
    }
}

// What a drag of the bar line ending `measure` would do with the modifiers held now.
static auto measure_resize_hint(const wormedit::ui::compose_view_t& view, unsigned measure) -> std::string {
    const auto modifiers = SDL_GetModState();
    const auto shift = (modifiers & SDL_KMOD_SHIFT) != 0;
    const auto carries = shift && (modifiers & SDL_KMOD_CTRL) != 0;
    if (shift && !carries) return "Drag to move only this bar line";
    auto hint = "Drag to resize measure " + std::to_string(measure);
    if (carries || view.measure_lane.bar_line_time == wormedit::bar_line_time_t::propagate)
        hint += " and carry later content";
    return hint;
}

// Holding Alt (Shift+Alt moves only the line, Ctrl+Shift+Alt also carries later content) shows every measure end line that can be dragged as a band, like a bookmark's hit
// area; the one under the pointer is stronger and named.
void draw_compose_measure_resize_affordance(const ComposePaintContext& paint) {
    const auto& view = *paint.view;
    if (state.measure_resize.measure_resize_active || wormedit::ui::nuklear::frontend::is_compose_input_occluded(view) || view.measure_rows.size() == 0 ||
        view.viewport_height_pixels <= 0.0 || (SDL_GetModState() & SDL_KMOD_ALT) == 0) return;
    const auto band = 6.0f;
    const auto inside = nk_input_is_mouse_hovering_rect(&paint.context->input, paint.viewport);
    const auto mouse_y = paint.context->input.mouse.pos.y;
    for (std::size_t index = 0; index < view.grid_lines.size(); ++index) {
        const auto& line = view.grid_lines[index];
        if (line.measure_number < 2 || line.measure_number - 2 >= view.measure_rows.size()) continue;
        const auto y = compose_projected_y(paint, line.y_pixels);
        if (y < paint.viewport.y || y > paint.viewport.y + paint.viewport.h) continue;
        const auto hovered = inside && std::abs(mouse_y - y) <= band;
        auto color = nk_rgb(110, 222, 236);
        color.a = hovered ? 70 : 26;
        field_rect(paint, nk_rect(paint.viewport.x, y - band, paint.viewport.w, band * 2.0f), 0.0f, color, 4);
        if (!hovered) continue;
        field_line(paint, paint.viewport.x, y, paint.viewport.x + paint.viewport.w, y, 2.2f,
                   nk_rgba(110, 222, 236, 230), 4);
        const auto label = measure_resize_hint(view, line.measure_number - 1);
        field_text(paint, nk_rect(paint.viewport.x + paint.rail.w + 4.0f, std::max(paint.viewport.y, y - 22.0f),
                                  std::min(420.0f, paint.viewport.w - paint.rail.w - 8.0f), 18.0f),
                   label.c_str(), static_cast<int>(label.size()), paint.context->style.font,
                   nk_rgba(18, 21, 29, 235), nk_rgb(148, 229, 238), 4);
    }
}

// Alt+drag of a bar line: the proposed end line and the meter it would set.
void draw_compose_measure_resize_overlay(const ComposePaintContext& paint) {
    if (!state.measure_resize.measure_resize_active) return;
    const auto y = compose_projected_y(paint, state.measure_resize.measure_resize_ghost_y_pixels);
    const auto color = state.measure_resize.measure_resize_valid ? nk_rgba(110, 222, 236, 215) : nk_rgba(232, 112, 112, 215);
    if (y >= paint.viewport.y && y <= paint.viewport.y + paint.viewport.h)
        field_line(paint, paint.viewport.x, y, paint.viewport.x + paint.viewport.w, y, 1.6f, color, 4);
    const auto* label = state.measure_resize.measure_resize_label.data();
    if (label[0] == '\0') return;
    const auto bounds = nk_rect(paint.viewport.x + paint.rail.w + 4.0f,
                                std::clamp(y - 20.0f, paint.viewport.y, paint.viewport.y + paint.viewport.h - 18.0f),
                                std::min(310.0f, paint.viewport.w - paint.rail.w - 8.0f), 18.0f);
    field_text(paint, bounds, label, static_cast<int>(strlen(label)), paint.context->style.font,
               nk_rgba(18, 21, 29, 235),
               state.measure_resize.measure_resize_valid ? nk_rgb(148, 229, 238) : nk_rgb(240, 150, 150), 4);
}

void draw_compose_offset_fit_overlay(const ComposePaintContext& paint) {
    const auto& view = *paint.view;
    if (!view.offset_fit_drag_active) return;
    const auto y = compose_projected_y(paint, view.offset_fit_target_y_pixels);
    if (y >= paint.viewport.y && y <= paint.viewport.y + paint.viewport.h) {
        field_line(paint, paint.viewport.x, y, paint.viewport.x + paint.viewport.w, y,
                       1.3f, nk_rgba(110, 222, 236, 215), 4);
    }
    const auto original = wormedit::to_double(wormedit::signed_rational_t{view.waveform_audio_offset_numerator,
                          view.waveform_audio_offset_denominator});
    const auto proposed = wormedit::to_double(wormedit::signed_rational_t{view.waveform_proposed_audio_offset_numerator,
                          view.waveform_proposed_audio_offset_denominator});
    char label[96]{};
    const auto length = snprintf(label, sizeof(label), "Offset %+.3f -> %+.3f s", original, proposed);
    if (length > 0) {
        const auto bounds = nk_rect(paint.viewport.x + paint.rail.w + 4.0f,
                                    paint.viewport.y + 18.0f,
                                    std::min(310.0f, paint.viewport.w - paint.rail.w - 8.0f), 18.0f);
        field_text(paint, bounds, label, static_cast<int>(strlen(label)),
                     paint.context->style.font, nk_rgba(18, 21, 29, 235), nk_rgb(148, 229, 238), 4);
    }
}

void draw_compose_timing_preview_legend(const ComposePaintContext& paint) {
    if (paint.view->timing_preview_rects.size() == 0) {
        return;
    }
    constexpr const char* legend = "Outlines: proposed notes/holds in cyan, BGM in purple";
    const bool fit_label = paint.view->beat_fit_drag_active || paint.view->offset_fit_drag_active;
    const auto top = paint.viewport.y + (fit_label ? 38.0f : 18.0f);
    const auto bounds = nk_rect(paint.viewport.x + paint.rail.w + 4.0f, top,
                                std::min(380.0f, paint.viewport.w - paint.rail.w - 8.0f), 17.0f);
    field_text(paint, bounds, legend, static_cast<int>(strlen(legend)),
                 paint.context->style.font, nk_rgba(18, 21, 29, 220), nk_rgb(194, 227, 238), 4);
}

void draw_compose_timing_marker_drag_ghosts(const ComposePaintContext& paint) {
    if (!state.timing_marker.timing_marker_drag_active ||
        state.timing_drag.timing_marker_capture.chart != paint.view->chart_id.value ||
        state.timing_drag.timing_marker_capture.revision != paint.view->document_revision) return;
    bool selected_fixed = false;
    for (size_t index = 0; index < paint.view->timing_markers.size(); ++index)
        selected_fixed |= paint.view->timing_markers[index].selected &&
                          paint.view->timing_markers[index].fixed_initial;
    const auto ghost_color = selected_fixed ? nk_rgb(242, 111, 104) : nk_rgb(255, 207, 99);
    const auto delta = static_cast<float>(state.timing_marker.timing_marker_current_y_pixels -
                                           state.timing_marker.timing_marker_anchor_y_pixels) *
                       wormedit::ui::screen_per_view_pixel_y(paint.viewport, paint.view->viewport_height_pixels);
    for (size_t index = 0; index < paint.view->timing_markers.size(); ++index) {
        const auto& marker = paint.view->timing_markers[index];
        if (!marker.selected) continue;
        auto ghost = compose_timing_marker_screen_rect(paint, marker);
        ghost.y += delta;
        field_rect(paint, ghost, 1.0f,
                     selected_fixed ? nk_rgba(242, 111, 104, 45) : nk_rgba(255, 207, 99, 40), 4);
        field_stroke_rect(paint, ghost, 1.0f, 2.0f, ghost_color, 4);
    }
}

}  // namespace compose_canvas_internal
