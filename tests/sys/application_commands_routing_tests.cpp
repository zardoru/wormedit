// Command availability and routing: refusals, tabs, docks, choosers, bookmarks and loops.

#include "application_commands_timing_fixture.h"
#include "session_window_overloads.h"
#include "sys/app/application_command_state.h"
#include "sys/commands/application_command_dispatch.h"
#include "sys/commands/application_commands.h"
#include "sys/compose/input/compose_input.h"
#include "sys/project/project_open.h"

#include <wormedit/core/command_registry.h>
#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/core/notifications.h>
#include <wormedit/core/selection_transform.h>
#include <wormedit/core/semantic_layer_editor.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>

using namespace wormedit::sys;
using namespace wormedit::application_commands_test;

TEST_CASE("Application command refresh updates only registered IDs",
          "[unit][sys][commands][command-refresh]") {
    const auto mode = GENERATE(0, 1, 2);
    AreaFixture fixture;
    const wormedit::workspace_controller_t workspace{
        .active_tab = mode == 0 ? wormedit::workspace_tab_t::setup : wormedit::workspace_tab_t::compose,
        .selected_chart = fixture.state.chart};
    std::optional<wormedit::editor_interaction_state_t> compose = fixture.state;
    application_command_state_t application;
    application.project.compose_view.compose_timing_focus = mode == 2;
    const project_identity_t project{.kind = project_session_kind_t::loaded, .asset_base = "/project"};
    auto registry = wormedit::command_registry_t::from(
        [](const wormedit::command_invocation_context_t&) { return wormedit::dispatch_outcome_t{}; });
    const auto diagnostics = refresh_application_command_states(
        registry, fixture.history, workspace, compose, application, project);
    for (const auto& diagnostic : diagnostics) UNSCOPED_INFO(diagnostic.message);
    CHECK(diagnostics.empty());
    CHECK(wormedit::find_command(registry, {"edit.copy"})->definition.enabled == (mode != 0));
    CHECK(wormedit::find_command(registry, {"edit.tool_draw"})->definition.enabled == (mode == 1));
}

TEST_CASE("Application command refresh reports missing IDs from every update group",
          "[unit][sys][commands][command-refresh]") {
    const std::string missing = GENERATE("document.open", "edit.copy", "edit.tool_draw",
        "edit.note_kind_tap", "hitsound.toggle_palette", "selection.select_same_sound_chart",
        "edit.apply_quantize", "view.open_layers", "navigation.next_marker", "transport.rate_faster",
        "workspace.open_compose", "timing.insert_bpm", "semantic_layer.select_slot_1",
        "semantic_layer.apply", "audio.paint_hitsound", "audio.toggle_click_audition");
    auto registry = wormedit::command_registry_t::from(
        [](const wormedit::command_invocation_context_t&) { return wormedit::dispatch_outcome_t{}; });
    REQUIRE(std::erase_if(registry.commands, [&](const wormedit::command_t& command) {
        return command.definition.id.value == missing;
    }) == 1);
    wormedit::document_history_t history;
    wormedit::workspace_controller_t workspace;
    std::optional<wormedit::editor_interaction_state_t> compose;
    application_command_state_t application;
    const project_identity_t project;
    const auto diagnostics = refresh_application_command_states(
        registry, history, workspace, compose, application, project);
    REQUIRE(diagnostics.size() == 1);
    CHECK(diagnostics.front().code == wormedit::diagnostic_code_t::invalid_id);
    CHECK(diagnostics.front().message.find(missing) != std::string::npos);
}

TEST_CASE("Application command refresh replaces stale enablement and checked state",
          "[unit][sys][commands][command-refresh]") {
    AreaFixture fixture;
    wormedit::workspace_controller_t workspace{
        .active_tab = wormedit::workspace_tab_t::compose, .selected_chart = fixture.state.chart};
    std::optional<wormedit::editor_interaction_state_t> compose = fixture.state;
    application_command_state_t application;
    const project_identity_t project;
    auto registry = wormedit::command_registry_t::from(
        [](const wormedit::command_invocation_context_t&) { return wormedit::dispatch_outcome_t{}; });
    REQUIRE(refresh_application_command_states(
        registry, fixture.history, workspace, compose, application, project).empty());
    CHECK(wormedit::find_command(registry, {"edit.tool_draw"})->definition.enabled);
    CHECK(wormedit::find_command(registry, {"workspace.open_compose"})->definition.checked == true);
    application.project.compose_view.compose_timing_focus = true;
    REQUIRE(refresh_application_command_states(
        registry, fixture.history, workspace, compose, application, project).empty());
    CHECK_FALSE(wormedit::find_command(registry, {"edit.tool_draw"})->definition.enabled);
    CHECK(wormedit::find_command(registry, {"workspace.open_compose"})->definition.checked == false);
}

