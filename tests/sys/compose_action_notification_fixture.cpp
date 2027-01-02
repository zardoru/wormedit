#include "compose_action_notification_fixture.h"
#include "application_dispatch_fixture.h"
#include "ui/compose_screen_axis.h"
#include "ui/frontend/runtime.h"

#include <wormedit/core/interaction_dispatch.h>

#include <catch2/catch_test_macros.hpp>

// Native drop hit testing is unrelated to the action dispatcher in this
// headless target; no rendered metadata pane can accept a file drop.
wormedit::ui::metadata_drop_target_t worm_ui_frontend_metadata_drop_target(uint32_t, float, float) {
    return {};
}

namespace wormedit::compose_action_notification_test {
using namespace wormedit::sys;

void check_action(bool value, std::source_location source) {
    INFO("Compose action check at " << source.line());
    CHECK(value);
}
void require_action(bool value, std::source_location source) {
    INFO("Compose action requirement at " << source.line());
    REQUIRE(value);
}
void check_action_false(bool value, std::source_location source) {
    check_action(!value, source);
}
void require_action_false(bool value, std::source_location source) {
    require_action(!value, source);
}

// Members are destroyed in reverse: the jobs stop before the state they report on.
struct action_notification_fixture_t::session_t {
    explicit session_t(notification_sink_t sink) : resource_copy{scheduler, sink}, export_runtime{sink} {}

