#pragma once

#include "wormedit/nuklear_config.h"

namespace wormedit::ui {

struct view_pixel_point_t {
    double x{};
    double y{};
};

// Maps a screen point into a compose view's pixel space. `viewport` is the screen rectangle the
// view is drawn in, and `view_width` by `view_height` is the view's size in pixels. The result is
// not clamped; callers decide the clamp policy.
inline auto screen_point_to_view_pixels(struct nk_rect viewport, double view_width, double view_height,
                                        double screen_x, double screen_y) -> view_pixel_point_t {
    return {.x = (screen_x - viewport.x) * view_width / viewport.w,
            .y = (screen_y - viewport.y) * view_height / viewport.h};
}

// Screen pixels per view pixel along one axis: multiply a view length by it for a screen length.
// These keep the float division the call sites always used.
inline auto screen_per_view_pixel_x(struct nk_rect viewport, double view_width) -> float {
    return viewport.w / static_cast<float>(view_width);
}
inline auto screen_per_view_pixel_y(struct nk_rect viewport, double view_height) -> float {
    return viewport.h / static_cast<float>(view_height);
}

// Screen offset of a view length along one axis, in the operation order the call sites used.
inline auto view_length_to_screen(double view_length, float screen_extent, double view_extent) -> float {
    return static_cast<float>(view_length) * screen_extent / static_cast<float>(view_extent);
}

// View length of a screen length along one axis.
inline auto screen_length_to_view(double screen_length, double view_extent, float screen_extent) -> double {
    return screen_length * view_extent / screen_extent;
}

} // namespace wormedit::ui
