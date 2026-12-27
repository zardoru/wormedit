#pragma once

#include "wormedit/nuklear_config.h"

#include <optional>

namespace wormedit::ui::nuklear {
// For shapes that move by less than a pixel from frame to frame. Nuklear only keeps whole
// positions, so shapes drawn while this lives are placed as if they belonged at floor(y), laid out
// on whole pixels as always, and then shown at `y` with soft edges.
class shape_slide_t {
  public:
    shape_slide_t(nk_command_buffer* canvas, float y);
    ~shape_slide_t();
    shape_slide_t(const shape_slide_t&) = delete;
    auto operator=(const shape_slide_t&) -> shape_slide_t& = delete;

    // For the conversion to vertices: the `y` of the slide whose shapes are being converted.
    [[nodiscard]] static auto converting() -> std::optional<double>;
    static void begin_conversion();

  private:
    nk_command_buffer* canvas_;
};
} // namespace wormedit::ui::nuklear
