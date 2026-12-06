// The BGA dock's narrow views of the frame: the shared Compose request slot and the shared
// canvas interaction. They are the only place the dock reaches the Compose window and state.
#include "ui/frontend/common.h"
#include "ui/nuklear/compose/compose_action_stamp.h"
#include "ui/nuklear/compose/compose_bga_panel.h"
#include "ui/nuklear/compose/compose_menu_command.h"
#include "ui/nuklear/compose/compose_panel_internal.h"
#include "ui/nuklear/compose/compose_resources.h"
#include "ui/nuklear/compose/compose_state.h"

namespace wormedit::ui::nuklear {

compose_bga_actions_t::compose_bga_actions_t(compose_request_t& request, request_stamp_t& stamp,
    request_stamp_t captured, std::string& menu_command, WormUiWorkspaceActionKind& workspace_kind,
    bga_usage_activation_t& usage)
    : request_(request), stamp_(stamp), captured_(captured), menu_command_(menu_command),
      workspace_kind_(workspace_kind), usage_(usage) {}

auto compose_bga_actions_t::is_available() const -> bool {
    return request_.kind == WORM_UI_COMPOSE_ACTION_NONE;
}

void compose_bga_actions_t::import_files(std::vector<std::string> paths) {
    if (!raise_compose_action(request_, stamp_, captured_, WORM_UI_COMPOSE_ACTION_IMPORT_BGA_FILES)) return;
    request_.resource.import_paths = std::move(paths);
}

void compose_bga_actions_t::remove_unused() {
    (void)raise_compose_action(request_, stamp_, captured_, WORM_UI_COMPOSE_ACTION_REMOVE_UNUSED_BGA);
}

void compose_bga_actions_t::delete_row(resource_id_t resource) {
    if (raise_compose_action(request_, stamp_, captured_, WORM_UI_COMPOSE_ACTION_DELETE_SOUNDS))
        request_.resource.sound_resource_ids = {resource};
}

auto compose_bga_actions_t::renumber(std::span<const std::uint64_t> selection, bool all) -> bool {
    if (!raise_compose_action(request_, stamp_, captured_, WORM_UI_COMPOSE_ACTION_RENUMBER_BMS_IDS)) return false;
    if (!all) request_.resource.set_sound_resources(selection);
    request_.resource.renumber_all = all;
    request_.resource.renumber_bga = true;
    return true;
}

void compose_bga_actions_t::next_free_slot() {
    emit_compose_menu_command(request_, stamp_, menu_command_, captured_, "navigation.next_free_bmp_slot");
}

void compose_bga_actions_t::activate_usage(const bga_usage_activation_t& usage) {
    if (workspace_kind_ != WORM_UI_WORKSPACE_ACTION_NONE) return;
    workspace_kind_ = WORM_UI_WORKSPACE_ACTION_BGA_USAGE_ACTIVATE;
    usage_ = usage;
}

compose_bga_input_t::compose_bga_input_t(worm_ui_nuklear_compose_state_t& state, compose_ui_window_t& action)
    : state_(state), action_(action) {}

auto compose_bga_input_t::armed_resource() const -> resource_id_t {
    return resource_id_t{state_.resource_picker.armed_resource_id};
}

void compose_bga_input_t::arm_draw_bga(resource_id_t resource) {
    set_armed_resource(state_, resource.value, compose_resource_origin_t::bga);
    worm_ui_nuklear_pick_draw_source(state_, action_, {draw_source_kind_t::bga, resource});
}

void compose_bga_input_t::clear_draw_source() {
    worm_ui_nuklear_pick_draw_source(state_, action_, {});
}

void compose_bga_input_t::set_lane_visible(visual_event_kind_t kind, bool visible) {
    const auto previous_count = action_.input.compose_inputs.size();
    append_compose_input(&action_, visible ? WORM_UI_COMPOSE_INPUT_BGA_LANE_REVEAL
                                           : WORM_UI_COMPOSE_INPUT_BGA_LANE_HIDE);
    if (action_.input.compose_inputs.size() == previous_count) return;
    action_.input.compose_inputs.back().bga_lane = kind;
}

void compose_bga_input_t::click_event(object_id_t event, request_stamp_t stamp) {
    if (action_.input.compose_inputs.size() >= compose_input_admission_limit) return;
    auto& input = action_.input.compose_inputs.emplace_back();
    input = {};
    input.kind = WORM_UI_COMPOSE_INPUT_BGA_EVENT_CLICK;
    input.object_id = event;
    input.timing_chart_id = stamp.chart_id;
    input.timing_document_revision = stamp.document_revision;
}

} // namespace wormedit::ui::nuklear
