#pragma once
#include <wormedit/core/resource_assignment.h>
#include <wormedit/core/bms_program_edit.h>

namespace wormedit {
[[nodiscard]] auto bms_occupied(const song_document_t& document, bms_resource_namespace_t name_space,
    std::span<const resource_id_t> ignored = {}) -> std::vector<bool>;
// The WAV slots of one chart's own list. A chart without one shares the project's.
[[nodiscard]] auto wav_slots_of_chart(const song_document_t& document, chart_id_t chart) -> std::vector<bool>;
// The first run of `count` free slots.
[[nodiscard]] auto find_free_bms_run(const std::vector<bool>& occupied, std::size_t count) -> std::optional<std::size_t>;
[[nodiscard]] auto stage_resource_asset_import(document_command_transaction_t& transaction,
    const import_resource_asset_action_t& action, std::optional<bms_program_target_key_t> selection)
    -> attempt_t<document_edit_effect_t>;
[[nodiscard]] auto stage_resource_sound_metadata(document_command_transaction_t& transaction,
    const set_resource_sound_metadata_action_t& action) -> attempt_t<document_edit_effect_t>;
[[nodiscard]] auto stage_bms_resource_declaration(document_command_transaction_t& transaction,
    const bms_program_edit_target_t& target, bms_resource_declaration_t declaration)
    -> attempt_t<document_edit_effect_t>;
// The catalog that knows a sound: the chart's own, or else the project's. A chart gives a sound its WAV
// ID with the first edit that plays it, so until then only the project knows it.
[[nodiscard]] auto catalog_of_sound(resource_id_t sound, const song_document_t& chart_catalog,
    const song_document_t& project) -> const song_document_t&;
// Appends an empty BGM column; a null ID means the limits were reached and `result` says why.
[[nodiscard]] auto create_bgm_source_lane(chart_document_t& chart, document_command_result_t& result)
    -> object_id_t;
}
