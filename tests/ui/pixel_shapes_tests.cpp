// Where Nuklear's shapes end up on the display's pixels at whole and fractional interface scales.
#include "ui/nuklear/render/pixel_shapes.h"
#include "ui/nuklear/render/scroll_motion.h"
#include "ui/nuklear/render/shape_slide.h"
#include "ui/nuklear/render/smooth_line.h"

#include <SDL3/SDL_render.h>
#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <span>
#include <vector>

using namespace wormedit::ui::nuklear;

namespace {
struct vertex_t { SDL_FPoint position, uv; SDL_FColor color; };

// Top and bottom of some geometry, in display pixels.
struct rows_t { float top, bottom; };

struct shape_fixture_t {
    nk_user_font font{};
    nk_context context{};
    nk_buffer commands{}, vertices{}, indices{};

    shape_fixture_t() {
        font.height = 12;
        font.width = [](nk_handle, float, const char*, int) { return 0.0f; };
        REQUIRE(nk_init_default(&context, &font));
        context.style.window.fixed_background = nk_style_item_color(nk_rgba(0, 0, 0, 0));
        nk_buffer_init_default(&commands);
        nk_buffer_init_default(&vertices);
        nk_buffer_init_default(&indices);
    }
    ~shape_fixture_t() {
        nk_buffer_free(&commands);
        nk_buffer_free(&vertices);
        nk_buffer_free(&indices);
        nk_free(&context);
    }
    template <typename Draw> auto rows_of(float scale, Draw&& draw) -> rows_t {
        nk_clear(&context);
        for (auto* buffer : {&commands, &vertices, &indices}) nk_buffer_clear(buffer);
        REQUIRE(nk_begin(&context, "shapes", nk_rect(0, 0, 200, 200), NK_WINDOW_NO_SCROLLBAR));
        draw(nk_window_get_canvas(&context));
        nk_end(&context);
        return convert(scale);
    }

  private:
    auto convert(float scale) -> rows_t {
        static constexpr nk_draw_vertex_layout_element layout[]{
            {NK_VERTEX_POSITION, NK_FORMAT_FLOAT, offsetof(vertex_t, position)},
            {NK_VERTEX_TEXCOORD, NK_FORMAT_FLOAT, offsetof(vertex_t, uv)},
            {NK_VERTEX_COLOR, NK_FORMAT_R32G32B32A32_FLOAT, offsetof(vertex_t, color)},
            {NK_VERTEX_LAYOUT_END}};
        nk_convert_config config{};
        config.vertex_layout = layout;
        config.vertex_size = sizeof(vertex_t);
        config.vertex_alignment = alignof(vertex_t);
        config.global_alpha = 1;
        config.circle_segment_count = config.curve_segment_count = config.arc_segment_count = 22;
        config.shape_AA = config.line_AA = NK_ANTI_ALIASING_ON;
        REQUIRE(convert_on_pixel_grid(context, commands, vertices, indices, config, {scale, scale}) ==
                NK_CONVERT_SUCCESS);
        const std::span converted{static_cast<const vertex_t*>(nk_buffer_memory_const(&vertices)),
                                  context.draw_list.vertex_count};
        REQUIRE_FALSE(converted.empty());
        const auto [top, bottom] = std::ranges::minmax(converted, {}, [](const vertex_t& at) { return at.position.y; });
        return {top.position.y * scale, bottom.position.y * scale};
    }
};
// Nuklear's fades are up to a hundredth of a pixel off.
auto near(float value) -> Catch::Approx { return Catch::Approx(value).margin(0.01); }
void check_rows(rows_t rows, float top, float bottom) {
    CHECK(rows.top == near(top));
    CHECK(rows.bottom == near(bottom));
}
constexpr nk_color white{255, 255, 255, 255};
// Which frames of a field at these positions are part of a motion.
auto moves_at(std::initializer_list<double> positions) -> std::vector<bool> {
    scroll_motion_t motion;
    std::vector<bool> moves;
    for (const auto position : positions) moves.push_back(motion.update({1, 1, position}));
    return moves;
}
} // namespace

