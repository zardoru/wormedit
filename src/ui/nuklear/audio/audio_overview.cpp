#include "ui/nuklear/audio/audio_overview.h"

#include "ui/nuklear/audio/audio_state.h"
#include "ui/nuklear/audio/audio_waveform_axis.h"
#include "ui/nuklear/chrome/chrome.h"
#include "ui/nuklear/chrome/color.h"
#include "ui/nuklear/render/theme.h"

#include <wormedit/audio/waveform_viewport.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace wormedit::ui {
namespace {

constexpr float grip_height = 14.0f;

// Which part of the row the frame covers. A frame too narrow to grab is widened, and then the rest
// of the row stands for the rest of the sound.
struct visible_frame_t {
    [[nodiscard]] static auto from(const audio::waveform_viewport_t& viewport, struct nk_rect row) -> visible_frame_t {
        constexpr float narrowest = 36.0f;
        const auto visible = audio::waveform_viewport_end_frame(viewport) - viewport.begin_frame;
        const auto part = static_cast<double>(visible) / static_cast<double>(viewport.total_frames);
        const auto width = std::clamp(static_cast<float>(part * row.w), std::min(narrowest, row.w), row.w);
        const auto hidden = viewport.total_frames - visible;
        const auto place = hidden == 0 ? 0.0 : static_cast<double>(viewport.begin_frame) / static_cast<double>(hidden);
        return {.travel = row.w - width, .hidden_frames = hidden,
                .bounds = nk_rect(row.x + static_cast<float>(place) * (row.w - width), row.y, width, row.h)};
    }
    [[nodiscard]] auto begin_frame_at(float x, struct nk_rect row) const -> std::uint64_t {
        const auto place = travel <= 0.0f ? 0.0 : std::clamp(static_cast<double>((x - row.x) / travel), 0.0, 1.0);
        return static_cast<std::uint64_t>(place * static_cast<double>(hidden_frames));
    }
    [[nodiscard]] auto grip() const -> struct nk_rect {
        return nk_rect(bounds.x, bounds.y + bounds.h - grip_height, bounds.w, grip_height);
    }

