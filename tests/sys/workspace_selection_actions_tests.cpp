#include "sys/app/application_edit_inputs.h"
#include "sys/project/compare_actions.h"
#include "sys/project/workspace_selection_actions.h"
#include "sys/resources/sound_import_staging.h"
#include "ui/frontend/session_requests.h"

#include "../core/interaction_test_fixture.h"
#include "../support/temporary_directory.h"

#include <catch2/catch_test_macros.hpp>
#include <wormedit/core/chart_editor.h>

#include <filesystem>
#include <fstream>
#include <string_view>
#include <vector>

using namespace wormedit;
using namespace wormedit::sys;

namespace {

struct workspace_action_fixture_t {
    document_history_t history{document_history_t::from(interaction_test::make_song())};
    workspace_controller_t workspace;
    notification_center_t center{[] { return notification_time_t{0}; }};
    notification_sink_t notifications{center};

    workspace_action_fixture_t() {
        const auto bound = workspace_controller_t::from(history);
        REQUIRE(bound.value);
        workspace = *bound.value;
        REQUIRE(workspace.selected_chart == chart_id_t{1});
    }

    void check_feedback(notification_severity_t severity, std::string_view message) {
        center.drain_inbox(notification_time_t{0});
        const auto* entry = center.current_line();
        REQUIRE(entry);
        CHECK(entry->severity == severity);
        CHECK(entry->source == notification_source_t::input);
        CHECK(entry->message == message);
    }

    auto select(WormUiWorkspaceActionKind kind, const ui::asset_selection_request_t& asset = {},
                chart_id_t comparison = {}) -> bool {
        return dispatch_workspace_selection_action(kind, asset, workspace.active_tab, comparison,
                                                   history.document, workspace, notifications);
    }
};

} // namespace

TEST_CASE("workspace selection refuses a stale sound without selecting an asset", "[workspace-selection-actions]") {
    workspace_action_fixture_t fixture;
    const ui::asset_selection_request_t asset{.audio_asset_id = asset_id_t{1}, .audio_resource_id = resource_id_t{7}};
    SECTION("resource was removed") {
        CHECK(fixture.select(WORM_UI_WORKSPACE_ACTION_SELECT_SOUND_RESOURCE, asset));
    }
    SECTION("resource points to a different asset") {
        fixture.history.document.resources.push_back({.id = asset.audio_resource_id, .asset = asset_id_t{2}});
        CHECK(fixture.select(WORM_UI_WORKSPACE_ACTION_SELECT_AUDIO_ASSET, asset));
    }
    CHECK_FALSE(fixture.workspace.audio_slices_asset);
    fixture.check_feedback(notification_severity_t::warning, "The selected sound changed; select it again.");
}

TEST_CASE("comparing the current chart picks another difficulty", "[workspace-selection-actions]") {
    workspace_action_fixture_t fixture;
    const auto first = *fixture.workspace.selected_chart;
    REQUIRE(apply_duplicate_chart_command(fixture.history, first).command.applied);
    const auto bound = workspace_controller_t::from(fixture.history);
    REQUIRE(bound.value);
    fixture.workspace = *bound.value;
    fixture.workspace.comparison_charts.clear();
    CHECK(fixture.select(WORM_UI_WORKSPACE_ACTION_COMPARE_SELECT_CHART, {}, first));
    CHECK(fixture.workspace.comparison_charts == std::vector{first, fixture.history.document.charts.back().id});
    fixture.check_feedback(notification_severity_t::hint, "Comparison difficulty selected.");
}

TEST_CASE("comparing the only difficulty asks for another one", "[workspace-selection-actions]") {
    workspace_action_fixture_t fixture;
    const auto previous = fixture.workspace.comparison_charts;
    CHECK(fixture.select(WORM_UI_WORKSPACE_ACTION_COMPARE_SELECT_CHART, {}, *fixture.workspace.selected_chart));
    CHECK(fixture.workspace.comparison_charts == previous);
    fixture.check_feedback(notification_severity_t::hint, "Add another difficulty to compare.");
}

TEST_CASE("a missing compare diagnostic target preserves workspace and cursor", "[workspace-selection-actions]") {
    workspace_action_fixture_t fixture;
    fixture.workspace.active_tab = workspace_tab_t::compare_validate;
    std::optional interaction{interaction_test::make_state(fixture.history)};
    const auto original_cursor = interaction->cursor;
    ui::compare_request_t request{.diagnostic_row = 0, .diagnostic_measure = measure_id_t{1},
                                  .diagnostic_chart = chart_id_t{1}};
    SECTION("chart is missing") { request.diagnostic_chart = chart_id_t{99}; }
    SECTION("measure is missing") { request.diagnostic_measure = measure_id_t{99}; }
    SECTION("row is past the measure") { request.diagnostic_row = 960; }
    dispatch_compare_diagnostic_jump(request, fixture.history, fixture.workspace, interaction, fixture.notifications);
    CHECK(fixture.workspace.active_tab == workspace_tab_t::compare_validate);
    CHECK(fixture.workspace.selected_chart == chart_id_t{1});
    REQUIRE(interaction);
    CHECK(interaction->cursor == original_cursor);
    fixture.check_feedback(notification_severity_t::warning, "The validation target is no longer available.");
}

#if defined(WORMEDIT_HAS_IMAGE_DECODER)
namespace {

// One frame that delivers a drop whose target changed, then one that is still current.
struct same_frame_drops_t : workspace_action_fixture_t {
    test::temporary_directory_t directory{test::temporary_directory_t::from().value()};
    std::filesystem::path image{directory.path() / "current.ppm"};
    std::vector<sound_drop_batch_t> batches;

    same_frame_drops_t() {
        workspace.active_tab = workspace_tab_t::compose;
        std::ofstream{image, std::ios::binary} << "P6\n1 1\n255\nxyz";
        const sound_drop_origin_t current{.project_id = history.document.id.value,
            .chart_id = workspace.selected_chart->value, .revision = history.document.revision,
            .tab = workspace.active_tab, .target = resource_drop_target_t::bga};
        auto stale = current;
        stale.tab = workspace_tab_t::metadata;
        batches = {{.origin = stale, .paths = {image.string()}}, {.origin = current, .paths = {image.string()}}};
        import_dropped_resources(true, {history, workspace, notifications}, batches);
    }
};

} // namespace

TEST_CASE("a stale resource drop does not consume a current batch in the same frame", "[workspace-selection-actions]") {
    const same_frame_drops_t drops;
    CHECK(drops.batches.empty());
    REQUIRE(drops.history.document.visual_assets.size() == 1);
    CHECK(drops.history.document.visual_assets.front().source_path == drops.image);
}

TEST_CASE("resource drops in the same frame each report their outcome", "[workspace-selection-actions]") {
    same_frame_drops_t drops;
    drops.center.drain_inbox(notification_time_t{0});
    const auto entries = drops.center.snapshot(notification_capacity);
    REQUIRE(entries.size() == 2);
    CHECK(entries.back().message == "The resource drop target changed; drop the files again.");
    CHECK(entries.front().severity == notification_severity_t::success);
}
#endif
