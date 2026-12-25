#include "ui/nuklear/app/frontend_transport.h"
#include "ui/nuklear/app/frontend_compose_input.h"
#include "ui/nuklear/app/frontend_events.h"
#include "ui/nuklear/app/frontend_modal_input.h"
#include "ui/nuklear/app/frontend_notifications.h"
#include "ui/nuklear/app/frontend_platform.h"
#include "ui/nuklear/app/frontend_project_dialogs.h"
#include "ui/frontend/actions.h"
#include "ui/frontend/runtime.h"
#include "ui/frontend/workspace_types.h"
#include "ui/frontend/workspace.h"
#include "ui/frontend/transport_status.h"
#include "ui/nuklear/audio/player_preview.h"
#include "ui/nuklear/chrome/chrome.h"
#include "ui/nuklear/chrome/popup_lifecycle.h"
#include "ui/nuklear/chrome/text_fit.h"
#include "ui/nuklear/chrome/tooltip.h"
#include "ui/nuklear/compose/compose_canvas.h"
#include "ui/nuklear/compose/compose_panel.h"
#include "ui/nuklear/compose/compose_snap_grid.h"
#include "ui/nuklear/compose/compose_state.h"
#include "ui/nuklear/compose/compose_ui_window_of.h"
#include "ui/nuklear/render/theme.h"
#include "ui/nuklear/render/vector_icons.h"

#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <string>
#include <utility>

namespace frontend = wormedit::ui::nuklear::frontend;
using namespace frontend;
using wormedit::ui::lucide::Glyph;

namespace {
struct frontend_transport_state_t {
    // Last drawn bounds for wheel and pointer routing.
    std::optional<struct nk_rect> player_preview_bounds{};
    double player_preview_wheel_steps{};
    bool player_preview_owns_press{};
    wormedit::ui::transport_status_text_t status_text;
};
frontend_transport_state_t transport_state;
} // namespace

bool frontend::take_player_preview_wheel(const SDL_MouseWheelEvent* event) {
    if (!transport_state.player_preview_bounds || (SDL_GetModState() & (SDL_KMOD_CTRL | SDL_KMOD_GUI)) == 0)
        return false;
    const auto& bounds = *transport_state.player_preview_bounds;
    if (event->mouse_x < bounds.x || event->mouse_x >= bounds.x + bounds.w ||
        event->mouse_y < bounds.y || event->mouse_y >= bounds.y + bounds.h) return false;
    transport_state.player_preview_wheel_steps += event->direction == SDL_MOUSEWHEEL_FLIPPED ? -event->y : event->y;
    return true;
}

// A press that starts on the floating preview belongs to it until every button is up; Compose
// reads raw pointer input, so without this a click on the preview would also hit the canvas
// behind it. A press that started in Compose stays Compose's even if it is released over it.

static bool is_in_player_preview(struct nk_vec2 point) {
    if (!transport_state.player_preview_bounds) return false;
    const auto& bounds = *transport_state.player_preview_bounds;
    return point.x >= bounds.x && point.x < bounds.x + bounds.w && point.y >= bounds.y &&
           point.y < bounds.y + bounds.h;
}

bool frontend::update_player_preview_press_ownership(const struct nk_mouse& mouse) {
    bool any_down = false;
    for (const auto& button : mouse.buttons) {
        const bool pressed_here = button.clicked != 0 && (button.down != 0 || button.clicked > 1);
        if (pressed_here && is_in_player_preview(button.clicked_pos)) transport_state.player_preview_owns_press = true;
        any_down = any_down || button.down != 0;
    }
    const bool owned = transport_state.player_preview_owns_press;
    if (!any_down) transport_state.player_preview_owns_press = false;
    return owned;
}

static bool status_minimap_available(const wormedit::ui::compose_view_t& view) {
    const bool has_timeline = view.bgm_bar_chart_timeline || view.has_bgm_events ||
        !view.bgm_bar_rows.empty() || !view.waveform_overview_rows.empty();
    return view.visible && view.scene_available && has_timeline &&
           worm_ui_nuklear_compose_overview_valid(&view);
}

