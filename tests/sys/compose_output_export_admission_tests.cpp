#include "frame_timing_fixtures.h"
#include "sys/app/project_file_job.h"
#include "sys/audio/rendered_audio_export.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <chrono>
#include <filesystem>
#include <thread>

namespace {
struct export_admission_fixture_t {
    compose_test_fixture_t compose_fixture;
    result_t<test::temporary_directory_t, std::string> directory = test::temporary_directory_t::from();
    notification_center_t center;
    notification_sink_t sink{center};
    task_scheduler_t scheduler{1, 1};
    runtime::resource_copy_t resource_copy{scheduler, sink};
    runtime::rendered_audio_export_t rendered_audio{scheduler, sink};
    runtime::output_group_export_t exporter{sink};
    metadata_drop_state_t drop;
    runtime::metadata_asset_t metadata{sink};

    auto history() -> document_history_t& { return compose_fixture.history; }

    void start_rendered_audio() {
        const auto& document = history().document;
        const wormedit::ui::chart_audio_export_action_t chart_audio{
            .project = document.id.value, .chart = document.charts.front().id.value,
            .revision = document.revision};
        REQUIRE(rendered_audio.start(document, chart_audio, {}));
    }

    void collect_rendered_audio() {
        rendered_audio.cancel();
        scheduler.shutdown();
        REQUIRE(rendered_audio.poll(history(), *compose_fixture.binding.value));
    }

    auto dispatch(wormedit::ui::compose_request_t compose) -> bool {
        REQUIRE(directory);
        const compose_action_inputs_t environment{
            .document = {.history = history(), .workspace = *compose_fixture.binding.value,
                .notifications = sink, .auditions = &compose_fixture.application.project.auditions},
            .editor = {compose_fixture.application, compose_fixture.interaction},
            .resources = compose_resource_inputs_t{.asset_base = directory->path(),
                .jobs = {scheduler, resource_copy, exporter}, .metadata = {drop, metadata}}};
        const auto& document = history().document;
        wormedit::ui::request_stamp_t stamp{};
        stamp.project_id.value = document.id.value;
        stamp.chart_id.value = document.charts.front().id.value;
        stamp.document_revision = document.revision;
        const wormedit::ui::sound_import_request_t sound_import{};
        const wormedit::ui::sound_properties_request_t sound_properties{};
        const wormedit::ui::compose_window_t action{compose, stamp, sound_import, sound_properties};

        using record_t = project_file_job_t<export_admission_fixture_t>;
        const auto active = record_t::from<&export_admission_fixture_t::rendered_audio,
            &export_admission_fixture_t::exporter>(*this, record_t::slot_t::exporting);
        return dispatch_compose_workspace_action(action, environment, 800, active.progress.active);
    }
};

auto request_output_replacement(const output_group_export_request_t& request, std::stop_token)
    -> output_group_export_task_result_t {
    if (request.plan.existing_files == existing_files_policy_t::ask)
        return {.confirmation_required = true, .message = "Replace existing files?"};
    return {.published = true, .message = "Replacement published."};
}

auto wait_for_output_replacement(export_admission_fixture_t& fixture) -> std::optional<std::string> {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{1};
    while (std::chrono::steady_clock::now() < deadline) {
        if (auto message = fixture.exporter.poll(fixture.history())) return message;
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    return {};
}
}

TEST_CASE("Output export waits while rendered audio is running",
          "[unit][sys][conversion][publication]") {
    export_admission_fixture_t fixture;
    auto& document = fixture.history().document;
    const auto chart = document.charts.front().id;
    document.output_groups = {
        {.name = "First", .family = format_family_t::native_project, .charts = {chart},
         .destination_kind = output_destination_kind_t::file,
         .relative_output_path = "exports/first.wormedit"}};
    const auto kind = GENERATE(WORM_UI_COMPOSE_ACTION_EXPORT_OUTPUT_GROUP,
                               WORM_UI_COMPOSE_ACTION_EXPORT_ALL_OUTPUT_GROUPS);
    fixture.start_rendered_audio();
    expect_compose_test(fixture.dispatch({.kind = kind}));
    CHECK_FALSE(fixture.exporter.is_busy());
    CHECK_FALSE(std::filesystem::exists(fixture.directory->path() / "exports/first.wormedit"));

    fixture.collect_rendered_audio();
    expect_compose_test(fixture.dispatch({.kind = kind}));
    CHECK(fixture.exporter.is_busy());
}

TEST_CASE("Confirming output replacement waits while rendered audio is running",
          "[unit][sys][conversion][publication]") {
    export_admission_fixture_t fixture;
    auto& document = fixture.history().document;
    auto plan = output_group_export_plan_t::from(document, {
        .charts = {document.charts.front().id}, .existing_files = existing_files_policy_t::ask});
    expect_compose_test(fixture.exporter.start(document, std::move(plan), {}, request_output_replacement).has_value());
    expect_compose_test(wait_for_output_replacement(fixture).has_value());
    expect_compose_test(fixture.exporter.confirmation_view().required);

    fixture.start_rendered_audio();
    const wormedit::ui::compose_request_t confirm{.kind = WORM_UI_COMPOSE_ACTION_CONFIRM_OUTPUT_EXPORT};
    expect_compose_test(fixture.dispatch(confirm));
    CHECK_FALSE(fixture.exporter.is_busy());
    CHECK(fixture.exporter.confirmation_view().required);

    fixture.collect_rendered_audio();
    expect_compose_test(fixture.dispatch(confirm));
    CHECK_FALSE(fixture.exporter.confirmation_view().required);
    CHECK(wait_for_output_replacement(fixture) == "Replacement published.");
}
