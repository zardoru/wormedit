#include "ui/nuklear/audio/player_preview.h"
#include "ui/field/field_motion.h"
#include "ui/nuklear/compose/compose_screen_point.h"
#include "ui/nuklear/audio/player_preview_texture.h"
#include "ui/nuklear/render/arrow_glyph.h"
#include "ui/nuklear/render/scroll_motion.h"
#include "ui/nuklear/render/shape_slide.h"

#include "wormedit/nuklear_config.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "ui/nuklear/chrome/chrome.h"
#include "ui/nuklear/chrome/content_layout.h"
#include "ui/nuklear/render/theme.h"
#include "ui/nuklear/chrome/ui_metrics.h"

namespace {

auto rect_valid(const wormedit::rect_t* rect, const wormedit::ui::player_preview_view_t* view) -> bool {
    constexpr double geometry_limit = 10'000'000.0;
    return rect && view && std::isfinite(rect->left) && std::isfinite(rect->top) &&
           std::isfinite(rect->right) && std::isfinite(rect->bottom) && rect->right >= rect->left &&
           rect->bottom >= rect->top && std::abs(rect->left) <= geometry_limit &&
           std::abs(rect->top) <= geometry_limit && std::abs(rect->right) <= geometry_limit &&
           std::abs(rect->bottom) <= geometry_limit;
}

auto screen_rect(const wormedit::rect_t* source, const wormedit::ui::player_preview_view_t* view,
                 struct nk_rect viewport) -> struct nk_rect {
    const auto scale_x = wormedit::ui::screen_per_view_pixel_x(viewport, view->viewport_width_pixels);
    const auto scale_y = wormedit::ui::screen_per_view_pixel_y(viewport, view->viewport_height_pixels);
    return nk_rect(viewport.x + static_cast<float>(source->left) * scale_x,
                   viewport.y + static_cast<float>(source->top) * scale_y,
                   static_cast<float>(source->right - source->left) * scale_x,
                   static_cast<float>(source->bottom - source->top) * scale_y);
}

// Compose's arrow artwork: a square as wide as the head, centered on it, never stretched to the
// head's height.
auto preview_arrow_points(struct nk_rect bounds, std::uint8_t glyph) -> std::array<float, 14> {
    const auto authored = wormedit::ui::arrow_polygon(glyph, bounds.x,
                                                      bounds.y + (bounds.h - bounds.w) * 0.5f, bounds.w);
    std::array<float, 14> points{};
    for (std::size_t index = 0; index < authored.size(); ++index) {
        points[index * 2] = authored[index].x;
        points[index * 2 + 1] = authored[index].y;
    }
    return points;
}

// The arrow outline is concave, so it is filled as its convex head and stem; the center panel's
// diamond is already convex.
void fill_preview_arrow(struct nk_command_buffer* canvas, const std::array<float, 14>& points,
                        std::uint8_t glyph, struct nk_color color) {
    if (glyph == wormedit::ui::last_arrow_glyph) {
        nk_fill_polygon(canvas, points.data(), 7, color);
        return;
    }
    nk_fill_triangle(canvas, points[0], points[1], points[2], points[3], points[12], points[13], color);
    nk_fill_polygon(canvas, points.data() + 4, 4, color);
}

void draw_glyph(struct nk_command_buffer* canvas, struct nk_rect bounds, std::uint8_t glyph,
                struct nk_color color) {
    if (wormedit::ui::is_arrow_glyph(glyph)) {
        fill_preview_arrow(canvas, preview_arrow_points(bounds, glyph), glyph, color);
        return;
    }
    nk_fill_rect(canvas, bounds, glyph == 1 ? 2.0f : 0.0f, color);
}

// Arrows are outlined along their artwork; bars and squares along their rectangle.
void stroke_glyph(struct nk_command_buffer* canvas, struct nk_rect bounds, std::uint8_t glyph,
                  float radius, float thickness, struct nk_color color) {
    if (wormedit::ui::is_arrow_glyph(glyph)) {
        const auto points = preview_arrow_points(bounds, glyph);
        nk_stroke_polygon(canvas, points.data(), 7, thickness, color);
        return;
    }
    nk_stroke_rect(canvas, bounds, radius, thickness, color);
}

} // namespace

