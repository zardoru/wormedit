#include "ui/nuklear/audio/audio_sounds_dock.h"

#include "ui/frontend/audio_slices_view.h"
#include "ui/frontend/compose_sounds_view.h"
#include "ui/nuklear/audio/audio_sound_selection.h"
#include "ui/nuklear/audio/audio_state.h"
#include "ui/nuklear/audio/audio_ui_window.h"
#include "ui/nuklear/compose/compose_sounds_panel.h"
#include "ui/nuklear/compose/compose_sounds_state.h"
#include "ui/nuklear/compose/compose_state.h"
#include "ui/nuklear/compose/compose_ui_window.h"

#include "wormedit/nuklear_config.h"

#include <algorithm>

namespace wormedit::ui {
namespace {

auto dock_state() -> compose_sounds_state_t& { return *worm_ui_nuklear_compose_state().sounds; }

void select_in_dock(std::uint64_t resource) {
    auto& catalog = dock_state().catalog;
    catalog.keysound_selection = {.selected = {resource}, .anchor = resource, .primary = resource};
    catalog.keysound_reveal_primary = true;
}

void show_open_sound_in_dock() {
    auto& audio = worm_ui_nuklear_audio_state();
    if (audio.selected_resource_id != 0 && audio.selected_resource_id != audio.dock_resource_id)
        select_in_dock(audio.selected_resource_id);
    audio.dock_resource_id = audio.selected_resource_id;
}

void open_sound_selected_in_dock(const audio_slices_view_t& view, audio_ui_window_t& action) {
    auto& audio = worm_ui_nuklear_audio_state();
    const auto primary = dock_state().catalog.keysound_selection.primary;
    if (primary != 0 && primary != audio.selected_resource_id && select_sound(view, resource_id_t{primary}, action))
        audio.dock_resource_id = primary;
}

} // namespace

void audio_sounds_dock_t::follow_selection(const audio_slices_view_t& view, audio_ui_window_t& action) const {
    show_open_sound_in_dock();
    open_sound_selected_in_dock(view, action);
}

auto audio_sounds_dock_t::is_available() const -> bool { return sounds_.keysounds_available; }

void audio_sounds_dock_t::handle_keys(const audio_slices_view_t& view, audio_ui_window_t& action) const {
    auto& audio = worm_ui_nuklear_audio_state();
    const auto& rows = sounds_.keysound_listed_resource_ids;
    if (audio.sound_list_focused && !rows.empty()) {
        const auto primary = dock_state().catalog.keysound_selection.primary;
        const auto found = std::ranges::find(rows, primary);
        const auto last = static_cast<std::ptrdiff_t>(rows.size()) - 1;
        if (audio.list_move_pending != 0) {
            const auto next = found == rows.end()
                ? (audio.list_move_pending < 0 ? last : 0)
                : std::clamp<std::ptrdiff_t>(found - rows.begin() + audio.list_move_pending, 0, last);
            select_in_dock(rows[static_cast<std::size_t>(next)]);
        }
        if (audio.list_audition_pending)
            audition_sound(view, resource_id_t{dock_state().catalog.keysound_selection.primary}, action);
    }
    audio.list_move_pending = 0;
    audio.list_audition_pending = false;
}

void audio_sounds_dock_t::render(nk_context* context, const audio_slices_view_t& view,
                                 audio_ui_window_t& action) const {
    auto& audio = worm_ui_nuklear_audio_state();
    auto& sounds = dock_state();
    show_open_sound_in_dock();
    handle_keys(view, action);

    const auto chart = sounds.catalog.keysound_chart_id;
    nuklear::compose_sounds_actions_t actions{window_.compose, window_.stamp, sounds_.stamp,
                                              window_.menu_command_id, window_.sound_import};
    nuklear::compose_sounds_input_t input{worm_ui_nuklear_compose_state(), window_};
    worm_ui_nuklear_render_compose_sounds(context, sounds_, sounds, actions, input, input_available_);
    // The list drops its selection with the chart it belonged to; the open sound is still open.
    if (chart != sounds.catalog.keysound_chart_id) audio.dock_resource_id = 0;

    const auto& dock = sounds.dock;
    audio.sound_list_valid = true;
    if (input_available_ && (nk_input_is_mouse_pressed(&context->input, NK_BUTTON_LEFT) ||
                             nk_input_is_mouse_pressed(&context->input, NK_BUTTON_RIGHT)))
        audio.sound_list_focused = nk_input_is_mouse_hovering_rect(&context->input,
            nk_rect(dock.sound_list_x, dock.sound_list_y, dock.sound_list_width, dock.sound_list_height));

    open_sound_selected_in_dock(view, action);
}

} // namespace wormedit::ui