static bool render_minimap_option(wormedit::ui::workspace_action_t& action, const char* label,
                                  WormUiComposeInputKind kind, bool checked) {
    nk_layout_row_dynamic(ui_context(), wormedit::ui::metrics::control_primary, 1);
    if (!wormedit::ui::chrome::button_label(ui_context(), label) ||
        action.input.compose_inputs.size() >= wormedit::ui::compose_input_admission_limit)
        return false;
    auto& input = action.input.compose_inputs.emplace_back();
    input = {};
    input.kind = kind;
    input.overview_primary = !checked;
    return true;
}

static void render_minimap_preferences(const wormedit::ui::workspace_view_t& view,
                                      wormedit::ui::workspace_action_t* action, struct nk_rect bounds) {
    static bool open = false;
    static struct nk_rect popup_bounds{};
    // Escape or a press outside closes it; the right-click that opens it is not a dismissal.
    const bool was_open = open;
    if (open && wormedit::ui::chrome::popup_dismiss_requested(ui_context(),
            wormedit::ui::chrome::popup_screen_bounds(ui_context(), popup_bounds))) {
        open = false;
        wormedit::ui::chrome::dismiss_popup(ui_context(), "Minimap preferences", popup_bounds);
    }
    if (nk_input_mouse_clicked(&ui_context()->input, NK_BUTTON_RIGHT, bounds) && !was_open) {
        const auto content = nk_window_get_content_region(ui_context());
        const auto height = (view.compose.bgm_bar_nps_available ? 90.0f : 60.0f)
            + 2 * wormedit::ui::chrome::menu_padding;
        popup_bounds = nk_rect(
            std::clamp(bounds.x - content.x, 0.0f, std::max(0.0f, content.w - 340.0f)),
            std::max(0.0f, bounds.y - content.y - height), 340, height);
        open = true;
    }
    if (!open) return;
    wormedit::ui::chrome::MenuSurface surface{};
    if (!wormedit::ui::chrome::surface_popup_begin(ui_context(), "Minimap preferences", popup_bounds,
                                                   surface)) {
        open = false;
        return;
    }
    const char* label = view.minimap_click_moves_paused_playhead
        ? "[x] Plain click moves paused playhead" : "[ ] Plain click moves paused playhead";
    const bool density_visible = view.compose.bgm_bar_nps_visible;
    if (render_minimap_option(*action, label, WORM_UI_COMPOSE_INPUT_SET_MINIMAP_PAUSED_BEHAVIOR,
                              view.minimap_click_moves_paused_playhead) ||
        (view.compose.bgm_bar_nps_available &&
         render_minimap_option(*action,
            density_visible ? "[x] Show notes per second" : "[ ] Show notes per second",
            WORM_UI_COMPOSE_INPUT_SET_MINIMAP_NPS, density_visible))) {
        open = false;
        nk_popup_close(ui_context());
    }
    wormedit::ui::chrome::surface_popup_end(ui_context(), surface);
}

static void render_status_minimap(const wormedit::ui::workspace_view_t& view,
                                  wormedit::ui::workspace_action_t* action, bool available) {
    if (available && view.compose.bgm_bar_rows.empty() && !view.compose.bgm_bar_chart_timeline) {
        const auto bounds = nk_widget_bounds(ui_context());
        nk_widget_disable_begin(ui_context());
        nk_label(ui_context(), "Overview unavailable", NK_TEXT_CENTERED);
        nk_widget_disable_end(ui_context());
        if (wormedit::ui::nuklear::tooltip::hovered(ui_context(), bounds))
            wormedit::ui::nuklear::tooltip::text(
                ui_context(), "Audio is unavailable for this chart overview.");
        return;
    }
    struct nk_rect bounds{};
    const auto widget = available ? nk_widget(&bounds, ui_context()) : NK_WIDGET_INVALID;
    const bool interactive = widget == NK_WIDGET_VALID || widget == NK_WIDGET_ROM;
    const bool readonly = (ui_context()->current->layout->flags & NK_WINDOW_ROM) != 0;
    const bool focused = window_focused() && interactive && !readonly &&
        !is_new_project_wizard_open() && !project_dialog_active() &&
        view.pending_bms_encoding_path.empty();
    auto compose_window = wormedit::ui::compose_ui_window_of(*action);
    worm_ui_nuklear_render_compose_bgm_bar(ui_context(), &view.compose, &compose_window, bounds, focused);
    if (available && window_focused() && !is_new_project_wizard_open() && !project_dialog_active())
        render_minimap_preferences(view, action, bounds);
}