namespace {

auto player_preview_header_valid(const wormedit::ui::player_preview_view_t* view) -> bool {
    if (!view || view->skin < wormedit::player_preview_skin_t::neutral ||
        view->skin > wormedit::player_preview_skin_t::squared ||
        view->layout > wormedit::player_preview_layout_t::focus ||
        view->content > wormedit::player_preview_content_t::bga_only ||
        view->bga_side > wormedit::player_preview_bga_side_t::right ||
        view->visual_fit < wormedit::visual_fit_policy_t::stretch ||
        view->visual_fit > wormedit::visual_fit_policy_t::cover) {
        return false;
    }
    return true;
}

auto player_preview_storage_valid(const wormedit::ui::player_preview_view_t& view) -> bool {
    if (!view.visible) return true;
    return std::isfinite(view.viewport_width_pixels) && view.viewport_width_pixels > 0.0 &&
        std::isfinite(view.viewport_height_pixels) && view.viewport_height_pixels > 0.0 &&
        view.visual_layers.size() <= wormedit::ui::player_preview_visual_layer_limit &&
        (view.scene_available || !view.status_text.empty()) &&
        (!view.scene_available || (bool(view.project_id) && view.document_revision != 0));
}

auto player_preview_geometry_valid(const wormedit::ui::player_preview_view_t& view) -> bool {
    for (std::size_t index = 0; index < view.lanes.size(); ++index)
        if (!view.lanes[index].lane_id || !rect_valid(&view.lanes[index].bounds, &view))
            return false;
    for (std::size_t index = 0; index < view.receptors.size(); ++index)
        if (!view.receptors[index].lane_id ||
            !rect_valid(&view.receptors[index].bounds, &view)) return false;
    for (std::size_t index = 0; index < view.hold_bodies.size(); ++index)
        if (!view.hold_bodies[index].note_id ||
            !rect_valid(&view.hold_bodies[index].bounds, &view)) return false;
    for (std::size_t index = 0; index < view.note_endpoints.size(); ++index)
        if (!view.note_endpoints[index].note_id ||
            !rect_valid(&view.note_endpoints[index].bounds, &view)) return false;
    return true;
}

auto preview_image_payload_valid(bool ready, bool pending, bool is_visual,
                                 std::uint64_t content_id, std::uint32_t width,
                                 std::uint32_t height, const std::uint8_t* pixels,
                                 std::size_t byte_count) -> bool {
    if (ready) return is_visual && !pending && (content_id != 0 || is_visual) && width != 0 &&
                      height != 0 && width <= WORM_UI_PLAYER_PREVIEW_IMAGE_MAX_DIMENSION &&
                      height <= WORM_UI_PLAYER_PREVIEW_IMAGE_MAX_DIMENSION && pixels &&
                      width <= SIZE_MAX / height / 4U &&
                      byte_count == static_cast<std::size_t>(width) * height * 4U;
    return content_id == 0 && width == 0 && height == 0 && pixels == nullptr && byte_count == 0;
}

auto preview_video_clock_valid(const wormedit::ui::player_preview_visual_layer_view_t& layer,
                               const wormedit::ui::player_preview_view_t& view) -> bool {
    if (layer.video_clock_ready)
        return layer.kind == wormedit::visual_event_kind_t::video &&
               layer.video_time_denominator != 0 &&
               layer.video_elapsed_sample_frames == view.sample_frame - layer.event_sample_frame;
    return layer.video_elapsed_sample_frames == 0 && layer.video_time_numerator == 0 &&
           layer.video_time_denominator == 0;
}

auto preview_visual_layer_valid(const wormedit::ui::player_preview_visual_layer_view_t& layer,
                                const wormedit::ui::player_preview_view_t& view) -> bool {
    if (!layer.object_id || !layer.resource_id ||
        layer.event_sample_frame > view.sample_frame ||
        layer.kind < wormedit::visual_event_kind_t::background ||
        layer.kind > wormedit::visual_event_kind_t::layer2 ||
        layer.diagnostic < wormedit::ui::player_preview_visual_diagnostic_t::none ||
        layer.diagnostic > wormedit::ui::player_preview_visual_diagnostic_t::video_decode_failed ||
        !preview_video_clock_valid(layer, view) ||
        (layer.video_frame && (layer.kind != wormedit::visual_event_kind_t::video ||
                               !layer.video_clock_ready)) ||
        (layer.static_image && layer.video_frame)) return false;
    const auto is_visual = layer.static_image || layer.video_frame;
    if (!preview_image_payload_valid(layer.image_ready, layer.image_pending, is_visual,
                                     layer.image_content_id, layer.image_width,
                                     layer.image_height, layer.rgba_pixels.data(),
                                     layer.rgba_pixels.size())) return false;
    if (layer.diagnostic == wormedit::ui::player_preview_visual_diagnostic_t::none)
        return layer.diagnostic_text.empty();
    if (!layer.video_frame || layer.diagnostic_text.empty() || layer.image_ready) return false;
    if (layer.diagnostic == wormedit::ui::player_preview_visual_diagnostic_t::video_frame_late)
        return layer.image_pending;
    if (layer.diagnostic == wormedit::ui::player_preview_visual_diagnostic_t::video_decode_failed)
        return !layer.image_pending;
    return false;
}

auto player_preview_visual_layers_valid(const wormedit::ui::player_preview_view_t& view) -> bool {
    for (std::size_t index = 0; index < view.visual_layers.size(); ++index)
        if (!preview_visual_layer_valid(view.visual_layers[index], view)) return false;
    return true;
}

auto player_preview_storyboard_sprite_valid(const wormedit::ui::player_preview_storyboard_sprite_view_t& sprite)
    -> bool {
    if (sprite.stable_id == 0 || sprite.layer_order > 4 || !std::isfinite(sprite.x) ||
        !std::isfinite(sprite.y) || !std::isfinite(sprite.origin_x) || sprite.origin_x < 0.0 ||
        sprite.origin_x > 1.0 || !std::isfinite(sprite.origin_y) || sprite.origin_y < 0.0 ||
        sprite.origin_y > 1.0 || !std::isfinite(sprite.scale_x) ||
        !std::isfinite(sprite.scale_y) || !std::isfinite(sprite.rotation_radians) ||
        !std::isfinite(sprite.opacity) || !std::isfinite(sprite.red) ||
        !std::isfinite(sprite.green) || !std::isfinite(sprite.blue)) return false;
    return preview_image_payload_valid(sprite.image_ready, sprite.image_pending,
                                       bool(sprite.resource_id), sprite.image_content_id,
                                       sprite.image_width, sprite.image_height, sprite.rgba_pixels.data(),
                                       sprite.rgba_pixels.size());
}

auto player_preview_storyboards_valid(const wormedit::ui::player_preview_view_t& view) -> bool {
    for (std::size_t index = 0; index < view.storyboard_sprites.size(); ++index)
        if (!player_preview_storyboard_sprite_valid(view.storyboard_sprites[index])) return false;
    return true;
}

} // namespace

