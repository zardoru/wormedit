#pragma once
#include "ui/frontend/request_stamp.h"
#include "ui/nuklear/compose/compose_state.h"
#include "ui/nuklear/chrome/chrome.h"
#include "ui/nuklear/chrome/popup_lifecycle.h"
#include <algorithm>
#include <optional>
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
inline auto catalog_confirmation(worm_ui_nuklear_compose_state_t::bga_catalog_t& catalog)
    -> CatalogConfirmation {
    return {catalog.bga_renumber_confirmation_open, catalog.bga_renumber_release_pending,
        catalog.bga_renumber_project, catalog.bga_renumber_chart, catalog.bga_renumber_revision,
        catalog.bga_renumber_resources, true};
}
// Temporary Sounds adapter until its renderer moves to the narrow contract.
inline auto catalog_confirmation(worm_ui_nuklear_compose_state_t& state, bool bga)
    -> CatalogConfirmation {
    if (bga) return catalog_confirmation(state.bga_catalog);
    return {state.keysound_slots.keysound_renumber_confirmation_open, state.keysound_slots.keysound_renumber_release_pending,
        state.keysound_slots.keysound_renumber_project, state.keysound_slots.keysound_renumber_chart, state.keysound_slots.keysound_renumber_revision,
        state.keysound_slots.keysound_renumber_resources, false};
}
inline void open_catalog_confirmation(CatalogConfirmation state, request_stamp_t stamp,
                                     const std::vector<std::uint64_t>& resources) {
    state.open = true;
    state.project = stamp.project_id.value;
    state.chart = stamp.chart_id.value;
    state.revision = stamp.document_revision;
    state.resources = resources;
}
// Temporary Sounds adapter until its renderer moves to the narrow contract.
inline void open_catalog_confirmation(CatalogConfirmation state, const compose_view_t& view,
                                     const std::vector<std::uint64_t>& resources) {
    open_catalog_confirmation(state, request_stamp_t::of(view), resources);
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
    const chrome::PopupContextStamp current{.project_id = stamp.project_id.value,
        .chart_id = stamp.chart_id.value, .revision = stamp.document_revision};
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
// Temporary Sounds adapter until its renderer moves to the narrow contract.
inline auto render_catalog_confirmation(nk_context* context, const compose_view_t& view,
                                       CatalogConfirmation state, bool bga) -> std::optional<bool> {
    const bool available = bga ? view.bga_ids_available : view.sounds.keysound_ids_available;
    state.bga = bga;
    return render_catalog_confirmation(context, request_stamp_t::of(view), state, available);
}
inline auto slot_review_active(const worm_ui_nuklear_compose_state_t& state) -> bool {
    return state.keysound_slots.keysound_slot_confirmation_open || state.keysound_slots.keysound_slot_release_pending ||
           state.keysound_slots.keysound_slot_batch.open || state.keysound_slots.keysound_slot_batch.commit_pending;
}
} // namespace wormedit::ui::nuklear