static void render_elided_status_label(std::string_view text, nk_flags alignment,
                                       struct nk_color color) {
    const auto bounds = nk_widget_bounds(ui_context());
    const auto* font = ui_context()->style.font;
    const auto label = wormedit::ui::chrome::fit_text_with_ellipsis(font, text, bounds.w);
    nk_label_colored(ui_context(), label.c_str(), alignment, color);
    if (wormedit::ui::nuklear::tooltip::hovered(ui_context(), bounds))
        wormedit::ui::nuklear::tooltip::text(ui_context(), text);
}

static auto workspace_status_text(const wormedit::ui::workspace_view_t& view, std::size_t selected)
    -> const wormedit::ui::transport_status_text_t& {
    auto& text = transport_state.status_text;
    const auto line = view.file_jobs.saving.active ? view.file_jobs.saving.label
        : view.notifications.current_text.empty() ? view.status_text : view.notifications.current_text;
    const bool input = std::ranges::any_of(ui_context()->input.mouse.buttons,
        [](const auto& button) { return button.clicked != 0; }) ||
        std::ranges::any_of(ui_context()->input.keyboard.keys,
        [](const auto& key) { return key.clicked != 0; });
    const auto rate = view.transport_sample_rate == 0 ? 1U : view.transport_sample_rate;
    const auto clock_at = [rate](std::uint64_t frame) {
        return wormedit::ui::transport_clock_t{.seconds = frame / rate,
            .milliseconds = static_cast<std::uint32_t>((frame % rate) * 1000 / rate)};
    };
    text.refresh({.status = line, .artist = view.artist, .difficulty = view.selected_difficulty,
        .selected = selected, .playing = view.transport_playing, .immediate = input,
        .source_clock = clock_at(view.transport_source_clock_frame), .compose_clock = clock_at(view.transport_compose_clock_frame),
        .clocks_differ = view.transport_clocks_differ, .time_is_source = view.transport_time_is_source,
        .position = view.transport_position}, SDL_GetTicksNS());
    return text;
}

static void render_transport_rate(const wormedit::ui::workspace_view_t& view, wormedit::ui::workspace_action_t* action) {
    const auto& rates = view.playback_rates;
    if (rates.entries.empty()) return;
    int index = static_cast<int>(rates.entries.size()) - 1;
    for (std::size_t i = 0; i < rates.entries.size(); ++i)
        if (rates.entries[i].id == view.transport_rate_id) index = static_cast<int>(i);
    int target = index;
    nk_spacing(ui_context(), 1);
    if (!view.transport_rate_available) nk_widget_disable_begin(ui_context());
    if (wormedit::ui::chrome::IconButton{Glyph::chevron_left, "Slower playback rate"}.render(ui_context()) &&
        index > 0) target = index - 1;
    nk_label(ui_context(), rates.entries[index].label.data(), NK_TEXT_CENTERED);
    if (wormedit::ui::chrome::IconButton{Glyph::chevron_right, "Faster playback rate"}.render(ui_context()) &&
        index + 1 < static_cast<int>(rates.entries.size())) target = index + 1;
    if (!view.transport_rate_available) nk_widget_disable_end(ui_context());
    nk_spacing(ui_context(), 1);
    if (view.transport_rate_available && target != index && action->kind == WORM_UI_WORKSPACE_ACTION_NONE) {
        action->kind = WORM_UI_WORKSPACE_ACTION_TRANSPORT_SET_RATE;
        action->transport.rate_index = static_cast<uint8_t>(target);
        action->transport.rate_id = rates.entries[target].id;
    }
    if (!view.transport_keep_pitch_available) nk_widget_disable_begin(ui_context());
    const auto* keep_pitch_hint = view.transport_keep_pitch_available
        ? "Preserve pitch at reduced speed" : "Keep pitch is unavailable without audio output";
    if (wormedit::ui::chrome::IconButton{Glyph::music_2, keep_pitch_hint,
                                         view.transport_keep_pitch}.render(ui_context()) &&
        view.transport_keep_pitch_available && action->kind == WORM_UI_WORKSPACE_ACTION_NONE) {
        action->kind = WORM_UI_WORKSPACE_ACTION_TRANSPORT_SET_KEEP_PITCH;
        action->transport.keep_pitch = !view.transport_keep_pitch;
    }
    if (!view.transport_keep_pitch_available) nk_widget_disable_end(ui_context());
}