TEST_CASE("Application route groups retain their own missing-context rejection",
          "[sys][application_commands][route-parity]") {
    using kind_t = application_command_kind_t;
    const auto route = GENERATE(
        std::pair{kind_t::edit_tool_select, "Select requires the active Compose chart."},
        std::pair{kind_t::edit_note_kind, "Note kind requires the active Compose chart."},
        std::pair{kind_t::measures_insert_before, "Measure editing requires the active Compose chart."},
        std::pair{kind_t::transport_loop_selection, "Select a committed area to loop playback."},
        std::pair{kind_t::transport_play_pause, "Chart preview is unavailable."},
        std::pair{kind_t::transport_external_play_start, "External player is unavailable."},
        std::pair{kind_t::transport_open_in_osu, "Open in osu! is unavailable."},
        std::pair{kind_t::edit_move_to_bgm, "Move to BGM requires selected notes on an editable BMS/BMSON chart."},
        std::pair{kind_t::edit_copy, "Clipboard requires the active Compose chart."},
        std::pair{kind_t::edit_delete, "Delete requires the active Compose chart."},
        std::pair{kind_t::selection_select_all, "Selection command requires the active Compose chart."},
        std::pair{kind_t::navigation_next_snap, "Snap navigation requires the active Compose chart."},
        std::pair{kind_t::navigation_go_to_bookmark, "Bookmark chooser requires the active Compose chart."},
        std::pair{kind_t::view_open_layers, "Dock command requires the active Compose chart."},
        std::pair{kind_t::navigation_next_bookmark, "Bookmark commands require the active Compose chart."},
        std::pair{kind_t::timing_insert_bpm, "Timing insertion requires the active Compose chart."},
        std::pair{kind_t::timing_toggle_lock, "Timing Lock requires Compose with Timing focus."},
        std::pair{kind_t::semantic_layer_select_slot, "Layer selection requires the active Compose chart."},
        std::pair{kind_t::semantic_layer_apply, "Choose a semantic layer and select playable notes first."});
    INFO(static_cast<int>(route.first));
    TimingInsertFixture fixture;
    fixture.compose_state.reset();
    const auto revision = fixture.fixture.history.document.revision;
    const auto result = fixture.invoke(route.first);
    check_command(!(result.value));
    require_command(result.diagnostics.size() == 1);
    check_command(result.diagnostics.front().message == route.second);
    check_command(fixture.fixture.history.document.revision == revision);
    check_command(fixture.fixture.history.undo.empty());
    fixture.center.drain_inbox(wormedit::notification_time_t{});
    require_command(fixture.center.current_line());
    check_command(fixture.center.current_line()->message == route.second);
    check_command(fixture.center.current_line()->count == 1);
}

TEST_CASE("Application unknown and outer-frame commands retain unsupported fallback",
          "[sys][application_commands][route-parity]") {
    const auto kind = GENERATE(static_cast<application_command_kind_t>(9999),
                              application_command_kind_t::document_new_project,
                              application_command_kind_t::workspace_options,
                              application_command_kind_t::workspace_command_menu);
    TimingInsertFixture fixture;
    const auto revision = fixture.fixture.history.document.revision;
    const auto result = fixture.invoke(kind);
    check_command(!(result.value));
    require_command(result.diagnostics.size() == 1);
    check_command(result.diagnostics.front().message == "Command is not implemented by the application.");
    fixture.center.drain_inbox(wormedit::notification_time_t{});
    const auto entries = fixture.center.snapshot(4);
    require_command(entries.size() == 1);
    check_command(entries.front().message == result.diagnostics.front().message);
    check_command(entries.front().source == wormedit::notification_source_t::system);
    check_command(entries.front().count == 1);
    check_command(fixture.fixture.history.document.revision == revision);
    check_command(fixture.fixture.history.undo.empty());
}

