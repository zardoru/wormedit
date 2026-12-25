#pragma once

#include "wormedit/nuklear_config.h"

namespace wormedit::audio { struct waveform_viewport_t; }

namespace wormedit::ui {

inline constexpr float audio_scroll_bar_height = 18.0f;

// One row with the whole sound as its track and the visible part as its thumb. Dragging the thumb
// scrolls; pressing elsewhere goes there.
void render_audio_scroll_bar(nk_context* context, audio::waveform_viewport_t& viewport);

} // namespace wormedit::ui
