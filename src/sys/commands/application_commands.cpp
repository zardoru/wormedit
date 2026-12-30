#include "sys/commands/application_commands.h"
#include <wormedit/core/catalogs.h>
#include <wormedit/core/hitsound_editor.h>
#include <wormedit/core/selection_transform.h>

#include <charconv>
#include <string_view>
#include <utility>

namespace wormedit::sys {
namespace {

struct command_name_t {
    std::string_view id;
    application_command_kind_t kind;
};

constexpr command_name_t command_names[]{
    {"edit.move_to_bgm", application_command_kind_t::edit_move_to_bgm},
    {"edit.move_next_to_bgm", application_command_kind_t::edit_move_next_to_bgm},
    {"document.new_project", application_command_kind_t::document_new_project},
    {"document.save_project", application_command_kind_t::document_save_project},
    {"document.open", application_command_kind_t::document_open},
    {"document.open_project_folder", application_command_kind_t::document_open_project_folder},
    {"document.save_as", application_command_kind_t::document_save_as},
    {"document.close", application_command_kind_t::document_close},
    {"app.quit", application_command_kind_t::app_quit},
    {"document.new_chart", application_command_kind_t::document_new_chart},
    {"history.undo", application_command_kind_t::history_undo},
    {"history.redo", application_command_kind_t::history_redo},
    {"transport.play_stop", application_command_kind_t::transport_play_stop},
    {"transport.play_pause", application_command_kind_t::transport_play_pause},
    {"transport.play_from_start", application_command_kind_t::transport_play_from_start},
    {"measures.split_at_cursor", application_command_kind_t::measures_split_at_cursor},
    {"transport.loop_selection", application_command_kind_t::transport_loop_selection},
    {"transport.toggle_loop_selection", application_command_kind_t::transport_toggle_loop_selection},
    {"measures.insert_before", application_command_kind_t::measures_insert_before},
    {"measures.insert_after", application_command_kind_t::measures_insert_after},
    {"measures.remove_empty", application_command_kind_t::measures_remove_empty},
    {"transport.stop", application_command_kind_t::transport_stop},
    {"transport.toggle_metronome", application_command_kind_t::transport_toggle_metronome},
    {"transport.external_play_start", application_command_kind_t::transport_external_play_start},
    {"transport.external_play_here", application_command_kind_t::transport_external_play_here},
    {"transport.external_stop", application_command_kind_t::transport_external_stop},
    {"transport.open_in_osu", application_command_kind_t::transport_open_in_osu},
    {"transport.rate_slower", application_command_kind_t::transport_rate_slower},
    {"transport.rate_faster", application_command_kind_t::transport_rate_faster},
    {"edit.delete", application_command_kind_t::edit_delete},
    {"edit.copy", application_command_kind_t::edit_copy},
    {"edit.cut", application_command_kind_t::edit_cut},
    {"edit.paste", application_command_kind_t::edit_paste},
    {"edit.tool_select", application_command_kind_t::edit_tool_select},
    {"edit.tool_draw", application_command_kind_t::edit_tool_draw},
    {"edit.tool_layer", application_command_kind_t::edit_tool_layer},
    {"selection.clear", application_command_kind_t::selection_clear},
    {"selection.select_same_sound_chart", application_command_kind_t::selection_select_same_sound_chart},
    {"selection.select_all", application_command_kind_t::selection_select_all},
    {"selection.select_all_objects", application_command_kind_t::selection_select_all_objects},
    {"selection.invert", application_command_kind_t::selection_invert},
    {"selection.select_all_after_cursor", application_command_kind_t::selection_select_all_after_cursor},
    {"selection.select_all_objects_after_cursor",
     application_command_kind_t::selection_select_all_objects_after_cursor},
    {"navigation.previous_snap", application_command_kind_t::navigation_previous_snap},
    {"navigation.next_snap", application_command_kind_t::navigation_next_snap},
    {"navigation.previous_marker", application_command_kind_t::navigation_previous_marker},
    {"navigation.next_marker", application_command_kind_t::navigation_next_marker},
    {"navigation.previous_bookmark", application_command_kind_t::navigation_previous_bookmark},
    {"navigation.next_bookmark", application_command_kind_t::navigation_next_bookmark},
    {"navigation.go_to_bookmark", application_command_kind_t::navigation_go_to_bookmark},
    {"navigation.go_to_sound", application_command_kind_t::navigation_go_to_sound},
    {"navigation.next_free_wav_slot", application_command_kind_t::navigation_next_free_wav_slot},
    {"navigation.next_free_bmp_slot", application_command_kind_t::navigation_next_free_bmp_slot},
    {"view.open_layers", application_command_kind_t::view_open_layers},
    {"document.export_output_group", application_command_kind_t::document_export_output_group},
    {"semantic_layer.create", application_command_kind_t::semantic_layer_create},
    {"view.toggle_sounds", application_command_kind_t::view_toggle_sounds},
    {"edit.toggle_quantize_preview", application_command_kind_t::edit_toggle_quantize_preview},
    {"edit.apply_quantize", application_command_kind_t::edit_apply_quantize},
    {"markers.add_bookmark", application_command_kind_t::markers_add_bookmark},
    {"view.notifications", application_command_kind_t::view_notifications},
    {"workspace.command_menu", application_command_kind_t::workspace_command_menu},
    {"workspace.options", application_command_kind_t::workspace_options},
    {"workspace.lane_keys", application_command_kind_t::workspace_lane_keys},
    {"workspace.open_setup", application_command_kind_t::workspace_open_setup},
    {"workspace.open_metadata", application_command_kind_t::workspace_open_metadata},
    {"workspace.open_timing", application_command_kind_t::workspace_open_timing},
    {"workspace.open_compose", application_command_kind_t::workspace_open_compose},
    {"workspace.open_storyboard", application_command_kind_t::workspace_open_storyboard},
    {"workspace.open_audio_slices", application_command_kind_t::workspace_open_audio_slices},
    {"workspace.open_compare_validate",
     application_command_kind_t::workspace_open_compare_validate},
    {"timing.tap_assistant", application_command_kind_t::timing_tap_assistant},
    {"timing.tap", application_command_kind_t::timing_tap},
    {"timing.toggle_lock", application_command_kind_t::timing_toggle_lock},
    {"timing.insert_bpm", application_command_kind_t::timing_insert_bpm},
    {"timing.insert_sv", application_command_kind_t::timing_insert_sv},
    {"timing.normalize_bpm_speed", application_command_kind_t::timing_normalize_bpm_speed},
    {"timing.open_settings", application_command_kind_t::timing_open_settings},
    {"semantic_layer.clear_target", application_command_kind_t::semantic_layer_clear_target},
    {"semantic_layer.apply", application_command_kind_t::semantic_layer_apply},
    {"semantic_layer.remove", application_command_kind_t::semantic_layer_remove},
    {"semantic_layer.toggle", application_command_kind_t::semantic_layer_toggle},
    {"audio.paint_hitsound", application_command_kind_t::audio_paint_hitsound},
    {"audio.toggle_click_audition", application_command_kind_t::audio_toggle_click_audition},
    {"audio.toggle_playback_audition", application_command_kind_t::audio_toggle_playback_audition},
    {"view.toggle_timing_readout", application_command_kind_t::view_toggle_timing_readout},
};

constexpr std::string_view semantic_layer_slot_prefix = "semantic_layer.select_slot_";

} // namespace

auto compose_input_status_with_precedence(std::string_view current,
                                         std::string_view input) noexcept -> std::string_view {
    if (input.empty() || (!current.empty() && input == "Compose navigation canceled.")) {
        return current;
    }
    return input;
}

auto parse_application_command(std::string_view id) noexcept
    -> std::optional<application_command_t> {
    if (id == "hitsound.toggle_palette")
        return application_command_t{.kind = application_command_kind_t::hitsound_toggle_palette};
    if (id == "hitsound.normalize_volume")
        return application_command_t{.kind = application_command_kind_t::hitsound_normalize_volume};
    for (const auto& entry : wormedit::hitsound_commands())
        if (entry.id == id)
            return application_command_t{.kind = application_command_kind_t::hitsound_edit,
                                          .hitsound = entry.change};
    if (id.starts_with(wormedit::selection_transform_command_prefix)) {
        const auto row = id.substr(wormedit::selection_transform_command_prefix.size());
        for (const auto& transform : wormedit::selection_transforms())
            if (transform.id == row)
                return application_command_t{.kind = application_command_kind_t::edit_transform_selection,
                                             .transform = &transform};
        return std::nullopt;
    }
    constexpr std::string_view note_kind_prefix = "edit.note_kind_";
    if (id.starts_with(note_kind_prefix)) {
        for (const auto& entry : wormedit::note_kinds)
            if (id.substr(note_kind_prefix.size()) == entry.command_id_suffix)
                return application_command_t{.kind = application_command_kind_t::edit_note_kind,
                    .note_kind = entry.kind};
        return std::nullopt;
    }
    for (const auto& command : command_names) {
        if (command.id == id) {
            return application_command_t{.kind = command.kind, .semantic_layer_slot = std::nullopt};
        }
    }

    if (!id.starts_with(semantic_layer_slot_prefix)) {
        return std::nullopt;
    }

    const auto suffix = id.substr(semantic_layer_slot_prefix.size());
    std::size_t slot{};
    const auto parsed = std::from_chars(suffix.data(), suffix.data() + suffix.size(), slot);
    if (suffix.empty() || parsed.ec != std::errc{} || parsed.ptr != suffix.data() + suffix.size() ||
        slot == 0) {
        return std::nullopt;
    }
    return application_command_t{.kind = application_command_kind_t::semantic_layer_select_slot,
                                 .semantic_layer_slot = slot};
}

} // namespace wormedit::sys
