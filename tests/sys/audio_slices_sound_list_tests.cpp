#include "application_dispatch_fixture.h"
#include "sys/project/workspace_view.h"
#include "ui/frontend/compose_sounds_view.h"
#include <catch2/catch_test_macros.hpp>

namespace {
using namespace wormedit;
using namespace wormedit::sys;

struct fixture_t {
    document_history_t history{document_history_t::from([] {
        auto song = action_notification_song();
        song.audio_assets = {{.id = asset_id_t{10}, .source_path = "kick.wav"},
                             {.id = asset_id_t{11}, .source_path = "snare.wav"}};
        song.resources = {{.id = resource_id_t{20}, .name = "Kick", .asset = asset_id_t{10},
                           .roles = {resource_role_t::sample}},
                          {.id = resource_id_t{21}, .name = "Snare", .asset = asset_id_t{11},
                           .roles = {resource_role_t::sample}, .tags = {"Drums"}}};
        return song;
    }())};
    workspace_controller_t workspace{*workspace_controller_t::from(history).value};
    application_command_state_t application;
    std::optional<editor_interaction_state_t> no_interaction;

    fixture_t() {
        workspace.active_tab = workspace_tab_t::audio_slices;
        workspace.selected_chart = chart_id_t{1};
    }
    // Asks to delete the kick against the document as it was at the given revision.
    void delete_kick(std::uint64_t revision) {
        ui::compose_request_t compose{};
        compose.kind = WORM_UI_COMPOSE_ACTION_DELETE_SOUNDS;
        compose.resource.sound_resource_ids = {resource_id_t{20}};
        const ui::request_stamp_t stamp{.chart_id = chart_id_t{1}, .project_id = history.document.id,
                                        .document_revision = revision};
        const ui::sound_import_request_t import{};
        const ui::sound_properties_request_t properties{};
        notification_center_t center;
        notification_sink_t sink{center};
        task_scheduler_t scheduler{1, 1};
        runtime::resource_copy_t copy{scheduler, sink};
        runtime::output_group_export_t exports{sink};
        metadata_drop_state_t drop;
        runtime::metadata_asset_t metadata{sink};
        const std::filesystem::path base;
        REQUIRE(dispatch_compose_workspace_action(ui::compose_window_t{compose, stamp, import, properties},
            {.document = {.history = history, .workspace = workspace, .notifications = sink},
             .editor = {application, no_interaction},
             .resources = compose_resource_inputs_t{.asset_base = base, .jobs = {scheduler, copy, exports},
                                                    .metadata = {drop, metadata}}}, 800, false));
    }
    auto project(const ui::keysound_dock_request_t& request) const -> frontend_workspace_view_t {
        const auto model = workspace_view_t::from(workspace, history.document);
        REQUIRE(model.value);
        return frontend_workspace_view_t::from(*model.value, history.document, "", {}, false,
                                               dock_sort_t::natural_name, request);
    }
};
} // namespace

TEST_CASE("Audio Slices lists the chart's sounds as Compose does", "[sys][sounds][audio-slices]") {
    const fixture_t fixture;
    const auto all = fixture.project({});
    const auto& sounds = *all.view.compose.sounds;
    CHECK(sounds.host == ui::sound_list_host_t::audio_slices);
    CHECK_FALSE(sounds.can_place());
    CHECK(sounds.keysounds_available);
    CHECK(sounds.keysounds.size() == 2);

    const auto tagged = fixture.project({.automatic_search = "drum"});
    REQUIRE(tagged.view.compose.sounds->keysounds.size() == 1);
    CHECK(tagged.view.compose.sounds->keysounds.front().name == "Snare");
}

TEST_CASE("Audio Slices edits its sound list without Compose ever having opened", "[sys][sounds][audio-slices]") {
    fixture_t fixture;
    fixture.delete_kick(fixture.history.document.revision);
    REQUIRE(fixture.history.document.resources.size() == 1);
    CHECK(fixture.history.document.resources.front().id == resource_id_t{21});
    CHECK(undo_document_command(fixture.history));
    CHECK(fixture.history.document.resources.size() == 2);

    fixture.delete_kick(fixture.history.document.revision - 1);
    CHECK(fixture.history.document.resources.size() == 2);
}
