#include "ui/nuklear/chrome/catalog_confirmation.h"
#include "ui/nuklear/compose/compose_resources.h"
#include "ui/nuklear/app/frontend_compose_bridge.h"
#include "ui/nuklear/app/frontend_compose_input.h"
#include "ui/nuklear/app/frontend_events.h"
#include "ui/nuklear/app/frontend_menus.h"
#include "ui/nuklear/app/frontend_modal_input.h"
#include "ui/nuklear/app/frontend_notifications.h"
#include "ui/nuklear/app/frontend_platform.h"
#include "ui/nuklear/app/frontend_project_dialogs.h"
#include "ui/frontend.h"
#include "ui/frontend/request_stamp.h"
#include "ui/frontend/targeted_action.h"
#include "ui/frontend/workspace.h"
#include "ui/field/rect.h"
#include "ui/nuklear/chrome/context_menu.h"
#include "ui/nuklear/compose/compose_canvas.h"
#include "ui/nuklear/compose/compose_inspector.h"
#include "ui/nuklear/compose/compose_layers_panel.h"
#include "ui/nuklear/compose/compose_panel.h"
#include "ui/nuklear/compose/compose_state.h"
#include "ui/nuklear/metadata/metadata_state.h"
#include "ui/nuklear/audio/audio_panel.h"
#include "ui/nuklear/audio/audio_state.h"
#include "ui/nuklear/resources/sound_import_runtime.h"

#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace frontend = wormedit::ui::nuklear::frontend;
using namespace frontend;

auto wormedit::ui::request_stamp_t::from(const worm_ui_compose_target_t& target) -> request_stamp_t {
    return {.chart_id = chart_id_t{target.chart},
            .project_id = song_id_t{target.project},
            .document_revision = target.revision};
}

wormedit::ui::metadata_drop_target_t worm_ui_frontend_metadata_drop_target(uint32_t window_id, float x, float y) {
    if (!ui_context() ||
        (window_id != 0 && (!ui_window() || window_id != SDL_GetWindowID(ui_window()))) || !std::isfinite(x) ||
        !std::isfinite(y))
        return {};
    return worm_ui_nuklear_metadata_drop_target(interface_scale().logical(x), interface_scale().logical(y));
}

void worm_ui_frontend_audio_waveform_viewport_request(wormedit::ui::audio_waveform_viewport_request_t* request) {
    if (!request) return;
    worm_ui_nuklear_audio_waveform_viewport_request(*request);
}

void worm_ui_frontend_bga_dock_request(wormedit::ui::bga_dock_request_t* request) {
    if (!request) return;
    const auto& state = worm_ui_nuklear_compose_state();
    *request = {};
    request->selected_project.value = state.bga_catalog.bga_project_id;
    request->selected_resource.value = state.bga_catalog.bga_selection.primary;
    request->find_uses_open = state.bga_catalog.find_uses_open;
    request->visible = state.dock_layout.layout.is_visible(wormedit::dock_panel_t::images) && state.bga_catalog.bga_list_valid;
    request->search = state.bga_catalog.bga_search.data();
    request->first_row = state.bga_catalog.bga_first_row;
    request->row_limit = state.bga_catalog.bga_row_limit;
    request->sort_by_id = state.bga_catalog.bga_sort_by_id;
    request->use_filter = static_cast<wormedit::resource_use_filter_t>(state.bga_catalog.bga_use_filter);
}

void worm_ui_frontend_bookmark_chooser_request(wormedit::ui::bookmark_chooser_request_t* request) {
    if (!request) return;
    const auto& compose = worm_ui_nuklear_compose_state();
    const auto& popup = compose.bookmark_ui.bookmark_chooser;
    const auto& chooser = popup.open ? popup : compose.dock_layout.markers;
    const auto visible = popup.open || compose.dock_layout.layout.is_visible(wormedit::dock_panel_t::markers);
    *request = {.first_row = chooser.first_row, .row_limit = chooser.row_limit, .open = visible,
        .sort = chooser.sort, .descending = chooser.descending};
    std::copy(chooser.query.begin(), chooser.query.end(), request->query);
}

