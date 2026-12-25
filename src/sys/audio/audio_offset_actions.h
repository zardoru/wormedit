#pragma once

#include "ui/frontend/session_requests.h"
#include <wormedit/core/document_command_types.h>
#include <wormedit/core/workspace.h>

#include <cstdint>
#include <optional>
#include <string>

namespace wormedit::sys {

inline auto validate_audio_offset_drag_binding(const wormedit::ui::audio_offset_drag_request_t& drag,
    const song_document_t& document, const workspace_controller_t& workspace,
    std::optional<std::uint32_t> selected_sample_rate) -> std::optional<std::string> {
    const auto supported_tab = workspace.active_tab == workspace_tab_t::audio_slices ||
                               workspace.active_tab == workspace_tab_t::metadata ||
                               workspace.active_tab == workspace_tab_t::compose;
    const auto inspects_other_sound = workspace.active_tab == workspace_tab_t::audio_slices &&
                                      workspace.audio_slices_asset != workspace.transport.audio_asset;
    if (!supported_tab || inspects_other_sound || !workspace.selected_chart || !selected_sample_rate ||
        *selected_sample_rate != drag.sample_rate)
        return "Audio offset drag expired after its chart or waveform changed.";
    const chart_stamp_t stamp{
        .document = {.project = document.id, .revision = drag.document_revision},
        .chart = drag.chart_id};
    if (!stamp.is_current(document, *workspace.selected_chart))
        return stale_action_message("Audio offset drag");
    return std::nullopt;
}

} // namespace wormedit::sys
