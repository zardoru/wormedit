#include "ui/nuklear/render/shape_slide.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace wormedit::ui::nuklear {
namespace {
std::optional<double> converting_y;

// Slides travel as custom commands with the position in 1/65536 of a unit as their data.
constexpr float slide_steps = 65536;
constexpr float slide_limit = 32000;
constexpr int no_slide = std::numeric_limits<int>::min();

void convert_slide(void*, short, short, unsigned short, unsigned short, nk_handle data) {
    converting_y.reset();
    if (data.id != no_slide) converting_y = static_cast<double>(data.id) / slide_steps;
}

void push_slide(nk_command_buffer* canvas, int data) {
    // Nuklear drops commands outside the clip, so this one claims all of it.
    if (canvas) nk_push_custom(canvas, canvas->clip, convert_slide, nk_handle_id(data));
}
} // namespace

shape_slide_t::shape_slide_t(nk_command_buffer* canvas, float y) : canvas_{canvas} {
    push_slide(canvas_, static_cast<int>(std::lround(std::clamp(y, -slide_limit, slide_limit) * slide_steps)));
}
shape_slide_t::~shape_slide_t() { push_slide(canvas_, no_slide); }

auto shape_slide_t::converting() -> std::optional<double> { return converting_y; }
void shape_slide_t::begin_conversion() { converting_y.reset(); }
} // namespace wormedit::ui::nuklear
