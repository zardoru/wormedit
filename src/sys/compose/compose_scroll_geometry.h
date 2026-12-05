#pragma once

#include <wormedit/core/vocabulary.h>
#include <wormedit/core/interaction_cursor_pose.h>

namespace wormedit::sys {

// Screen-axis rules shared with the renderer (source y, wheel delta, visual navigation) live in
// ui/compose_screen_axis.h; this header keeps the one rule that needs the interaction model.

// The first row settles one fifth of the viewport from the #000-facing edge.
inline auto compose_cursor_screen_anchor(double viewport_height, bool downscroll) -> double {
    return editor_cursor_screen_anchor(viewport_height, downscroll
        ? editor_field_scroll_direction_t::down : editor_field_scroll_direction_t::up);
}

} // namespace wormedit::sys