double worm_ui_frontend_compose_bgm_lane_width(uint64_t project, uint64_t chart, uint64_t lane) {
    return worm_ui_nuklear_stem_lane_width(worm_ui_nuklear_compose_state(), project, chart, lane);
}
void worm_ui_frontend_keysound_dock_request(wormedit::ui::keysound_dock_request_t* request) {
    if (!request) return;
    const auto& state = worm_ui_nuklear_compose_state();
    request->sound_picker_open = state.sound_picker_ui.sound_picker.open;
    request->sound_picker_query = state.sound_picker_ui.sound_picker.query.data();
    request->sort_by_id = state.keysound_filters.keysound_sort_by_id;
    request->slots_mode = state.keysound_filters.keysound_slots_mode;
    request->selected_slot = state.keysound_catalog.keysound_selected_slot;
    request->selected_slot_explicit = state.keysound_catalog.keysound_selected_slot_explicit;
    request->search = state.keysound_catalog.keysound_slots_search.data();
    request->first_row = state.keysound_catalog.keysound_slots_first_row;
    request->row_limit = state.keysound_catalog.keysound_slots_row_limit;
    request->automatic_search = state.keysound_filters.keysound_filters.search.data();
    request->use_filter = static_cast<wormedit::resource_use_filter_t>(state.keysound_filters.keysound_filters.use_filter);
    request->group_filter_active = state.keysound_filters.keysound_filters.group_filter_active;
    request->group_filter_ids.clear();
    for (const auto id : state.keysound_filters.keysound_filters.group_ids)
        request->group_filter_ids.push_back(wormedit::sound_group_id_t{id});
    request->include_ungrouped = state.keysound_filters.keysound_filters.include_ungrouped;
    request->layer_filter_kind = static_cast<wormedit::keysound_layer_filter_kind_t>(state.keysound_filters.keysound_filters.layer_filter_kind);
    request->layer_filter_id = wormedit::layer_id_t{state.keysound_filters.keysound_filters.layer_filter_id};
    request->collapsed_group_ids.clear();
    for (const auto id : state.keysound_filters.keysound_filters.collapsed_group_ids)
        request->collapsed_group_ids.push_back(wormedit::sound_group_id_t{id});
    request->ungrouped_collapsed = state.keysound_filters.keysound_filters.ungrouped_collapsed;
    request->selected_resource_ids.clear();
    for (const auto id : state.keysound_catalog.keysound_selection.selected)
        request->selected_resource_ids.push_back(wormedit::resource_id_t{id});
    request->include_selected_metadata = state.keysound_catalog.keysound_group_review.open_pending;
    request->automatic_first_row = state.keysound_filters.keysound_auto_first_row;
    request->automatic_row_limit = state.keysound_filters.keysound_auto_row_limit;
    request->primary_resource_id = wormedit::resource_id_t{state.keysound_catalog.keysound_selection.primary};
    request->filter_layer_first_row = state.keysound_filters.keysound_filter_layer_first;
    request->filter_layer_row_limit = 64;
}

bool worm_ui_frontend_stage_sound_slot_batch(uint64_t project, uint64_t chart, uint64_t revision,
    uint16_t first_slot, const wormedit::ui::sound_slot_import_item_t* items, size_t count, const char* reason) {
    auto& state = worm_ui_nuklear_compose_state();
    if (!state.keysound_filters.keysound_slots_mode) return false;
    if (wormedit::ui::nuklear::slot_review_active(state) || state.keysound_slots.keysound_pending_file) {
        state.keysound_slots.keysound_slot_feedback = "Finish the current WAV slot review before choosing another file.";
        return false;
    }
    worm_ui_sound_slot_batch_stage(state.keysound_slots.keysound_slot_batch, project, chart, revision,
                                   first_slot, items, count, reason);
    return true;
}

