// Screen shapes of value curves: which steps are drawn as slopes, and how dashes follow a path.
#include "ui/field/field_renderer.h"
#include "ui/step_curve.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <cmath>
#include <vector>
#include <source_location>

using namespace wormedit::ui;

namespace {
// Holds of `hold` pixels with jumps of `step` between them.
auto staircase(float hold, float step, curve_time_axis_t axis) -> std::vector<SDL_FPoint> {
    std::vector<SDL_FPoint> path;
    for (int index = 0; index < 4; ++index) {
        const auto value = static_cast<float>(index) * step;
        for (const auto time : {static_cast<float>(index) * hold, static_cast<float>(index + 1) * hold})
            path.push_back(axis == curve_time_axis_t::horizontal ? SDL_FPoint{time, value} : SDL_FPoint{value, time});
    }
    return path;
}
auto length_of(std::span<const SDL_FPoint> path) -> float {
    float length = 0;
    for (std::size_t index = 1; index < path.size(); ++index)
        length += std::hypot(path[index].x - path[index - 1].x, path[index].y - path[index - 1].y);
    return length;
}
void check_curve(bool value, std::source_location where = std::source_location::current()) {
    INFO("check at line " << where.line());
    CHECK(value);
}
} // namespace

TEST_CASE("Steps of a few pixels become a slope through their middles", "[ui][step-curve]") {
    const auto axis = GENERATE(curve_time_axis_t::horizontal, curve_time_axis_t::vertical);
    auto path = staircase(10, 3, axis);
    blend_small_steps(path, axis);
    REQUIRE(path.size() == 5);
    const auto middle = axis == curve_time_axis_t::horizontal ? SDL_FPoint{10, 1.5f} : SDL_FPoint{1.5f, 10};
    CHECK((path[1].x == middle.x && path[1].y == middle.y));
}

TEST_CASE("Readable steps and jumps beside a long hold stay steps", "[ui][step-curve]") {
    const auto [hold, step] = GENERATE(std::pair{10.0f, 10.0f}, std::pair{100.0f, 3.0f});
    auto path = staircase(hold, step, curve_time_axis_t::horizontal);
    const auto points = path.size();
    blend_small_steps(path, curve_time_axis_t::horizontal);
    CHECK(path.size() == points);
}

TEST_CASE("Value scales are labeled at round steps", "[ui][step-curve]") {
    const auto [spacing, step] = GENERATE(std::pair{0.875, 1.0}, std::pair{0.21, 0.25}, std::pair{2.0, 2.0},
                                          std::pair{37.0, 50.0}, std::pair{0.0, 1.0});
    CHECK(round_scale_step(spacing) == Catch::Approx(step));
}

TEST_CASE("Grid lines keep one thickness wherever they fall at a fractional scale", "[ui][field][step-curve]") {
    const auto scale = GENERATE(1.0f, 1.25f, 1.5f, 2.0f);
    field::renderer_t renderer;
    renderer.begin({0, 0, 200, 200}, {scale, scale});
    for (int line = 0; line < 12; ++line) renderer.hline(1, 0, 100, 10.0f + static_cast<float>(line) * 7.3f, 1.5f, {255, 255, 255, 255});
    const auto vertices = renderer.vertices();
    REQUIRE(vertices.size() == 48);
    for (std::size_t quad = 0; quad < vertices.size(); quad += 4) {
        const auto top = vertices[quad].position.y * scale, bottom = vertices[quad + 2].position.y * scale;
        check_curve(bottom - top == Catch::Approx(std::round(1.5f * scale)));
        check_curve(top == Catch::Approx(std::round(top)));
    }
}

TEST_CASE("Dashes bend with a path and keep their length over its corners", "[ui][step-curve]") {
    const std::vector<SDL_FPoint> path{{0, 0}, {7, 0}, {7, 0}, {7, 3}, {30, 3}};
    std::vector<SDL_FPoint> piece;
    std::vector<float> lengths;
    bool has_bent_dash = false;
    for_each_dash(path, piece, [&](std::span<const SDL_FPoint> dash) {
        lengths.push_back(length_of(dash));
        has_bent_dash |= dash.size() > 2;
    });
    REQUIRE(lengths.size() == 4);
    for (const auto length : lengths) CHECK(length == Catch::Approx(5));
    CHECK(has_bent_dash);
}

TEST_CASE("An open curve has soft edges and an even width around its corners", "[ui][field][step-curve]") {
    field::renderer_t renderer;
    renderer.begin({0, 0, 200, 200});
    const std::vector<SDL_FPoint> path{{10, 10}, {50, 10}, {50, 40}};
    renderer.polyline(3, path, 3, {255, 255, 255, 255});
    const auto vertices = renderer.vertices();
    REQUIRE(vertices.size() == 12);
    for (std::size_t index = 0; index < vertices.size(); ++index)
        check_curve((vertices[index].color.a == 0) == (index % 4 == 0 || index % 4 == 3));
    // The solid part is 2 pixels wide on both sides of the corner, with a pixel of fade around it.
    check_curve(std::abs(vertices[1].position.y - vertices[2].position.y) == Catch::Approx(2));
    check_curve(std::abs(vertices[9].position.x - vertices[10].position.x) == Catch::Approx(2));
    check_curve(std::abs(vertices[5].position.x - vertices[6].position.x) == Catch::Approx(2));
    check_curve(std::abs(vertices[5].position.y - vertices[6].position.y) == Catch::Approx(2));
    check_curve(std::ranges::max(renderer.indices()) < vertices.size());

    renderer.begin({0, 0, 5, 5});
    renderer.polyline(3, path, 3, {255, 255, 255, 255});
    check_curve(renderer.vertices().empty());
}
