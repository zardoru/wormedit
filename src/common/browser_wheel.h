#pragma once

#include <cstdint>

namespace wormedit::platform {

// The browser page classifies each wheel event and injects it with the class in SDL's `which`
// field, so the class travels with its event. SDL itself only reports pixels / 100, which cannot
// tell a 110 px trackpad event from a 125 px mouse notch. Injected events carry their own pointer
// position but no window: the editor thread fills that in before anything reads it.
inline constexpr std::uint32_t browser_wheel_unknown = 0x57484c30;
inline constexpr std::uint32_t browser_wheel_trackpad = 0x57484c31;
inline constexpr std::uint32_t browser_wheel_notch = 0x57484c32;

[[nodiscard]] constexpr auto is_browser_wheel(std::uint32_t which) noexcept -> bool {
    return which >= browser_wheel_unknown && which <= browser_wheel_notch;
}

} // namespace wormedit::platform
