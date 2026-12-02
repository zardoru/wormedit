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
void service_browser_assets(document_history_t& history, const std::filesystem::path& asset_base,
                            std::uint64_t session, bool loaded, bool busy);
} // namespace platform
} // namespace wormedit
