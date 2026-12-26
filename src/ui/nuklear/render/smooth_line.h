#pragma once

#include "wormedit/nuklear_config.h"

#include <SDL3/SDL_rect.h>

#include <span>

namespace wormedit::ui::nuklear {
// Nuklear's own line commands round every point to a whole pixel, which makes a gentle slope jagged
// and its width uneven. This one keeps the fractions, so antialiasing has something to work with.
void stroke_smooth_line(nk_command_buffer* canvas, std::span<const SDL_FPoint> points, float width, nk_color color);

// Releases the previous frame's lines. Call before building a frame.
void begin_smooth_line_frame();
} // namespace wormedit::ui::nuklear