static void render_metronome_toggle(const wormedit::ui::workspace_view_t& view,
                                    wormedit::ui::workspace_action_t& action) {
    if (!view.transport_metronome_available) nk_widget_disable_begin(ui_context());
    const auto hint = view.transport_metronome_enabled ? "Disable metronome" : "Enable metronome";
    if (wormedit::ui::chrome::IconButton{Glyph::metronome, hint,
                                        view.transport_metronome_enabled}.render(ui_context()) &&
        view.transport_metronome_available && action.kind == WORM_UI_WORKSPACE_ACTION_NONE)
        action.kind = WORM_UI_WORKSPACE_ACTION_TRANSPORT_TOGGLE_METRONOME;
    if (!view.transport_metronome_available) nk_widget_disable_end(ui_context());
}

static bool snap_badge_available(const wormedit::ui::workspace_view_t& view) {
    const auto own = wormedit::ui::chrome::context_menu_owns_input(
        worm_ui_nuklear_compose_state().snap_grid.snap_grid_menu);
    return window_focused() && view.active_tab == wormedit::workspace_tab_t::compose &&
        view.compose.scene_available && !is_compose_input_occluded(view.compose) && !view.is_options_open() &&
        !project_modal_active(view) && !notification_modal() && !project_dialog_active() &&
        !nuklear_text_entry_active() && !ime_composition_active() &&
        !notification_document_gesture_active() && !view.compose.paste_active &&
        (!compose_popup_owns_input() || own);
}

// Play/pause and stop, shared by the status bar and the full-screen preview's transport strip.
static void render_play_stop_buttons(const wormedit::ui::workspace_view_t* view,
                                     wormedit::ui::workspace_action_t* action) {
    if (!view->transport_available) nk_widget_disable_begin(ui_context());
    const char* play_hint = view->transport_playing ? "Pause playback (Space)"
                            : view->transport_paused ? "Resume playback (Space)"
                            : view->compose.visible ? "Play from cursor (Space)"
                            : view->active_tab == wormedit::workspace_tab_t::audio_slices ? "Play chart" // Space plays the sound
                                                                                          : "Play chart (Space)";
    if (wormedit::ui::chrome::IconButton{view->transport_playing ? Glyph::pause : Glyph::play,
                                         play_hint,
                                         view->transport_playing}.render(ui_context()) &&
        view->transport_available)
        action->kind = WORM_UI_WORKSPACE_ACTION_TRANSPORT_PLAY_PAUSE;
    if (!view->transport_available) nk_widget_disable_end(ui_context());
    const bool can_stop = view->transport_playing || view->transport_paused || view->sound_playing;
    if (!can_stop) nk_widget_disable_begin(ui_context());
    if (wormedit::ui::chrome::IconButton{Glyph::square, "Stop playback"}
            .render(ui_context()) &&
        can_stop)
        action->kind = WORM_UI_WORKSPACE_ACTION_TRANSPORT_STOP;
    if (!can_stop) nk_widget_disable_end(ui_context());
}

static void render_status_transport_buttons(const wormedit::ui::workspace_view_t* view,
                                            wormedit::ui::workspace_action_t* action) {
    render_play_stop_buttons(view, action);
    if (wormedit::ui::chrome::IconButton{Glyph::eye,
                                         view->player_preview.visible ? "Hide player preview"
                                                                      : "Show player preview",
                                         view->player_preview.visible}.render(ui_context()) &&
        action->kind == WORM_UI_WORKSPACE_ACTION_NONE)
        action->kind = WORM_UI_WORKSPACE_ACTION_TOGGLE_PLAYER_PREVIEW;
    render_metronome_toggle(*view, *action);
}