int worm_ui_nuklear_player_preview_view_valid(const wormedit::ui::player_preview_view_t* view) {
    if (!player_preview_header_valid(view)) return 0;
    if (!view->visible) return 1;
    return player_preview_storage_valid(*view) && player_preview_geometry_valid(*view) &&
           player_preview_visual_layers_valid(*view) && player_preview_storyboards_valid(*view);
}

namespace {

struct PreviewCanvas {
    struct nk_context* context;
    struct SDL_Renderer* renderer;
    const wormedit::ui::player_preview_view_t* view;
    struct nk_rect viewport;
    // Where the note field and the BGA are drawn inside `viewport`. They coincide in the floating
    // window; elsewhere the field keeps the scene's aspect ratio so notes keep their proportions.
    struct nk_rect field;
    struct nk_rect bga;
    bool draw_field{true};
    // The field scrolls from frame to frame, so its shapes are drawn between whole pixels.
    bool moving{};
};

// The edge that says where a scrolling shape is. The other one follows at a whole height, so a
// shape never changes size while it moves.
enum class shape_anchor_t : std::uint8_t { top, bottom };

// Draws one shape of the scrolling field with `draw(rect)`.
template <typename Draw>
void draw_scrolling(struct nk_command_buffer* target, const PreviewCanvas& canvas, struct nk_rect rect,
                    shape_anchor_t anchor, Draw draw) {
    if (!canvas.moving) {
        draw(rect);
        return;
    }
    // Nuklear drops fractions; this part keeps 14 from arriving as 13.99999.
    const auto height = std::floor(rect.h + 1.0f / 512);
    const auto edge = anchor == shape_anchor_t::top ? rect.y : rect.y + rect.h;
    const wormedit::ui::nuklear::shape_slide_t slide{target, edge};
    rect.y = std::floor(edge) - (anchor == shape_anchor_t::top ? 0.0f : height);
    rect.h = height;
    draw(rect);
}

auto aspect_field_width(const wormedit::ui::player_preview_view_t& view, float height) -> float {
    return height * static_cast<float>(view.viewport_width_pixels / view.viewport_height_pixels);
}

auto make_preview_canvas(struct nk_context* context, struct SDL_Renderer* renderer,
                         const wormedit::ui::player_preview_view_t* view, struct nk_rect area)
    -> PreviewCanvas {
    PreviewCanvas canvas{context, renderer, view, area, area, area, true};
    if (view->content == wormedit::player_preview_content_t::bga_only) {
        canvas.draw_field = false;
        return canvas;
    }
    if (view->layout == wormedit::player_preview_layout_t::floating) {
        // The field keeps the scene's aspect ratio, so DP and SP lanes are never squeezed.
        const auto scene_aspect = aspect_field_width(*view, 1.0f);
        const auto fit_width = std::min(area.w, area.h * scene_aspect);
        const auto fit_height = scene_aspect > 0.0f ? fit_width / scene_aspect : area.h;
        canvas.field = nk_rect(area.x + (area.w - fit_width) * 0.5f, area.y, fit_width, fit_height);
        return canvas;
    }
    const auto scene_aspect = aspect_field_width(*view, 1.0f);
    // The height always follows the final width, so a narrow window shrinks the field instead of
    // stretching it.
    const auto field_width = std::min(area.w, area.h * scene_aspect);
    if (view->layout == wormedit::player_preview_layout_t::focus) {
        const auto focus_height = scene_aspect > 0.0f ? field_width / scene_aspect : area.h;
        canvas.field = nk_rect(area.x + (area.w - field_width) * 0.5f,
                               area.y + (area.h - focus_height) * 0.5f, field_width, focus_height);
        return canvas;
    }
    // Tall windows: keep a quarter of the width for the BGA and shrink the field in proportion.
    const auto full_width = std::min(field_width, area.w * 0.75f);
    const auto full_height = scene_aspect > 0.0f ? full_width / scene_aspect : area.h;
    const auto bga_width = std::max(0.0f, area.w - full_width);
    const auto bga_right = view->bga_side == wormedit::player_preview_bga_side_t::right;
    canvas.field = nk_rect(bga_right ? area.x : area.x + bga_width,
                           area.y + (area.h - full_height) * 0.5f, full_width, full_height);
    canvas.bga = nk_rect(bga_right ? area.x + full_width : area.x, area.y, bga_width, area.h);
    return canvas;
}

// Corner rounding of note and receptor outlines; the Square skin has none.
auto preview_outline_radius(const wormedit::ui::player_preview_view_t& view, float rounded) -> float {
    return view.skin == wormedit::player_preview_skin_t::squared ? 0.0f : rounded;
}

// The four skins, layouts, contents and BGA sides, in the order of their enum values.
constexpr const char* skin_labels[] = {"Rounded", "Mania", "Arrows", "Square"};
constexpr const char* layout_labels[] = {"Window", "Full screen", "Focus"};
constexpr const char* content_labels[] = {"Play", "BGA only"};
constexpr const char* side_labels[] = {"BGA left", "BGA right"};
constexpr const char* color_labels[] = {"Layout", "Layers", "Snap"};

auto preview_settings_of(const wormedit::ui::player_preview_view_t& view)
    -> wormedit::player_preview_settings_t {
    wormedit::player_preview_settings_t settings{view.skin};
    settings.layout = view.layout;
    settings.content = view.content;
    settings.bga_side = view.bga_side;
    settings.color_view = view.color_view;
    settings.zoom = view.zoom;
    settings.show_state_layers = view.show_state_layers;
    return settings;
}

struct PreviewControls {
    struct nk_context* context;
    const wormedit::ui::player_preview_view_t* view;
    WormUiWorkspaceActionKind* kind;
    wormedit::player_preview_settings_t* request;
    wormedit::player_preview_settings_t chosen;
    bool changed{};

