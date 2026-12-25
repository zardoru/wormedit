#include "ui/nuklear/audio/audio_state.h"
#include "core/text_util.h"
#include <algorithm>

auto worm_ui_nuklear_audio_state_t::matches_tags(std::span<const std::string> tags) const -> bool {
    const auto needle = wormedit::text_util::ascii_lowercase(tag_filter);
    return needle.empty() || std::ranges::any_of(tags, [&needle](const auto& tag) {
        return wormedit::text_util::ascii_lowercase(tag).find(needle) != std::string::npos;
    });
}

auto worm_ui_nuklear_audio_state() noexcept -> worm_ui_nuklear_audio_state_t& {
    static worm_ui_nuklear_audio_state_t state;
    return state;
}

void worm_ui_nuklear_reset_audio_state() {
    worm_ui_nuklear_audio_state() = {};
}

auto worm_ui_nuklear_audio_list_key_command(int direction, bool audition) noexcept -> bool {
    auto& state = worm_ui_nuklear_audio_state();
    if (!state.sound_list_valid || !state.sound_list_focused)
        return false;
    if (direction < 0) state.list_move_pending = -1;
    else if (direction > 0) state.list_move_pending = 1;
    state.list_audition_pending = state.list_audition_pending || audition;
    return true;
}

auto worm_ui_nuklear_audio_play_pause_key(bool is_pressed) noexcept -> bool {
    auto& state = worm_ui_nuklear_audio_state();
    if (!state.can_play_shown_sound) return false;
    state.play_pause_pending = state.play_pause_pending || is_pressed;
    return true;
}

void worm_ui_nuklear_audio_zoom_text(const char* text) noexcept {
    for (const char* character = text; character && *character != '\0'; ++character)
        worm_ui_nuklear_audio_state().waveform_zoom_steps_pending += *character == '+' ? 1 : *character == '-' ? -1 : 0;
}
