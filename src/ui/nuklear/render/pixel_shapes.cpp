#include "ui/nuklear/render/pixel_shapes.h"
#include "ui/nuklear/render/shape_slide.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <optional>
#include <span>

namespace wormedit::ui::nuklear {
namespace {
SDL_FPoint conversion_scale{1, 1};
// How the shape_slide_t whose shapes are being converted places them. All in pixels.
struct slide_t {
    float lead{};   // What rounding the whole position to a pixel would move it by.
    float offset{}; // From that pixel to where the shape is shown.

    static auto from_conversion() -> std::optional<slide_t> {
        const auto y = shape_slide_t::converting();
        if (!y) return std::nullopt;
        const auto whole = std::floor(*y) * conversion_scale.y;
        const auto pixel = std::round(whole);
        return slide_t{static_cast<float>(whole - pixel), static_cast<float>(*y * conversion_scale.y - pixel)};
    }
};
// SDL multiplies by the scale again, and its software renderer then drops the fractions of a box's
// corner and size. This part of a pixel keeps 37 from coming back as 36.99999 and landing on 36.
constexpr float rounding_guard = 1.0f / 1024;

template <typename Command> auto as(const nk_command& command) -> const Command& {
    return reinterpret_cast<const Command&>(command);
}

// Adds shapes to the draw list from interface units, in pixels.
struct pixel_pen_t {
    nk_draw_list* list;
    SDL_FPoint scale;
    std::optional<slide_t> slide{slide_t::from_conversion()};

    template <typename X, typename Y> [[nodiscard]] auto point(X x, Y y) const -> struct nk_vec2 {
        return nk_vec2(static_cast<float>(x) * scale.x,
                       static_cast<float>(y) * scale.y - (slide ? slide->lead : 0.0f));
    }
    [[nodiscard]] auto point(const struct nk_vec2i& at) const -> struct nk_vec2 { return point(at.x, at.y); }
    [[nodiscard]] auto length(float units) const -> float { return units * scale.y; }
    // Like browsers, a 1-unit border stays one solid pixel until two fit.
    [[nodiscard]] auto line_width(float units) const -> float {
        return std::max(1.0f, std::floor(length(units) + 0.01f));
    }
    template <typename Rect> [[nodiscard]] auto box(const Rect& rect) const -> struct nk_rect {
        const auto first = point(rect.x, rect.y), last = point(rect.x + rect.w, rect.y + rect.h);
        const auto left = std::round(first.x), top = std::round(first.y);
        return nk_rect(left, top, std::max(1.0f, std::round(last.x) - left), std::max(1.0f, std::round(last.y) - top));
    }

    // A square box ends exactly between pixels, so it needs no fade unless it slides.
    void fill_box(const struct nk_rect& at, nk_color color) const {
        const auto anti_aliasing = list->config.shape_AA;
        if (!slide) list->config.shape_AA = NK_ANTI_ALIASING_OFF;
        nk_draw_list_path_rect_to(list, nk_vec2(at.x, at.y),
                                  nk_vec2(at.x + at.w + rounding_guard, at.y + at.h + rounding_guard), 0);
        nk_draw_list_path_fill(list, color);
        list->config.shape_AA = anti_aliasing;
    }

