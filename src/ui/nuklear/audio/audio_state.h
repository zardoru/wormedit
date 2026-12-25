#pragma once

#include "ui/frontend/audio_slicer.h"
#include "ui/nuklear/audio/audio_playhead.h"
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <string>
#include <vector>
#include <wormedit/audio/waveform_viewport.h>
#include <wormedit/core/vocabulary.h>

struct worm_ui_nuklear_audio_state_t {
    wormedit::audio::waveform_viewport_t waveform_viewport{};
    std::uint64_t waveform_asset_id{};
    bool waveform_pan_active{};
    float waveform_pan_anchor_x{};
    wormedit::audio::waveform_viewport_t waveform_pan_origin{};
    std::uint64_t waveform_revision{};
    // The zoom kept from sound to sound, in Compose's unit.
    double waveform_pixels_per_measure{wormedit::default_pixels_per_standard_measure};
    int waveform_zoom_steps_pending{}; // from the + and - keys
    bool sound_list_focused{};
    // The sounds and their properties are out of the way, for a wider waveform.
    bool sound_list_folded{};
    int list_move_pending{};
    bool list_audition_pending{};
    std::uint64_t properties_resource_id{}, properties_revision{}, properties_project_id{};
    char properties_name[257]{};
    int properties_kind{};
    // A placed cut, or the start of the slices, being dragged to another place.
    struct cut_drag_t {
        std::uint64_t resource_id{}, document_revision{};
        std::uint64_t frame{};
        float anchor_x{};
        bool has_moved{};
        bool moves_start{};
    };
    std::optional<cut_drag_t> cut_drag;
    // The overview's frame, held this far from its left edge.
    std::optional<float> scroll_grab_x;
    wormedit::ui::audio_playhead_t playhead;
    // The playhead is held in the overview. The sound is quiet meanwhile and goes on when it is let go.
    struct playhead_hold_t {
        bool was_playing{};
    };
    std::optional<playhead_hold_t> playhead_hold;
    bool can_play_shown_sound{};
    bool play_pause_pending{}; // from the Space key
    bool offset_drag_active{};
    double offset_drag_frames_per_pixel{};
    float offset_drag_anchor_x{};
    float offset_drag_width{};
    std::uint64_t offset_drag_chart_id{};
    std::uint64_t offset_drag_document_revision{};
    std::uint64_t offset_drag_asset_id{};
    std::uint64_t offset_drag_total_frames{};
    std::uint32_t offset_drag_sample_rate{};
    std::int64_t offset_drag_delta_frames{};
    bool offset_escape_pending{};
    bool offset_cancel_pending{};
    std::optional<wormedit::ui::audio_slicer_settings_t> slicer_pending_draft;
    // The project's sounds when the MIDI steps asked for an import, to tell which one it brought.
    std::optional<std::vector<wormedit::resource_id_t>> sounds_before_guided_import;
    char search_text[128]{};
    char tag_filter[128]{};
    char new_tag[257]{};
    [[nodiscard]] auto matches_tags(std::span<const std::string> tags) const -> bool;
    // The selected resource may share an audio asset with another catalog entry.
    std::uint64_t selected_project_id{};
    std::uint64_t selected_resource_id{};
    // The selection last handed to the Sounds list, to tell which of the two changed since.
    std::uint64_t dock_resource_id{};
    // Only the verified application activation setter updates these source IDs.
    std::uint64_t selected_channel_id{};
    std::uint64_t selected_clip_id{};
    bool find_uses_open{};
    std::uint64_t sound_list_document_revision{};
    bool import_drop_valid{};
    float import_drop_x{}, import_drop_y{}, import_drop_width{}, import_drop_height{};
    bool sound_list_valid{};
    float sound_list_x{}, sound_list_y{}, sound_list_width{}, sound_list_height{};
};

[[nodiscard]] auto worm_ui_nuklear_audio_state() noexcept -> worm_ui_nuklear_audio_state_t&;

void worm_ui_nuklear_reset_audio_state();

// The native adapter guards text, IME, modal, and tab ownership before queuing.
[[nodiscard]] auto worm_ui_nuklear_audio_list_key_command(int direction, bool audition) noexcept -> bool;
// The + and - keys zoom the waveform as they zoom Compose's field.
void worm_ui_nuklear_audio_zoom_text(const char* text) noexcept;
// Space plays the shown sound from its playhead, or pauses it. False when no sound is shown to play.
[[nodiscard]] auto worm_ui_nuklear_audio_play_pause_key(bool is_pressed) noexcept -> bool;
namespace wormedit::ui { struct audio_waveform_viewport_request_t; }
void worm_ui_nuklear_audio_waveform_viewport_request(wormedit::ui::audio_waveform_viewport_request_t& request) noexcept;
