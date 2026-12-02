#pragma once

#include <cstdint>
#include <filesystem>

namespace wormedit {
struct document_history_t;

namespace platform {
void show_browser_manual();
void show_browser_native_downloads();
void download_browser_workspace();
void show_browser_asset_relinker();
// The temporary-workspace notice shown on first start; the choice persists in this browser.
[[nodiscard]] auto browser_workspace_notice_dismissed() -> bool;
void dismiss_browser_workspace_notice();
// The page classifies each wheel event and injects it with the class in SDL's `which` field, so
// the class travels with its event. SDL itself only reports pixels / 100, which cannot tell a
// 110 px trackpad event from a 125 px mouse notch. Any other `which` means the page did not know.
inline constexpr std::uint32_t browser_wheel_trackpad = 0x57484c31;
inline constexpr std::uint32_t browser_wheel_notch = 0x57484c32;
void service_browser_assets(document_history_t& history, const std::filesystem::path& asset_base,
                            std::uint64_t session, bool loaded, bool busy);
} // namespace platform
} // namespace wormedit
