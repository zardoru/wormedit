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

} // namespace wormedit::ui
