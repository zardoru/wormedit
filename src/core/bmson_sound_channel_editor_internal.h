#pragma once
#include <string>
#include <wormedit/core/bmson_sound_channel_editor.h>
#include <wormedit/core/command.h>
#include <wormedit/core/result.h>

namespace wormedit {
// Changes only the working document; the caller owns publication and the returned Undo label.
auto stage_delete_bmson_bgm_marker(document_command_transaction_t& transaction, chart_id_t chart,
                                   object_id_t bgm_event) -> attempt_t<document_edit_effect_t>;
auto stage_assign_bmson_sound_event(document_command_transaction_t& transaction, chart_id_t chart,
                                    object_id_t semantic_event,
                                    std::optional<lane_id_t> playable_lane)
    -> attempt_t<document_edit_effect_t>;
// insert_bmson_stem_point without the history step; returns the new BGM event.
auto stage_bmson_stem_point(document_command_transaction_t& transaction, chart_id_t chart, object_id_t channel,
                            local_position_t target, bool prefer_restart, std::optional<bmson_source_geometry_t> geometry)
    -> attempt_t<object_id_t>;
// The history step here includes everything staged before.
auto cut_bmson_stem(document_command_transaction_t& transaction, chart_id_t chart, object_id_t reference_bgm_event,
                    std::span<const std::uint64_t> rows, std::vector<std::uint64_t> kept_frames = {})
    -> document_command_result_t;
} // namespace wormedit
