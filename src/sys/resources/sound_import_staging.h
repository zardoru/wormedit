#pragma once
#include "ui/frontend/sound_import.h"
#include "ui/frontend/workspace_types.h"

#include "sys/compose/actions/compose_action_outcome.h"
#include "sys/resources/sound_drop_transaction.h"
#include <span>
#include <string>

namespace wormedit::ui {
struct asset_selection_request_t;
struct compose_window_t;
}

namespace wormedit::sys {
struct compose_editor_inputs_t;

auto stage_sound_import(const song_document_t& document, const workspace_controller_t& workspace,
                        std::span<const std::string> paths, wormedit::ui::sound_import_kind_t fixed_kind = wormedit::ui::sound_import_kind_t::generic,
                        const chart_document_t* selected_chart = nullptr)
    -> compose_action_outcome_t;
auto stage_sound_slot_batch(const song_document_t& document, chart_id_t chart,
                            std::uint16_t first_slot, std::span<const std::string> paths,
                            const chart_document_t* selected_chart = nullptr)
    -> compose_action_outcome_t;
auto stage_dropped_sound_import(const song_document_t& document, const sound_drop_batch_t& batch,
                                const chart_document_t* selected_chart = nullptr)
    -> compose_action_outcome_t;

[[nodiscard]] auto dispatch_reviewed_sound_edit(const ui::compose_window_t& action,
    WormUiWorkspaceActionKind kind, const ui::asset_selection_request_t& selection,
    const document_edit_inputs_t& document, const compose_editor_inputs_t& editor) -> bool;

void import_dropped_resources(bool session_loaded, const document_edit_inputs_t& document,
                              std::vector<sound_drop_batch_t>& batches);

} // namespace wormedit::sys