TEST_CASE("Application history and measure feedback precedes a failed workspace bind",
          "[sys][application_commands][route-parity][notifications]") {
    using namespace wormedit;
    const auto kind = GENERATE(application_command_kind_t::history_undo,
                              application_command_kind_t::history_redo,
                              application_command_kind_t::measures_insert_before,
                              application_command_kind_t::measures_insert_after,
                              application_command_kind_t::measures_split_at_cursor);
    TimingInsertFixture fixture;
    auto& history = fixture.fixture.history;
    require_command(apply_semantic_layer_edit(history,
        insert_edit_t<semantic_layer_edit_value_t>{.chart = chart_id_t{7},
            .value = {.name = "Seed"}}).applied);
    if (kind == application_command_kind_t::history_redo)
        require_command(undo_document_command(history));
    fixture.workspace.song = song_id_t{99};
    const auto result = fixture.invoke(kind);
    check_command(!(result.value));
    require_command(result.diagnostics.size() == 1);
    check_command(result.diagnostics.front().code == diagnostic_code_t::invalid_id);
    fixture.center.drain_inbox(notification_time_t{});
    const auto entries = fixture.center.snapshot(4);
    require_command(entries.size() == 2);
    check_command(entries.front().source == notification_source_t::document);
    check_command(entries.front().severity == notification_severity_t::error);
    check_command(entries.front().message == "workspace cannot be rebound to a different song identity");
    check_command(entries.back().source == notification_source_t::edit);
    check_command(entries.back().severity == notification_severity_t::success);
    check_command(entries.front().count == 1);
    check_command(entries.back().count == 1);
    check_command(entries.front().post_sequence > entries.back().post_sequence);
}

TEST_CASE("Application tab commands require applied switches and preserve repeated-tab behavior",
          "[sys][application_commands][route-parity]") {
    using namespace wormedit;
    const auto mode = GENERATE(0, 1, 2); // same tab, disabled tab, stale binding
    TimingInsertFixture fixture;
    if (mode == 2) --fixture.workspace.document_revision;
    const auto revision = fixture.fixture.history.document.revision;
    const auto result = fixture.invoke(mode == 1 ? application_command_kind_t::workspace_open_storyboard
                                                 : application_command_kind_t::workspace_open_compose);
    check_command(result.value == (mode == 0));
    check_command(result.diagnostics.empty() == (mode == 0));
    check_command(fixture.workspace.active_tab == workspace_tab_t::compose);
    check_command(fixture.fixture.history.document.revision == revision);
    check_command(fixture.fixture.history.undo.empty());
    fixture.center.drain_inbox(notification_time_t{});
    const auto entries = fixture.center.snapshot(4);
    require_command(entries.size() == 1);
    check_command(entries.front().count == 1);
    check_command(entries.front().source == notification_source_t::input);
    check_command(entries.front().message == (mode == 0 ? "Workspace tab changed."
        : mode == 1 ? "storyboard editing is not available yet" : stale_action_message("Workspace action")));
}

TEST_CASE("bookmark dispatcher preserves one typed seek producer warning", "[unit][sys][commands][notification]") {
    using namespace wormedit;
    TimingInsertFixture fixture;
    auto& chart = fixture.fixture.history.document.charts.front();
    chart.bookmarks.push_back({.id = object_id_t{1001}, .label = "Next",
        .anchor = marker_anchor_t::beat, .position = local_position_t{measure_id_t{1}, 900}});
    test_transport_t transport{fixture.application_state, true};
    fixture.application_state.project.transport.preview_playhead_absolute_row = 0.0;
    transport.seek_frame = [&](std::uint64_t) {
        return compose_action_outcome_t::from(
            std::string{"Opaque seek failure."}, wormedit::notification_severity_t::warning,
            wormedit::notification_source_t::audio, compose_feedback_delivery_t::notification);
    };
    check_command(fixture.invoke(application_command_kind_t::navigation_previous_bookmark).value);
    fixture.center.drain_inbox(notification_time_t{0});
    const auto entries = fixture.center.snapshot(notification_capacity);
    require_command(entries.size() == 1);
    check_command(entries[0].severity == notification_severity_t::warning);
    check_command(entries[0].source == notification_source_t::audio);
    check_command(entries[0].count == 1);
}

