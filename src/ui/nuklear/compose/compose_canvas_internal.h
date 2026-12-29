#pragma once

#include <SDL3/SDL_rect.h>
#include "ui/hitsound_icons.h"
#include "ui/nuklear/app/sdl_backend.h"
#include "ui/nuklear/compose/compose_canvas.h"
#include "ui/nuklear/compose/compose_bookmark_label.h"
#include "ui/nuklear/render/scroll_motion.h"
#include "ui/frontend/compose_bga_event_view.h"

struct ComposePaintContext;

namespace compose_canvas_internal {

struct tile_renderer_scope_t;
struct static_hover_records_t;
struct static_paint_indices_t;
struct static_paint_window_t;
struct static_paint_storage_t;
struct canvas_cache_state_t;
class static_draw_work_scope_t;
struct ComposeTimingLaneLayout;
struct field_hitsound_stroke_t;
struct ComposeHoveredBgm;

using static_draw_kind_t = wormedit::ui::nuklear::compose_static_draw_kind_t;

extern wormedit::ui::field::renderer_t* tile_renderer_override;

auto paint_field(nk_context* context) -> wormedit::ui::field::renderer_t&;
auto canvas_cache(nk_context* context) -> canvas_cache_state_t&;
auto paint_indices(nk_context* context) -> static_paint_indices_t&;
void refresh_static_work(nk_context* context, const wormedit::ui::compose_view_t& view);
auto canvas_accounted_source_bytes(nk_context* context, const wormedit::ui::compose_view_t& view)
    -> std::size_t;
auto field_color(nk_color color) -> wormedit::ui::field::color_t;
void field_line(const ComposePaintContext& paint, float x0, float y0, float x1, float y1,
                       float width, nk_color color, wormedit::ui::field::layer_t layer = 0);
auto compose_document_viewport_origin(const wormedit::ui::compose_view_t& view) -> double;
auto compose_projection_y_scale(const wormedit::ui::compose_view_t& view, struct nk_rect viewport)
    -> float;
struct nk_rect compose_unclipped_screen_rect(const wormedit::ui::compose_rect_t* source,
                                          const wormedit::ui::compose_view_t* view, struct nk_rect viewport);
struct nk_rect compose_screen_rect(const wormedit::ui::compose_rect_t* source,
                                          const wormedit::ui::compose_view_t* view, struct nk_rect viewport);
void field_rect(const ComposePaintContext& paint, struct nk_rect bounds, float rounding,
                       nk_color color, wormedit::ui::field::layer_t layer = 0);
void field_stroke_rect(const ComposePaintContext& paint, struct nk_rect bounds, float rounding,
                              float width, nk_color color,
                              wormedit::ui::field::layer_t layer = 0);
void field_text(const ComposePaintContext& paint, struct nk_rect bounds, const char* text,
                       int length, const nk_user_font* font, nk_color, nk_color foreground,
                       wormedit::ui::field::layer_t layer = 0);
// White-on-black-outline text stays legible on any lane color: the glyph run is drawn in black
// at the eight 1 px offsets, then in the text color.
void field_text_outlined(const ComposePaintContext& paint, struct nk_rect bounds,
                                const char* text, int length, const nk_user_font* font,
                                nk_color foreground,
                                wormedit::ui::field::layer_t layer = 0);
auto compose_note_artwork_rect(struct nk_rect rect, wormedit::lane_glyph_t glyph)
    -> struct nk_rect;
auto compose_hover_holes(const ComposePaintContext& paint,unsigned pass)
    -> std::optional<std::vector<SDL_FRect>>;
auto compose_timing_coverage_holes(const ComposePaintContext& paint)
    -> std::optional<std::vector<SDL_FRect>>;
auto compose_note_holes(const ComposePaintContext& paint)
    -> std::optional<std::vector<SDL_FRect>>;
auto compose_tile_request(const ComposePaintContext& paint, unsigned pass, bool scrolling)
    -> wormedit::ui::field::tile_request_t;
auto has_compose_pass_edge_guard(unsigned pass, bool retained) -> bool;
void draw_compose_grid_lines(const ComposePaintContext& paint);
void draw_compose_lane_layout_segments(const ComposePaintContext& paint);
float compose_projected_y(const ComposePaintContext& paint, double y_pixels);
// The line drawn across the field: at the playhead while it shows, otherwise at the edit cursor.
auto compose_head_y(const ComposePaintContext& paint) -> std::optional<float>;
// Bar-line handles in the measure lane. Drawn every frame (not in the cached grid pass) because
// they follow the selection; the grid line itself stays the one bar-line projection.
void draw_compose_measure_lane(const ComposePaintContext& paint);
void draw_compose_beat_sections(const ComposePaintContext& paint);
void draw_compose_beat_bookmarks(const ComposePaintContext& paint,
    std::optional<wormedit::ui::bookmark_label_box_t>& previous);
void draw_compose_audio_sections(const ComposePaintContext& paint);
// The song preview band. A point-only preview ends at the audition default, drawn fainter
// because no length is stored.
// While a preview edge or label is dragged, a ghost line follows the pointer; the preview moves to
// the snapped row on release.
void draw_compose_audio_span_drag_ghost(const ComposePaintContext& paint);
void draw_compose_preview_span(const ComposePaintContext& paint,
    std::optional<wormedit::ui::bookmark_label_box_t>& previous);
void draw_compose_audio_bookmarks(const ComposePaintContext& paint,
    std::optional<wormedit::ui::bookmark_label_box_t>& previous);
void draw_compose_scene_background(const ComposePaintContext& paint,
                                          ComposeTimingLaneLayout& layout);
void draw_compose_timing_preview_rects(const ComposePaintContext& paint);
void draw_compose_playhead(const ComposePaintContext& paint);
void draw_compose_cursor(const ComposePaintContext& paint);
auto compose_timing_marker_document_rect(const wormedit::ui::compose_view_t& view,
                                                const wormedit::ui::compose_timing_marker_view_t& marker)
    -> wormedit::ui::compose_rect_t;
auto compose_timing_marker_screen_rect(const ComposePaintContext& paint,
                                               const wormedit::ui::compose_timing_marker_view_t& marker)
    -> struct nk_rect;
auto compose_hovered_timing_marker(const ComposePaintContext& paint)
    -> const wormedit::ui::compose_timing_marker_view_t*;
void compose_timing_lane_layout(const ComposePaintContext& paint, ComposeTimingLaneLayout& layout);
void draw_compose_timing_lanes(const ComposePaintContext& paint,
                                      ComposeTimingLaneLayout& layout);
void draw_compose_timing_header_tooltip(const ComposePaintContext& paint,
                                               const ComposeTimingLaneLayout& layout);
void draw_compose_timing_layer(const ComposePaintContext& paint,
                                      const ComposeTimingLaneLayout& layout);
void draw_compose_waveform_layer(const ComposePaintContext& paint,
                                        const ComposeTimingLaneLayout& layout);
void draw_compose_proposed_grid(const ComposePaintContext& paint);
void draw_compose_beat_fit_overlay(const ComposePaintContext& paint);
// Holding Alt (Shift+Alt moves only the line) shows every measure end line that can be dragged as a band, like a bookmark's hit
// area; the one under the pointer is stronger and named.
void draw_compose_measure_resize_affordance(const ComposePaintContext& paint);
// Alt+drag of a bar line: the proposed end line and the meter it would set.
void draw_compose_measure_resize_overlay(const ComposePaintContext& paint);
void draw_compose_offset_fit_overlay(const ComposePaintContext& paint);
void draw_compose_timing_preview_legend(const ComposePaintContext& paint);
void draw_compose_timing_marker_drag_ghosts(const ComposePaintContext& paint);
void draw_compose_hold_bodies(const ComposePaintContext& paint);
// Longest UTF-8 prefix of text that, followed by an ellipsis, fits in max_width.
// Returns -1 when not even one character plus the ellipsis fits.
auto fit_label_prefix(const nk_user_font* font, const char* text, int length,
                             float max_width) -> int;
void draw_compose_paint_ghost(const ComposePaintContext& paint);
void draw_compose_notes(const ComposePaintContext& paint);
// Timing focus mutes each note without touching what lies behind it, so the
// waveform stays fully opaque.
void draw_compose_notes_veil(const ComposePaintContext& paint);
void draw_compose_dead_spans(const ComposePaintContext& paint);
void draw_compose_export_cuts(const ComposePaintContext& paint);
void draw_compose_foreground_markers(const ComposePaintContext& paint);
void draw_compose_bgm_events(const ComposePaintContext& paint,
                                   ComposeHoveredBgm& hovered);
ComposeHoveredBgm draw_compose_audio_markers(const ComposePaintContext& paint,
                                                   bool draw_events=true);
void draw_compose_area_band(const ComposePaintContext& paint);
void draw_compose_editor_overlays(const ComposePaintContext& paint,
                                         const ComposeHoveredBgm& hovered);
auto compose_notes_require_direct(const wormedit::ui::compose_view_t& view) -> bool;
void begin_compose_scene_field(nk_context* context, const wormedit::ui::compose_view_t& view,
                                      struct nk_rect viewport);

struct tile_renderer_scope_t {
    wormedit::ui::field::renderer_t* previous{};
    explicit tile_renderer_scope_t(wormedit::ui::field::renderer_t& renderer)
        : previous(tile_renderer_override) { tile_renderer_override=&renderer; }
    ~tile_renderer_scope_t() { tile_renderer_override=previous; }
};

struct static_hover_records_t {
    std::vector<std::size_t> notes, holds;
};

struct static_paint_indices_t {
    std::array<wormedit::ui::field::static_interval_index_t,11> passes;
    std::uint64_t style{}, generation{};
    std::size_t bytes{}, scanned{}, extracted{};
    double glyph_guard{32};
    std::vector<std::size_t> query_scratch;
    std::unordered_map<std::uint64_t,static_hover_records_t> notes_by_id;
    template<class T, class Bounds>
    void rebuild_pass(unsigned pass, const T* records, std::size_t count, Bounds bounds) {
        std::vector<wormedit::ui::field::static_interval_t> intervals;
        intervals.reserve(count);
        for (std::size_t index=0; index<count; ++index) {
            const auto [begin,end]=bounds(records[index]);
            intervals.push_back({begin,end,index});
        }
        passes[pass].rebuild(intervals);
        bytes+=passes[pass].accounted_bytes();
    }
    void refresh(const wormedit::ui::compose_view_t& view) {
        scanned=0; extracted=0;
        if (!view.static_scene || (style==view.static_scene_style_generation &&
            generation==view.static_scene_source_generation)) return;
        style=view.static_scene_style_generation;
        generation=view.static_scene_source_generation;
        bytes=0;
        const auto& source=*view.static_scene;
        query_scratch.resize(std::max({source.bands.size(),source.lanes.size(),source.bgm_lanes.size(),
            source.grid_lines.size(),source.timing_markers.size(),source.hold_bodies.size(),
            source.bgm_events.size(),source.bga_events.size(),source.note_endpoints.size()}));
        bytes+=query_scratch.capacity()*sizeof(std::size_t);
        glyph_guard=32;
        for (std::size_t index=0; index<source.lanes.size(); ++index)
            glyph_guard=std::max(glyph_guard,
                (source.lanes[index].bounds.right-source.lanes[index].bounds.left)*.5+20);
        const auto rect=[](const auto& value) { return std::pair{value.bounds.top,value.bounds.bottom}; };
        rebuild_pass(2,source.bands.data(),source.bands.size(),rect);
        rebuild_pass(3,source.lanes.data(),source.lanes.size(),rect);
        rebuild_pass(4,source.bgm_lanes.data(),source.bgm_lanes.size(),rect);
        rebuild_pass(5,source.grid_lines.data(),source.grid_lines.size(),
            [](const auto& line) { return std::pair{line.y_pixels-16,line.y_pixels+16}; });
        rebuild_pass(6,source.timing_markers.data(),source.timing_markers.size(),
            [](const auto& marker) { return std::pair{marker.marker_y_pixels-16,marker.marker_y_pixels+16}; });
        rebuild_pass(7,source.hold_bodies.data(),source.hold_bodies.size(),rect);
        rebuild_pass(8,source.bgm_events.data(),source.bgm_events.size(),rect);
        rebuild_pass(9,source.note_endpoints.data(),source.note_endpoints.size(),rect);
        rebuild_pass(10,source.bga_events.data(),source.bga_events.size(),rect);
        notes_by_id.clear();
        notes_by_id.reserve(source.note_endpoints.size()+source.hold_bodies.size());
        for (std::size_t index=0; index<source.note_endpoints.size(); ++index)
            notes_by_id[source.note_endpoints[index].note_id.value].notes.push_back(index);
        for (std::size_t index=0; index<source.hold_bodies.size(); ++index)
            notes_by_id[source.hold_bodies[index].note_id.value].holds.push_back(index);
        bytes+=notes_by_id.bucket_count()*sizeof(void*);
        for (const auto& [id,records]:notes_by_id)
            bytes+=sizeof(id)+sizeof(records)+6*sizeof(void*)+
                (records.notes.capacity()+records.holds.capacity())*sizeof(std::size_t);
    }
};

struct static_paint_window_t { double origin{},height{}; };

struct static_paint_storage_t {
    static_paint_indices_t& indices;
    explicit static_paint_storage_t(static_paint_indices_t& source) : indices(source) {}
    wormedit::ui::compose_view_t view{};
    template<class T>
    void select_records(unsigned pass, const T* source, std::vector<T>& target,
                        double begin, double end, double offset) {
        const auto result=indices.passes[pass].query_into(
            begin,end,indices.query_scratch);
        indices.scanned+=result.scanned;
        // Scratch holds at least the source record count for every pass.
        // Overflow nevertheless preserves output/order with the compatible query.
        const auto fallback=result.overflow ? indices.passes[pass].query(begin,end)
                                            : wormedit::common::interval_query_t{};
        const auto indices=result.overflow ? std::span<const std::size_t>(fallback.indices)
            : std::span<const std::size_t>(this->indices.query_scratch).first(result.count);
        this->indices.extracted+=indices.size();
        target.clear();
        target.reserve(indices.size());
        for (const auto index:indices) {
            auto value=source[index];
            if constexpr (requires { value.bounds; }) {
                value.bounds.top+=offset; value.bounds.bottom+=offset;
                if constexpr (std::is_same_v<T, wormedit::ui::compose_bgm_event_view_t>) {
                    value.head_top_pixels += static_cast<float>(offset);
                    value.head_bottom_pixels += static_cast<float>(offset);
                }
            } else if constexpr (requires { value.y_pixels; }) value.y_pixels+=offset;
            else value.marker_y_pixels+=offset;
            target.push_back(value);
        }
    }
    template<class T>
    void select(unsigned pass, const std::vector<T>& source, std::vector<T>& target,
                double begin, double end, double offset) {
        select_records(pass, source.data(), target, begin, end, offset);
    }
    auto accounted_bytes() const -> std::size_t {
        return view.bands.capacity() * sizeof(wormedit::ui::compose_band_view_t) +
            view.lanes.capacity() * sizeof(wormedit::ui::compose_lane_view_t) +
            view.grid_lines.capacity() * sizeof(wormedit::ui::compose_grid_line_view_t) +
            view.timing_markers.capacity() * sizeof(wormedit::ui::compose_timing_marker_view_t) +
            view.hold_bodies.capacity() * sizeof(wormedit::ui::compose_hold_view_t) +
            view.note_endpoints.capacity() * sizeof(wormedit::ui::compose_note_view_t) +
            view.bgm_lanes.capacity() * sizeof(wormedit::ui::compose_bgm_lane_view_t) +
            view.bgm_events.capacity() * sizeof(wormedit::ui::compose_bgm_event_view_t) +
            view.bga_events.capacity() * sizeof(wormedit::ui::compose_bga_event_view_t);
    }
    void copy_drawing_metadata(const wormedit::ui::compose_view_t& current) {
        view.viewport_width_pixels = current.viewport_width_pixels;
        view.viewport_height_pixels = current.viewport_height_pixels;
        view.playable_field_left_pixels = current.playable_field_left_pixels;
        view.playable_field_right_pixels = current.playable_field_right_pixels;
        view.bga_lane_visible = current.bga_lane_visible;
        view.bga_lane_bounds = current.bga_lane_bounds;
        view.timing_lane_visibility_mask = current.timing_lane_visibility_mask;
        view.has_waveform_geometry = current.has_waveform_geometry || !current.waveform_rows.empty();
        view.waveform_timing_locked = current.waveform_timing_locked;
        view.beat_fit_chart_row = current.beat_fit_chart_row;
        view.beat_fit_drag_active = current.beat_fit_drag_active;
        view.bms_measure_labels = current.bms_measure_labels;
        view.selected_bms_measure_number_plus_one = current.selected_bms_measure_number_plus_one;
        view.hover_note_visible = current.hover_note_visible;
        view.hover_note_id.value = current.hover_note_id.value;
        view.chart_id.value = current.chart_id.value;
        view.document_revision = current.document_revision;
    }
    // Tile callbacks need drawing metadata and the selected primitive pass only.
    // Keep their owned rows between callbacks instead of copying the complete frame view.
    void build(const wormedit::ui::compose_view_t& current, unsigned pass,
               static_paint_window_t query,static_paint_window_t projection) {
        copy_drawing_metadata(current);
        view.bands.clear(); view.lanes.clear(); view.grid_lines.clear();
        view.timing_markers.clear(); view.hold_bodies.clear(); view.note_endpoints.clear();
        view.bgm_lanes.clear(); view.bgm_events.clear(); view.bga_events.clear();
        const auto& source=*current.static_scene;
        const auto offset=current.static_scene_world_origin_pixels-projection.origin;
        const auto margin=std::max(32.0,indices.glyph_guard);
        const auto query_begin=query.origin-current.static_scene_world_origin_pixels;
        const auto begin=query_begin-margin, end=query_begin+query.height+margin;
        view.viewport_height_pixels=projection.height;
        switch (pass) {
        case 2:
            select(2,source.bands,view.bands,begin,end,offset);
            select(3,source.lanes,view.lanes,begin,end,offset);
            select(4,source.bgm_lanes,view.bgm_lanes,begin,end,offset);
            break;
        case 3: select(pass,source.lanes,view.lanes,begin,end,offset); break;
        case 4: select(pass,source.bgm_lanes,view.bgm_lanes,begin,end,offset); break;
        case 5: select(pass,source.grid_lines,view.grid_lines,begin,end,offset); break;
        case 6: select(pass,source.timing_markers,view.timing_markers,begin,end,offset); break;
        case 7:
            select(7,source.hold_bodies,view.hold_bodies,begin,end,offset);
            select(8,source.bgm_events,view.bgm_events,begin,end,offset);
            break;
        case 8: select(pass,source.bgm_events,view.bgm_events,begin,end,offset); break;
        case 9: select(pass,source.note_endpoints,view.note_endpoints,begin,end,offset); break;
        case 10: select(pass,source.bga_events,view.bga_events,begin,end,offset); break;
        default: break;
        }
    }
};

struct canvas_cache_state_t final : wormedit::ui::nuklear::compose_canvas_cache_t {
    static_paint_indices_t indices;
    static_paint_storage_t scratch{indices};
    wormedit::ui::nuklear::scroll_motion_t scroll_motion;
    bool measure_static_work{};
    wormedit::ui::nuklear::compose_static_work_t static_work;
};

class static_draw_work_scope_t {
  public:
    static_draw_work_scope_t(nk_context* context, unsigned pass, static_draw_kind_t kind)
        : context_(context), field_(paint_field(context)) {
        auto& owner = wormedit::ui::nuklear::compose_canvas_cache(context);
        if (!owner) return;
        auto& cache = static_cast<canvas_cache_state_t&>(*owner);
        if (!cache.measure_static_work || pass >= cache.static_work.passes.size()) return;
        work_ = &cache.static_work.passes[pass][static_cast<std::size_t>(kind)];
        vertices_ = field_.vertices().size();
        indices_ = field_.indices().size();
        batches_ = field_.batches().size();
        scanned_ = cache.indices.scanned;
        extracted_ = cache.indices.extracted;
        tiles_ = field_.tile_work();
        started_ = SDL_GetTicksNS();
    }
    ~static_draw_work_scope_t() {
        if (!work_) return;
        const auto& cache = canvas_cache(context_);
        const auto tiles = field_.tile_work();
        ++work_->calls;
        work_->vertices += field_.vertices().size() - vertices_;
        work_->indices += field_.indices().size() - indices_;
        work_->batches += field_.batches().size() - batches_;
        work_->scanned += cache.indices.scanned - scanned_;
        work_->extracted += cache.indices.extracted - extracted_;
        work_->raster_vertices += tiles.raster_vertices - tiles_.raster_vertices;
        work_->raster_indices += tiles.raster_indices - tiles_.raster_indices;
        work_->raster_draws += tiles.raster_draws - tiles_.raster_draws;
        work_->nanoseconds += SDL_GetTicksNS() - started_;
    }
  private:
    nk_context* context_{};
    wormedit::ui::field::renderer_t& field_;
    wormedit::ui::nuklear::compose_static_draw_work_t* work_{};
    wormedit::ui::field::tile_work_t tiles_;
    std::size_t vertices_{}, indices_{}, batches_{}, scanned_{}, extracted_{};
    std::uint64_t started_{};
};

struct ComposeTimingLaneLayout {
    std::array<struct nk_rect, wormedit::timing_lane_kind_count> lanes{};
    std::array<struct nk_color, wormedit::timing_lane_kind_count> colors{};
    float field_left{};
};

struct field_hitsound_stroke_t {
    const ComposePaintContext& paint;
    struct nk_rect bounds;
    nk_color tint;
    wormedit::ui::field::layer_t layer{2};
    void line(float x0, float y0, float x1, float y1) {
        field_line(paint, bounds.x + x0*bounds.w/24, bounds.y + y0*bounds.h/24,
            bounds.x + x1*bounds.w/24, bounds.y + y1*bounds.h/24, std::max(1.0f, bounds.h/14), tint, layer);
    }
    void path(std::span<const wormedit::ui::hitsound_icons::point_t> points) {
        for (std::size_t index = 1; index < points.size(); ++index)
            line(points[index-1][0], points[index-1][1], points[index][0], points[index][1]);
    }
    void circle(float x, float y, float radius) {
        for (int index = 0; index < 12; ++index) {
            const auto a = static_cast<float>(index)*6.2831853f/12;
            const auto b = static_cast<float>(index+1)*6.2831853f/12;
            line(x+radius*std::cos(a), y+radius*std::sin(a), x+radius*std::cos(b), y+radius*std::sin(b));
        }
    }
};

struct ComposeHoveredBgm {
    std::string_view detail{};
    bool restart{};
    bool slice{};
};

template<class PaintT, class Draw>
void draw_indexed_region(const PaintT& paint,unsigned pass,
                                SDL_FRect region,Draw draw) {
    if (!paint.view->static_scene || pass==5) { draw(paint); return; }
    const double scale=compose_projection_y_scale(*paint.view,paint.viewport);
    const auto delta=region.y-paint.viewport.y;
    auto& storage = canvas_cache(paint.context).scratch;
    const static_paint_window_t projection{compose_document_viewport_origin(*paint.view),
                                            paint.view->viewport_height_pixels};
    const static_paint_window_t query{projection.origin+delta/scale,region.h/scale};
    storage.build(*paint.view,pass,query,projection);
    wormedit::ui::nuklear::compose_field(paint.context).account_tile_source(
        canvas_accounted_source_bytes(paint.context, *paint.view));
    if (pass == 6) {
        // The interval halo includes neighboring bodies, but direct projection
        // publishes timing markers only when their centers are in the viewport.
        std::erase_if(storage.view.timing_markers, [&](const auto& marker) {
            return marker.marker_y_pixels < 0 ||
                   marker.marker_y_pixels > storage.view.viewport_height_pixels;
        });
    }
    auto indexed=paint; indexed.view=&storage.view;
    draw(indexed);
}

template<class PaintT, class Draw>
void prepare_compose_tiles(const PaintT& paint,unsigned pass,
                                  const wormedit::ui::field::tile_request_t& request,Draw draw) {
    if (!paint.view->static_scene) return;
    const double scale=compose_projection_y_scale(*paint.view,paint.viewport);
    // Integer staging keeps legacy truncation in the positive screen-coordinate
    // domain. The tile rasterizer translates geometry and clips back afterward.
    constexpr SDL_FPoint raster_origin{0,4096};
    paint_field(paint.context).prepare_tiles(request,
        paint.view->static_scene_covered_begin_pixels*scale,
        paint.view->static_scene_covered_end_pixels*scale,
        canvas_accounted_source_bytes(paint.context, *paint.view),
        [&](auto& renderer,double origin) {
            tile_renderer_scope_t scoped(renderer);
            // A geometry halo prevents tile-edge clipping from changing authored
            // arrow centers or clamped timing marker bodies before raster cropping.
            const auto halo=std::max(96.0f,paint.viewport.w*.5f);
            auto& storage = canvas_cache(paint.context).scratch;
            const static_paint_window_t window{(origin-halo)/scale,(512+2*halo)/scale};
            storage.build(*paint.view,pass,window,window);
            wormedit::ui::nuklear::compose_field(paint.context).account_tile_source(
                canvas_accounted_source_bytes(paint.context, *paint.view));
            auto prepared=paint;
            storage.view.hover_note_visible=false;
            prepared.view=&storage.view;
            const auto staged=renderer.viewport();
            prepared.viewport=nk_rect(staged.x,staged.y-halo,paint.viewport.w,512+2*halo);
            prepared.rail=nk_rect(staged.x,staged.y-halo,paint.rail.w,512+2*halo);
            draw(prepared);
        },raster_origin);
}

template<class PaintT, class Draw>
void draw_static_tile_region(const PaintT& paint,unsigned pass,
                                    SDL_FRect region,
                                    const wormedit::ui::field::tile_request_t& base,
                                    bool indexed,bool capture,Draw draw) {
    auto& field=paint_field(paint.context);
    const auto previous=field.push_clip(region);
    const auto first=field.indices().size();
    if (indexed) draw_indexed_region(paint,pass,region,draw);
    else draw(paint);
    if (capture) {
        auto strip=base;
        strip.origin+=region.y-base.viewport.y;
        strip.viewport=region;
        field.capture_tiles(strip,first);
    }
    field.pop_clip(previous);
}

// Ready intersections and missing strips occupy disjoint clips in the same pass.
// Dynamic selection/hover paths keep their original per-object draw order.
template<class PaintT, class Draw>
void draw_compose_cached_pass(const PaintT& paint, unsigned pass,
                                    bool scrolling, bool dynamic, Draw draw,
                                    std::span<const SDL_FRect> holes={}) {
    if (dynamic || !paint_field(paint.context).can_retain_tiles()) {
        const static_draw_work_scope_t measured{paint.context, pass, static_draw_kind_t::direct};
        draw(paint);
        return;
    }
    auto& field=paint_field(paint.context);
    auto request=compose_tile_request(paint,pass,scrolling);
    const auto base_request=request;
    const bool retained=scrolling && paint.view->static_scene;
    const double scale=compose_projection_y_scale(*paint.view,paint.viewport);
    const auto guard_size=pass==9 ? paint_indices(paint.context).glyph_guard*scale : 32.0;
    if (scrolling && pass!=2 && guard_size>=request.viewport.h*.5) {
        const static_draw_work_scope_t measured{paint.context, pass, static_draw_kind_t::direct};
        draw(paint); return;
    }
    if (retained) {
        const static_draw_work_scope_t measured{paint.context, pass, static_draw_kind_t::preparation};
        prepare_compose_tiles(paint,pass,request,draw);
    }
    if (scrolling && has_compose_pass_edge_guard(pass,retained)) {
        const auto guard=static_cast<float>(guard_size);
        const auto top=std::ceil(request.viewport.y+guard);
        const auto bottom=std::floor(request.viewport.y+request.viewport.h-guard);
        for (const auto region:std::array<SDL_FRect,2>{{
            {request.viewport.x,request.viewport.y,request.viewport.w,top-request.viewport.y},
            {request.viewport.x,bottom,request.viewport.w,
                request.viewport.y+request.viewport.h-bottom}}}) {
            for (const auto outside:wormedit::ui::field::subtract_rectangles(region,holes)) {
                const static_draw_work_scope_t measured{paint.context, pass, static_draw_kind_t::guard};
                draw_static_tile_region(paint,pass,outside,base_request,retained,false,draw);
            }
        }
        request.origin+=top-request.viewport.y;
        request.viewport.y=top;
        request.viewport.h=bottom-top;
    }
    bool ready{};
    {
        const static_draw_work_scope_t measured{paint.context, pass, static_draw_kind_t::composite};
        ready = field.composite_tiles(request,holes);
    }
    if (!ready) {
        for (const auto missing:field.missing_tiles(request)) {
            for (const auto region:wormedit::ui::field::subtract_rectangles(missing,holes)) {
                const static_draw_work_scope_t measured{paint.context, pass, static_draw_kind_t::missing};
                draw_static_tile_region(paint,pass,region,base_request,retained,!retained,draw);
            }
        }
    }
    for (const auto hole:holes) {
        const static_draw_work_scope_t measured{paint.context, pass, static_draw_kind_t::hole};
        const auto previous=field.push_clip(hole);
        draw_indexed_region(paint,pass,hole,draw);
        field.pop_clip(previous);
    }
}

}  // namespace compose_canvas_internal
