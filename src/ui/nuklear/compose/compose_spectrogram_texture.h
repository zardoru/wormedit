#pragma once

#include <cstdint>
#include <span>

struct SDL_Renderer;
struct SDL_Texture;
namespace wormedit::ui { struct compose_spectrum_row_view_t; }

void worm_ui_nuklear_spectrogram_set_renderer(SDL_Renderer* renderer);

// The spectrogram rows as one image: a texel per band across and a texel per viewport row down,
// rows without data left clear. Colours span the range below `reference` (the song's loud
// level). Rebuilt on every call; null without a renderer.
auto compose_spectrogram_texture(std::span<const wormedit::ui::compose_spectrum_row_view_t> rows,
                                 int viewport_height, std::uint8_t reference) -> SDL_Texture*;