TEST_CASE("next marker reaches an audio-time bookmark through the timing index",
          "[unit][sys][commands][markers]") {
    using namespace wormedit;
    TimingInsertFixture fixture;
    auto& chart = fixture.fixture.history.document.charts.front();
    chart.bookmarks.push_back({.id = object_id_t{1002}, .label = "Audio",
        .anchor = marker_anchor_t::audio_time, .audio_milliseconds = 2000});
    check_command(fixture.invoke(application_command_kind_t::navigation_next_marker).value);
    // Cursor row 720 sits at 1400 ms (BPM 150 from row 480); 2000 ms is 360 rows later.
    check_command(fixture.compose_state->cursor == local_position_t{measure_id_t{2}, 120});
}

namespace {
struct bookmark_chooser_recorder_t {
    unsigned calls{};
    worm_ui_compose_target_t target{};
    bool accepted{true};
    auto operator==(const bookmark_chooser_recorder_t&) const -> bool = default;
    auto operator()(worm_ui_targeted_action_t action, worm_ui_compose_target_t requested) -> bool {
        if (action != worm_ui_targeted_action_t::bookmark_chooser) return false;
        ++calls;
        target = requested;
        return accepted;
    }
};

} // namespace

TEST_CASE("Go To Bookmark command opens the retained chooser with the active context",
          "[sys][application_commands][bookmark]") {
    TimingInsertFixture fixture;
    const auto revision = fixture.fixture.history.document.revision;
    const auto cursor = fixture.compose_state->cursor;
    bookmark_chooser_recorder_t chooser;
    fixture.application_state.services.run_targeted_ui_action = std::ref(chooser);
    require_command(fixture.invoke(application_command_kind_t::navigation_go_to_bookmark).value);
    check_command(chooser.calls == 1);
    check_command(chooser.target.project == fixture.fixture.history.document.id.value);
    check_command(chooser.target.chart == fixture.compose_state->chart.value);
    check_command(chooser.target.revision == revision);
    check_command(fixture.fixture.history.document.revision == revision);
    check_command(fixture.compose_state->cursor == cursor);
    fixture.workspace.active_tab = wormedit::workspace_tab_t::metadata;
    check_command(!fixture.invoke(application_command_kind_t::navigation_go_to_bookmark).value);
    check_command(chooser.calls == 1);
}

TEST_CASE("Go To Bookmark command rejects a missing or blocked chooser callback",
          "[sys][application_commands][bookmark]") {
    TimingInsertFixture fixture;
    check_command(!fixture.invoke(application_command_kind_t::navigation_go_to_bookmark).value);
    bookmark_chooser_recorder_t chooser{.accepted = false};
    fixture.application_state.services.run_targeted_ui_action = std::ref(chooser);
    check_command(!fixture.invoke(application_command_kind_t::navigation_go_to_bookmark).value);
}

TEST_CASE("Bookmark navigation reset retains the clock and clears project seeks",
          "[sys][application_commands][bookmark][ownership]") {
    application_command_state_t state;
    auto now = std::chrono::steady_clock::time_point{} + std::chrono::seconds{10};
    state.bookmarks.fixed_clock = &now;
    state.bookmarks.record_seek(wormedit::chart_id_t{7}, 192);
    reset_application_project_edit_state(state);
    check_command(!state.bookmarks.recent_seek_row(wormedit::chart_id_t{7}));
    check_command(state.bookmarks.now() == now);
    now += std::chrono::milliseconds{301};
    check_command(state.bookmarks.now() == now);
}

TEST_CASE("Dock commands use the active Compose context without editing history",
          "[sys][application_commands][dock-shortcuts]") {
    TimingInsertFixture fixture;
    const auto revision = fixture.fixture.history.document.revision;
    const auto undo_size = fixture.fixture.history.undo.size();
    unsigned calls{};
    fixture.application_state.services.run_targeted_ui_action = [&](worm_ui_targeted_action_t dock,
        worm_ui_compose_target_t target) {
        ++calls;
        check_command(dock >= worm_ui_targeted_action_t::dock_open_layers);
        check_command(target.project == fixture.fixture.history.document.id.value);
        check_command(target.chart == fixture.compose_state->chart.value);
        check_command(target.revision == revision);
        return true;
    };
    for (const auto kind : {application_command_kind_t::view_open_layers,
                            application_command_kind_t::semantic_layer_create,
                            application_command_kind_t::view_toggle_sounds}) {
        require_command(fixture.invoke(kind).value);
        fixture.workspace.active_tab = wormedit::workspace_tab_t::metadata;
        check_command(!fixture.invoke(kind).value);
        fixture.workspace.active_tab = wormedit::workspace_tab_t::compose;
        fixture.compose_state->active_gesture.emplace();
        check_command(!fixture.invoke(kind).value);
        fixture.compose_state->active_gesture.reset();
        fixture.application_state.project.compose_view.compose_timing_focus = true;
        check_command(!fixture.invoke(kind).value);
        fixture.application_state.project.compose_view.compose_timing_focus = false;
    }
    check_command(calls == 3);
    check_command(fixture.fixture.history.document.revision == revision);
    check_command(fixture.fixture.history.undo.size() == undo_size);
}

