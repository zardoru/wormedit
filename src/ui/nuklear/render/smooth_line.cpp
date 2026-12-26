#include "ui/nuklear/render/smooth_line.h"

#include "ui/nuklear/render/pixel_shapes.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <deque>
#include <vector>

namespace wormedit::ui::nuklear {
namespace {
struct smooth_line_t {
    std::vector<SDL_FPoint> points;
    float width{};
    nk_color color{};
};

// Nuklear reads a custom command's data when it converts the frame, so the lines live until the next
// one. A deque keeps their addresses, and their storage is used again.
std::deque<smooth_line_t> lines;
std::size_t line_count{};

void convert_smooth_line(void* canvas, short, short, unsigned short, unsigned short, nk_handle data) {
    auto* list = static_cast<nk_draw_list*>(canvas);
    const auto& line = *static_cast<const smooth_line_t*>(data.ptr);
    const pixel_scope_t pixels{*list};
    for (const auto& point : line.points)
        nk_draw_list_path_line_to(list, nk_vec2(point.x * pixels.scale.x, point.y * pixels.scale.y));
    nk_draw_list_path_stroke(list, line.color, NK_STROKE_OPEN, line.width * pixels.scale.y);
}
} // namespace

void begin_smooth_line_frame() { line_count = 0; }

void stroke_smooth_line(nk_command_buffer* canvas, std::span<const SDL_FPoint> points, float width, nk_color color) {
    const auto is_finite = [](const SDL_FPoint& point) { return std::isfinite(point.x) && std::isfinite(point.y); };
    if (!canvas || points.size() < 2 || !std::ranges::all_of(points, is_finite)) return;
    if (line_count == lines.size()) lines.emplace_back();
    auto& line = lines[line_count++];
    line.points.assign(points.begin(), points.end());
    line.width = width;
    line.color = color;
    const auto [left, right] = std::ranges::minmax(points, {}, &SDL_FPoint::x);
    const auto [top, bottom] = std::ranges::minmax(points, {}, &SDL_FPoint::y);
    const auto margin = width + 1.0f;
    nk_push_custom(canvas, nk_rect(left.x - margin, top.y - margin, right.x - left.x + 2.0f * margin,
                                   bottom.y - top.y + 2.0f * margin),
                   convert_smooth_line, nk_handle_ptr(&line));
}
} // namespace wormedit::ui::nuklear
