// Output export jobs from every workspace tab.

#include "../support/temporary_directory.h"
#include "../support/timing_links_fixture.h"
#include "../support/workspace_result_assertions.h"
#include "compose_action_notification_fixture.h"
#include "sys/app/application_defaults.h"
#include "sys/compose/input/compose_input.h"
#include "sys/resources/resource_job_state.h"

#include <wormedit/audio/slice_render.h>
#include <wormedit/core/chart_editor.h>
#include <wormedit/core/command.h>
#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/core/notifications.h>
#include <wormedit/core/workspace.h>
#include <wormedit/formats/bmson.h>
#include <wormedit/formats/native_project.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

using namespace wormedit;
using namespace wormedit::sys;
using namespace wormedit::compose_action_notification_test;

namespace {
auto wait_for_slice_export(action_notification_fixture_t& fixture) -> std::optional<std::string> {
    for (int attempt = 0; attempt < 1000; ++attempt) {
        if (auto result = fixture.export_runtime.poll(fixture.history)) return result;
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    return std::nullopt;
}

auto replacement_confirmation_worker(const output_group_export_request_t& request, std::stop_token)
    -> output_group_export_task_result_t {
    if (request.plan.existing_files == existing_files_policy_t::ask)
        return {.confirmation_required = true, .message = "Replace existing files?"};
    return {.published = true, .message = "Replacement published."};
}

} // namespace

TEST_CASE("Export replacement choices reach the pending job from every workspace tab",
          "[unit][sys][conversion][publication]") {
    const auto tab = GENERATE(workspace_tab_t::setup, workspace_tab_t::metadata,
        workspace_tab_t::compose, workspace_tab_t::audio_slices, workspace_tab_t::compare_validate);
    const auto choice = GENERATE(WORM_UI_COMPOSE_ACTION_CONFIRM_OUTPUT_EXPORT,
                                 WORM_UI_COMPOSE_ACTION_CANCEL_OUTPUT_EXPORT);
    action_notification_fixture_t fixture;
    fixture.workspace.active_tab = tab;
    std::optional<editor_interaction_state_t> retained;
    if (tab == workspace_tab_t::compose) retained = fixture.state;
    auto plan = output_group_export_plan_t::from(fixture.history.document,
        {.charts = {fixture.state.chart}, .existing_files = existing_files_policy_t::ask});
    require_action(static_cast<bool>(fixture.export_runtime.start(
        fixture.history.document, std::move(plan), {}, replacement_confirmation_worker)));
    require_action(wait_for_slice_export(fixture).has_value());
    require_action(fixture.export_runtime.confirmation_view().required);

    require_action(fixture.dispatch_workspace(fixture.action(choice), retained));
    require_action(!fixture.export_runtime.confirmation_view().required);
    check_action(fixture.export_runtime.is_busy() ==
        (choice == WORM_UI_COMPOSE_ACTION_CONFIRM_OUTPUT_EXPORT));
    if (choice == WORM_UI_COMPOSE_ACTION_CONFIRM_OUTPUT_EXPORT)
        check_action(wait_for_slice_export(fixture) == "Replacement published.");
    check_action(fixture.history.undo.empty());
    check_action(fixture.history.document.output_groups.empty());
}

TEST_CASE("Export all publishes every target from the Project tab without Compose state",
          "[unit][sys][conversion][publication]") {
    action_notification_fixture_t fixture;
    auto directory = test::temporary_directory_t::from();
    require_action(directory.has_value());
    fixture.asset_base = directory->path();
    fixture.workspace.active_tab = workspace_tab_t::setup;
    auto& document = fixture.history.document;
    document.output_groups = {
        {.name = "First", .family = format_family_t::native_project,
         .charts = {fixture.state.chart}, .destination_kind = output_destination_kind_t::file,
         .relative_output_path = "exports/first.wormedit"},
        {.name = "Second", .family = format_family_t::native_project,
         .charts = {fixture.state.chart}, .destination_kind = output_destination_kind_t::file,
         .relative_output_path = "exports/second.wormedit"}};
    const auto before = write_native_project(document).value;
    std::optional<editor_interaction_state_t> retained;

    require_action(fixture.dispatch_workspace(
        fixture.action(WORM_UI_COMPOSE_ACTION_EXPORT_ALL_OUTPUT_GROUPS), retained));
    require_action(fixture.export_runtime.is_busy());
    const auto completed = wait_for_slice_export(fixture);
    require_action(completed.has_value());
    INFO(*completed);
    check_action(*completed == "2 output targets published.");
    for (const auto& group : document.output_groups)
        check_action(std::filesystem::file_size(fixture.asset_base / group.relative_output_path) > 0);
    check_action(!retained);
    check_action(fixture.history.undo.empty());
    check_action(write_native_project(document).value == before);
}

TEST_CASE("BMSON output export rejects missing stem before writing music or destination",
          "[unit][sys][conversion][publication]") {
    action_notification_fixture_t fixture;
    const auto directory = std::filesystem::temp_directory_path() /
        ("wormedit-app-slice-export-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()));
    struct cleanup_t {
        std::filesystem::path path;
        ~cleanup_t() { std::error_code error; std::filesystem::remove_all(path, error); }
    } cleanup{directory};
    std::filesystem::create_directories(directory);
    std::ofstream(directory / "music.wav", std::ios::binary) << "retained source bytes";
    fixture.asset_base = directory;
    auto& document = fixture.history.document;
    document.audio_assets = {{.id = asset_id_t{20}, .source_path = "missing-stem.wav"},
                             {.id = asset_id_t{21}, .source_path = "music.wav"}};
    document.resources = {{.id = resource_id_t{22}, .asset = asset_id_t{21},
                           .roles = {resource_role_t::music}}};
    auto& chart = document.charts.front();
    chart.source_family = format_family_t::bmson;
    chart.sound_channels = {{.id = object_id_t{23}, .source_clip = {.source = asset_id_t{20}},
        .events = {{.id = object_id_t{24}, .position = {measure_id_t{1}, 0}}}}};
    chart.measures.front().bgm_events = {{.id = object_id_t{25},
        .position = {measure_id_t{1}, 0}, .sound_channel_event = object_id_t{24}}};
    document.output_groups = {{.family = format_family_t::osu_mania,
        .charts = {chart_id_t{1}}, .relative_output_path = "exports"}};
    const auto revision = document.revision;
    const auto status = fixture.dispatch(fixture.action(WORM_UI_COMPOSE_ACTION_EXPORT_OUTPUT_GROUP));
    require_action(status == "Export target preparation started in the background.");
    const auto completed = wait_for_slice_export(fixture);
    require_action(completed.has_value());
    check_action(completed->find("Cannot decode") != std::string::npos);
    check_action_false(std::filesystem::exists(directory / "exports"));
    check_action(std::filesystem::file_size(directory / "music.wav") == 21);
    check_action(document.revision == revision);
    check_action(fixture.history.undo.empty());
}

TEST_CASE("BMSON editor export publishes sliced audio and reports conversion losses",
          "[unit][sys][conversion][publication]") {
    // Slow: all 24 chart-selection/tab/format/path combinations publish and verify three real WAV slices.
    const bool other_selected_chart = GENERATE(false, true);
    const auto tab = GENERATE(workspace_tab_t::compose, workspace_tab_t::setup, workspace_tab_t::metadata);
    const auto target = GENERATE(format_family_t::osu_mania, format_family_t::bms);
    const auto named_output = GENERATE(false, true);
    action_notification_fixture_t fixture;
    const auto directory = std::filesystem::temp_directory_path() /
        ("wormedit-app-slice-success-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()));
    struct cleanup_t {
        std::filesystem::path path;
        ~cleanup_t() { std::error_code error; std::filesystem::remove_all(path, error); }
    } cleanup{directory};
    std::filesystem::create_directories(directory);
    const std::string text = R"({"version":"1.0.0","info":{"title":"Editor slices","artist":"test","mode_hint":"beat-7k","resolution":240,"init_bpm":120},"lines":[{"y":0},{"y":960}],"sound_channels":[{"name":"stem.wav","notes":[{"x":1,"y":0,"c":false},{"x":1,"y":240,"c":true},{"x":0,"y":480,"l":120,"c":false}]}]})";
    const auto parsed = parse_bmson_bytes(std::as_bytes(std::span{text.data(), text.size()}));
    require_action(parsed.value.has_value());
    require_action_false(!parsed.ok());
    fixture.history = document_history_t::from(*parsed.value);
    if (other_selected_chart) {
        const auto added = apply_new_chart_command(fixture.history);
        INFO((added.command.diagnostics.empty() ? "" : added.command.diagnostics.front().message));
        require_action(static_cast<bool>(added));
        fixture.history.undo.clear();
    }
    auto& exported_chart = fixture.history.document.charts.front();
    exported_chart.semantic_layers = {{.id = layer_id_t{900}, .name = "Export layer"}};
    for (auto& measure : exported_chart.measures)
        for (auto& note : measure.notes) note.semantic_layers = {layer_id_t{900}};
    fixture.history.document.output_groups = {{.family = target,
        .charts = {fixture.history.document.charts.front().id},
        .relative_output_path = named_output
            ? (target == format_family_t::osu_mania ? "exports/chart.osu" : "exports/chart.bme")
            : "exports"}};
    const auto workspace = workspace_controller_t::from(fixture.history);
    require_action(static_cast<bool>((workspace.value && workspace.diagnostics.empty())));
    fixture.workspace = *workspace.value;
    fixture.workspace.active_tab = tab;
    fixture.workspace.selected_chart = other_selected_chart ? fixture.history.document.charts.back().id
        : fixture.history.document.charts.front().id;
    fixture.state.chart = *fixture.workspace.selected_chart;
    fixture.state.cursor = {fixture.history.document.charts.front().measures.front().id, 0};
    fixture.state.active_lane = fixture.history.document.charts.front().lane_layouts.front().layout.lanes.front().id;
    fixture.asset_base = directory;
    const std::vector<float> pcm(88'200, 0.125F);
    const auto wav = audio::encode_wav_pcm16(pcm, 44'100);
    std::ofstream(directory / "stem.wav", std::ios::binary).write(wav.data(), wav.size());
    const auto revision = fixture.history.document.revision;
    std::optional<editor_interaction_state_t> retained;
    require_action(fixture.dispatch_workspace(fixture.action(WORM_UI_COMPOSE_ACTION_EXPORT_OUTPUT_GROUP), retained));
    const auto completed = wait_for_slice_export(fixture);
    require_action(completed.has_value());
    check_action(completed->starts_with("Output target published"));
    check_action(completed->find("conversion loss") != std::string::npos);
    check_action(completed->size() <= notification_message_max_bytes);
    const auto notifications = fixture.entries();
    check_action(std::ranges::any_of(notifications, [&](const auto& entry) {
        return entry.severity == notification_severity_t::warning && entry.message == *completed &&
               entry.detail.find("layer") != std::string::npos &&
               entry.detail.find("hold tail") != std::string::npos &&
               entry.detail.find("Chart ") != std::string::npos;
    }));
    const auto output_directory =
        directory / fixture.history.document.output_groups.front().relative_output_path;
    std::size_t charts{}, sounds{};
    for (const auto& file : std::filesystem::directory_iterator(output_directory)) {
        charts += file.path().extension() == (target == format_family_t::osu_mania ? ".osu" : ".bme");
        sounds += file.path().extension() == ".wav";
    }
    check_action(charts == 1);
    check_action(sounds == 3);
    check_action(fixture.history.document.revision == revision);
    check_action(fixture.history.undo.empty());
    check_action(std::filesystem::file_size(directory / "stem.wav") == wav.size());
}

TEST_CASE("BMSON editor BMS export materializes silent gameplay in typed folders",
          "[unit][sys][conversion][publication]") {
    const auto dotted_destination = GENERATE(false, true);
    action_notification_fixture_t fixture;
    const auto directory = std::filesystem::temp_directory_path() /
        ("wormedit-app-silent-bms-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()));
    struct cleanup_t {
        std::filesystem::path path;
        ~cleanup_t() { std::error_code error; std::filesystem::remove_all(path, error); }
    } cleanup{directory};
    std::filesystem::create_directories(directory);
    const std::string text = R"({"version":"1.0.0","info":{"title":"Silent gameplay","artist":"test","mode_hint":"beat-7k","resolution":240,"init_bpm":120},"lines":[{"y":0},{"y":960}],"sound_channels":[]})";
    const auto parsed = parse_bmson_bytes(std::as_bytes(std::span{text.data(), text.size()}));
    require_action(parsed.value.has_value());
    require_action_false(!parsed.ok());
    fixture.history = document_history_t::from(*parsed.value);
    auto& chart = fixture.history.document.charts.front();
    const auto& lanes = chart.lane_layouts.front().layout.lanes;
    const auto lane = std::ranges::find(lanes, lane_role_t::playable, &lane_definition_t::role);
    require_action(lane != lanes.end());
    chart.measures.front().notes = {{.id = object_id_t{1000},
        .position = {chart.measures.front().id, 0}, .lane = lane->id}};
    fixture.history.document.output_groups = {{.family = format_family_t::bms,
        .charts = {chart.id},
        .relative_output_path = dotted_destination ? "exports/chart.pms" : "exports"}};
    const auto workspace = workspace_controller_t::from(fixture.history);
    require_action(static_cast<bool>((workspace.value && workspace.diagnostics.empty())));
    fixture.workspace = *workspace.value;
    fixture.workspace.active_tab = workspace_tab_t::compose;
    fixture.workspace.selected_chart = chart.id;
    fixture.state.chart = chart.id;
    fixture.state.cursor = {chart.measures.front().id, 0};
    fixture.state.active_lane = lane->id;
    fixture.asset_base = directory;
    const auto revision = fixture.history.document.revision;
    require_action(fixture.dispatch(fixture.action(WORM_UI_COMPOSE_ACTION_EXPORT_OUTPUT_GROUP)) ==
                   "Export target preparation started in the background.");
    const auto completed = wait_for_slice_export(fixture);
    require_action(completed.has_value());
    check_action(completed->starts_with("Output target published"));
    const auto output_directory =
        directory / fixture.history.document.output_groups.front().relative_output_path;
    check_action(std::filesystem::exists(output_directory / "conversion-silence.wav"));
    std::size_t charts{}, sounds{};
    for (const auto& file : std::filesystem::directory_iterator(output_directory)) {
        charts += file.path().extension() == ".bme";
        sounds += file.path().extension() == ".wav";
    }
    check_action(charts == 1);
    check_action(sounds == 1);
    check_action(fixture.history.document.revision == revision);
    check_action(fixture.history.undo.empty());
    check_action(!chart.measures.front().notes.front().sound);
}

namespace {
auto configure_linked_project_export(action_notification_fixture_t& fixture) -> chart_id_t {
    auto linked = test::timing_links_fixture_t::from();
    const auto source = linked.source_id;
    const auto target = linked.target_id;
    fixture.history = std::move(linked.history);
    const auto binding = workspace_controller_t::from(fixture.history);
    test::require_workspace_result(binding);
    fixture.workspace = *binding.value;
    fixture.workspace.selected_chart = target;
    fixture.state.chart = target;
    return source;
}

} // namespace

TEST_CASE("Project export rejects stale stamps and reports missing paths without Compose state",
          "[unit][sys][project-access][timing-links]") {
    const auto kind = GENERATE(WORM_UI_COMPOSE_ACTION_EXPORT_OUTPUT_GROUP,
                               WORM_UI_COMPOSE_ACTION_EXPORT_ALL_OUTPUT_GROUPS);
    const bool stale = GENERATE(false, true);
    action_notification_fixture_t fixture;
    const auto source = configure_linked_project_export(fixture);
    fixture.workspace.active_tab = workspace_tab_t::setup;
    std::optional<editor_interaction_state_t> state;
    auto action = fixture.action(kind);
    if (stale) {
        const auto& event = fixture.history.document.find_chart(source)->bpms.front();
        require_action(apply_bpm_edit(fixture.history, update_edit_t<bpm_edit_value_t>{.chart = source, .id = event.id,
            .value = bpm_edit_value_t::from(event.position, timing_bpm_value_t{.beats_per_minute = {150, 1}})}).applied);
    }
    const auto before = write_native_project(fixture.history.document).value;
    const auto undo_entries = fixture.history.undo.size();
    require_action(fixture.dispatch_workspace(action, state));
    const auto entries = fixture.entries();
    const std::string_view expected = stale ? "project, chart or document revision changed" : "Save the project before exporting";
    INFO("Expected export rejection: " << expected);
    check_action(std::ranges::any_of(entries, [&](const auto& entry) {
        return entry.message.find(expected) != std::string::npos;
    }));
    check_action(!state);
    check_action(fixture.history.undo.size() == undo_entries);
    check_action(write_native_project(fixture.history.document).value == before);
    check_action(!fixture.export_runtime.is_busy());
}

TEST_CASE("New project exports group charts with an excluded difficulty active",
          "[unit][sys][output-groups][workflow-blockers]") {
    const bool empty = GENERATE(false, true);
    action_notification_fixture_t fixture;
    auto document = make_initial_document(song_id_t{1}, "osu-mania-7k");
    require_action(document.has_value());
    fixture.history = document_history_t::from(std::move(*document));
    const auto added = apply_add_chart_command(fixture.history, fixture.history.document.charts.front().id);
    require_action(added.payload.chart.has_value());
    fixture.workspace = *workspace_controller_t::from(fixture.history).value;
    fixture.workspace.active_tab = workspace_tab_t::compose;
    fixture.workspace.selected_chart = *added.payload.chart;
    fixture.state.chart = *added.payload.chart;
    const auto root = std::filesystem::temp_directory_path() / "wormedit-excluded-export";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
    fixture.asset_base = root;
    if (empty) fixture.history.document.output_groups.front().charts.clear();
    const auto status = fixture.dispatch(fixture.action(WORM_UI_COMPOSE_ACTION_EXPORT_OUTPUT_GROUP));
    INFO(status);
    if (empty) {
        check_action(!fixture.export_runtime.is_busy());
        check_action(status == "The selected output group has no matching charts.");
        check_action(!std::filesystem::exists(root / "osu"));
    } else {
        require_action(fixture.export_runtime.is_busy());
        const auto completed = wait_for_slice_export(fixture);
        require_action(completed.has_value());
        INFO(*completed);
        check_action(completed->starts_with("Output target published"));
        const auto output = root / "exports/osu";
        check_action(std::filesystem::is_directory(output));
        std::size_t charts{};
        for (const auto& entry : std::filesystem::directory_iterator(output))
            if (entry.path().extension() == ".osu") ++charts;
        check_action(charts == 1);
    }
    std::filesystem::remove_all(root);
}