static void render_transport_readout(const std::string& text, const std::string& hint,
                                     void (*draw)(nk_command_buffer*, struct nk_rect, struct nk_color),
                                     const std::string& alternate = {}) {
    struct nk_rect bounds{};
    if (nk_widget(&bounds, ui_context()) == NK_WIDGET_INVALID) return;
    const float icon_size = bounds.w < 110.0f ? 18.0f : 24.0f;
    const float text_offset = icon_size + 2.0f;
    const auto tint = ui_context()->style.text.color;
    draw(nk_window_get_canvas(ui_context()), nk_rect(bounds.x, bounds.y, icon_size, bounds.h), tint);
    const auto* font = ui_context()->style.font;
    nk_draw_text(nk_window_get_canvas(ui_context()),
        nk_rect(bounds.x + text_offset, bounds.y + (bounds.h - font->height) * 0.5f,
                bounds.w - text_offset, font->height), text.c_str(), static_cast<int>(text.size()),
        font, nk_rgba(0, 0, 0, 0), tint);
    if (wormedit::ui::nuklear::tooltip::hovered(ui_context(), bounds)) {
        const auto tooltip = hint + "\n" + text + (alternate.empty() ? std::string{} : "\n" + alternate);
        wormedit::ui::nuklear::tooltip::text(ui_context(), tooltip.c_str());
    }
}

// Columns render_transport_rate fills: gutter, slower, rate label, faster, gutter, keep pitch.
static void push_transport_rate_columns(nk_context* context, float control, float gutter) {
    nk_layout_row_template_push_static(context, gutter);
    wormedit::ui::chrome::IconButton::layout_columns(context, 1, control);
    nk_layout_row_template_push_static(context, 40);
    wormedit::ui::chrome::IconButton::layout_columns(context, 1, control);
    nk_layout_row_template_push_static(context, gutter);
    wormedit::ui::chrome::IconButton::layout_columns(context, 1, control);
}

struct status_bar_layout_t {
    bool show_snap{}, show_zoom{}, show_rate{}, show_badge{}, show_row{}, show_musical{}, show_details{};
    float control{}, gutter{}, snap{}, notification{}, time{}, row{}, musical{}, details{};

    static auto from(const wormedit::ui::workspace_view_t& view, std::size_t selected, float width)
        -> status_bar_layout_t {
        const bool compact = width < 1600.0f;
        const bool snap = view.compose.visible && view.compose.area_snap_denominator != 0;
        // The badge and the selection count both take room from the status text and the chart name.
        const bool badge = notification_badge_visible(view.notifications);
        return {.show_snap = snap,
            .show_zoom = !compact && snap && std::isfinite(view.compose.pixels_per_standard_measure),
            .show_rate = width >= 900.0f, .show_badge = badge, .show_row = !compact,
            .show_musical = width >= 1100.0f, .show_details = !compact,
            .control = compact ? 32.0f : wormedit::ui::chrome::IconButton::width,
            .gutter = compact ? 0.0f : 10.0f, .snap = 80.0f,
            .notification = width < 900.0f ? 40.0f : 180.0f,
            .time = compact ? 96.0f : 112.0f, .row = compact ? 68.0f : 92.0f,
            .musical = compact ? 60.0f : 88.0f,
            .details = compact ? 0.0f : badge && selected != 0 ? 80.0f : std::clamp((width - 960.0f) * 0.5f, 120.0f, 240.0f)};
    }
    void begin(nk_context* context) const {
        nk_layout_row_template_begin(context, 30);
        wormedit::ui::chrome::IconButton::layout_columns(context, 4, control);
        // Rate stepper: chevrons hug the value, with a gutter on both sides.
        if (show_rate) push_transport_rate_columns(context, control, gutter);
        if (show_snap) nk_layout_row_template_push_static(context, snap);
        if (show_zoom) nk_layout_row_template_push_static(context, 116);
        nk_layout_row_template_push_dynamic(context);
        if (show_badge) nk_layout_row_template_push_static(context, notification);
        nk_layout_row_template_push_static(context, time);
        if (show_row) nk_layout_row_template_push_static(context, row);
        if (show_musical) nk_layout_row_template_push_static(context, musical);
        if (show_details) nk_layout_row_template_push_static(context, details);
        nk_layout_row_template_end(context);
    }
    auto operator==(const status_bar_layout_t&) const -> bool = default;
};

