#pragma once

#include <wormedit/core/audio_offset_editor.h>
#include <wormedit/core/vocabulary.h>

#include <cstdint>
#include <optional>
#include <string>

namespace wormedit {
class notification_sink_t;
struct workspace_controller_t;
namespace ui {
struct audio_offset_drag_request_t;
struct request_stamp_t;
}

namespace sys {
struct application_command_state_t;
struct compose_scene_cache_t;
struct document_edit_inputs_t;

struct audio_offset_gesture_t {
    proposal_t<audio_offset_drag_t> proposal;
    workspace_tab_t tab;

    [[nodiscard]] auto is_current(const song_document_t&, std::optional<chart_id_t>, workspace_tab_t) const -> bool;
};

[[nodiscard]] auto validate_audio_offset_drag_binding(const ui::audio_offset_drag_request_t&,
    const song_document_t&, const workspace_controller_t&, std::optional<std::uint32_t> selected_sample_rate)
    -> std::optional<std::string>;

void dispatch_audio_offset_drag_action(const ui::audio_offset_drag_request_t&, const document_edit_inputs_t&,
    std::optional<audio_offset_gesture_t>&, bool timing_locked, std::optional<std::uint32_t> selected_sample_rate);

void drop_stale_audio_offset_gesture(std::optional<audio_offset_gesture_t>&, const song_document_t&,
                                    const workspace_controller_t&, bool timing_locked);

auto toggle_compose_audio_offset_lock(const ui::request_stamp_t&, const document_history_t&,
    const workspace_controller_t&, application_command_state_t&, compose_scene_cache_t&,
    std::optional<audio_offset_gesture_t>&) -> std::string;

void dispatch_audio_offset_lock_feedback(const ui::request_stamp_t&, const document_edit_inputs_t&,
    application_command_state_t&, compose_scene_cache_t&, std::optional<audio_offset_gesture_t>&);

} // namespace sys
} // namespace wormedit
