#pragma once

#include "ui/frontend/common.h"
#include "ui/frontend/compose_semantic_layers_view.h"
#include "ui/frontend/targeted_action.h"
#include "ui/nuklear/chrome/context_menu.h"
#include "ui/nuklear/chrome/dialog.h"
#include "wormedit/nuklear_config.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// The Draw chip's layer reveal: scroll the dock to the paint target in the captured project and chart.
struct compose_layer_chip_reveal_t {
    std::uint64_t project{};
    std::uint64_t chart{};
    std::uint64_t layer{};
};

// The Layers dock's retained UI state: its context menu, editors, dialogs and picks. The dock reads
// the catalog through compose_semantic_layers_view_t and never reaches the rest of Compose.
struct compose_layers_state_t {
    using layer_creation_request_t = worm_ui_compose_target_t;

    std::array<char, wormedit::ui::semantic_layer_name_input_bytes> semantic_layer_name{};
    nk_colorf semantic_layer_color{};
    bool semantic_layer_color_editor_visible{};
    bool semantic_layer_name_editor_visible{};
    bool semantic_layer_name_focus_pending{};
    // Stamp object id is the captured layer id.
    wormedit::ui::chrome::ContextMenu layers_menu{.title = "Layer actions"};
    bool layers_menu_input_consumed{};
    wormedit::ui::compose_semantic_layer_view_t layers_menu_layer{};
    std::string layers_menu_layer_name;
    std::size_t layers_menu_row_index{};
    std::optional<layer_creation_request_t> layer_creation_request;
    std::optional<layer_creation_request_t> layer_creation_context;
    wormedit::ui::chrome::Dialog layer_creation_dialog{};
    std::array<char, wormedit::ui::semantic_layer_name_input_bytes> layer_creation_name{};
    bool layer_creation_focus_pending{};
    std::size_t layers_panel_total_count{};
    std::uint64_t layers_panel_chart_id{};
    std::uint64_t layers_panel_project_id{};
    // Rows picked with Ctrl/Cmd or Shift, by stable layer ID so the picks survive scrolling
    // the windowed list. Kept sorted so a row check is a binary search even for a 100k-layer
    // range. Chart-scoped UI state; the paint target stays separate.
    std::vector<std::uint64_t> multi_selected_layers;
    std::uint64_t multi_selection_anchor{};
    // A Shift-click whose anchor or end is outside the loaded rows; sys resolves it against
    // the whole filtered list and the answer is applied when it comes back through the view.
    std::uint64_t pending_range_anchor{};
    std::uint64_t pending_range_target{};
    // Name filter text; the sys state echoes it back through the view.
    std::array<char, 256> layers_filter_text{};
    // "Delete notes in layer" confirmation for the captured menu layer.
    bool delete_notes_confirmation_visible{};
    // "Unlink small layers" dialog and its threshold text; opened at a document revision.
    bool unlink_dialog_open{};
    std::uint64_t unlink_dialog_revision{};
    std::array<char, 12> unlink_threshold_text{};
    wormedit::ui::chrome::Dialog layer_action_dialog{};
    // Set by the Draw chip; consumed once the dock has scrolled to the layer.
    std::optional<compose_layer_chip_reveal_t> chip_reveal;
};