TEST_CASE("Dock commands reject absent and unavailable callbacks",
          "[sys][application_commands][dock-shortcuts]") {
    TimingInsertFixture fixture;
    for (const auto kind : {application_command_kind_t::view_open_layers,
                            application_command_kind_t::semantic_layer_create,
                            application_command_kind_t::view_toggle_sounds}) {
        fixture.application_state.services.run_targeted_ui_action = {};
        check_command(!fixture.invoke(kind).value);
        fixture.application_state.services.run_targeted_ui_action = [](auto, auto) { return false; };
        check_command(!fixture.invoke(kind).value);
    }
}

TEST_CASE("Go to sound command opens the retained chooser with the active context",
          "[sys][application_commands][sound-picker]") {
    TimingInsertFixture fixture;
    const auto revision = fixture.fixture.history.document.revision;
    const auto cursor = fixture.compose_state->cursor;
    unsigned calls{};
    fixture.application_state.services.run_targeted_ui_action = [&](auto action, auto target) {
        ++calls;
        check_command(action == worm_ui_targeted_action_t::sound_picker);
        check_command(target.project == fixture.fixture.history.document.id.value);
        check_command(target.chart == fixture.compose_state->chart.value);
        check_command(target.revision == revision);
        return true;
    };
    require_command(fixture.invoke(application_command_kind_t::navigation_go_to_sound).value);
    check_command(calls == 1);
    check_command(fixture.fixture.history.document.revision == revision);
    check_command(fixture.compose_state->cursor == cursor);
    fixture.workspace.active_tab = wormedit::workspace_tab_t::metadata;
    check_command(!fixture.invoke(application_command_kind_t::navigation_go_to_sound).value);
    check_command(calls == 1);
}

TEST_CASE("Go to sound command rejects a missing or blocked chooser callback",
          "[sys][application_commands][sound-picker]") {
    TimingInsertFixture fixture;
    check_command(!fixture.invoke(application_command_kind_t::navigation_go_to_sound).value);
    fixture.application_state.services.run_targeted_ui_action = [](auto, auto) { return false; };
    check_command(!fixture.invoke(application_command_kind_t::navigation_go_to_sound).value);
    fixture.application_state.services.run_targeted_ui_action = [](auto, auto) { return true; };
    fixture.compose_state->active_gesture.emplace();
    check_command(!fixture.invoke(application_command_kind_t::navigation_go_to_sound).value);
}

TEST_CASE("Unavailable command feedback uses display names and a generic missing-command message",
          "[sys][application_commands][command-feedback]") {
    const auto registry = wormedit::command_registry_t::from({});
    application_command_state_t state;
    CHECK(unavailable_application_command_message(registry, wormedit::command_id_t{"history.undo"}, state) ==
          "Command is currently unavailable: Undo");
    CHECK(unavailable_application_command_message(registry, std::nullopt, state) ==
          "Command is currently unavailable.");
    CHECK(unavailable_application_command_message(registry, wormedit::command_id_t{"missing.command"}, state) ==
          "Command is currently unavailable.");
}

