#pragma once

#include <cstdint>
#include <optional>

namespace wormedit::ui::nuklear {
// Notices a field that scrolls from frame to frame, whatever scrolls it: playback, momentum,
// autoscroll or a touchpad. A single jump is not motion; its frame is drawn like any still one.
class scroll_motion_t {
  public:
    struct frame_t {
        std::uint64_t subject{}; // What is shown; another chart is not a scroll.
        double scale{};
        double position{};
    };
    // Once per drawn frame: whether this one is part of a motion and may be drawn between whole
    // pixels.
    auto update(const frame_t& frame) -> bool;

  private:
    std::optional<frame_t> previous_;
    bool scrolled_{};
};

// True once after a frame drawn in motion. Another frame has to follow it, or a field that just
// came to rest would keep the softer picture of one that moves.
auto take_scroll_settle() -> bool;
} // namespace wormedit::ui::nuklear