void worm_ui_frontend_sound_slot_batch_result(bool applied, const char* message) {
    worm_ui_sound_slot_batch_result(worm_ui_nuklear_compose_state().keysound_slots.keysound_slot_batch,
                                    applied, message);
}

bool worm_ui_frontend_stage_sound_slot_file_at(uint64_t project, uint64_t chart,
    uint64_t revision, uint16_t slot, uint64_t occupied_resource, const char* path) {
    auto& state = worm_ui_nuklear_compose_state();
    if (!state.keysound_filters.keysound_slots_mode) return false;
    if (wormedit::ui::nuklear::slot_review_active(state) || state.keysound_slots.keysound_pending_file) {
        state.keysound_slots.keysound_slot_feedback = "Finish the current WAV slot review before choosing another file.";
        return false;
    }
    if (!path || slot == 0 || slot > wormedit::bms_max_slot || state.keysound_catalog.keysound_slots_project != project ||
        state.keysound_catalog.keysound_slots_chart != chart || state.keysound_catalog.keysound_slots_revision != revision) {
        state.keysound_slots.keysound_slot_feedback = "The selected WAV slot is no longer available.";
        return true;
    }
    state.keysound_slots.keysound_pending_path = path;
    state.keysound_slots.keysound_pending_project = project;
    state.keysound_slots.keysound_pending_chart = chart;
    state.keysound_slots.keysound_pending_revision = revision;
    state.keysound_slots.keysound_pending_slot = slot;
    state.keysound_slots.keysound_pending_occupied_resource = occupied_resource;
    state.keysound_slots.keysound_pending_file = true;
    state.keysound_slots.keysound_slot_feedback.clear();
    return true;
}

bool worm_ui_frontend_stage_sound_slot_file(uint64_t project, uint64_t chart, uint64_t revision,
                                            const char* path, size_t file_count) {
    auto& state = worm_ui_nuklear_compose_state();
    if (!state.keysound_filters.keysound_slots_mode) return false;
    if (!path || file_count != 1) {
        state.keysound_slots.keysound_slot_feedback = "Choose exactly one file for a BMS WAV slot.";
        return true;
    }
    if (state.keysound_catalog.keysound_slots_project != project ||
        state.keysound_catalog.keysound_slots_chart != chart || state.keysound_catalog.keysound_slots_revision != revision ||
        state.keysound_catalog.keysound_selected_slot == 0 ||
        state.keysound_catalog.keysound_selected_slot > wormedit::bms_max_slot || !state.keysound_catalog.keysound_selected_slot_resource_known) {
        state.keysound_slots.keysound_slot_feedback = "The selected WAV slot is no longer available.";
        return true;
    }
    return worm_ui_frontend_stage_sound_slot_file_at(project, chart, revision,
        state.keysound_catalog.keysound_selected_slot, state.keysound_catalog.keysound_selected_slot_resource, path);
}

bool worm_ui_frontend_bga_list_contains(uint32_t window_id, float x, float y) {
    x = interface_scale().logical(x);
    y = interface_scale().logical(y);
    if (!ui_context() || (window_id && (!ui_window() || SDL_GetWindowID(ui_window()) != window_id))) return false;
    const auto& state = worm_ui_nuklear_compose_state();
    return state.bga_catalog.bga_list_valid && wormedit::ui::is_point_in_rect({state.bga_catalog.bga_list_x, state.bga_catalog.bga_list_y,
            state.bga_catalog.bga_list_width, state.bga_catalog.bga_list_height}, x, y);
}

