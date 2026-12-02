#pragma once

#include "wormedit/nuklear_config.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

// Nuklear moves a button's clicked_pos on release as well as on press, so nk_widget_is_mouse_clicked
// reports a click on whatever widget the pointer is let go over: a drag out of a color picker, or a
// press on a button that fires at once (Nuklear buttons trigger on press) and opens or closes a
// panel, so other rows slide under the still-held pointer. A row therefore arms itself only when it
// is under the pointer on the frame of the press, and widget_is_clicked accepts the release only
// for a widget still at the rectangle it armed with.
namespace wormedit::ui::chrome {

namespace pointer_press_detail {
struct press_t {
    // Rows under the pointer on the frame of the latest press.
    std::vector<struct nk_rect> armed;
};
inline auto presses() -> std::array<press_t, NK_BUTTON_MAX>& {
    static std::array<press_t, NK_BUTTON_MAX> value{};
    return value;
}
inline auto same_rect(struct nk_rect left, struct nk_rect right) -> bool {
    return std::fabs(left.x - right.x) < 0.5f && std::fabs(left.y - right.y) < 0.5f &&
           std::fabs(left.w - right.w) < 0.5f && std::fabs(left.h - right.h) < 0.5f;
}
}  // namespace pointer_press_detail

// Called by the SDL backend for every button press, before Nuklear sees it.
inline void record_pointer_press(enum nk_buttons button) {
    if (button < 0 || button >= NK_BUTTON_MAX) return;
    pointer_press_detail::presses()[static_cast<std::size_t>(button)].armed.clear();
}

// Drop-in for nk_widget_is_mouse_clicked on custom-drawn rows: true on the release of a press
// that began on this widget, at the place it occupied when pressed.
inline auto widget_is_clicked(nk_context* context, enum nk_buttons button) -> bool {
    auto& press = pointer_press_detail::presses()[static_cast<std::size_t>(button)];
    const auto bounds = nk_widget_bounds(context);
    if (nk_input_is_mouse_pressed(&context->input, button) && nk_widget_is_hovered(context))
        press.armed.push_back(bounds);
    if (!nk_widget_is_mouse_clicked(context, button)) return false;
    return std::ranges::any_of(press.armed, [bounds](struct nk_rect armed) {
        return pointer_press_detail::same_rect(armed, bounds);
    });
}

}  // namespace wormedit::ui::chrome