    template <typename Value, std::size_t Count>
    void segmented(const char* const (&labels)[Count], Value& field) {
        const auto selected = static_cast<int>(field);
        const auto picked = wormedit::ui::chrome::Segmented{labels, static_cast<int>(Count), selected}
                                .render(context);
        if (picked != selected) {
            field = static_cast<Value>(picked);
            changed = true;
        }
    }

    void state_layers_checkbox() {
        namespace chrome = wormedit::ui::chrome;
        const auto state = chosen.show_state_layers ? chrome::CheckState::on : chrome::CheckState::off;
        if (chrome::Checkbox{"Miss", state,
                             "Show the miss (poor) image and the storyboard Fail/Pass layers"}
                .render(context)) {
            chosen.show_state_layers = !chosen.show_state_layers;
            changed = true;
        }
    }

    void hide_button() {
        if (wormedit::ui::chrome::button_label(context, "Hide") && kind &&
            *kind == WORM_UI_WORKSPACE_ACTION_NONE)
            *kind = WORM_UI_WORKSPACE_ACTION_TOGGLE_PLAYER_PREVIEW;
    }

    // Zoom steps multiply the scale by this factor each.
    static constexpr double zoom_step = 1.15;

    void zoom_by(double steps) {
        const auto next = wormedit::player_preview_settings_t::clamp_zoom(
            chosen.zoom * std::pow(zoom_step, steps));
        if (next != chosen.zoom) {
            chosen.zoom = next;
            changed = true;
        }
    }

    void zoom_out_button() {
        if (wormedit::ui::chrome::button_label(context, "-")) zoom_by(-1.0);
    }

    // Shows the current percentage; a click resets to 100%.
    void zoom_reset_button() {
        char label[16]{};
        std::snprintf(label, sizeof(label), "%d%%", static_cast<int>(std::lround(chosen.zoom * 100.0)));
        if (wormedit::ui::chrome::button_label(context, label) && chosen.zoom != 1.0) {
            chosen.zoom = 1.0;
            changed = true;
        }
    }

    void zoom_in_button() {
        if (wormedit::ui::chrome::button_label(context, "+")) zoom_by(1.0);
    }

