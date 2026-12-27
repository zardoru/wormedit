// The texture that keeps a waveform from one frame to the next.
#include "ui/field/field_renderer.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cmath>
#include <vector>

using namespace wormedit::ui::field;

namespace {
constexpr int side = 64;

// A field that a waveform as wide as the picture fills from top to bottom.
struct waveform_fixture_t {
    SDL_Surface* surface = SDL_CreateSurface(side, side, SDL_PIXELFORMAT_RGBA32);
    SDL_Renderer* device = SDL_CreateSoftwareRenderer(surface);
    renderer_t field;

    ~waveform_fixture_t() {
        field.invalidate_envelopes();
        SDL_DestroyRenderer(device);
        SDL_DestroySurface(surface);
    }
    void prepare(double scroll) {
        std::vector<envelope_row_t> rows;
        for (int row = -2; row < side + 2; ++row)
            rows.push_back({.world_y = std::floor(scroll) + row, .rms = {1, 1}, .peak = {1, 1}});
        const SDL_FRect area{0, 0, side, side};
        field.begin(area, {1, 1}, {}, device);
        REQUIRE(field.envelope(0, 0, rows, area, scroll, 1, {.rms = {255, 255, 255, 255}, .peak = {255, 255, 255, 255}}));
    }
    // How many rows show the waveform.
    [[nodiscard]] auto show() const -> int {
        REQUIRE(SDL_SetRenderDrawColor(device, 0, 0, 0, 255));
        REQUIRE(SDL_RenderClear(device));
        REQUIRE(field.submit(device));
        REQUIRE(SDL_FlushRenderer(device));
        int count = 0;
        for (int y = 0; y < side; ++y) {
            SDL_Color color{};
            SDL_ReadSurfacePixel(surface, side / 2, y, &color.r, &color.g, &color.b, &color.a);
            count += color.r != 0;
        }
        return count;
    }
};
} // namespace

TEST_CASE("A waveform is whole after frames that were prepared but never shown", "[ui][field]") {
    waveform_fixture_t waveform;
    const auto shown_before = GENERATE(false, true);
    waveform.prepare(0);
    if (shown_before) CHECK(waveform.show() == side);
    // The first of these has new rows, and the second has none.
    waveform.prepare(20);
    waveform.prepare(20);
    CHECK(waveform.show() == side);
    // From its texture, not row by row.
    CHECK(waveform.field.envelope_work().stem_fallbacks == 0);
    waveform.prepare(24);
    CHECK(waveform.show() == side);
}

TEST_CASE("A waveform that scrolls draws only its new rows", "[ui][field]") {
    waveform_fixture_t waveform;
    waveform.prepare(0);
    CHECK(waveform.show() == side);
    waveform.prepare(4);
    CHECK(waveform.field.envelope_work().regenerated_rows == 4);
    CHECK(waveform.show() == side);
}