    void draw(const nk_command_line& line) const {
        const auto a = point(line.begin), b = point(line.end);
        if (a.x != b.x && a.y != b.y) {
            nk_draw_list_stroke_line(list, a, b, line.color, length(line.line_thickness));
            return;
        }
        const auto width = line_width(line.line_thickness);
        const auto across = [&](float center) { return std::round(center - width * 0.5f); };
        const auto along = [](float from, float to) { return std::round(std::max(from, to)) - std::round(std::min(from, to)); };
        const auto rect = a.x == b.x
            ? nk_rect(across(a.x), std::round(std::min(a.y, b.y)), width, along(a.y, b.y))
            : nk_rect(std::round(std::min(a.x, b.x)), across(a.y), along(a.x, b.x), width);
        if (rect.w > 0 && rect.h > 0 && line.color.a) fill_box(rect, line.color);
    }
    void draw(const nk_command_rect& rect) const {
        if (!rect.w || !rect.h) return;
        const auto width = line_width(rect.line_thickness);
        auto inner = box(rect);
        inner = nk_rect(inner.x + width * 0.5f, inner.y + width * 0.5f, std::max(0.0f, inner.w - width),
                        std::max(0.0f, inner.h - width));
        nk_draw_list_stroke_rect(list, inner, rect.color,
                                 std::max(0.0f, length(rect.rounding) - width * 0.5f), width);
    }
    void draw(const nk_command_rect_filled& rect) const {
        if (!rect.w || !rect.h || !rect.color.a) return;
        if (rect.rounding) nk_draw_list_fill_rect(list, box(rect), rect.color, length(rect.rounding));
        else fill_box(box(rect), rect.color);
    }
    void draw(const nk_command_rect_multi_color& rect) const {
        if (rect.w && rect.h)
            nk_draw_list_fill_rect_multi_color(list, box(rect), rect.left, rect.top, rect.right, rect.bottom);
    }
    void draw(const nk_command_curve& curve) const {
        nk_draw_list_stroke_curve(list, point(curve.begin), point(curve.ctrl[0]), point(curve.ctrl[1]), point(curve.end),
                                  curve.color, list->config.curve_segment_count, length(curve.line_thickness));
    }
    template <typename Circle> [[nodiscard]] auto center(const Circle& circle) const -> struct nk_vec2 {
        return point(static_cast<float>(circle.x) + static_cast<float>(circle.w) * 0.5f,
                     static_cast<float>(circle.y) + static_cast<float>(circle.h) * 0.5f);
    }
    void draw(const nk_command_circle& circle) const {
        nk_draw_list_stroke_circle(list, center(circle), length(static_cast<float>(circle.w) * 0.5f), circle.color,
                                   list->config.circle_segment_count, length(circle.line_thickness));
    }
    void draw(const nk_command_circle_filled& circle) const {
        nk_draw_list_fill_circle(list, center(circle), length(static_cast<float>(circle.w) * 0.5f), circle.color,
                                 list->config.circle_segment_count);
    }
    template <typename Arc> void trace(const Arc& arc) const {
        const auto middle = point(arc.cx, arc.cy);
        nk_draw_list_path_line_to(list, middle);
        nk_draw_list_path_arc_to(list, middle, length(arc.r), arc.a[0], arc.a[1], list->config.arc_segment_count);
    }
    void draw(const nk_command_arc& arc) const {
        trace(arc);
        nk_draw_list_path_stroke(list, arc.color, NK_STROKE_CLOSED, length(arc.line_thickness));
    }
    void draw(const nk_command_arc_filled& arc) const {
        trace(arc);
        nk_draw_list_path_fill(list, arc.color);
    }
    void draw(const nk_command_triangle& triangle) const {
        nk_draw_list_stroke_triangle(list, point(triangle.a), point(triangle.b), point(triangle.c), triangle.color,
                                     length(triangle.line_thickness));
    }
    void draw(const nk_command_triangle_filled& triangle) const {
        nk_draw_list_fill_triangle(list, point(triangle.a), point(triangle.b), point(triangle.c), triangle.color);
    }
    template <typename Path> void trace_points(const Path& path) const {
        for (const auto& at : std::span{path.points, static_cast<std::size_t>(path.point_count)})
            nk_draw_list_path_line_to(list, point(at));
    }
    void draw(const nk_command_polygon& polygon) const {
        trace_points(polygon);
        nk_draw_list_path_stroke(list, polygon.color, NK_STROKE_CLOSED, length(polygon.line_thickness));
    }
    void draw(const nk_command_polygon_filled& polygon) const {
        trace_points(polygon);
        nk_draw_list_path_fill(list, polygon.color);
    }
    void draw(const nk_command_polyline& line) const {
        trace_points(line);
        nk_draw_list_path_stroke(list, line.color, NK_STROKE_OPEN, length(line.line_thickness));
    }
    void draw_shape(const nk_command& command) const {
        switch (command.type) {
        case NK_COMMAND_LINE: return draw(as<nk_command_line>(command));
        case NK_COMMAND_CURVE: return draw(as<nk_command_curve>(command));
        case NK_COMMAND_RECT: return draw(as<nk_command_rect>(command));
        case NK_COMMAND_RECT_FILLED: return draw(as<nk_command_rect_filled>(command));
        case NK_COMMAND_RECT_MULTI_COLOR: return draw(as<nk_command_rect_multi_color>(command));
        case NK_COMMAND_CIRCLE: return draw(as<nk_command_circle>(command));
        case NK_COMMAND_CIRCLE_FILLED: return draw(as<nk_command_circle_filled>(command));
        case NK_COMMAND_ARC: return draw(as<nk_command_arc>(command));
        case NK_COMMAND_ARC_FILLED: return draw(as<nk_command_arc_filled>(command));
        case NK_COMMAND_TRIANGLE: return draw(as<nk_command_triangle>(command));
        case NK_COMMAND_TRIANGLE_FILLED: return draw(as<nk_command_triangle_filled>(command));
        case NK_COMMAND_POLYGON: return draw(as<nk_command_polygon>(command));
        case NK_COMMAND_POLYGON_FILLED: return draw(as<nk_command_polygon_filled>(command));
        case NK_COMMAND_POLYLINE: return draw(as<nk_command_polyline>(command));
        default: return;
        }
    }
};

auto position_offset(const nk_convert_config& config) -> std::size_t {
    const auto* element = config.vertex_layout;
    while (element->attribute != NK_VERTEX_POSITION && element->attribute != NK_VERTEX_ATTRIBUTE_COUNT) ++element;
    return element->offset;
}

// Text and images are placed in interface units, and custom commands choose for themselves.
void convert_command(nk_draw_list& list, const nk_command& command) {
    switch (command.type) {
    case NK_COMMAND_NOP: return;
    case NK_COMMAND_SCISSOR: {
        const auto& clip = as<nk_command_scissor>(command);
        add_clip(list, nk_rect(clip.x, clip.y, clip.w, clip.h));
        return;
    }
    case NK_COMMAND_TEXT: {
        const auto& text = as<nk_command_text>(command);
        nk_draw_list_add_text(&list, text.font, nk_rect(text.x, text.y, text.w, text.h), text.string, text.length,
                              text.height, text.foreground);
        return;
    }
    case NK_COMMAND_IMAGE: {
        const auto& image = as<nk_command_image>(command);
        nk_draw_list_add_image(&list, image.img, nk_rect(image.x, image.y, image.w, image.h), image.col);
        return;
    }
    case NK_COMMAND_CUSTOM: {
        const auto& custom = as<nk_command_custom>(command);
        custom.callback(&list, custom.x, custom.y, custom.w, custom.h, custom.callback_data);
        return;
    }
    default: {
        const pixel_scope_t pixels{list};
        pixel_pen_t{&list, pixels.scale}.draw_shape(command);
    }
    }
}
} // namespace

pixel_scope_t::pixel_scope_t(nk_draw_list& target)
    : list{target}, scale{conversion_scale}, first_vertex_{target.vertex_count} {}

pixel_scope_t::~pixel_scope_t() {
    const auto slide = slide_t::from_conversion();
    if (scale.x == 1 && scale.y == 1 && !slide) return;
    const auto down = slide ? slide->offset : 0.0f;
    auto* vertices = static_cast<std::byte*>(nk_buffer_memory(list.vertices)) + position_offset(list.config);
    for (std::size_t index = first_vertex_; index < list.vertex_count; ++index) {
        auto* position = vertices + index * list.config.vertex_size;
        SDL_FPoint at{};
        std::memcpy(&at, position, sizeof(at));
        at = {(at.x + rounding_guard) / scale.x, (at.y + down + rounding_guard) / scale.y};
        std::memcpy(position, &at, sizeof(at));
    }
}

auto convert_on_pixel_grid(nk_context& context, nk_buffer& commands, nk_buffer& vertices, nk_buffer& indices,
                           const nk_convert_config& config, SDL_FPoint scale) -> nk_flags {
    conversion_scale = scale.x > 0 && scale.y > 0 ? scale : SDL_FPoint{1, 1};
    shape_slide_t::begin_conversion();
    nk_draw_list_setup(&context.draw_list, &config, &commands, &vertices, &indices, config.line_AA, config.shape_AA);
    const nk_command* command{};
    nk_foreach(command, &context) convert_command(context.draw_list, *command);
    nk_flags result = NK_CONVERT_SUCCESS;
    if (commands.needed > commands.allocated + (commands.memory.size - commands.size))
        result |= NK_CONVERT_COMMAND_BUFFER_FULL;
    if (vertices.needed > vertices.allocated) result |= NK_CONVERT_VERTEX_BUFFER_FULL;
    if (indices.needed > indices.allocated) result |= NK_CONVERT_ELEMENT_BUFFER_FULL;
    return result;
}
} // namespace wormedit::ui::nuklear