    void publish() const {
        if (changed && kind && *kind == WORM_UI_WORKSPACE_ACTION_NONE && request) {
            *kind = WORM_UI_WORKSPACE_ACTION_SET_PLAYER_PREVIEW_SETTINGS;
            *request = chosen;
        }
    }
};

void render_preview_controls(struct nk_context* context,
                             const wormedit::ui::player_preview_view_t* view,
                             WormUiWorkspaceActionKind* kind,
                             wormedit::player_preview_settings_t* settings_request,
                             double wheel_zoom_steps) {
    PreviewControls controls{context, view, kind, settings_request, preview_settings_of(*view)};
    if (wheel_zoom_steps != 0.0) controls.zoom_by(wheel_zoom_steps);
    const auto compact = view->layout != wormedit::player_preview_layout_t::floating;
    if (compact) {
        // One row over the picture, so a full-screen preview keeps almost all of its height.
        nk_layout_row_begin(context, NK_DYNAMIC, wormedit::ui::metrics::control_compact, 10);
        nk_layout_row_push(context, 0.19f);
        controls.segmented(skin_labels, controls.chosen.skin);
        nk_layout_row_push(context, 0.17f);
        controls.segmented(layout_labels, controls.chosen.layout);
        nk_layout_row_push(context, 0.11f);
        controls.segmented(content_labels, controls.chosen.content);
        nk_layout_row_push(context, 0.12f);
        controls.segmented(side_labels, controls.chosen.bga_side);
        nk_layout_row_push(context, 0.13f);
        controls.segmented(color_labels, controls.chosen.color_view);
        nk_layout_row_push(context, 0.04f);
        controls.zoom_out_button();
        nk_layout_row_push(context, 0.06f);
        controls.zoom_reset_button();
        nk_layout_row_push(context, 0.04f);
        controls.zoom_in_button();
        nk_layout_row_push(context, 0.06f);
        controls.state_layers_checkbox();
        nk_layout_row_push(context, 0.06f);
        controls.hide_button();
        nk_layout_row_end(context);
    } else {
        nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 1);
        controls.segmented(skin_labels, controls.chosen.skin);
        nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 1);
        controls.segmented(layout_labels, controls.chosen.layout);
        nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 1);
        controls.segmented(color_labels, controls.chosen.color_view);
        // Play/BGA only needs room for both labels; Miss and Hide share the rest.
        static constexpr float content_row[] = {0.5f, 0.25f, 0.25f};
        nk_layout_row(context, NK_DYNAMIC, wormedit::ui::metrics::control_compact, 3, content_row);
        controls.segmented(content_labels, controls.chosen.content);
        controls.state_layers_checkbox();
        controls.hide_button();
        nk_layout_row_dynamic(context, wormedit::ui::metrics::control_compact, 3);
        controls.zoom_out_button();
        controls.zoom_reset_button();
        controls.zoom_in_button();
    }
    controls.publish();
}

const char* preview_visual_label(wormedit::visual_event_kind_t kind) {
    switch (kind) {
    case wormedit::visual_event_kind_t::background: return "Background";
    case wormedit::visual_event_kind_t::poor: return "Poor";
    case wormedit::visual_event_kind_t::layer: return "Layer";
    case wormedit::visual_event_kind_t::layer2: return "Layer 2";
    case wormedit::visual_event_kind_t::video: return "Video";
    case wormedit::visual_event_kind_t::storyboard: return "Storyboard";
    }
    return "Visual";
}

const char* preview_image_state(const wormedit::ui::player_preview_visual_layer_view_t& layer) {
    if (layer.image_ready) return " · RGBA ready";
    if (layer.diagnostic == wormedit::ui::player_preview_visual_diagnostic_t::video_frame_late)
        return " · late frame";
    if (layer.diagnostic == wormedit::ui::player_preview_visual_diagnostic_t::video_decode_failed)
        return " · decode failed";
    if (layer.image_pending) return " · loading";
    if (layer.static_image || layer.video_frame) return " · unavailable";
    return "";
}

void render_preview_visual_layer(struct nk_context* context,
                                 const wormedit::ui::player_preview_visual_layer_view_t& layer) {
    nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 1);
    const auto* label = preview_visual_label(layer.kind);
    const auto* image_state = preview_image_state(layer);
    if (layer.video_clock_ready) {
        nk_labelf(context, NK_TEXT_LEFT, "%s resource %llu · t=%llu/%u s%s", label,
                  static_cast<unsigned long long>(layer.resource_id.value),
                  static_cast<unsigned long long>(layer.video_time_numerator),
                  layer.video_time_denominator, image_state);
    } else {
        nk_labelf(context, NK_TEXT_LEFT, "%s resource %llu%s", label,
                  static_cast<unsigned long long>(layer.resource_id.value), image_state);
    }
    if (layer.diagnostic != wormedit::ui::player_preview_visual_diagnostic_t::none) {
        nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 1);
        nk_labelf(context, NK_TEXT_LEFT, "Event %llu: %s",
                  static_cast<unsigned long long>(layer.object_id.value), layer.diagnostic_text.data());
    }
}

void render_preview_status(struct nk_context* context,
                           const wormedit::ui::player_preview_view_t* view) {
    nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 1);
    if (!view->scene_available) {
        nk_label(context, !view->status_text.empty() ? view->status_text.c_str() : "Preview unavailable",
                 NK_TEXT_LEFT);
    } else {
        nk_labelf(context, NK_TEXT_LEFT, "Frame %llu · %zu notes · %zu sprites%s%s",
                  static_cast<unsigned long long>(view->sample_frame),
                  view->note_endpoints.size(), view->storyboard_sprites.size(),
                  view->pre_zero ? " · count-in" : "",
                  view->split_stage ? " · split stage" : "");
    }
    for (std::size_t index = 0; index < view->visual_layers.size(); ++index)
        render_preview_visual_layer(context, view->visual_layers[index]);
}

void merge_preview_result(worm_ui_nuklear_preview_visual_result_t& result,
                          const worm_ui_nuklear_preview_visual_result_t& additional) {
    result.drew_image = result.drew_image || additional.drew_image;
    if (result.first_failure == worm_ui_nuklear_preview_visual_failure_t::none &&
        additional.first_failure != worm_ui_nuklear_preview_visual_failure_t::none) {
        result.first_failed_resource_id = additional.first_failed_resource_id;
        result.first_failure = additional.first_failure;
    }
    result.failure_count += additional.failure_count;
}

