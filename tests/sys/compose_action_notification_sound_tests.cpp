// Sound targets, relinking, auditions and sample columns.

#include "../support/workspace_result_assertions.h"
#include "compose_action_notification_fixture.h"
#include "sys/app/application_command_state.h"
#include "sys/compose/actions/compose_audition_requests.h"
#include "sys/compose/actions/compose_sound_actions.h"
#include "sys/compose/input/compose_input.h"

#include <wormedit/core/command.h>
#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/core/workspace.h>
#include <wormedit/formats/bmson.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <filesystem>
#include <fstream>
#include <optional>
#include <span>
#include <string>

using namespace wormedit;
using namespace wormedit::sys;
using namespace wormedit::compose_action_notification_test;

TEST_CASE("BMSON lane_mode dispatcher shares channel and sound targets with atomic refusal",
          "[unit][sys][bmson][lane_mode]") {
    const bool sounds_tab = GENERATE(false, true);
    action_notification_fixture_t fixture;
    const std::string text = R"({"version":"1.0.0","info":{"title":"Modes","artist":"test","mode_hint":"beat-7k","resolution":240,"init_bpm":120},"lines":[{"y":0},{"y":960}],"sound_channels":[{"name":"stem.wav","notes":[{"x":0,"y":0,"c":false},{"x":0,"y":240,"c":true}]}]})";
    const auto parsed = parse_bmson_bytes(std::as_bytes(std::span{text.data(), text.size()}));
    require_action(parsed.value.has_value());
    fixture.history = document_history_t::from(*parsed.value);
    fixture.workspace = *workspace_controller_t::from(fixture.history).value;
    fixture.workspace.active_tab = sounds_tab ? workspace_tab_t::audio_slices : workspace_tab_t::compose;
    fixture.state.chart = fixture.history.document.charts.front().id;
    fixture.state.cursor = {fixture.history.document.charts.front().measures.front().id, 0};
    auto action = fixture.action(WORM_UI_COMPOSE_ACTION_PACK_BMSON_CHANNEL);
    action.compose.bmson.channel_id.value = fixture.history.document.charts.front().sound_channels.front().id.value;
    const auto revision = fixture.history.document.revision;
    check_action(fixture.dispatch(action) == "continuation points need a stem lane");
    check_action(fixture.history.document.revision == revision && fixture.history.undo.empty());
    action.compose.kind = WORM_UI_COMPOSE_ACTION_KEEP_BMSON_STEM_CUTS;
    const std::size_t kept = fixture.dispatch(action) == "New copies of the stem now come with these cuts.";
    require_action(kept == (sounds_tab ? 0 : 1)); // only the Compose menu has it
    action.stamp.document_revision = fixture.history.document.revision;
    action.compose.kind = WORM_UI_COMPOSE_ACTION_RESTART_AND_PACK_BMSON_CHANNEL;
    require_action(fixture.dispatch(action) == "BMSON channel lane mode changed.");
    check_action(fixture.history.undo.size() == 1 + kept);
    action = fixture.action(WORM_UI_COMPOSE_ACTION_MAKE_BMSON_STEM);
    action.compose.resource.id.value = fixture.history.document.resources.front().id.value;
    require_action(fixture.dispatch(action) == "BMSON channel lane mode changed.");
    check_action(fixture.history.undo.size() == 2 + kept && fixture.history.document.resources.front().sound_kind == sound_kind_t::stem);
    check_action(undo_document_command(fixture.history) && fixture.history.document.resources.front().sound_kind == sound_kind_t::keysound);
    check_action(undo_document_command(fixture.history) && fixture.history.document.charts.front().sound_channels.front().events.back().continuation);
}

TEST_CASE("Relinking a missing sound to a fallback candidate is one undo step",
          "[compose-action-notifications][audio-fallback]") {
    action_notification_fixture_t fixture;
    const auto base = std::filesystem::temp_directory_path() / "wormedit-fallback-relink";
    std::error_code error;
    std::filesystem::remove_all(base, error);
    std::filesystem::create_directories(base);
    std::ofstream(base / "snare.ogg") << "x";
    std::ofstream(base / "snare.flac") << "x";
    fixture.asset_base = base;
    fixture.history.document.audio_assets = {{.id = asset_id_t{5}, .source_path = "snare.wav"}};
    fixture.history.document.resources = {{.id = resource_id_t{6}, .name = "snare", .asset = asset_id_t{5},
                                           .missing = true}};
    fixture.history = document_history_t::from(fixture.history.document);
    auto action = fixture.action(WORM_UI_COMPOSE_ACTION_RELINK_SOUND_FALLBACK);
    action.compose.resource.id.value = 6;
    action.compose.resource.fallback_candidate = 9;
    const auto revision = fixture.history.document.revision;
    (void)fixture.dispatch(action);
    check_action(fixture.history.document.revision == revision);
    check_action(fixture.history.undo.empty());

    action.compose.resource.fallback_candidate = 1;
    check_action(fixture.dispatch(action) == "Sound relinked to snare.flac.");
    check_action(fixture.workspace.document_revision == fixture.history.document.revision);
    check_action(fixture.workspace.history.undo_depth == 1);
    check_action(fixture.history.document.audio_assets.front().source_path == std::filesystem::path{"snare.flac"});
    check_action_false(fixture.history.document.resources.front().missing);
    check_action(fixture.history.undo.size() == 1);
    require_action(undo_document_command(fixture.history));
    check_action(fixture.history.document.audio_assets.front().source_path == std::filesystem::path{"snare.wav"});
    check_action(fixture.history.document.resources.front().missing);
    std::filesystem::remove_all(base, error);
}

