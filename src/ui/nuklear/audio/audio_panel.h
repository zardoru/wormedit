#pragma once

#include <span>

struct nk_context;
namespace wormedit::ui {
class audio_sounds_dock_t;
struct audio_slices_view_t;
struct audio_ui_window_t;
struct waveform_row_view_t;
}

[[nodiscard]] int worm_ui_nuklear_audio_slices_view_valid(const wormedit::ui::audio_slices_view_t* view);

void worm_ui_nuklear_render_audio_slices(struct nk_context* context,
                                         const wormedit::ui::audio_slices_view_t* view,
                                         wormedit::ui::audio_ui_window_t* action, bool show_asset_catalog,
                                         bool window_focused,
                                         std::span<const wormedit::ui::waveform_row_view_t> columns = {},
                                         const wormedit::ui::audio_sounds_dock_t* dock = nullptr);