void frontend::render_status_bar(const wormedit::ui::workspace_view_t* view,
                              wormedit::ui::workspace_action_t* action) {
    const auto selected = view->compose.visible ? std::max(view->compose.selected_object_count,
        view->compose.selected_note_count + view->compose.selected_bgm_event_count) : 0;
    const auto layout = status_bar_layout_t::from(*view, selected, nk_window_get_bounds(ui_context()).w);
    layout.begin(ui_context());
    render_status_transport_buttons(view, action);
    if (layout.show_rate) render_transport_rate(*view, action);
    if (layout.show_snap) {
        auto compose_window = wormedit::ui::compose_ui_window_of(*action);
        render_compose_snap_badge(ui_context(), view->compose, compose_window.compose, compose_window.stamp, snap_badge_available(*view));
    }
    if (layout.show_zoom)
        nk_labelf(ui_context(), NK_TEXT_CENTERED, "%.0f px/measure",
                  view->compose.pixels_per_standard_measure);
    const auto& status = workspace_status_text(*view, selected);
    render_elided_status_label(status.status(), NK_TEXT_LEFT, notification_status_color(view->notifications));
    if (layout.show_badge)
        render_notification_badge(view->notifications, action->notifications);
    const auto& other_time = status.other_elapsed();
    render_transport_readout(status.elapsed(), view->transport_time_is_source
            ? "Playhead time, source (minutes:seconds.milliseconds)"
            : "Playhead time, export cuts removed (minutes:seconds.milliseconds)",
        wormedit::ui::vector_icons::timer,
        other_time.empty() ? std::string{}
            : (view->transport_time_is_source ? "Export cuts removed: " : "Source: ") + other_time);
    if (layout.show_row) render_transport_readout(status.source_row(), "Current absolute chart row (zero-based, source)",
        wormedit::ui::vector_icons::grid,
        status.compose_row().empty() ? std::string{} : "Export cuts removed: " + status.compose_row());
    if (layout.show_musical) render_transport_readout(status.source_musical_position(), "Measure:beat (one-based, using the chart meter, source)",
                             wormedit::ui::vector_icons::measure_lane,
        status.compose_musical_position().empty() ? std::string{}
            : "Export cuts removed: " + status.compose_musical_position());
    if (layout.show_details) render_elided_status_label(status.details(), NK_TEXT_RIGHT, ui_context()->style.text.color);
}

// Compose and Audio Slices size themselves to the viewport and never scroll. The group is shared
// with the scrolling tabs (Metadata, Project), so they must not inherit its scroll offset.

// Two rows under the mode tabs, except on Audio Slices: the transport seek bar, and below it the song-length
// BGM bar when the chart has BGM audio. Stopped or paused, the seek bar shows the Compose cursor
// (or the paused point) as the playhead. Dragging while stopped navigates Compose;
// dragging during playback or pause seeks the transport.
static constexpr float bgm_bar_row_height = 48.0f;

static void render_seek_grip(struct nk_rect bounds, nk_size position, nk_size steps) {
    using wormedit::ui::theme::UiColor;
    auto* canvas = nk_window_get_canvas(ui_context());
    const float width = 14.0f;
    const float x = bounds.x + static_cast<float>(position) / static_cast<float>(steps) *
        std::max(0.0f, bounds.w - width);
    const auto handle = nk_rect(x, bounds.y, width, bounds.h);
    nk_fill_rect(canvas, handle, 3.0f, wormedit::ui::chrome::color(UiColor::text_bright));
    for (int row = 0; row < 3; ++row) {
        for (int column = 0; column < 2; ++column) {
            const auto dot = nk_rect(x + 4.0f + column * 4.0f,
                bounds.y + bounds.h * 0.5f - 5.0f + row * 4.0f, 2.0f, 2.0f);
            nk_fill_circle(canvas, dot, wormedit::ui::chrome::color(UiColor::background));
        }
    }
}

