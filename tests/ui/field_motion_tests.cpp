// How moving content is shown between the display's pixels.
#include "ui/field/field_motion.h"
#include "ui/field/field_renderer.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

using namespace wormedit::ui::field;

TEST_CASE("Motion strips cover the area and show the picture moved by the offset", "[ui][field]") {
    const auto offset = GENERATE(0.75f, 0.2f, -0.2f, -0.75f);
    const auto texel = GENERATE(1.0f, 1 / 1.5f);
    INFO("offset " << offset << ", texel " << texel);
    const auto strips = motion_strips(100, 50, offset * texel, texel);
    CHECK(strips.front().top == 100);
    CHECK(strips.back().bottom == 150);
    CHECK(strips[0].bottom == strips[1].top);
    CHECK(strips[1].bottom == strips[2].top);
    const auto& moved = strips[1];
    CHECK(moved.top - moved.source_top == Catch::Approx(offset * texel).margin(1e-4));
    CHECK(moved.bottom - moved.source_bottom == Catch::Approx(offset * texel).margin(1e-4));
}

TEST_CASE("Motion strips repeat the outer rows instead of fading them", "[ui][field]") {
    // Moved up by a quarter, the picture starts on the row above the area and ends inside it.
    const auto strips = motion_strips(100, 50, -0.25f, 1);
    CHECK(strips[0].bottom - strips[0].top <= 0.25f);
    CHECK(strips[2].source_top == strips[2].source_bottom);
    CHECK(strips[2].source_top == 149.5f);
    CHECK(strips[2].bottom - strips[2].top == Catch::Approx(0.75f));
}

TEST_CASE("Content stays on whole pixels where the display cannot move it", "[ui][field]") {
    renderer_t field;
    field.begin({0, 0, 40, 40});
    REQUIRE_FALSE(field.can_move());
    {
        const motion_scope_t motion(field, 0.5f);
        CHECK(field.viewport().y == 0);
        CHECK(field.viewport().h == 40);
    }
    CHECK(field.viewport().h == 40);
}