    editor_interaction_state_t state;
    application_command_state_t application;
    task_scheduler_t scheduler{1, 1};
    runtime::resource_copy_t resource_copy;
    runtime::output_group_export_t export_runtime;
};

action_notification_fixture_t::action_notification_fixture_t()
    : history{document_history_t::from(action_notification_song())},
      workspace{*workspace_controller_t::from(history).value},
      session_{std::make_unique<session_t>(sink)},
      state{session_->state},
      application{session_->application},
      scheduler{session_->scheduler},
      resource_copy{session_->resource_copy},
      export_runtime{session_->export_runtime} {
    workspace.active_tab = workspace_tab_t::compose;
    workspace.selected_chart = chart_id_t{1};
    state.chart = chart_id_t{1};
    state.active_lane = lane_id_t{1};
    state.active_snap_denominator = 4;
    state.supported_snap_denominators = {4};
    state.cursor = {measure_id_t{1}, 0};
}

action_notification_fixture_t::~action_notification_fixture_t() = default;

void action_notification_fixture_t::capture_hold() {
    state.active_gesture = proposal_t<hold_gesture_t, document_stamp_t>{
        .stamp = document_stamp_t::from(history.document.revision),
        .payload = hold_gesture_t{pending_hold_t{}}};
}

auto compose_action_request_t::window() const -> ui::compose_window_t {
    return {compose, stamp, sound_import, sound_properties};
}

auto compose_input_request_t::window() -> ui::compose_input_window_t {
    return {input, compose, stamp, audio_offset_drag};
}

auto action_notification_fixture_t::current_stamp() const -> ui::request_stamp_t {
    return {.chart_id = state.chart, .project_id = history.document.id,
            .document_revision = history.document.revision};
}

auto action_notification_fixture_t::action(WormUiComposeActionKind kind) const -> compose_action_request_t {
    compose_action_request_t value{};
    value.compose.kind = kind;
    value.stamp = current_stamp();
    return value;
}

auto action_notification_fixture_t::input_request(const ui::compose_input_action_t& event) const
    -> compose_input_request_t {
    compose_input_request_t value{};
    value.stamp = current_stamp();
    value.input.compose_input_viewport_width_pixels = 900;
    value.input.compose_inputs = {event};
    return value;
}

auto action_notification_fixture_t::dispatch(const compose_action_request_t& value, bool post_notifications)
    -> std::string {
    auto notifications = post_notifications ? sink : notification_sink_t::muted();
    std::optional<editor_interaction_state_t> retained;
    metadata_drop_state_t drop;
    runtime::metadata_asset_t metadata;
    const compose_action_inputs_t environment{
        .document = {.history = history, .workspace = workspace, .notifications = notifications},
        .editor = {application, retained},
        .resources = compose_resource_inputs_t{.asset_base = asset_base, .jobs = {scheduler, resource_copy, export_runtime},
                                               .metadata = {drop, metadata}}};
    return dispatch_compose_view_action(value.window(), environment, state, 800, false);
}

auto action_notification_fixture_t::dispatch_workspace(
    const compose_action_request_t& value, std::optional<editor_interaction_state_t>& interaction) -> bool {
    metadata_drop_state_t drop;
    runtime::metadata_asset_t metadata{sink};
    const compose_action_inputs_t environment{
        .document = {.history = history, .workspace = workspace, .notifications = sink,
                     .auditions = &application.project.auditions},
        .editor = {application, interaction},
        .resources = compose_resource_inputs_t{.asset_base = asset_base, .jobs = {scheduler, resource_copy, export_runtime},
                                               .metadata = {drop, metadata}}};
    return dispatch_compose_workspace_action(value.window(), environment, 800, false);
}

auto action_notification_fixture_t::dispatch_input_with(
    compose_input_request_t& value, compose_scene_cache_t& cache, viewport_input_controller_t& viewport,
    editor_navigation_input_controller_t& navigation, double viewport_delta_seconds) -> std::string {
    auto window = value.window();
    const compose_input_inputs_t environment{{history, workspace, sink}, application, {cache, viewport, navigation}};
    return dispatch_compose_input_action(window, environment, state, viewport_delta_seconds);
}

auto action_notification_fixture_t::invoke_registered(const char* id) -> bool {
    std::optional<editor_interaction_state_t> interaction = state;
    std::optional<timing_lane_pseudonote_outcome_t> timing;
    const auto registry = command_registry_t::from([&](const auto& request) {
        const auto command = parse_application_command(request.command.value);
        return command ? invoke_application_command(*command, history, workspace, interaction,
            timing, application, sink) : dispatch_outcome_t{};
    });
    const auto result = invoke_command(registry, {id}, {.workspace_active = true,
        .active_tab = workspace_tab_t::compose, .visible_tabs = {workspace_tab_t::compose}});
    state = *interaction;
    return result.value.is_invoked();
}

auto action_notification_fixture_t::entries() -> std::vector<notification_entry_t> {
    center.drain_inbox(notification_time_t{});
    return center.snapshot(256);
}

bga_input_fixture_t::bga_input_fixture_t()
    : cache_storage_{std::make_unique<compose_scene_cache_t>()}, cache{*cache_storage_} {
    history.document.visual_assets = {{.id = asset_id_t{61}, .kind = asset_kind_t::image},
        {.id = asset_id_t{62}, .kind = asset_kind_t::video}};
    history.document.resources = {{.id = resource_id_t{31}, .asset = asset_id_t{61}, .roles = {resource_role_t::bga}},
        {.id = resource_id_t{32}, .asset = asset_id_t{62}, .roles = {resource_role_t::bga}}};
    history.document.charts.front().bga_events = {{.id = object_id_t{41},
        .position = {measure_id_t{1}, 240}, .resource = resource_id_t{31}, .kind = visual_event_kind_t::layer}};
    state.set_selected_objects({{editor_selection_object_kind_t::bga_event, object_id_t{41}}});
    state.bga_revealed_lane_mask = 4;
    state.viewport_height_pixels = 600;
}

bga_input_fixture_t::~bga_input_fixture_t() = default;

auto bga_input_fixture_t::input(WormUiComposeInputKind kind, ui::bga_lane_target_t lane)
    -> compose_input_request_t {
    return input_request({.kind = kind, .object_id = {41},
        .timing_chart_id = {1}, .timing_document_revision = history.document.revision,
        .resource_role = wormedit::resource_role_t::bga, .x_pixels = 150,
        .y_pixels = ui::compose_source_y(state.pixels_per_standard_measure / 4 - state.viewport_scroll_pixels,
            state.viewport_height_pixels, compose_field_downscroll(history.document.charts.front(), application.preferences.editor_preferences)),
        .bga_lane = lane});
}

void bga_input_fixture_t::check_unchanged(std::uint64_t revision) const {
    check_action(history.document.revision == revision);
    check_action(history.undo.empty());
    const auto& event = history.document.charts.front().bga_events.front();
    check_action(event.kind == visual_event_kind_t::layer);
    check_action(event.resource == resource_id_t{31});
    check_action(event.position == local_position_t{measure_id_t{1}, 240});
}

auto bga_input_fixture_t::dispatch_input(compose_input_request_t& value, double viewport_delta_seconds)
    -> std::string {
    return dispatch_input_with(value, cache, viewport, navigation, viewport_delta_seconds);
}

} // namespace wormedit::compose_action_notification_test