namespace {
auto check_timing_focus_command_policy(
    const wormedit::command_registry_t& registry,
    const wormedit::command_registry_t& timing_registry,
    const wormedit::command_t& command,
    application_command_state_t& state) -> bool {
    using namespace wormedit;
    const auto parsed = parse_application_command(command.definition.id.value);
    REQUIRE(parsed);
    const bool disabled = application_command_disabled_by_timing_focus(parsed->kind);
    const auto* timing_command = find_command(timing_registry, command.definition.id);
    REQUIRE(timing_command);
    INFO(command.definition.id.value);
    CHECK(timing_command->definition.enabled == (command.definition.enabled && !disabled));
    CHECK(unavailable_application_command_message(registry, command.definition.id, state) ==
          (disabled ? "Timing focus is on: press F4 to edit notes."
                    : "Command is currently unavailable: " + command.definition.display_name));
    return disabled;
}

auto check_timing_focus_registry_policy(
    const wormedit::command_registry_t& registry,
    const wormedit::command_registry_t& timing_registry,
    application_command_state_t& state) -> std::size_t {
    std::size_t disabled_count{};
    for (const auto& command : registry.commands)
        disabled_count += check_timing_focus_command_policy(
            registry, timing_registry, command, state);
    return disabled_count;
}

void check_compose_registry_policy(const wormedit::command_registry_t& registry,
                                   const wormedit::command_registry_t& compose_registry) {
    using namespace wormedit;
    for (const auto& command : registry.commands) {
        const auto* compose_command = find_command(compose_registry, command.definition.id);
        REQUIRE(compose_command);
        CHECK(compose_command->definition.enabled ==
              (command.definition.enabled && command.definition.id.value != "edit.tool_select"));
    }
}

void check_compose_refusal_messages(const wormedit::command_registry_t& registry,
                                    application_command_state_t& state) {
    for (const auto& command : registry.commands)
        CHECK(unavailable_application_command_message(registry, command.definition.id, state) ==
              "Command is currently unavailable: " + command.definition.display_name);
}

} // namespace

TEST_CASE("Timing focus policy controls production registry enablement and refusal feedback",
          "[sys][application_commands][command-feedback]") {
    using namespace wormedit;
    const auto registry = command_registry_t::from({});
    auto timing_registry = registry;
    apply_timing_focus_command_policy(timing_registry, false);
    auto compose_registry = registry;
    (void)update_command_state(compose_registry, command_id_t{"edit.tool_select"}, false, std::nullopt);
    apply_timing_focus_command_policy(compose_registry, true);
    application_command_state_t state;
    state.project.compose_view.compose_timing_focus = true;
    CHECK(check_timing_focus_registry_policy(registry, timing_registry, state) == 8 + selection_transforms().size());
    check_compose_registry_policy(registry, compose_registry);

    state.project.compose_view.compose_timing_focus = false;
    check_compose_refusal_messages(registry, state);
}

TEST_CASE("Timing focus refusals explain the same F4 remedy at the direct command boundary",
          "[sys][application_commands][command-feedback]") {
    const auto registry = wormedit::command_registry_t::from({});
    TimingInsertFixture fixture;
    fixture.application_state.project.compose_view.compose_timing_focus = true;
    for (const auto& command : registry.commands) {
        const auto parsed = parse_application_command(command.definition.id.value);
        REQUIRE(parsed);
        if (!application_command_disabled_by_timing_focus(parsed->kind)) continue;
        CHECK_FALSE(fixture.invoke(parsed->kind).value);
        CHECK(fixture.latest_message() == "Timing focus is on: press F4 to edit notes.");
    }
}

TEST_CASE("Loop selection command passes committed source rows without editing the chart", "[sys][application_commands][loop-selection]") {
    TimingInsertFixture fixture;
    unsigned calls{};
    test_transport_t transport{fixture.application_state};
    transport.change_loop = [&](wormedit::chart_id_t chart,
        std::uint64_t revision, std::uint64_t begin, std::uint64_t end, bool enabled) {
        ++calls;
        check_command(chart == wormedit::chart_id_t{7});
        check_command(revision == 9);
        check_command(begin == 121 && end == 480 && enabled);
        return true;
    };
    require_command(fixture.invoke(application_command_kind_t::transport_loop_selection).value);
    check_command(calls == 1);
    check_command(fixture.fixture.history.undo.empty());
    check_command(fixture.fixture.history.document.revision == 9);
}

