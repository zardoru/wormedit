#pragma once
#include "ui/frontend/request_stamp.h"
#include "ui/nuklear/chrome/chrome.h"
#include "ui/nuklear/chrome/popup_lifecycle.h"
#include <algorithm>
#include <optional>
#include <vector>

struct compose_bga_catalog_state_t;
namespace wormedit::ui::nuklear {
struct CatalogConfirmation {
    bool& open;
    bool& release;
    std::uint64_t& project;
    std::uint64_t& chart;
    std::uint64_t& revision;
    std::vector<std::uint64_t>& resources;
    bool bga;
};
auto catalog_confirmation(compose_bga_catalog_state_t& catalog) -> CatalogConfirmation;

inline void open_catalog_confirmation(CatalogConfirmation state, request_stamp_t stamp,
                                     const std::vector<std::uint64_t>& resources) {
    state.open = true;
    state.project = stamp.project_id.value;
    state.chart = stamp.chart_id.value;
    state.revision = stamp.document_revision;
    state.resources = resources;
}
inline void close_catalog_confirmation(CatalogConfirmation state) {
    state.open = false;
    chrome::popup_arm_release(state.release);
    state.resources.clear();
}
// None means still open or cancelled; false/true select the captured subset/all.
inline auto render_catalog_confirmation(nk_context* context, request_stamp_t stamp,
                                       CatalogConfirmation state, bool available) -> std::optional<bool> {
    if (!state.open) return std::nullopt;
    const auto bounds = nk_rect(0, 60, std::min(360.0f, nk_window_get_content_region(context).w),
                                204 + 2 * chrome::menu_padding);
    const auto* title = state.bga ? "Renumber BMP IDs" : "Renumber WAV IDs";
    const auto current = chrome::PopupContextStamp::from(stamp);
    if (!available || !chrome::popup_context_matches(
            {state.project, state.chart, state.revision}, current)) {
        close_catalog_confirmation(state);
        chrome::dismiss_popup(context, title, bounds);
        return std::nullopt;
    }
    chrome::MenuSurface surface{};
    if (!chrome::surface_popup_begin(context, title, bounds, surface)) {
        close_catalog_confirmation(state);
        return std::nullopt;
    }
    nk_layout_row_dynamic(context, 66, 1);
    nk_label_wrap(context, state.bga
        ? "Renumber BMP IDs in natural name order? Choose selected images or all BGA."
        : "Renumber WAV IDs in natural name order? Choose the selected sounds or the whole list.");
    nk_layout_row_dynamic(context, 28, 2);
    std::optional<bool> choice;
    if (!state.resources.empty() && wormedit::ui::chrome::button_label(context, "Selected")) choice = false;
    if (wormedit::ui::chrome::button_label(context, state.bga ? "All BGA" : "All sounds")) choice = true;
    if (wormedit::ui::chrome::button_label(context, "Cancel")) close_catalog_confirmation(state);
    if (!state.open || choice.has_value()) nk_popup_close(context);
    chrome::surface_popup_end(context, surface);
    return choice;
}
} // namespace wormedit::ui::nuklear
