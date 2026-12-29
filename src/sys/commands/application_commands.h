#pragma once
#include <wormedit/core/osu_hitsample.h>
#include <wormedit/core/vocabulary.h>

#include <cstddef>
#include <optional>
#include <string_view>

namespace wormedit {
struct selection_transform_t;
}

namespace wormedit::sys {

// Typed application-level commands handled by the system frontend. The
// registry keeps stable textual IDs for shortcut profiles and UI integration;
// this value is the validated form used by the application dispatcher.
enum class application_command_kind_t {
    document_new_project,
    document_save_project,
    document_open,
    document_open_project_folder,
    document_save_as,
    document_close,
    app_quit,
    document_new_chart,
    history_undo,
    history_redo,
    transport_play_stop,
    transport_play_pause,
    transport_play_from_start,
    transport_loop_selection,
    transport_toggle_loop_selection,
    measures_insert_before,
    measures_insert_after,
    measures_remove_empty,
    measures_split_at_cursor,
    transport_stop,
    transport_toggle_metronome,
    transport_external_play_start,
    transport_external_play_here,
    transport_external_stop,
    transport_open_in_osu,
    transport_rate_slower,
    transport_rate_faster,
    edit_delete,
    edit_copy,
    edit_cut,
    edit_paste,
    edit_move_to_bgm,
    edit_move_next_to_bgm,
    edit_note_kind,
    edit_tool_select,
    edit_tool_draw,
    edit_tool_layer,
    selection_clear,
    selection_select_all,
    selection_select_all_objects,
    selection_select_same_sound_chart,
    selection_invert,
    selection_select_all_after_cursor,
    selection_select_all_objects_after_cursor,
    navigation_previous_snap,
    navigation_next_snap,
    navigation_previous_marker,
    navigation_next_marker,
    navigation_previous_bookmark,
    navigation_next_bookmark,
    navigation_go_to_bookmark,
    navigation_go_to_sound,
    navigation_next_free_wav_slot,
    navigation_next_free_bmp_slot,
    view_open_layers,
    semantic_layer_create,
    document_export_output_group,
    view_toggle_sounds,
    edit_toggle_quantize_preview,
    edit_apply_quantize,
    edit_transform_selection,
    markers_add_bookmark,
    view_notifications,
    workspace_options,
    workspace_lane_keys,
    workspace_open_setup,
    workspace_open_metadata,
    workspace_open_timing,
    workspace_open_compose,
    workspace_open_storyboard,
    workspace_open_audio_slices,
    workspace_open_compare_validate,
    timing_tap_assistant,
    timing_tap,
    timing_toggle_lock,
    timing_insert_bpm,
    timing_insert_sv,
    timing_normalize_bpm_speed,
    timing_open_settings,
    semantic_layer_select_slot,
    semantic_layer_clear_target,
    semantic_layer_apply,
    semantic_layer_remove,
    semantic_layer_toggle,
    audio_paint_hitsound,
    audio_toggle_click_audition,
    audio_toggle_playback_audition,
    view_toggle_timing_readout,
    workspace_command_menu,
    hitsound_edit,
    hitsound_toggle_palette,
    hitsound_normalize_volume,
};

struct application_command_t {
    application_command_kind_t kind{};
    // Set only for semantic_layer_select_slot. Slots in the external ID format
    // are one-based and must be positive.
    std::optional<std::size_t> semantic_layer_slot;
    std::optional<wormedit::note_kind_t> note_kind;
    std::optional<wormedit::hitsound_change_t> hitsound;
    // Set only for edit_transform_selection; a row of selection_transforms().
    const wormedit::selection_transform_t* transform{};

    auto operator==(const application_command_t&) const -> bool = default;
};

[[nodiscard]] auto parse_application_command(std::string_view id) noexcept
    -> std::optional<application_command_t>;

// Focus cleanup emits navigation cancellation even on otherwise idle frames.
// Keep the last command result until input produces a meaningful new status.
[[nodiscard]] auto compose_input_status_with_precedence(std::string_view current,
                                                       std::string_view input) noexcept
    -> std::string_view;

} // namespace wormedit::sys