TEST_CASE("Boxes, borders and straight lines cover whole pixels at any interface scale", "[ui][pixel-shapes]") {
    struct expected_t { float scale, box_top, box_bottom, line_top, line_width; };
    const auto expected = GENERATE(expected_t{1, 11, 30, 41, 1}, expected_t{1.25f, 14, 38, 51, 1},
                                   expected_t{1.5f, 17, 45, 61, 1}, expected_t{2, 22, 60, 81, 2});
    INFO("scale " << expected.scale);
    shape_fixture_t shapes;
    check_rows(shapes.rows_of(expected.scale, [](auto* canvas) {
        nk_fill_rect(canvas, nk_rect(11, 11, 100, 19), 0, white);
    }), expected.box_top, expected.box_bottom);
    // A border lies inside its box. The fade around it reaches the middle of the next pixel, where it is clear.
    check_rows(shapes.rows_of(expected.scale, [](auto* canvas) {
        nk_stroke_rect(canvas, nk_rect(11, 11, 100, 19), 0, 1, white);
    }), expected.box_top - 0.5f, expected.box_bottom + 0.5f);
    const auto line = shapes.rows_of(expected.scale, [](auto* canvas) { nk_stroke_line(canvas, 11, 41, 100, 41, 1, white); });
    check_rows(line, expected.line_top, expected.line_top + expected.line_width);
}

TEST_CASE("A smooth line keeps its fractions and scales its width", "[ui][pixel-shapes]") {
    shape_fixture_t shapes;
    const std::array<SDL_FPoint, 2> points{{{10, 20.25f}, {90, 20.25f}}};
    const auto draw = [&](nk_command_buffer* canvas) { stroke_smooth_line(canvas, points, 4, white); };
    const auto once = shapes.rows_of(1, draw), twice = shapes.rows_of(2, draw);
    CHECK((once.top + once.bottom) / 2 == near(20.25f));
    CHECK((twice.top + twice.bottom) / 2 == near(40.5f));
    CHECK(twice.bottom - twice.top - (once.bottom - once.top) == near(4));
}

TEST_CASE("A sliding shape is shown at its exact place and keeps its height", "[ui][pixel-shapes]") {
    const auto scale = GENERATE(1.0f, 1.25f, 1.5f, 2.0f);
    const auto y = GENERATE(20.0f, 20.25f, 20.9375f, 21.5f);
    INFO("scale " << scale << ", y " << y);
    shape_fixture_t shapes;
    const auto rows = shapes.rows_of(scale, [&](nk_command_buffer* canvas) {
        const shape_slide_t slide(canvas, y);
        nk_fill_rect(canvas, nk_rect(11, std::floor(y), 100, 12), 0, white);
    });
    // The fade reaches half a pixel to either side.
    check_rows(rows, y * scale - 0.5f, y * scale + std::round(12 * scale) + 0.5f);
}

TEST_CASE("Shapes after a slide stand still again", "[ui][pixel-shapes]") {
    shape_fixture_t shapes;
    check_rows(shapes.rows_of(1.5f, [](nk_command_buffer* canvas) {
        { const shape_slide_t slide(canvas, 20.25f); }
        nk_fill_rect(canvas, nk_rect(11, 11, 100, 19), 0, white);
    }), 17, 45);
}

TEST_CASE("Two moves in a row are a scroll and one is a jump", "[ui][pixel-shapes]") {
    CHECK(moves_at({0, 5, 6, 4, 4, 4}) == std::vector{false, false, true, true, false, false});
}

TEST_CASE("Coming to rest asks for one more frame to draw the still picture", "[ui][pixel-shapes]") {
    static_cast<void>(take_scroll_settle());
    static_cast<void>(moves_at({0, 5}));
    CHECK_FALSE(take_scroll_settle());
    static_cast<void>(moves_at({0, 5, 6}));
    CHECK(take_scroll_settle());
    CHECK_FALSE(take_scroll_settle());
}

TEST_CASE("Zooming and changing charts are not scrolls", "[ui][pixel-shapes]") {
    scroll_motion_t motion;
    for (const double position : {0, 1, 2}) static_cast<void>(motion.update({1, 1, position}));
    CHECK_FALSE(motion.update({1, 2, 3}));
    CHECK_FALSE(motion.update({1, 2, 4}));
    CHECK(motion.update({1, 2, 5}));
    CHECK_FALSE(motion.update({2, 2, 6}));
}