TEST_CASE("Lane-less chart fallback relink preserves revision guards and undo",
          "[compose-action-notifications][audio-fallback][missing-audio]") {
    action_notification_fixture_t fixture;
    const auto base = std::filesystem::temp_directory_path() / "wormedit-fallback-relink-lane-less";
    std::error_code error;
    std::filesystem::remove_all(base, error);
    std::filesystem::create_directories(base);
    std::ofstream(base / "snare.ogg") << "x";
    std::ofstream(base / "snare.flac") << "x";
    fixture.asset_base = base;
    fixture.history.document.audio_assets = {{.id = asset_id_t{5}, .source_path = "snare.wav"}};
    fixture.history.document.resources = {{.id = resource_id_t{6}, .name = "snare", .asset = asset_id_t{5},
                                           .missing = true}};
    fixture.history.document.charts.front().lane_layouts.clear();
    fixture.history.document.charts.front().input_profile.bindings.clear();
    fixture.history = document_history_t::from(fixture.history.document);
    std::optional<editor_interaction_state_t> interaction;
    wormedit::test::require_workspace_result(rebind_workspace(fixture.workspace, fixture.history));
    auto action = fixture.action(WORM_UI_COMPOSE_ACTION_RELINK_SOUND_FALLBACK);
    action.compose.resource.id.value = 6;
    action.compose.resource.fallback_candidate = 9;
    const auto revision = fixture.history.document.revision;
    (void)fixture.dispatch_workspace(action, interaction);
    check_action(fixture.history.document.revision == revision);
    check_action(fixture.history.undo.empty());

    action.compose.resource.fallback_candidate = 1;
    auto stale = action;
    ++stale.stamp.document_revision;
    (void)fixture.dispatch_workspace(stale, interaction);
    check_action(fixture.history.document.revision == revision);
    check_action(fixture.history.undo.empty());
    require_action(fixture.dispatch_workspace(action, interaction));
    check_action(!interaction);
    check_action(fixture.history.document.charts.front().lane_layouts.empty());
    check_action(fixture.history.document.audio_assets.front().source_path == std::filesystem::path{"snare.flac"});
    check_action_false(fixture.history.document.resources.front().missing);
    check_action(fixture.history.undo.size() == 1);
    require_action(undo_document_command(fixture.history));
    check_action(fixture.history.document.audio_assets.front().source_path == std::filesystem::path{"snare.wav"});
    check_action(fixture.history.document.resources.front().missing);
    std::filesystem::remove_all(base, error);
}

TEST_CASE("Sounds tab audition reaches the shared resource dispatcher without a Compose interaction",
          "[sys][sound-audition]") {
    action_notification_fixture_t fixture;
    fixture.workspace.active_tab = workspace_tab_t::audio_slices;
    fixture.history.document.audio_assets = {{.id = asset_id_t{10}, .source_path = "voice.wav"}};
    fixture.history.document.resources = {{.id = resource_id_t{20}, .name = "Voice",
        .asset = asset_id_t{10}, .roles = {resource_role_t::sample}}};
    auto action = fixture.action(WORM_UI_COMPOSE_ACTION_AUDITION_SOUND);
    action.compose.resource.id.value = 20;
    CHECK(dispatch_compose_sound_action(action.window(), fixture.history, fixture.workspace,
        *fixture.workspace.selected_chart, fixture.application, fixture.sink) == "Playing Voice.");
    CHECK(fixture.application.project.auditions.has_pending_request(catalog_audition_request_t{.resource = resource_id_t{20}}));
    CHECK(fixture.history.undo.empty());
}

TEST_CASE("Sounds tab audition rejects a stale document before scheduling audio",
          "[sys][sound-audition]") {
    action_notification_fixture_t fixture;
    fixture.workspace.active_tab = workspace_tab_t::audio_slices;
    fixture.history.document.audio_assets = {{.id = asset_id_t{10}, .source_path = "voice.wav"}};
    fixture.history.document.resources = {{.id = resource_id_t{20}, .asset = asset_id_t{10},
        .roles = {resource_role_t::sample}}};
    auto action = fixture.action(WORM_UI_COMPOSE_ACTION_AUDITION_SOUND);
    action.compose.resource.id.value = 20;
    ++action.stamp.document_revision;
    std::optional<editor_interaction_state_t> interaction;
    REQUIRE(fixture.dispatch_workspace(action, interaction));
    CHECK_FALSE(fixture.application.project.auditions.has_pending_request());
    CHECK(fixture.history.undo.empty());
}

TEST_CASE("Optional sample columns start hidden and use independent visibility bits",
          "[compose-action-notifications][sample-controls]") {
    const auto lane = GENERATE(timing_lane_kind_t::volume, timing_lane_kind_t::sample_set);
    action_notification_fixture_t fixture;
    const auto bit = 1U << static_cast<unsigned>(lane);
    CHECK((fixture.application.project.compose_view.compose_timing_lane_visibility_mask & optional_timing_lane_mask) == 0);
    auto action = fixture.action(WORM_UI_COMPOSE_ACTION_TOGGLE_TIMING_LANE_VISIBILITY);
    action.compose.recipe.timing_lane = lane;
    CHECK(fixture.dispatch(action) == "Compose timing lane shown.");
    CHECK((fixture.application.project.compose_view.compose_timing_lane_visibility_mask & optional_timing_lane_mask) == bit);
    action = fixture.action(WORM_UI_COMPOSE_ACTION_TOGGLE_TIMING_LANE_VISIBILITY);
    action.compose.recipe.timing_lane = lane;
    CHECK(fixture.dispatch(action) == "Compose timing lane hidden.");
    CHECK((fixture.application.project.compose_view.compose_timing_lane_visibility_mask & optional_timing_lane_mask) == 0);
}
