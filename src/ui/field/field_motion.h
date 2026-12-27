#pragma once
#include <SDL3/SDL.h>
#include <array>
#include <memory>
namespace wormedit::ui::field {
// The software renderer moves boxes to whole pixels, and has no time for a filtered picture.
auto can_draw_between_pixels(SDL_Renderer* device) -> bool;
// The offscreen picture that moving content is drawn into before it is shown between pixels.
class motion_layer_t {
  public:
    // Null when the device cannot draw between pixels.
    static auto from(SDL_Renderer* device) -> std::unique_ptr<motion_layer_t>;
    ~motion_layer_t();
    motion_layer_t(const motion_layer_t&) = delete;
    auto operator=(const motion_layer_t&) -> motion_layer_t& = delete;
    auto device() const noexcept -> SDL_Renderer* { return device_; }
    // Makes the cleared picture the render target, large enough for `area` at the current render
    // scale. False leaves the target as it was.
    auto begin(SDL_FRect area) -> bool;
    // Returns to the previous target. The caller then draws texture() with motion_strips().
    auto end() -> bool;
    auto texture() const noexcept -> SDL_Texture* { return texture_; }
    // Texture coordinates of a point in render units.
    auto uv(SDL_FPoint point) const noexcept -> SDL_FPoint;

  private:
    explicit motion_layer_t(SDL_Renderer* device) : device_(device) {}
    auto resize(int width, int height) -> bool;
    SDL_Renderer* device_{};
    SDL_Texture* texture_{};
    SDL_Texture* previous_target_{};
    SDL_FPoint scale_{1, 1};
    int width_{}, height_{};
};
// A horizontal strip of the screen and the part of the picture it shows.
struct motion_strip_t {
    float top{}, bottom{};
    float source_top{}, source_bottom{};
};
// The strips that show the picture `offset` further down on rows [top, top + height) of the screen.
// The first and last drawn rows repeat outwards, so the edges stay solid. `texel` is the height
// of one picture row.
auto motion_strips(float top, float height, float offset, float texel) -> std::array<motion_strip_t, 3>;
}
