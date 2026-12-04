#pragma once

#include <wormedit/core/vocabulary.h>
#include <wormedit/core/interaction_cursor_pose.h>

namespace wormedit::sys {

// The first row settles one fifth of the viewport from the #000-facing edge.
inline auto compose_cursor_screen_anchor(double viewport_height, bool downscroll) -> double {
    return editor_cursor_screen_anchor(viewport_height, downscroll
        ? editor_field_scroll_direction_t::down : editor_field_scroll_direction_t::up);
}

// Fraction of the viewport, in source order and clamped to [0, 1], under a screen-space y.
inline auto compose_source_fraction(double viewport_y, double viewport_height, bool downscroll)
    -> double {
    if (!(viewport_height > 0.0)) return 0.0;
    const auto source = compose_source_y(viewport_y, viewport_height, downscroll);
    return source <= 0.0 ? 0.0 : (source >= viewport_height ? 1.0 : source / viewport_height);
}

} // namespace wormedit::sys