static void report_transport_seek_hover(const wormedit::ui::workspace_view_t& view,
                                        wormedit::ui::workspace_action_t& action, struct nk_rect bounds) {
    if (view.compose.selected_audio_asset_id.value == 0 || view.transport_sample_rate == 0 ||
        view.transport_end_frame == 0 || !nk_input_is_mouse_hovering_rect(&ui_context()->input, bounds))
        return;
    const auto inset_x = ui_context()->style.progress.padding.x + ui_context()->style.progress.border;
    const auto inset_y = ui_context()->style.progress.padding.y + ui_context()->style.progress.border;
    const auto cursor = nk_rect(bounds.x + inset_x, bounds.y + inset_y,
                                bounds.w - 2.0f * inset_x, bounds.h - 2.0f * inset_y);
    const auto ratio = cursor.w > 0.0f
        ? std::max(0.0f, static_cast<float>(ui_context()->input.mouse.pos.x - cursor.x)) / cursor.w
        : 0.0f;
    constexpr nk_size seek_steps = 10'000;
    const auto pointer_step = static_cast<nk_size>(std::clamp(
        static_cast<float>(seek_steps) * ratio, 0.0f, static_cast<float>(seek_steps)));
    const auto source_frame =
        (view.transport_end_frame / seek_steps) * pointer_step +
        ((view.transport_end_frame % seek_steps) * pointer_step) / seek_steps;
    if (source_frame > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) return;
    action.input.hover_source.frame = static_cast<std::int64_t>(source_frame);
    action.input.hover_source.frame_valid = true;
    action.input.hover_source.total_frames = view.transport_end_frame;
    action.input.hover_source.sample_rate = view.transport_sample_rate;
    const auto& compose = view.compose;
    if (compose.hover_timing_valid && !compose.hover_timing_from_minimap &&
        compose.hover_timing_source_frame == action.input.hover_source.frame &&
        compose.hover_timing_total_frames == view.transport_end_frame &&
        compose.hover_timing_sample_rate == view.transport_sample_rate &&
        wormedit::ui::nuklear::tooltip::hovered(ui_context(), bounds))
        wormedit::ui::chrome::timing_tooltip(ui_context(), compose.hover_timing_label.c_str());
}

// The seek progress in the current layout slot. The Compose bar also reports the hovered source
// time for its timing tooltip; the full-screen preview's bar does not.
static void render_transport_seek_progress(const wormedit::ui::workspace_view_t& view,
                                           wormedit::ui::workspace_action_t& action, bool report_hover) {
    constexpr nk_size seek_steps = 10'000;
    if (view.transport_end_frame == 0) {
        nk_size unavailable_position = 0;
        nk_widget_disable_begin(ui_context());
        nk_progress(ui_context(), &unavailable_position, seek_steps, NK_FIXED);
        nk_widget_disable_end(ui_context());
        return;
    }
    const auto bounded_frame = std::min(view.transport_frame, view.transport_end_frame);
    nk_size seek_position = static_cast<nk_size>(
        static_cast<long double>(bounded_frame) /
        static_cast<long double>(view.transport_end_frame) * seek_steps);
    const bool draggable = view.transport_available &&
        (view.compose.scene_available || view.transport_playing || view.transport_paused);
    const auto bounds = nk_widget_bounds(ui_context());
    if (nk_progress(ui_context(), &seek_position, seek_steps, draggable ? NK_MODIFIABLE : NK_FIXED) &&
        draggable) {
        action.kind = WORM_UI_WORKSPACE_ACTION_TRANSPORT_SEEK;
        action.transport.seek_frame =
            (view.transport_end_frame / seek_steps) * seek_position +
            ((view.transport_end_frame % seek_steps) * seek_position) / seek_steps;
    }
    if (report_hover) report_transport_seek_hover(view, action, bounds);
    render_seek_grip(bounds, seek_position, seek_steps);
}

static void render_transport_seek_bar(const wormedit::ui::workspace_view_t& view,
                                      wormedit::ui::workspace_action_t& action) {
    nk_layout_row_dynamic(ui_context(), transport_seek_row_height, 1);
    render_transport_seek_progress(view, action, true);
}