bool worm_ui_frontend_sound_list_contains(uint32_t window_id, float x, float y) {
    x = interface_scale().logical(x);
    y = interface_scale().logical(y);
    if (!ui_context() ||
        (window_id != 0 && (!ui_window() || window_id != SDL_GetWindowID(ui_window()))) || !std::isfinite(x) ||
        !std::isfinite(y))
        return false;
    const auto& audio = worm_ui_nuklear_audio_state();
    if (context_tab() == WORM_UI_WORKSPACE_TAB_AUDIO_SLICES) {
        return !notification_modal() && !project_dialog_active() &&
            !worm_ui_nuklear_sound_import_active() && !menu_owns_input() && audio.import_drop_valid &&
            wormedit::ui::is_point_in_rect({audio.import_drop_x, audio.import_drop_y,
                audio.import_drop_width, audio.import_drop_height}, x, y);
    }
    return worm_ui_nuklear_sound_list_contains(x, y) ||
        (audio.sound_list_valid && wormedit::ui::is_point_in_rect({audio.sound_list_x, audio.sound_list_y,
             audio.sound_list_width, audio.sound_list_height}, x, y));
}

int worm_ui_frontend_compose_left_dock_pixels(void) {
    return static_cast<int>(std::lround(worm_ui_nuklear_compose_state().dock_layout.branch_dock_width_drawn));
}

// Input requirements of a targeted action. Each action names the gate it needs in the table below, so a
// difference between two actions is a visible choice there rather than a missing condition.
namespace {
struct input_gate_t {
    bool compose_shortcuts{};      // Compose shortcut scope is active (focus is in the Compose area)
    bool no_modal{};               // no notification modal and no project dialog
    bool no_text_entry{};          // no Nuklear text field editing
    bool no_inline_editors{};      // no inline timing/offset, go-to-measure or bookmark rename
    bool export_available{};       // the project can export now
    bool menu_blocks{};            // an open menu popup also blocks the action
    bool no_pending_layer_request{};
};
enum class target_source_t {
    none,              // the handler is handed the target as is
    frame_context,     // must equal the target published by the last frame
    document_context,  // must equal the Compose document context
};
struct targeted_action_entry_t {
    input_gate_t gate;
    target_source_t source;
    bool (*run)(worm_ui_targeted_action_t, const worm_ui_compose_target_t&);
};
}

static bool targeted_gate_open(const input_gate_t& gate) {
    const auto& compose = worm_ui_nuklear_compose_state();
    if (!ui_context() || !window_focused() || ime_composition_active() || compose_popup_owns_input(gate.menu_blocks))
        return false;
    if (gate.compose_shortcuts && !compose_area_shortcuts_active()) return false;
    if (gate.no_modal && (notification_modal() || project_dialog_active())) return false;
    if (gate.no_text_entry && nuklear_text_entry_active()) return false;
    if (gate.no_inline_editors &&
        (compose.inline_timing.inline_timing_open || compose.inline_offset.inline_offset_open ||
         compose.dialogs.go_to_measure_open || compose.bookmark_ui.bookmark_rename.active ||
         compose.bookmark_ui.bookmark_rename.release_pending)) return false;
    if (gate.export_available && !project_export_available()) return false;
    if (gate.no_pending_layer_request && compose.layer_editor.layer_creation_request) return false;
    return true;
}

static bool targeted_source_matches(target_source_t source, const worm_ui_compose_target_t& target) {
    const auto& compose = worm_ui_nuklear_compose_state();
    switch (source) {
    case target_source_t::none: return true;
    case target_source_t::frame_context:
        return target && target == frame_target();
    case target_source_t::document_context:
        return target == worm_ui_compose_target_t{compose.document_context.last_project_id,
            compose.document_context.last_chart_id, compose.document_context.last_document_revision};
    }
    return false;
}

static bool run_open_bookmark_chooser(worm_ui_targeted_action_t, const worm_ui_compose_target_t& target) {
    auto& compose = worm_ui_nuklear_compose_state();
    worm_ui_nuklear_bookmark_chooser_open(compose.bookmark_ui.bookmark_chooser, target.project, target.chart,
                                          target.revision);
    return true;
}