TEST_CASE("Loop selection command rejects missing invalid and unavailable areas", "[sys][application_commands][loop-selection]") {
    TimingInsertFixture fixture;
    unsigned calls{};
    test_transport_t transport{fixture.application_state};
    transport.change_loop = [&](auto, auto, auto, auto, bool) {
        ++calls;
        return false;
    };
    check_command(!fixture.invoke(application_command_kind_t::transport_loop_selection).value);
    check_command(calls == 1);
    fixture.compose_state->retained_selection_range.reset();
    check_command(!fixture.invoke(application_command_kind_t::transport_loop_selection).value);
    check_command(calls == 1);
    fixture.compose_state->retained_selection_range = wormedit::position_span_t{
        {wormedit::measure_id_t{1}, 480}, {wormedit::measure_id_t{1}, 121}};
    check_command(!fixture.invoke(application_command_kind_t::transport_loop_selection).value);
    check_command(calls == 1);
    fixture.workspace.active_tab = wormedit::workspace_tab_t::metadata;
    check_command(!fixture.invoke(application_command_kind_t::transport_loop_selection).value);
    fixture.application_state.bind_transport(nullptr);
    check_command(!fixture.invoke(application_command_kind_t::transport_loop_selection).value);
}

TEST_CASE("Project export command opens from every project tab without Compose dock routing",
          "[sys][application_commands][project-access]") {
    TimingInsertFixture fixture;
    unsigned calls{};
    fixture.application_state.services.run_targeted_ui_action = [&](auto action, auto target) {
        ++calls;
        check_command(action == worm_ui_targeted_action_t::project_export);
        check_command(target.project == fixture.fixture.history.document.id.value);
        check_command(target.chart == fixture.workspace.selected_chart->value);
        check_command(target.revision == fixture.fixture.history.document.revision);
        return true;
    };
    for (const auto tab : {wormedit::workspace_tab_t::setup, wormedit::workspace_tab_t::metadata,
                           wormedit::workspace_tab_t::compose, wormedit::workspace_tab_t::audio_slices,
                           wormedit::workspace_tab_t::compare_validate}) {
        fixture.workspace.active_tab = tab;
        require_command(fixture.invoke(application_command_kind_t::document_export_output_group).value);
    }
    check_command(calls == 5);
    fixture.compose_state->active_gesture.emplace();
    check_command(!fixture.invoke(application_command_kind_t::document_export_output_group).value);
    fixture.compose_state->active_gesture.reset();
    fixture.application_state.services.run_targeted_ui_action = {};
    check_command(!fixture.invoke(application_command_kind_t::document_export_output_group).value);
}

TEST_CASE("Registered bookmark Add snaps the playing cursor and deduplicates", "[sys][gesture-verbs]") {
    TimingInsertFixture f;
    test_transport_t transport{f.application_state, true};
    f.application_state.project.transport.preview_playhead_absolute_row = 241.0;
    require_command(invoke_selection_command(f, "markers.add_bookmark").value.is_invoked());
    const auto& bookmarks = f.fixture.history.document.charts.front().bookmarks;
    require_command(bookmarks.size() == 1);
    // New bookmarks keep their audio time, so read the row back through the beat anchor.
    check_command(bookmarks.front().anchor == wormedit::marker_anchor_t::audio_time);
    const auto* indices = f.fixture.history.indices(f.fixture.history.document.charts.front().id);
    require_command(indices && indices->measures && indices->timing.value);
    const auto beat = wormedit::bookmark_edit_value_t::from(bookmarks.front())
                          .with_anchor(wormedit::marker_anchor_t::beat, *indices->measures,
                                       *indices->timing.value);
    require_command(beat && beat->position);
    check_command(beat->position->row == 240);
    check_command(bookmarks.front().label.empty());
    const auto revision = f.fixture.history.document.revision;
    (void)invoke_selection_command(f, "markers.add_bookmark");
    check_command(f.fixture.history.document.revision == revision);
    check_command(f.fixture.history.undo.size() == 1);
}

TEST_CASE("Registered loop toggle disables without a retained area and shares rejection guards", "[sys][gesture-verbs]") {
    TimingInsertFixture f;
    f.compose_state->retained_selection_range.reset();
    test_transport_t transport{f.application_state};
    transport.loop_enabled = true;
    unsigned calls{};
    transport.change_loop = [&](auto chart, auto revision, auto begin, auto end, bool enabled) {
        ++calls;
        check_command(chart == f.compose_state->chart && revision == f.fixture.history.document.revision);
        check_command(!enabled && begin == 0 && end == 0);
        return true;
    };
    require_command(invoke_selection_command(f, "transport.toggle_loop_selection").value.is_invoked());
    check_command(calls == 1);
    check_command(!invoke_selection_command(f, "transport.loop_selection").value.is_invoked());
    check_command(calls == 1);
}