void draw_preview_lanes(const PreviewCanvas& canvas, bool background_visible) {
    const auto* view = canvas.view;
    for (std::size_t index = 0; index < view->lanes.size(); ++index) {
        const auto rect = screen_rect(&view->lanes[index].bounds, view, canvas.field);
        // Compose's lane colors, so wide keyboard layouts read the same way here.
        const auto& lane = view->lanes[index];
        const auto key = wormedit::ui::theme::compose_key_color(lane.key_color, lane.lane_id);
        auto fill = (lane.display_order & 1U) != 0 ? key.lane_alternate : key.lane;
        if (background_visible) fill.a = 196;
        nk_fill_rect(canvas.context ? nk_window_get_canvas(canvas.context) : nullptr, rect, 0.0f, fill);
        nk_stroke_rect(nk_window_get_canvas(canvas.context), rect, 0.0f, 1.0f,
                       nk_rgb(67, 76, 96));
    }
}

auto preview_snap_color(std::uint64_t row, std::uint64_t period) -> struct nk_color {
    const auto color = wormedit::ui::arrow_snap_color(wormedit::ui::note_snap_class(row, period));
    return nk_rgb(color.r, color.g, color.b);
}

// Notes and holds are colored as Compose does for the chosen view: the lane's key color, the
// semantic layer, or the snap class. Anything without a color of its own keeps the default.
auto preview_note_color(const wormedit::ui::player_preview_note_view_t& note,
                        wormedit::player_preview_color_view_t color_view) -> struct nk_color {
    const auto fallback = note.tail ? nk_rgb(114, 205, 220) : nk_rgb(231, 184, 86);
    if (color_view == wormedit::player_preview_color_view_t::snap)
        return preview_snap_color(note.grid_row, note.grid_period);
    if (color_view == wormedit::player_preview_color_view_t::layers)
        return note.semantic_color_visible
                   ? nk_rgba(note.semantic_red, note.semantic_green, note.semantic_blue,
                             note.semantic_alpha)
                   : fallback;
    const auto key = wormedit::ui::theme::compose_key_color(note.key_color, note.lane_id);
    if (!key.has_color) return fallback;
    return note.tail ? key.long_note.value_or(key.note) : key.note;
}

auto preview_hold_color(const wormedit::ui::player_preview_hold_view_t& hold,
                        wormedit::player_preview_color_view_t color_view) -> struct nk_color {
    const auto fallback = nk_rgb(75, 148, 189);
    if (color_view == wormedit::player_preview_color_view_t::snap)
        return preview_snap_color(hold.grid_row, hold.grid_period);
    if (color_view == wormedit::player_preview_color_view_t::layers)
        return hold.semantic_color_visible
                   ? nk_rgba(hold.semantic_red, hold.semantic_green, hold.semantic_blue,
                             hold.semantic_alpha)
                   : fallback;
    const auto key = wormedit::ui::theme::compose_key_color(hold.key_color, hold.lane_id);
    return key.has_color ? key.hold_body : fallback;
}

void draw_preview_holds(struct nk_command_buffer* target, const PreviewCanvas& canvas) {
    // The head ends under its note, or under the receptor while the hold is held.
    const auto tail = canvas.view->downscroll ? shape_anchor_t::top : shape_anchor_t::bottom;
    for (std::size_t index = 0; index < canvas.view->hold_bodies.size(); ++index) {
        const auto& hold = canvas.view->hold_bodies[index];
        const auto color = preview_hold_color(hold, canvas.view->color_view);
        draw_scrolling(target, canvas, screen_rect(&hold.bounds, canvas.view, canvas.field), tail,
                       [&](struct nk_rect rect) { nk_fill_rect(target, rect, 0.0f, color); });
    }
}

// Measure heads span the whole field; the first row of the measure gets the brighter line.
void draw_preview_measure_lines(struct nk_command_buffer* target, const PreviewCanvas& canvas) {
    const auto scale = wormedit::ui::screen_per_view_pixel_y(canvas.field, canvas.view->viewport_height_pixels);
    for (const auto& line : canvas.view->measure_lines) {
        const auto y = canvas.field.y + static_cast<float>(line.y_pixels) * scale;
        draw_scrolling(target, canvas, nk_rect(canvas.field.x, y, canvas.field.w, 0.0f), shape_anchor_t::top,
                       [&](struct nk_rect rect) {
                           nk_stroke_line(target, rect.x, rect.y, rect.x + rect.w, rect.y, 1.5f,
                                          nk_rgba(210, 220, 240, 150));
                       });
    }
}

void draw_preview_receptors(struct nk_command_buffer* target, const PreviewCanvas& canvas) {
    for (std::size_t index = 0; index < canvas.view->receptors.size(); ++index) {
        const auto& receptor = canvas.view->receptors[index];
        const auto rect = screen_rect(&receptor.bounds, canvas.view, canvas.field);
        const auto glyph = static_cast<std::uint8_t>(receptor.glyph);
        draw_glyph(target, rect, glyph, nk_rgb(94, 108, 137));
        stroke_glyph(target, rect, glyph, preview_outline_radius(*canvas.view, 2.0f), 1.5f, nk_rgb(218, 226, 242));
    }
}