    float travel{};
    std::uint64_t hidden_frames{};
    struct nk_rect bounds{};
};

// Six dots, like the grip of the seek bar at the top.
void draw_grip_dots(nk_command_buffer* canvas, struct nk_rect grip) {
    const auto color = theme::ui(theme::UiColor::background);
    for (int column = 0; column < 3; ++column)
        for (int row = 0; row < 2; ++row)
            nk_fill_circle(canvas, nk_rect(grip.x + grip.w * 0.5f - 5.0f + static_cast<float>(column) * 4.0f,
                                           grip.y + grip.h * 0.5f - 3.0f + static_cast<float>(row) * 4.0f, 2.0f, 2.0f), color);
}

void draw_caption(nk_context* context, nk_command_buffer* canvas, struct nk_rect grip, std::string_view text) {
    const auto* font = theme::small_font ? theme::small_font : context->style.font;
    const auto width = font->width(font->userdata, font->height, text.data(), static_cast<int>(text.size()));
    nk_draw_text(canvas, nk_rect(grip.x + (grip.w - width) * 0.5f, grip.y + (grip.h - font->height) * 0.5f, width + 1.0f, font->height),
                 text.data(), static_cast<int>(text.size()), font, nk_rgba(0, 0, 0, 0), theme::ui(theme::UiColor::text_muted));
}

void draw_peaks(nk_command_buffer* canvas, struct nk_rect bounds, std::span<const float> peaks) {
    if (peaks.empty()) return;
    // Quiet sounds fill the row too: it shows where the notes are, not how loud they are.
    const auto loudest = std::max(0.001f, std::ranges::max(peaks));
    const auto color = theme::ui(theme::UiColor::waveform_rms);
    const auto width = bounds.w / static_cast<float>(peaks.size());
    auto x = bounds.x;
    for (const auto peak : peaks) {
        const auto height = std::max(1.0f, peak / loudest * bounds.h);
        // Whole pixels, so that no gaps show between the bars.
        nk_fill_rect(canvas, nk_rect(std::floor(x), bounds.y + (bounds.h - height) * 0.5f, std::ceil(x + width) - std::floor(x), height), 0.0f, color);
        x += width;
    }
}

void update_scroll(nk_context* context, audio::waveform_viewport_t& viewport, struct nk_rect row) {
    auto& grab = worm_ui_nuklear_audio_state().scroll_grab_x;
    const auto& input = context->input;
    if ((context->current->flags & NK_WINDOW_NO_INPUT) || !nk_input_is_mouse_down(&input, NK_BUTTON_LEFT)) {
        grab.reset();
        return;
    }
    const auto frame = visible_frame_t::from(viewport, row);
    const auto x = input.mouse.pos.x;
    if (!grab) {
        if (!nk_input_is_mouse_click_down_in_rect(&input, NK_BUTTON_LEFT, row, nk_true)) return;
        const bool is_on_frame = x >= frame.bounds.x && x <= frame.bounds.x + frame.bounds.w;
        grab = is_on_frame ? x - frame.bounds.x : frame.bounds.w * 0.5f;
        if (is_on_frame) return;
    }
    viewport.begin_frame = frame.begin_frame_at(x - *grab, row);
    viewport = audio::clamp_waveform_viewport(viewport);
}

// Shades what the waveform does not show, and frames what it does.
void draw_visible_frame(nk_context* context, nk_command_buffer* canvas, struct nk_rect row, const visible_frame_t& frame,
                        bool is_hovered) {
    const auto& bounds = frame.bounds;
    const bool can_scroll = frame.hidden_frames != 0;
    const auto shade = chrome::with_alpha(theme::ui(theme::UiColor::background), 170);
    nk_fill_rect(canvas, nk_rect(row.x, row.y, bounds.x - row.x, row.h), 0.0f, shade);
    nk_fill_rect(canvas, nk_rect(bounds.x + bounds.w, row.y, row.x + row.w - bounds.x - bounds.w, row.h), 0.0f, shade);
    const auto color = !can_scroll ? chrome::with_alpha(theme::ui(theme::UiColor::text_muted), 70)
                                   : theme::ui(is_hovered ? theme::UiColor::text_bright : theme::UiColor::text_muted);
    nk_stroke_rect(canvas, nk_rect(bounds.x + 0.5f, bounds.y + 0.5f, bounds.w - 1.0f, bounds.h - 1.0f), metrics::radius_control, 1.0f, color);
    nk_fill_rect(canvas, frame.grip(), metrics::radius_control, color);
    if (can_scroll) draw_grip_dots(canvas, frame.grip());
    else draw_caption(context, canvas, frame.grip(), "Whole sound");
}

} // namespace

void render_audio_overview(nk_context* context, std::span<const float> peaks, std::optional<std::uint64_t> playing_frame,
                           audio::waveform_viewport_t& viewport) {
    nk_layout_row_dynamic(context, audio_overview_height, 1);
    struct nk_rect row{};
    if (nk_widget(&row, context) == NK_WIDGET_INVALID || row.w <= 2.0f * audio_waveform_edge_width + 1.0f ||
        !audio::is_waveform_viewport_valid(viewport)) return;
    row.x += audio_waveform_edge_width;
    row.w -= 2.0f * audio_waveform_edge_width;
    update_scroll(context, viewport, row);
    const auto frame = visible_frame_t::from(viewport, row);
    const bool is_held = worm_ui_nuklear_audio_state().scroll_grab_x.has_value();
    const bool is_hovered = is_held || (!(context->current->flags & NK_WINDOW_NO_INPUT) &&
                                        nk_input_is_mouse_hovering_rect(&context->input, frame.bounds));
    auto* canvas = nk_window_get_canvas(context);
    nk_fill_rect(canvas, row, metrics::radius_control, theme::ui(theme::UiColor::waveform_background));
    draw_peaks(canvas, nk_rect(row.x, row.y + 2.0f, row.w, row.h - grip_height - 4.0f), peaks);
    draw_visible_frame(context, canvas, row, frame, is_hovered);
    if (playing_frame) {
        const auto place = static_cast<double>(*playing_frame) / static_cast<double>(viewport.total_frames);
        const auto x = row.x + static_cast<float>(std::min(place, 1.0)) * row.w;
        nk_stroke_line(canvas, x, row.y, x, row.y + row.h - grip_height, 1.0f, theme::ui(theme::UiColor::text_bright));
    }
    if (!is_held && nuklear::tooltip::hovered(context, row))
        nuklear::tooltip::text(context, frame.hidden_frames != 0 ? "The whole sound. The frame is the part shown above: drag it to scroll."
                                                                 : "The whole sound, all of it shown above. Zoom in to scroll.");
}

} // namespace wormedit::ui
