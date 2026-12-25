#include "ui/nuklear/audio/audio_sound_selection.h"

#include "ui/frontend/audio_slices_view.h"
#include "ui/nuklear/audio/audio_state.h"
#include "ui/nuklear/audio/audio_ui_window.h"

#include <algorithm>

namespace wormedit::ui {
namespace {
auto find_sound(const audio_slices_view_t& view, resource_id_t resource) -> const sound_row_view_t* {
    const auto found = std::ranges::find(view.sound_rows, resource, &sound_row_view_t::resource_id);
    return found == view.sound_rows.end() ? nullptr : &*found;
}
} // namespace

auto select_sound(const audio_slices_view_t& view, resource_id_t resource, audio_ui_window_t& action) -> bool {
    const auto* row = find_sound(view, resource);
    if (!row || action.kind != WORM_UI_WORKSPACE_ACTION_NONE) return false;
    auto& audio = worm_ui_nuklear_audio_state();
    audio.selected_project_id = view.usage_song_id.value;
    audio.selected_resource_id = resource.value;
    audio.selected_channel_id = 0;
    audio.selected_clip_id = 0;
    action.asset_selection.audio_resource_id = resource;
    const bool is_open = view.has_selected_asset && view.selected_asset_id == row->asset_id;
    if (row->asset_id && !is_open) {
        action.kind = WORM_UI_WORKSPACE_ACTION_SELECT_AUDIO_ASSET;
        action.asset_selection.audio_asset_id = row->asset_id;
    } else action.kind = WORM_UI_WORKSPACE_ACTION_SELECT_SOUND_RESOURCE;
    return true;
}

void audition_sound(const audio_slices_view_t& view, resource_id_t resource, audio_ui_window_t& action) {
    const auto* row = find_sound(view, resource);
    if (!row || row->missing || !row->asset_id) return;
    action.request_sound_audition(resource, {.chart_id = view.chart_id, .project_id = view.usage_song_id,
                                             .document_revision = view.document_revision});
}

void play_shown_sound(const audio_slices_view_t& view, audio_ui_window_t& action) {
    if (action.audio_slicer) return;
    const auto frame = worm_ui_nuklear_audio_state().playhead.resume();
    action.audio_slicer = audio_slicer_audition_t{view.selected_resource_id, frame, view.total_frames};
}

void pause_shown_sound(audio_ui_window_t& action) {
    if (action.audio_slicer) return;
    worm_ui_nuklear_audio_state().playhead.pause();
    action.audio_slicer = audio_slicer_stop_t{};
}

void play_or_pause_shown_sound(const audio_slices_view_t& view, audio_ui_window_t& action) {
    if (view.playhead) pause_shown_sound(action);
    else play_shown_sound(view, action);
}
} // namespace wormedit::ui
