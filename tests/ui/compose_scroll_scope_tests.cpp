// Where Compose draws its scrolling content while it moves.
#include "ui/nuklear/compose/compose_scroll_scope.h"
#include "ui/frontend/compose.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cmath>

TEST_CASE("Moving Compose content is drawn on whole pixels less than one away", "[ui][field][scroll-motion]") {
    const auto pixels_per_unit = GENERATE(1.0f, 1.25f, 1.5f);
    const auto downscroll = GENERATE(false, true);
    const auto scroll = GENERATE(0.0, 0.3, 101.9, 4096.5);
    INFO("pixels per unit " << pixels_per_unit << ", downscroll " << downscroll << ", scroll " << scroll);
    wormedit::ui::compose_view_t view{};
    view.viewport_height_pixels = 532;
    view.downscroll = downscroll;
    view.area_scroll_pixels = scroll;
    // The canvas is a little shorter than the view it shows.
    const auto viewport = nk_rect(0, 168, 1180, 519);
    const auto shift = compose_canvas_internal::compose_scroll_shift(view, viewport, pixels_per_unit);
    CHECK(std::abs(shift) * pixels_per_unit < 1);
    const auto origin = (downscroll ? -scroll - 532 : scroll) * 519 / 532;
    const auto drawn = (origin - shift) * pixels_per_unit;
    CHECK(drawn == Catch::Approx(std::round(drawn)).margin(1e-3));
}