void draw_preview_notes(struct nk_command_buffer* target, const PreviewCanvas& canvas) {
    for (std::size_t index = 0; index < canvas.view->note_endpoints.size(); ++index) {
        const auto& note = canvas.view->note_endpoints[index];
        const auto glyph = static_cast<std::uint8_t>(note.glyph);
        const auto draw_note = [&](struct nk_rect rect) {
            draw_glyph(target, rect, glyph, preview_note_color(note, canvas.view->color_view));
            // Compose outlines arrow notes in dark ink and bar notes in light.
            stroke_glyph(target, rect, glyph, preview_outline_radius(*canvas.view, 1.5f), 1.0f,
                         wormedit::ui::is_arrow_glyph(glyph) ? nk_rgb(17, 24, 34) : nk_rgb(239, 245, 255));
        };
        draw_scrolling(target, canvas, screen_rect(&note.bounds, canvas.view, canvas.field), shape_anchor_t::top,
                       draw_note);
    }
}

void draw_preview_warning(struct nk_command_buffer* target, const PreviewCanvas& canvas,
                          const worm_ui_nuklear_preview_visual_result_t& result) {
    if (result.failure_count == 0 || !canvas.context->style.font) return;
    char warning[192]{};
    std::snprintf(warning, sizeof(warning), "Visual resource %llu: %s%s",
                  static_cast<unsigned long long>(result.first_failed_resource_id),
                  worm_ui_nuklear_preview_visual_failure_message(result.first_failure),
                  result.failure_count > 1 ? " (additional failures)" : "");
    const auto bounds = nk_rect(canvas.viewport.x + 6.0f, canvas.viewport.y + 6.0f,
                                std::max(1.0f, canvas.viewport.w - 12.0f), 22.0f);
    const auto background = nk_rgba(78, 25, 31, 232);
    nk_fill_rect(target, bounds, 2.0f, background);
    nk_draw_text(target, bounds, warning, static_cast<int>(std::strlen(warning)),
                 canvas.context->style.font, background, nk_rgb(255, 218, 222));
}

auto clip_to(struct nk_rect outer, struct nk_rect inner) -> struct nk_rect {
    const auto left = std::max(outer.x, inner.x);
    const auto top = std::max(outer.y, inner.y);
    const auto right = std::min(outer.x + outer.w, inner.x + inner.w);
    const auto bottom = std::min(outer.y + outer.h, inner.y + inner.h);
    return nk_rect(left, top, std::max(0.0f, right - left), std::max(0.0f, bottom - top));
}

void draw_preview_scene(const PreviewCanvas& canvas) {
    auto result = worm_ui_nuklear_draw_player_preview_visual_layers(
        nk_window_get_canvas(canvas.context), canvas.bga, canvas.renderer, canvas.view);
    auto* target = nk_window_get_canvas(canvas.context);
    // Storyboard sprites belong to the BGA panel: they never spill onto the note field.
    const auto field_clip = target->clip;
    nk_push_scissor(target, clip_to(field_clip, canvas.bga));
    merge_preview_result(result, worm_ui_nuklear_draw_player_preview_storyboard_sprites(
                                    target, canvas.bga, canvas.renderer, canvas.view, false));
    nk_push_scissor(target, field_clip);
    if (canvas.draw_field) {
        draw_preview_lanes(canvas, result.drew_image);
        draw_preview_measure_lines(target, canvas);
        draw_preview_holds(target, canvas);
        draw_preview_receptors(target, canvas);
        draw_preview_notes(target, canvas);
    }
    nk_push_scissor(target, clip_to(field_clip, canvas.bga));
    merge_preview_result(result, worm_ui_nuklear_draw_player_preview_storyboard_sprites(
                                    target, canvas.bga, canvas.renderer, canvas.view, true));
    nk_push_scissor(target, field_clip);
    draw_preview_warning(target, canvas, result);
}

void draw_preview_canvas(struct nk_context* context, struct SDL_Renderer* renderer,
                         const wormedit::ui::player_preview_view_t* view, struct nk_rect viewport) {
    auto* target = nk_window_get_canvas(context);
    if (!target) return;
    // Stay inside the window: a picture taller than what remains is cut at the window edge.
    const auto previous_clip = target->clip;
    nk_push_scissor(target, clip_to(previous_clip, viewport));
    nk_fill_rect(target, viewport, 2.0f, nk_rgb(14, 17, 24));
    static wormedit::ui::nuklear::scroll_motion_t motion;
    auto canvas = make_preview_canvas(context, renderer, view, viewport);
    canvas.moving = wormedit::ui::field::can_draw_between_pixels(renderer) &&
        motion.update({view->chart_id.value, view->zoom, static_cast<double>(view->sample_frame)});
    if (view->scene_available) draw_preview_scene(canvas);
    nk_push_scissor(target, previous_clip);
}

