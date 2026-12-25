#include "ui/nuklear/audio/audio_scroll_bar.h"

#include "ui/nuklear/audio/audio_state.h"
#include "ui/nuklear/chrome/chrome.h"
#include "ui/nuklear/chrome/color.h"
#include "ui/nuklear/render/theme.h"

#include <wormedit/audio/waveform_viewport.h>

#include <algorithm>
#include <cstdint>

namespace wormedit::ui {
namespace {

// Where the visible part of the sound sits on the bar. A thumb too short to grab is widened, and
// then the rest of the track stands for the rest of the sound.
struct scroll_thumb_t {
    [[nodiscard]] static auto from(const audio::waveform_viewport_t& viewport, struct nk_rect track) -> scroll_thumb_t {
        constexpr float shortest = 36.0f;
        const auto visible = audio::waveform_viewport_end_frame(viewport) - viewport.begin_frame;
        const auto part = static_cast<double>(visible) / static_cast<double>(viewport.total_frames);
        const auto width = std::clamp(static_cast<float>(part * track.w), std::min(shortest, track.w), track.w);
        return {.travel = track.w - width, .hidden_frames = viewport.total_frames - visible, .bounds = nk_rect(
            track.x + (viewport.total_frames == visible ? 0.0f : static_cast<float>(
                static_cast<double>(viewport.begin_frame) / static_cast<double>(viewport.total_frames - visible)) * (track.w - width)),
            track.y, width, track.h)};
    }
    [[nodiscard]] auto begin_frame_at(float x, struct nk_rect track) const -> std::uint64_t {
        const auto place = travel <= 0.0f ? 0.0 : std::clamp(static_cast<double>((x - track.x) / travel), 0.0, 1.0);
        return static_cast<std::uint64_t>(place * static_cast<double>(hidden_frames));
    }

    float travel{};
    std::uint64_t hidden_frames{};
    struct nk_rect bounds{};
};

// Six dots, like the grip of the seek bar at the top.
void draw_grip(nk_command_buffer* canvas, struct nk_rect thumb) {
    const auto color = theme::ui(theme::UiColor::background);
    for (int column = 0; column < 3; ++column)
        for (int row = 0; row < 2; ++row)
            nk_fill_circle(canvas, nk_rect(thumb.x + thumb.w * 0.5f - 5.0f + static_cast<float>(column) * 4.0f,
                                           thumb.y + thumb.h * 0.5f - 3.0f + static_cast<float>(row) * 4.0f, 2.0f, 2.0f), color);
}

void update_scroll(nk_context* context, audio::waveform_viewport_t& viewport, struct nk_rect track) {
    auto& grab = worm_ui_nuklear_audio_state().scroll_grab_x;
    const auto& input = context->input;
    if ((context->current->flags & NK_WINDOW_NO_INPUT) || !nk_input_is_mouse_down(&input, NK_BUTTON_LEFT)) {
        grab.reset();
        return;
    }
    const auto thumb = scroll_thumb_t::from(viewport, track);
    const auto x = input.mouse.pos.x;
    if (!grab) {
        if (!nk_input_is_mouse_click_down_in_rect(&input, NK_BUTTON_LEFT, track, nk_true)) return;
        const bool is_on_thumb = x >= thumb.bounds.x && x <= thumb.bounds.x + thumb.bounds.w;
        grab = is_on_thumb ? x - thumb.bounds.x : thumb.bounds.w * 0.5f;
        if (is_on_thumb) return;
    }
    viewport.begin_frame = thumb.begin_frame_at(x - *grab, track);
    viewport = audio::clamp_waveform_viewport(viewport);
}

} // namespace

void render_audio_scroll_bar(nk_context* context, audio::waveform_viewport_t& viewport) {
    nk_layout_row_dynamic(context, audio_scroll_bar_height, 1);
    struct nk_rect track{};
    if (nk_widget(&track, context) == NK_WIDGET_INVALID || track.w <= 1.0f || !audio::is_waveform_viewport_valid(viewport)) return;
    update_scroll(context, viewport, track);
    const auto thumb = scroll_thumb_t::from(viewport, track);
    const bool is_held = worm_ui_nuklear_audio_state().scroll_grab_x.has_value();
    const bool can_scroll = thumb.hidden_frames != 0;
    const bool is_hovered = is_held || (!(context->current->flags & NK_WINDOW_NO_INPUT) &&
                                        nk_input_is_mouse_hovering_rect(&context->input, thumb.bounds));
    auto* canvas = nk_window_get_canvas(context);
    nk_fill_rect(canvas, track, metrics::radius_control, theme::ui(theme::UiColor::waveform_background));
    const auto color = theme::ui(can_scroll && is_hovered ? theme::UiColor::text_bright : theme::UiColor::text_muted);
    nk_fill_rect(canvas, thumb.bounds, metrics::radius_control, can_scroll ? color : chrome::with_alpha(color, 70));
    if (can_scroll) draw_grip(canvas, thumb.bounds);
    if (!is_held && nuklear::tooltip::hovered(context, track))
        nuklear::tooltip::text(context, can_scroll ? "Drag to scroll through the sound" : "The whole sound is in view. Zoom in to scroll.");
}

} // namespace wormedit::ui
