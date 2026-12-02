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
// What the page knows about the wheel event SDL is about to deliver: 0 unknown, 1 trackpad (smooth
// pixel motion), 2 mouse wheel notch. SDL only reports pixels / 100, which cannot tell them apart.
[[nodiscard]] auto browser_wheel_hint() -> int;
void service_browser_assets(document_history_t& history, const std::filesystem::path& asset_base,
                            std::uint64_t session, bool loaded, bool busy);
} // namespace platform
} // namespace wormedit