void render_preview_window_content(struct nk_context* context, struct SDL_Renderer* renderer,
                                   const wormedit::ui::player_preview_view_t* view,
                                   WormUiWorkspaceActionKind* kind,
                                   wormedit::player_preview_settings_t* settings_request,
                                   double wheel_zoom_steps) {
    render_preview_controls(context, view, kind, settings_request, wheel_zoom_steps);
    render_preview_status(context, view);
    struct nk_rect viewport{};
    // The picture takes what is left of the window as it is now, including after a resize.
    nk_layout_row_dynamic(context,
        wormedit::ui::layout::remaining_content_height(context, {.minimum = 180.0f, .include_spacing = true}), 1);
    if (nk_widget(&viewport, context) != NK_WIDGET_INVALID)
        draw_preview_canvas(context, renderer, view, viewport);
}

// Full-screen and focus layouts: the picture fills the window and one row of controls floats
// over its top edge.
// The footer gets the window's last row; the picture ends above it so the strip never covers it.
// The control row above is usually not full, so Nuklear's next-widget position would still point
// into it: a one-pixel row closes it before measuring what remains.
void render_preview_footer(struct nk_context* context, const worm_ui_nuklear_preview_footer_t& footer) {
    nk_layout_row_dynamic(context, 1.0f, 1);
    // nk_spacing on a full one-column row would open another row of the same height.
    nk_spacer(context);
    // The footer height includes the window's bottom padding, which the content region already
    // leaves out.
    const auto spacer = wormedit::ui::layout::remaining_content_height(
        context, {.minimum = 0.0f,
                  .reserved = footer.height - context->style.window.padding.y,
                  .include_spacing = true});
    nk_layout_row_dynamic(context, spacer, 1);
    nk_spacer(context);
    footer.render(context, footer.user);
}

void render_preview_immersive_content(struct nk_context* context, struct SDL_Renderer* renderer,
                                      const wormedit::ui::player_preview_view_t* view,
                                      WormUiWorkspaceActionKind* kind,
                                      wormedit::player_preview_settings_t* settings_request,
                                      struct nk_rect area, double wheel_zoom_steps,
                                      const worm_ui_nuklear_preview_footer_t* footer) {
    const bool has_footer = footer && footer->render && footer->height > 0.0f;
    auto picture = area;
    if (has_footer) picture.h = std::max(1.0f, area.h - footer->height);
    draw_preview_canvas(context, renderer, view, picture);
    render_preview_controls(context, view, kind, settings_request, wheel_zoom_steps);
    if (!view->scene_available) {
        nk_layout_row_dynamic(context, wormedit::ui::metrics::row_text, 1);
        nk_label(context, !view->status_text.empty() ? view->status_text.c_str() : "Preview unavailable",
                 NK_TEXT_LEFT);
    }
    if (has_footer) render_preview_footer(context, *footer);
}

} // namespace

void worm_ui_nuklear_render_player_preview(struct nk_context* context,
                                           struct SDL_Renderer* renderer,
                                           const wormedit::ui::player_preview_view_t* view,
                                           WormUiWorkspaceActionKind* kind,
                                           wormedit::player_preview_settings_t* settings_request,
                                           int window_width, int top_inset, int window_height,
                                           double wheel_zoom_steps,
                                           const worm_ui_nuklear_preview_footer_t* footer) {
    if (!context || !view || !view->visible) return;
    static constexpr const char* window_name = "Player preview";
    // The floating window keeps its own place while a full-window layout borrows the same window.
    static struct nk_rect floating_bounds{};
    static bool had_floating_bounds{};
    static bool was_immersive{};
    const auto immersive = view->layout != wormedit::player_preview_layout_t::floating;
    if (immersive) {
        // Below the title bar: SDL claims clicks in its drag zone before Nuklear sees them.
        const auto top = static_cast<float>(top_inset);
        const auto area = nk_rect(0.0f, top, static_cast<float>(window_width),
                                  std::max(1.0f, static_cast<float>(window_height) - top));
        nk_window_set_bounds(context, window_name, area);
        if (nk_begin(context, window_name, area, NK_WINDOW_NO_SCROLLBAR))
            render_preview_immersive_content(context, renderer, view, kind, settings_request, area,
                                             wheel_zoom_steps, footer);
        nk_end(context);
        was_immersive = true;
        return;
    }
    const auto panel_width = std::min(360.0f, std::max(260.0f, window_width * 0.32f));
    const auto panel_height = std::min(580.0f, std::max(300.0f, window_height - 90.0f));
    const auto default_bounds = nk_rect(static_cast<float>(window_width) - panel_width - 18.0f, 72.0f,
                                        panel_width, panel_height);
    if (was_immersive && had_floating_bounds) nk_window_set_bounds(context, window_name, floating_bounds);
    was_immersive = false;
    if (nk_begin(context, window_name, default_bounds,
                 NK_WINDOW_BORDER | NK_WINDOW_TITLE | NK_WINDOW_MOVABLE | NK_WINDOW_SCALABLE)) {
        render_preview_window_content(context, renderer, view, kind, settings_request, wheel_zoom_steps);
        floating_bounds = nk_window_get_bounds(context);
        had_floating_bounds = true;
    }
    nk_end(context);
}

bool worm_ui_nuklear_player_preview_covers_workspace(const wormedit::ui::player_preview_view_t& view) {
    return view.visible && view.layout != wormedit::player_preview_layout_t::floating;
}

void worm_ui_nuklear_shutdown_player_preview(void) {
    worm_ui_nuklear_shutdown_player_preview_textures();
}