static bool run_open_sound_picker(worm_ui_targeted_action_t, const worm_ui_compose_target_t& target) {
    open_compose_sound_picker(worm_ui_nuklear_compose_state().sound_picker_ui.sound_picker, target.project,
                              target.chart, target.revision);
    return true;
}

static bool run_open_project_export(worm_ui_targeted_action_t, const worm_ui_compose_target_t& target) {
    auto& dialogs = worm_ui_nuklear_compose_state().dialogs;
    dialogs.export_dialog_open = true;
    dialogs.export_dialog_project_id = target.project;
    dialogs.export_dialog_chart_id = target.chart;
    dialogs.export_dialog_revision = target.revision;
    dialogs.export_dialog = {};
    return true;
}

static bool run_dock_action(worm_ui_targeted_action_t action, const worm_ui_compose_target_t& target) {
    auto& compose = worm_ui_nuklear_compose_state();
    auto& layout = compose.dock_layout.layout;
    const bool compact = compose.dock_layout.compact_dock_layout;
    switch (action) {
    case worm_ui_targeted_action_t::dock_open_layers:
        layout.show(wormedit::dock_panel_t::layers, !layout.is_visible(wormedit::dock_panel_t::layers));
        if (layout.is_visible(wormedit::dock_panel_t::layers) && compact)
            layout.show(wormedit::dock_panel_t::sounds, false);
        return true;
    case worm_ui_targeted_action_t::dock_create_layer:
        layout.show(wormedit::dock_panel_t::layers, true);
        // Compact Compose has room for one dock; reveal the requested Layers dock.
        if (compact) layout.show(wormedit::dock_panel_t::sounds, false);
        compose.layer_editor.layer_creation_request = target;
        return true;
    case worm_ui_targeted_action_t::dock_toggle_sounds:
        layout.show(wormedit::dock_panel_t::sounds, !layout.is_visible(wormedit::dock_panel_t::sounds));
        if (layout.is_visible(wormedit::dock_panel_t::sounds) && compact)
            layout.show(wormedit::dock_panel_t::layers, false);
        compose.dock_layout.sounds_dock_bmson_tab = false;
        return true;
    default: return false;
    }
}

namespace {
constexpr input_gate_t picker_gate{.compose_shortcuts = true, .no_modal = true, .no_text_entry = true,
                                    .no_inline_editors = true, .menu_blocks = true};
constexpr input_gate_t dock_gate{.compose_shortcuts = true, .no_modal = true, .no_text_entry = true,
                                  .no_inline_editors = true, .menu_blocks = true, .no_pending_layer_request = true};
// Chooser: allowed over a modal or outside the Compose shortcut scope, as before.
constexpr input_gate_t chooser_gate{.no_text_entry = true, .no_inline_editors = true, .menu_blocks = true};
// Export: may be asked for while a text field has focus, and ignores the menu popup.
constexpr input_gate_t export_gate{.no_modal = true, .export_available = true};

constexpr targeted_action_entry_t targeted_action_table[] = {
    /* bookmark_chooser   */ {chooser_gate, target_source_t::none, run_open_bookmark_chooser},
    /* sound_picker       */ {picker_gate, target_source_t::none, run_open_sound_picker},
    /* project_export     */ {export_gate, target_source_t::frame_context, run_open_project_export},
    /* dock_open_layers   */ {dock_gate, target_source_t::document_context, run_dock_action},
    /* dock_create_layer  */ {dock_gate, target_source_t::document_context, run_dock_action},
    /* dock_toggle_sounds */ {dock_gate, target_source_t::document_context, run_dock_action},
};
}

static_assert(std::size(targeted_action_table) ==
              static_cast<std::size_t>(worm_ui_targeted_action_t::dock_toggle_sounds) + 1,
              "every worm_ui_targeted_action_t needs a row in targeted_action_table");

