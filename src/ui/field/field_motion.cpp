#include "ui/field/field_motion.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string_view>
namespace wormedit::ui::field {
auto can_draw_between_pixels(SDL_Renderer* device) -> bool {
    const auto* name = device ? SDL_GetRendererName(device) : nullptr;
    return name && std::string_view(name) != SDL_SOFTWARE_RENDERER;
}
auto motion_layer_t::from(SDL_Renderer* device) -> std::unique_ptr<motion_layer_t> {
    if (!can_draw_between_pixels(device)) return nullptr;
    return std::unique_ptr<motion_layer_t>(new motion_layer_t(device));
}
motion_layer_t::~motion_layer_t() {
    if (texture_) SDL_DestroyTexture(texture_);
}
auto motion_layer_t::resize(int width, int height) -> bool {
    if (texture_ && width <= width_ && height <= height_) return true;
    if (width <= 0 || height <= 0) return false;
    if (texture_) SDL_DestroyTexture(texture_);
    width_ = std::max(width, width_);
    height_ = std::max(height, height_);
    texture_ = SDL_CreateTexture(device_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET, width_, height_);
    if (texture_ && SDL_SetTextureScaleMode(texture_, SDL_SCALEMODE_LINEAR) &&
        SDL_SetTextureBlendMode(texture_, SDL_BLENDMODE_BLEND_PREMULTIPLIED)) return true;
    if (texture_) SDL_DestroyTexture(texture_);
    texture_ = nullptr;
    width_ = height_ = 0;
    return false;
}
auto motion_layer_t::begin(SDL_FRect area) -> bool {
    // Content may sit one row outside the area on either side.
    if (!SDL_GetRenderScale(device_, &scale_.x, &scale_.y) ||
        !resize(static_cast<int>(std::ceil((area.x + area.w) * scale_.x)),
                static_cast<int>(std::ceil((area.y + area.h + 1) * scale_.y)))) return false;
    previous_target_ = SDL_GetRenderTarget(device_);
    std::uint8_t red{}, green{}, blue{}, alpha{};
    if (!SDL_GetRenderDrawColor(device_, &red, &green, &blue, &alpha) ||
        !SDL_SetRenderTarget(device_, texture_)) return false;
    const bool ready = SDL_SetRenderScale(device_, scale_.x, scale_.y) &&
                       SDL_SetRenderDrawColor(device_, 0, 0, 0, 0) && SDL_RenderClear(device_);
    SDL_SetRenderDrawColor(device_, red, green, blue, alpha);
    return ready || (end(), false);
}
auto motion_layer_t::end() -> bool {
    return SDL_SetRenderTarget(device_, previous_target_);
}
auto motion_layer_t::uv(SDL_FPoint point) const noexcept -> SDL_FPoint {
    return {point.x * scale_.x / static_cast<float>(width_), point.y * scale_.y / static_cast<float>(height_)};
}
auto motion_strips(float top, float height, float offset, float texel) -> std::array<motion_strip_t, 3> {
    const auto bottom = top + height;
    // Content clipped to the area starts on the whole row nearest to where the offset came from.
    const auto drawn = top + std::round(-offset / texel) * texel;
    const auto first_row = drawn + texel * .5f, last_row = drawn + height - texel * .5f;
    const auto begin = std::clamp(first_row + offset, top, bottom);
    const auto end = std::clamp(last_row + offset, begin, bottom);
    return {{{top, begin, first_row, first_row},
             {begin, end, begin - offset, end - offset},
             {end, bottom, last_row, last_row}}};
}
}
