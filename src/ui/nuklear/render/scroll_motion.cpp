#include "ui/nuklear/render/scroll_motion.h"

#include <utility>

namespace wormedit::ui::nuklear {
namespace {
bool drawn_in_motion{};
}

auto scroll_motion_t::update(const frame_t& frame) -> bool {
    const bool scrolled = previous_ && previous_->subject == frame.subject && previous_->scale == frame.scale &&
                          previous_->position != frame.position;
    const bool moving = scrolled && scrolled_;
    scrolled_ = scrolled;
    previous_ = frame;
    drawn_in_motion |= moving;
    return moving;
}

auto take_scroll_settle() -> bool {
    return std::exchange(drawn_in_motion, false);
}
} // namespace wormedit::ui::nuklear