// Flat stand-in while the song's waveform is still being prepared.
static void render_bgm_bar_placeholder() {
    struct nk_rect bounds{};
    if (nk_widget(&bounds, ui_context()) == NK_WIDGET_INVALID) return;
    auto* canvas = nk_window_get_canvas(ui_context());
    nk_fill_rect(canvas, bounds, 0.0f,
                 wormedit::ui::theme::compose(wormedit::ui::theme::ComposeColor::overview));
    const auto* font = ui_context()->style.font;
    const char* text = "Preparing song waveform…";
    if (!font) return;
    const auto length = static_cast<int>(std::strlen(text));
    const auto width = font->width(font->userdata, font->height, text, length);
    nk_draw_text(canvas, nk_rect(bounds.x + (bounds.w - width) * 0.5f,
                                 bounds.y + (bounds.h - font->height) * 0.5f, width, font->height),
                 text, length, font, nk_rgba(0, 0, 0, 0),
                 wormedit::ui::chrome::color(wormedit::ui::theme::UiColor::text_muted));
}

bool frontend::has_transport_seek_bar(const wormedit::ui::workspace_view_t& view) {
    return view.active_tab != wormedit::workspace_tab_t::audio_slices;
}

void frontend::render_transport_seek_control(const wormedit::ui::workspace_view_t& view,
                                         wormedit::ui::workspace_action_t& action) {
    if (!has_transport_seek_bar(view)) return;
    render_transport_seek_bar(view, action);
    // Compose reserves the row when the toolbar shows the song overview.
    if (!view.compose.visible || !view.compose.bgm_bar_reserved) return;
    nk_layout_row_dynamic(ui_context(), bgm_bar_row_height, 1);
    if (status_minimap_available(view.compose)) render_status_minimap(view, &action, true);
    else render_bgm_bar_placeholder();
}

// The full-screen preview's transport strip: play/pause, stop, rate with keep pitch, and a plain
// seek bar. No snap badge, readouts or diagnostics; those belong to the editor's status bar.
struct preview_transport_strip_t {
    const wormedit::ui::workspace_view_t* view{};
    wormedit::ui::workspace_action_t* action{};
};

static constexpr float preview_transport_row_height = 30.0f;

static void render_preview_transport_strip(nk_context* context, void* user) {
    const auto& strip = *static_cast<const preview_transport_strip_t*>(user);
    const auto control = wormedit::ui::chrome::IconButton::width;
    nk_layout_row_template_begin(context, preview_transport_row_height);
    wormedit::ui::chrome::IconButton::layout_columns(context, 2, control);
    push_transport_rate_columns(context, control, 10.0f);
    nk_layout_row_template_push_static(context, 10.0f);
    nk_layout_row_template_push_dynamic(context);
    nk_layout_row_template_end(context);
    render_play_stop_buttons(strip.view, strip.action);
    render_transport_rate(*strip.view, strip.action);
    nk_spacing(context, 1);
    render_transport_seek_progress(*strip.view, *strip.action, false);
    // Navigation that keeps working over the picture; it moves the Compose cursor, which is the
    // preview's playhead while stopped.
    auto compose_window = wormedit::ui::compose_ui_window_of(*strip.action);
    worm_ui_nuklear_compose_preview_navigation(context, &strip.view->compose, &compose_window,
                                               window_focused(), ime_composition_active());
}

void frontend::clear_player_preview_bounds() {
    transport_state.player_preview_bounds.reset();
}

void frontend::render_player_preview(const WorkspaceRenderContext& frame) {
    preview_transport_strip_t strip{&frame.view, &frame.action};
    const worm_ui_nuklear_preview_footer_t footer{
        .height = preview_transport_row_height + 2.0f * ui_context()->style.window.padding.y,
        .render = render_preview_transport_strip,
        .user = &strip};
    worm_ui_nuklear_render_player_preview(ui_context(), ui_renderer(), &frame.view.player_preview,
                                          &frame.action.kind, &frame.action.player_preview_settings, frame.width,
                                          worm_ui_frontend_title_bar_height(), frame.height,
                                          std::exchange(transport_state.player_preview_wheel_steps, 0.0), &footer);
    const auto* preview_window = frame.view.player_preview.visible
        ? nk_window_find(ui_context(), "Player preview") : nullptr;
    if (preview_window) transport_state.player_preview_bounds = preview_window->bounds;
    else transport_state.player_preview_bounds.reset();
}