bool worm_ui_frontend_run_targeted_action(worm_ui_targeted_action_t action, worm_ui_compose_target_t target) {
    const auto index = static_cast<std::size_t>(action);
    if (index >= std::size(targeted_action_table)) return false;
    const auto& entry = targeted_action_table[index];
    if (!targeted_gate_open(entry.gate) || !targeted_source_matches(entry.source, target)) return false;
    return entry.run(action, target);
}

static bool compose_dock_input_available() {
    return targeted_gate_open(dock_gate);
}

size_t worm_ui_frontend_free_slot_search_start(bool bmp) {
    const auto& compose = worm_ui_nuklear_compose_state();
    if (bmp) return compose.bga_catalog.free_slot_cursor;
    return compose.keysound_filters.keysound_slots_mode && compose.keysound_catalog.keysound_selected_slot_explicit
        ? compose.keysound_catalog.keysound_selected_slot : 0;
}

bool worm_ui_frontend_reveal_free_slot(worm_ui_compose_target_t target, bool bmp, size_t slot) {
    // Same gate and document-context target as the dock actions; the slot range is this action's own input.
    if (!targeted_gate_open(dock_gate) || !targeted_source_matches(target_source_t::document_context, target) ||
        slot == 0 || slot > wormedit::bms_max_slot) return false;
    auto& compose = worm_ui_nuklear_compose_state();
    if (bmp) {
        compose.bga_catalog.free_slot_cursor = slot;
        return true;
    }
    auto& layout = compose.dock_layout.layout;
    layout.show(wormedit::dock_panel_t::sounds, true);
    if (compose.dock_layout.compact_dock_layout) layout.show(wormedit::dock_panel_t::layers, false);
    compose.dock_layout.sounds_dock_bmson_tab = false;
    auto& filters = compose.keysound_filters;
    auto& catalog = compose.keysound_catalog;
    filters.keysound_slots_mode = true;
    catalog.keysound_slots_search.fill(0);
    catalog.keysound_selected_slot = static_cast<std::uint16_t>(slot);
    catalog.keysound_selected_slot_explicit = true;
    catalog.keysound_selected_slot_resource = 0;
    catalog.keysound_selected_slot_resource_known = false;
    catalog.keysound_reveal_primary = true;
    compose.keysound_slots.keysound_slot_feedback.clear();
    worm_ui_keysound_clear(catalog.keysound_selection);
    return true;
}

void frontend::consume_layer_creation_request(const wormedit::ui::workspace_view_t& view,
                                            wormedit::ui::workspace_action_t& action) {
    auto& compose = worm_ui_nuklear_compose_state();
    const auto request = std::exchange(compose.layer_editor.layer_creation_request, std::nullopt);
    if (!request || !compose_dock_input_available() || !view.project_loaded || view.options.visible ||
        view.compose.timing_focus || view.active_tab != WORM_UI_WORKSPACE_TAB_COMPOSE ||
        !view.compose.visible || !view.compose.scene_available || external_project_modal_active(view) ||
        is_compose_input_occluded(view.compose) || *request != worm_ui_compose_target_t{view.compose.project_id.value, view.compose.chart_id.value,
                                              view.compose.document_revision} ||
        action.kind != WORM_UI_WORKSPACE_ACTION_NONE || action.input.compose_inputs.size() != 0 ||
        (action.compose.kind != WORM_UI_COMPOSE_ACTION_NONE &&
         action.compose.kind != WORM_UI_COMPOSE_ACTION_SET_SEMANTIC_LAYER_WINDOW)) return;
    worm_ui_nuklear_open_layer_creation(view.compose, compose);
}

void worm_ui_frontend_bga_move_preview(uint64_t* chart_id, uint64_t* document_revision,
                                       uint64_t* event_id, double* y_pixels) {
    const auto& state = worm_ui_nuklear_compose_state();
    const bool active = window_focused() && state.bga_interaction.bga_event_move_active;
    if (chart_id) *chart_id = active ? state.timing_drag.bga_capture.chart : 0;
    if (document_revision) *document_revision = active ? state.timing_drag.bga_capture.revision : 0;
    if (event_id) *event_id = active ? state.bga_interaction.bga_event_move_object_id : 0;
    if (y_pixels) *y_pixels = active ? state.bga_interaction.bga_event_move_current_y_pixels : 0.0;
}

