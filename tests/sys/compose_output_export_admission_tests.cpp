#include "frame_timing_fixtures.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <filesystem>

TEST_CASE("Output export waits while a file job outside Compose is running",
          "[unit][sys][conversion][publication]") {
    compose_test_fixture_t fixture;
    auto directory = test::temporary_directory_t::from();
    REQUIRE(directory.has_value());
    auto& document = fixture.history.document;
    const auto chart = document.charts.front().id;
    document.output_groups = {
        {.name = "First", .family = format_family_t::native_project, .charts = {chart},
         .destination_kind = output_destination_kind_t::file,
         .relative_output_path = "exports/first.wormedit"}};
    notification_center_t center;
    notification_sink_t sink{center};
    task_scheduler_t scheduler{1, 1};
    runtime::resource_copy_t resource_copy{scheduler, sink};
    runtime::output_group_export_t export_runtime{sink};
    metadata_drop_state_t drop;
    runtime::metadata_asset_t metadata{sink};
    const compose_action_inputs_t environment{
        .document = {.history = fixture.history, .workspace = *fixture.binding.value,
                     .notifications = sink, .auditions = &fixture.application.project.auditions},
        .editor = {fixture.application, fixture.interaction},
        .resources = compose_resource_inputs_t{.asset_base = directory->path(),
                                               .jobs = {scheduler, resource_copy, export_runtime},
                                               .metadata = {drop, metadata}}};
    wormedit::ui::workspace_action_t action{};
    action.compose.kind = GENERATE(WORM_UI_COMPOSE_ACTION_EXPORT_OUTPUT_GROUP,
                                   WORM_UI_COMPOSE_ACTION_EXPORT_ALL_OUTPUT_GROUPS);
    action.stamp.project_id.value = document.id.value;
    action.stamp.chart_id.value = chart.value;
    action.stamp.document_revision = document.revision;

    // Rendered audio, slicing and metadata import reach Compose as one external file job.
    REQUIRE(dispatch_compose_workspace_action(action, environment, 800, true));
    CHECK_FALSE(export_runtime.is_busy());
    CHECK_FALSE(std::filesystem::exists(directory->path() / "exports/first.wormedit"));

    // The same request starts once the external job is gone.
    REQUIRE(dispatch_compose_workspace_action(action, environment, 800, false));
    CHECK(export_runtime.is_busy());
}
