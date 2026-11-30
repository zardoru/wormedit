#include "ui/nuklear/compose/compose_spectrogram_texture.h"

#include "ui/frontend/compose.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <vector>

namespace {
SDL_Renderer* renderer{};
SDL_Texture* texture{};
int texture_height{};
std::vector<std::uint32_t> pixels;

// Levels from quiet to loud, after matplotlib's perceptually uniform "inferno" map.
constexpr std::array<std::array<float, 3>, 9> inferno_stops{{
    {0, 0, 4}, {31, 12, 72}, {85, 15, 109}, {136, 34, 106}, {186, 54, 85},
    {227, 89, 51}, {249, 140, 10}, {249, 201, 50}, {252, 255, 164}}};
// The map spans this far below the song's loud level; quieter reads as clear.
constexpr double colour_range_db = 54.0;

auto rgba(float r, float g, float b, float a) -> std::uint32_t {
    // SDL_PIXELFORMAT_RGBA32 is byte-ordered R, G, B, A in memory.
    const std::array<std::uint8_t, 4> bytes{static_cast<std::uint8_t>(r), static_cast<std::uint8_t>(g),
                                            static_cast<std::uint8_t>(b), static_cast<std::uint8_t>(a)};
    std::uint32_t value{};
    std::memcpy(&value, bytes.data(), sizeof(value));
    return value;
}

auto build_palette(std::uint8_t reference) -> std::array<std::uint32_t, 256> {
    using level_t = wormedit::ui::compose_spectrum_level_t;
    const auto loud_db = level_t::db(reference);
    const auto quiet_db = loud_db - colour_range_db;
    std::array<std::uint32_t, 256> palette{};
    for (std::size_t code = 0; code < palette.size(); ++code) {
        const auto db = level_t::db(static_cast<std::uint8_t>(code));
        const auto level = std::clamp((db - quiet_db) / (loud_db - quiet_db), 0.0, 1.0);
        const auto position = level * (inferno_stops.size() - 1);
        const auto stop = std::min(static_cast<std::size_t>(position), inferno_stops.size() - 2);
        const auto t = static_cast<float>(position - static_cast<double>(stop));
        const auto& a = inferno_stops[stop];
        const auto& b = inferno_stops[stop + 1];
        palette[code] = rgba(a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t,
                             static_cast<float>(std::min(1.0, level * 4.0) * 235.0));
    }
    return palette;
}

auto ensure_texture(int height) -> bool {
    if (texture && texture_height == height) return true;
    if (texture) SDL_DestroyTexture(texture);
    texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING,
                                static_cast<int>(wormedit::ui::compose_spectrum_band_count), height);
    texture_height = texture ? height : 0;
    if (!texture) return false;
    SDL_SetTextureBlendMode(texture, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_LINEAR);
    return true;
}
} // namespace

void worm_ui_nuklear_spectrogram_set_renderer(SDL_Renderer* value) {
    if (texture) SDL_DestroyTexture(texture);
    texture = nullptr;
    texture_height = 0;
    renderer = value;
}

auto compose_spectrogram_texture(std::span<const wormedit::ui::compose_spectrum_row_view_t> rows,
                                 int viewport_height, std::uint8_t reference) -> SDL_Texture* {
    static std::optional<std::uint8_t> palette_reference;
    static std::array<std::uint32_t, 256> palette{};
    if (palette_reference != reference) {
        palette = build_palette(reference);
        palette_reference = reference;
    }
    constexpr auto width = wormedit::ui::compose_spectrum_band_count;
    if (!renderer || rows.empty() || viewport_height <= 0 || viewport_height > 16'384 ||
        !ensure_texture(viewport_height))
        return nullptr;
    pixels.assign(width * static_cast<std::size_t>(viewport_height), 0);
    for (const auto& row : rows) {
        if (!std::isfinite(row.y_pixels)) continue;
        const auto y = static_cast<int>(std::floor(row.y_pixels));
        if (y < 0 || y >= viewport_height) continue;
        auto* line = pixels.data() + static_cast<std::size_t>(y) * width;
        for (std::size_t band = 0; band < width; ++band) line[band] = palette[row.bands[band]];
    }
    if (!SDL_UpdateTexture(texture, nullptr, pixels.data(), static_cast<int>(width * sizeof(std::uint32_t))))
        return nullptr;
    return texture;
}
