#pragma once

#include <cstdint>

struct nk_context;

namespace wormedit::ui {
struct audio_slices_view_t;
struct audio_ui_window_t;
struct compose_sounds_view_t;
struct compose_ui_window_t;

// Compose's Sounds list as Audio Slices shows it. Selecting a sound in either selects it in both,
// so a sound picked in Compose is the one that opens here.
class audio_sounds_dock_t {
public:
    audio_sounds_dock_t(const compose_sounds_view_t& sounds, compose_ui_window_t& window, bool input_available)
        : sounds_(sounds), window_(window), input_available_(input_available) {}

    // The list is a chart's: without one there is nothing to render.
    [[nodiscard]] auto is_available() const -> bool;
    void render(nk_context* context, const audio_slices_view_t& view, audio_ui_window_t& action) const;
    // Keeps the two selections the same while the list is folded away.
    void follow_selection(const audio_slices_view_t& view, audio_ui_window_t& action) const;

private:
    void handle_keys(const audio_slices_view_t& view, audio_ui_window_t& action) const;

    const compose_sounds_view_t& sounds_;
    compose_ui_window_t& window_;
    bool input_available_;
};
} // namespace wormedit::ui