void frontend::close_unavailable_inline_offset(const wormedit::ui::workspace_view_t& view) {
    auto& compose = worm_ui_nuklear_compose_state();
    if (!compose.inline_offset.inline_offset_open) return;
    const bool available = window_focused() && view.project_loaded &&
        view.active_tab == WORM_UI_WORKSPACE_TAB_COMPOSE && view.compose.visible &&
        view.compose.audio_offset_editable && !view.options.visible && !project_modal_active(view) &&
        (compose.inline_offset.inline_offset_in_inspector ? compose.dock_layout.layout.is_visible(wormedit::dock_panel_t::inspector) && !view.compose.timing_focus
                                            : view.compose.timing_focus) &&
        compose.inline_offset.inline_offset_chart_id == view.compose.chart_id.value &&
        compose.inline_offset.inline_offset_revision == view.compose.document_revision;
    if (!available || compose.inline_offset.inline_offset_cancel_pending) {
        worm_ui_nuklear_cancel_inline_offset(compose);
        nk_edit_unfocus(ui_context());
    }
}

// The screen title is centered on the window, not on the room left by the menus.

void frontend::retire_unavailable_layer_actions(const wormedit::ui::workspace_view_t& view) {
    if (!window_focused() || !view.project_loaded || view.options.visible || external_project_modal_active(view))
        worm_ui_nuklear_compose_state().dialogs.export_dialog_open = false;
    if (!window_focused() || !view.project_loaded || view.options.visible || external_project_modal_active(view))
        worm_ui_nuklear_compose_state().preview_audio.open = false;
    if (!window_focused() || !view.project_loaded || view.options.visible || external_project_modal_active(view))
        worm_ui_nuklear_compose_state().chart_audio.open = false;
    if (view.active_tab == WORM_UI_WORKSPACE_TAB_COMPOSE && window_focused() &&
        view.project_loaded && view.compose.visible && !is_compose_input_occluded(view.compose) &&
        !view.options.visible && !external_project_modal_active(view)) return;
    auto& state = worm_ui_nuklear_compose_state();
    state.layer_editor.layer_creation_request.reset();
    state.layer_editor.layer_creation_context.reset();
    state.abandon_palette_context_menus();
    wormedit::ui::chrome::context_menu_abandon(state.layer_editor.layers_menu);
    abandon_compose_quantize_popup();
    state.bga_interaction.bga_stack_open = false;
    state.layer_editor.layers_menu_input_consumed = false;
    state.layer_editor.semantic_layer_name_editor_visible = false;
    state.layer_editor.semantic_layer_name_focus_pending = false;
    state.layer_editor.semantic_layer_color_editor_visible = false;
}

void worm_ui_frontend_resource_placed(uint64_t placed_resource_id, uint64_t next_resource_id) {
    worm_ui_nuklear_advance_resource_picker(placed_resource_id, next_resource_id);
}

bool worm_ui_frontend_compose_viewport_for_testing(wormedit::ui::testing_rect_view_t* output) {
    if (!headless() || !output) return false;
    const auto viewport = compose_canvas_viewport_for_testing();
    if (!viewport) return false;
    *output = *viewport;
    return true;
}

void worm_ui_frontend_set_dock_layout(const wormedit::ui_layout_preferences_t& layout) {
    worm_ui_nuklear_compose_state().dock_layout.layout = layout;
}
auto worm_ui_frontend_dock_layout() -> const wormedit::ui_layout_preferences_t& {
    return worm_ui_nuklear_compose_state().dock_layout.layout;
}
bool worm_ui_frontend_dock_layout_is_editing() {
    return worm_ui_nuklear_compose_state().dock_layout.pointer.is_active();
}
