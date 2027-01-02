// The Compose dispatcher: stale stamps, routes, rebind failures and single notifications.

#include "compose_action_notification_fixture.h"
#include "sys/app/application_command_state.h"
#include "sys/app/semantic_layer_state.h"
#include "sys/commands/application_command_dispatch.h"
#include "sys/compose/actions/compose_audition_requests.h"
#include "sys/compose/actions/compose_sound_actions.h"
#include "sys/compose/input/compose_input.h"
#include "sys/resources/resource_job_state.h"

#include <wormedit/audio/slice_render.h>
#include <wormedit/core/command.h>
#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/core/workspace.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace wormedit;
using namespace wormedit::sys;
using namespace wormedit::compose_action_notification_test;

TEST_CASE("Compose dispatcher posts a semantic edit once and preserves undo", "[compose-action-notifications]") {
    action_notification_fixture_t fixture;
    const auto revision = fixture.history.document.revision;
    require_action(fixture.dispatch(fixture.action(WORM_UI_COMPOSE_ACTION_ADD_SEMANTIC_LAYER)) ==
            "Semantic layer added.");
    require_action(fixture.history.document.charts.front().semantic_layers.size() == 1);
    check_action(fixture.history.document.revision != revision);
    check_action(fixture.history.undo.size() == 1);
    const auto entries = fixture.entries();
    require_action(entries.size() == 1);
    check_action(entries.front().severity == notification_severity_t::success);
    check_action(entries.front().source == notification_source_t::edit);
    check_action(entries.front().count == 1);
    require_action(undo_document_command(fixture.history));
    check_action(fixture.history.document.charts.front().semantic_layers.empty());
}

TEST_CASE("Compose dispatcher rejects stale actions without changing history", "[compose-action-notifications]") {
    action_notification_fixture_t fixture;
    auto action = fixture.action(WORM_UI_COMPOSE_ACTION_ADD_SEMANTIC_LAYER);
    --action.stamp.document_revision;
    const auto revision = fixture.history.document.revision;
    check_action(fixture.dispatch(action) ==
                 "Compose view action ignored because the project, chart or document revision changed.");
    check_action(fixture.history.document.revision == revision);
    check_action(fixture.history.undo.empty());
    check_action(fixture.history.document.charts.front().semantic_layers.empty());
    const auto entries = fixture.entries();
    require_action(entries.size() == 1);
    check_action(entries.front().severity == notification_severity_t::warning);
}

TEST_CASE("Compose NONE remains quiet even with an absent chart", "[compose-action-notifications]") {
    action_notification_fixture_t fixture;
    fixture.workspace.selected_chart.reset();
    check_action(fixture.dispatch(compose_action_request_t{}) == "");
    check_action(fixture.entries().empty());
    check_action(fixture.history.undo.empty());
}

TEST_CASE("Compose edits reject a stale boundary before reaching synchronous handlers",
          "[compose-action-notifications]") {
    action_notification_fixture_t fixture;
    const auto kind = GENERATE(WORM_UI_COMPOSE_ACTION_SET_MEASURE_METER,
                               WORM_UI_COMPOSE_ACTION_SET_MEASURES_METER,
                               WORM_UI_COMPOSE_ACTION_SET_MEASURES_LENGTH,
                               WORM_UI_COMPOSE_ACTION_ADD_EXPORT_CUT_FROM_SELECTION,
                               WORM_UI_COMPOSE_ACTION_UPDATE_EXPORT_CUT,
                               WORM_UI_COMPOSE_ACTION_DELETE_EXPORT_CUT,
                               WORM_UI_COMPOSE_ACTION_REMOVE_MEASURE_WITH_CONTENTS,
                               WORM_UI_COMPOSE_ACTION_MOVE_BAR_LINE,
                               WORM_UI_COMPOSE_ACTION_APPLY_LANE_LAYOUT_PROFILE,
                               WORM_UI_COMPOSE_ACTION_PREVIEW_SV_RECIPE_FORM,
                               WORM_UI_COMPOSE_ACTION_APPLY_SV_RECIPE_FORM,
                               WORM_UI_COMPOSE_ACTION_AREA_CONVERT_TO_STOP);
    auto action = fixture.action(kind);
    action.compose.measure.meter_numerator_text = "3";
    action.compose.measure.meter_denominator_text = "4";
    const std::uint64_t measure = 1;
    action.compose.measure.ids = {measure};
    --action.stamp.document_revision;
    check_action(fixture.dispatch(action) ==
                 "Compose view action ignored because the project, chart or document revision changed.");
    check_action(fixture.history.document.revision == 1);
    check_action(fixture.history.undo.empty());
    check_action(fixture.history.document.charts.front().measures.front().definition.meter ==
                 meter_t{4, 4});
    const auto entries = fixture.entries();
    require_action(entries.size() == 1);
    check_action(entries.front().severity == notification_severity_t::warning);
}

TEST_CASE("Compose pending gesture rejects an edit without changing history", "[compose-action-notifications]") {
    action_notification_fixture_t fixture;
    fixture.capture_hold();
    const auto revision = fixture.history.document.revision;
    check_action(fixture.dispatch(fixture.action(WORM_UI_COMPOSE_ACTION_ADD_SEMANTIC_LAYER)) ==
          "Finish or cancel the active Compose gesture before adding a semantic layer.");
    const auto entries = fixture.entries();
    require_action(entries.size() == 1);
    check_action(entries.front().severity == notification_severity_t::warning);
    check_action(fixture.history.document.revision == revision);
    check_action(fixture.history.undo.empty());
    check_action(fixture.history.document.charts.front().semantic_layers.empty());
    check_action((fixture.state.hold() != nullptr));
}

TEST_CASE("Compose mutation keeps rebind failure visible with document severity", "[compose-action-notifications]") {
    action_notification_fixture_t fixture;
    fixture.workspace.song = song_id_t{99};
    check_action(fixture.dispatch(fixture.action(WORM_UI_COMPOSE_ACTION_ADD_SEMANTIC_LAYER)) ==
          "workspace cannot be rebound to a different song identity");
    const auto entries = fixture.entries();
    require_action(entries.size() == 2);
    check_action(entries.front().severity == notification_severity_t::error);
    check_action(entries.front().source == notification_source_t::document);
    check_action(entries.back().severity == notification_severity_t::success);
    check_action(entries.back().source == notification_source_t::edit);
    check_action(entries.back().message == "Semantic layer added.");
    check_action(entries.front().count == 1);
    check_action(entries.back().count == 1);
    check_action(fixture.history.document.charts.front().semantic_layers.size() == 1);
    check_action(fixture.history.undo.size() == 1);
    require_action(undo_document_command(fixture.history));
    check_action(fixture.history.document.charts.front().semantic_layers.empty());
}

TEST_CASE("Compose resource dispatcher retains exactly one start and terminal notification", "[compose-action-notifications]") {
    const bool visual = GENERATE(false, true);
    const auto directory = std::filesystem::temp_directory_path() /
        ("wormedit-compose-resource-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    struct cleanup_t {
        std::filesystem::path directory;
        ~cleanup_t() { std::error_code error; std::filesystem::remove_all(directory, error); }
    } cleanup{directory};
    action_notification_fixture_t fixture;
    fixture.asset_base = directory / "project";
    std::filesystem::create_directories(fixture.asset_base);
    const auto source = directory / "source.wav";
    std::ofstream{source} << "actual resource copy bytes";
    fixture.history.document.settings.audio_asset_directory = "media/audio";
    fixture.history.document.settings.visual_asset_directory = "media/images";
    if (visual) fixture.history.document.visual_assets.push_back({.id = asset_id_t{1}, .source_path = source});
    else fixture.history.document.audio_assets.push_back({.id = asset_id_t{1}, .source_path = source});
    auto action = fixture.action(WORM_UI_COMPOSE_ACTION_COPY_RESOURCE_TO_PROJECT);
    action.compose.resource.asset_id.value = 1;
    require_action(fixture.dispatch(action) == "Resource copy started in the background.");
    std::optional<std::string> result;
    for (int attempt = 0; attempt < 200 && !result; ++attempt) {
        result = fixture.resource_copy.poll(fixture.history, fixture.workspace);
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    require_action(result.has_value());
    require_action_false(fixture.resource_copy.poll(fixture.history, fixture.workspace).has_value());
    const auto entries = fixture.entries();
    require_action(entries.size() == 2);
    check_action(entries.front().severity == notification_severity_t::success);
    check_action(entries.front().source == notification_source_t::import_);
    check_action(entries.back().severity == notification_severity_t::info);
    check_action(entries.back().message == "Resource copy started in the background.");
    check_action(entries.front().count == 1);
    check_action(entries.back().count == 1);
    check_action(fixture.history.undo.size() == 1);
    const auto copied_path = visual ? fixture.history.document.visual_assets.front().source_path
                                   : fixture.history.document.audio_assets.front().source_path;
    check_action(copied_path == (visual ? "media/images/source.wav" : "media/audio/source.wav"));
    check_action(std::filesystem::is_regular_file(fixture.asset_base / copied_path));
}

TEST_CASE("Workspace stale actions use the shared message without mutation",
          "[compose-action-notifications][stale-message]") {
    const auto kind = GENERATE(WORM_UI_COMPOSE_ACTION_SET_LANE_PROFILE,
                              WORM_UI_COMPOSE_ACTION_SET_BGM_COLUMN_COUNT,
                              WORM_UI_COMPOSE_ACTION_RELINK_SOUND_FALLBACK);
    action_notification_fixture_t fixture;
    const auto revision = fixture.history.document.revision;
    auto action = fixture.action(kind);
    --action.stamp.document_revision;
    std::optional<editor_interaction_state_t> interaction;
    require_action(fixture.dispatch_workspace(action, interaction));
    const auto entries = fixture.entries();
    require_action(entries.size() == 1);
    const char* label = "BMS branch action";
    if (kind == WORM_UI_COMPOSE_ACTION_SET_LANE_PROFILE) label = "Lane layout change";
    if (kind == WORM_UI_COMPOSE_ACTION_SET_BGM_COLUMN_COUNT) label = "BGM column count edit";
    if (kind == WORM_UI_COMPOSE_ACTION_RELINK_SOUND_FALLBACK) label = "Sound relink";
    check_action(entries.front().message == stale_action_message(label));
    check_action(entries.front().severity == notification_severity_t::warning);
    check_action(fixture.history.document.revision == revision);
    check_action(fixture.history.undo.empty());
}

TEST_CASE("Standalone sound-layer entry rejects stale revisions with shared feedback",
          "[compose-action-notifications][sound-layer-stamp]") {
    action_notification_fixture_t fixture;
    auto action = fixture.action(WORM_UI_COMPOSE_ACTION_ADD_SOUND_LAYER);
    --action.stamp.document_revision;
    const std::uint64_t resource = 21;
    action.compose.resource.sound_resource_ids = {resource_id_t{resource}};

    action.compose.layer.id.value = 7;
    const auto revision = fixture.history.document.revision;
    const auto response = dispatch_compose_sound_action(action.window(), fixture.history, fixture.workspace,
        fixture.state.chart, fixture.application, fixture.sink);
    require_action(response.has_value());
    check_action(*response == stale_action_message("Sound layer edit"));
    const auto entries = fixture.entries();
    require_action(entries.size() == 1);
    check_action(entries.front().severity == notification_severity_t::error);
    check_action(fixture.history.document.revision == revision);
    check_action(fixture.history.undo.empty());
}

TEST_CASE("Standalone sound edits use shared stale feedback without mutation",
          "[compose-action-notifications][sound-command-stamp]") {
    action_notification_fixture_t fixture;
    fixture.history.document.charts.front().source_family = format_family_t::bms;
    const auto kind = GENERATE(WORM_UI_COMPOSE_ACTION_DELETE_SOUNDS,
                               WORM_UI_COMPOSE_ACTION_GROUP_SOUNDS,
                               WORM_UI_COMPOSE_ACTION_UNGROUP_SOUNDS,
                               WORM_UI_COMPOSE_ACTION_RENUMBER_BMS_IDS);
    auto action = fixture.action(kind);
    --action.stamp.document_revision;
    const std::uint64_t resource = 21;
    action.compose.resource.sound_resource_ids = {resource_id_t{resource}};

    const wormedit::ui::sound_group_assignment_t assignment{.name = "Group", .sound_ids = {resource_id_t{resource}}};
    action.compose.resource.sound_group_assignments = {assignment};

    const auto revision = fixture.history.document.revision;
    const auto response = dispatch_compose_sound_action(action.window(), fixture.history, fixture.workspace,
        fixture.state.chart, fixture.application, fixture.sink);
    require_action(response.has_value());
    const auto* label = kind == WORM_UI_COMPOSE_ACTION_DELETE_SOUNDS ? "Resource deletion"
        : kind == WORM_UI_COMPOSE_ACTION_RENUMBER_BMS_IDS ? "BMS identifier renumber"
        : "Sound group edit";
    check_action(*response == stale_action_message(label));
    const auto entries = fixture.entries();
    require_action(entries.size() == 1);
    check_action(entries.front().severity == notification_severity_t::error);
    check_action(fixture.history.document.revision == revision);
    check_action(fixture.history.undo.empty());
}

TEST_CASE("Reviewed sound-import confirmation checks expiry before a pending gesture",
          "[compose-action-notifications][sound-import-stamp]") {
    action_notification_fixture_t fixture;
    const auto kind = GENERATE(0, 1, 2, 3);
    auto action = fixture.action(WORM_UI_COMPOSE_ACTION_CONFIRM_SOUND_IMPORT);
    action.stamp.project_id = song_id_t{fixture.history.document.id.value + (kind == 0 ? 1 : 0)};
    if (kind == 1) ++action.stamp.chart_id.value;
    if (kind == 2) --action.stamp.document_revision;
    const auto response = confirm_reviewed_sound_import(action.window(),
        fixture.history, fixture.workspace, fixture.sink, false, true);
    check_action(response == (kind == 3 ? "Finish or cancel the Compose gesture before importing sounds."
                                        : "The import target changed. Cancel and choose the files again."));
    const auto entries = fixture.entries();
    require_action(entries.size() == 1);
    check_action(entries.front().severity == notification_severity_t::warning);
    check_action(entries.front().source == notification_source_t::import_);
    check_action(fixture.history.document.revision == 1);
    check_action(fixture.history.undo.empty());
}

TEST_CASE("Rejected Compose meter edits keep their validation feedback without rebinding",
          "[compose-action-notifications][compose-outcome]") {
    action_notification_fixture_t fixture;
    fixture.workspace.song = song_id_t{99};
    const auto selected = GENERATE(false, true);
    auto action = fixture.action(selected ? WORM_UI_COMPOSE_ACTION_SET_MEASURES_METER
                                          : WORM_UI_COMPOSE_ACTION_SET_MEASURE_METER);
    const std::array<std::uint64_t, 1> ids{0};
    action.compose.measure.ids.assign(ids.begin(), ids.end());
    action.compose.measure.meter_numerator_text = "0";
    action.compose.measure.meter_denominator_text = "4";
    check_action(fixture.dispatch(action) == "A meter needs a non-zero numerator and denominator.");
    const auto entries = fixture.entries();
    require_action(entries.size() == 1);
    check_action(entries.front().severity == notification_severity_t::warning);
    check_action(fixture.history.undo.empty());
}

TEST_CASE("Rejected Compose measure edits retain validation feedback",
          "[compose-action-notifications][compose-outcome]") {
    action_notification_fixture_t fixture;
    fixture.workspace.song = song_id_t{99};
    const auto kind = GENERATE(WORM_UI_COMPOSE_ACTION_REMOVE_MEASURE_WITH_CONTENTS,
                               WORM_UI_COMPOSE_ACTION_MOVE_BAR_LINE);
    auto action = fixture.action(kind);
    const std::array<std::uint64_t, 1> ids{0};
    action.compose.measure.ids.assign(ids.begin(), ids.end());
    const auto expected = kind == WORM_UI_COMPOSE_ACTION_REMOVE_MEASURE_WITH_CONTENTS
                              ? "A chart needs at least one measure."
                              : "A meter needs a non-zero numerator and denominator.";
    check_action(fixture.dispatch(action) == expected);
    const auto entries = fixture.entries();
    require_action(entries.size() == 1);
    check_action(entries.front().severity == notification_severity_t::warning);
    check_action(fixture.history.undo.empty());
}

TEST_CASE("Compose area mutations rebind the workspace before publishing feedback",
          "[compose-action-notifications][compose-outcome]") {
    action_notification_fixture_t fixture;
    fixture.state.retained_selection_range =
        position_span_t{{measure_id_t{1}, 0}, {measure_id_t{1}, 240}};
    const auto kind = GENERATE(WORM_UI_COMPOSE_ACTION_AREA_ADD_SV_RECIPE,
                               WORM_UI_COMPOSE_ACTION_AREA_ADD_SPEED_SPAN);
    const auto status = fixture.dispatch(fixture.action(kind));
    check_action(status == (kind == WORM_UI_COMPOSE_ACTION_AREA_ADD_SV_RECIPE
                                ? "SV recipe added over the selected area."
                                : "SPEEDS span added over the selected area."));
    check_action(fixture.history.undo.size() == 1);
    check_action(fixture.workspace.document_revision == fixture.history.document.revision);
    check_action(fixture.workspace.history.undo_depth == 1);
    const auto entries = fixture.entries();
    require_action(entries.size() == 1);
    check_action(entries.front().severity == notification_severity_t::success);
}

TEST_CASE("Sound and BGA rebind failures keep one edit-sourced error and their distinct text",
          "[compose-action-notifications][compose-outcome]") {
    action_notification_fixture_t fixture;
    const auto bga = GENERATE(false, true);
    if (bga)
        fixture.history.document.visual_assets = {{.id = asset_id_t{61}, .kind = asset_kind_t::image}};
    else
        fixture.history.document.audio_assets = {{.id = asset_id_t{61}, .source_path = "unused.wav"}};
    fixture.history.document.resources = {{.id = resource_id_t{31}, .name = "Unused",
        .asset = asset_id_t{61}, .roles = {bga ? resource_role_t::bga : resource_role_t::sample}}};
    fixture.workspace.song = song_id_t{99};
    auto action = fixture.action(bga ? WORM_UI_COMPOSE_ACTION_REMOVE_UNUSED_BGA
                                    : WORM_UI_COMPOSE_ACTION_DELETE_SOUNDS);
    const std::array<std::uint64_t, 1> ids{31};
    action.compose.resource.sound_resource_ids = {resource_id_t{ids[0]}};

    check_action(fixture.dispatch(action) == (bga ? "BGA changed, but workspace rebinding failed."
        : "workspace cannot be rebound to a different song identity"));
    check_action(fixture.history.undo.size() == 1);
    const auto entries = fixture.entries();
    require_action(entries.size() == 1);
    check_action(entries.front().severity == notification_severity_t::error);
    check_action(entries.front().source == notification_source_t::edit);
    check_action(entries.front().count == 1);
}

TEST_CASE("Sound import rebind failure retains one import-sourced diagnostic", "[compose-action-notifications][compose-outcome]") {
    action_notification_fixture_t fixture;
    const auto directory = std::filesystem::temp_directory_path() /
        ("wormedit-feedback-import-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(directory);
    const auto path = directory / "sound.wav";
    const std::vector<float> pcm(882, 0.125F);
    const auto wav = audio::encode_wav_pcm16(pcm, 44'100);
    std::ofstream(path, std::ios::binary).write(wav.data(), wav.size());
    fixture.workspace.song = song_id_t{99};
    const std::array<std::string, 1> paths{path.string()};
    const auto message = import_keysound_files(fixture.history, fixture.workspace, fixture.state.chart,
                                               paths, fixture.sink);
    std::filesystem::remove_all(directory);
    check_action(message == "workspace cannot be rebound to a different song identity");
    check_action(fixture.history.undo.size() == 1);
    const auto entries = fixture.entries();
    require_action(entries.size() == 1);
    check_action(entries.front().severity == notification_severity_t::error);
    check_action(entries.front().source == notification_source_t::import_);
    check_action(entries.front().count == 1);
}

TEST_CASE("Compose unknown and unsupported enum routes reject once without binding",
          "[compose-action-notifications][route-parity]") {
    action_notification_fixture_t fixture;
    const auto kind = static_cast<WormUiComposeActionKind>(255);
    fixture.workspace.song = song_id_t{99};
    const auto revision = fixture.history.document.revision;
    check_action(fixture.dispatch(fixture.action(kind)) == "Compose action was rejected.");
    check_action(fixture.history.document.revision == revision);
    check_action(fixture.history.undo.empty());
    const auto entries = fixture.entries();
    require_action(entries.size() == 1);
    check_action(entries.front().message == "Compose action was rejected.");
    check_action(entries.front().source == notification_source_t::input);
    check_action(entries.front().severity == notification_severity_t::warning);
    check_action(entries.front().count == 1);
}

TEST_CASE("Compose area clear side effect retains precedence across enum groups",
          "[compose-action-notifications][route-parity]") {
    const auto kind = GENERATE(WORM_UI_COMPOSE_ACTION_NONE,
                               WORM_UI_COMPOSE_ACTION_SET_QUANTIZE_SETTINGS,
                               WORM_UI_COMPOSE_ACTION_TOGGLE_Y_LOCK,
                               static_cast<WormUiComposeActionKind>(255));
    action_notification_fixture_t fixture;
    fixture.state.retained_selection_range =
        position_span_t{{measure_id_t{1}, 0}, {measure_id_t{1}, 480}};
    fixture.state.retained_canvas_selection_range = canvas_row_span_t{0, 480};
    auto action = fixture.action(kind);
    action.compose.area.clear_requested = true;
    action.compose.quantize.divisions = 4;
    const auto revision = fixture.history.document.revision;
    const auto message = fixture.dispatch(action);
    const bool is_quantize_setting = kind == WORM_UI_COMPOSE_ACTION_SET_QUANTIZE_SETTINGS;
    check_action(fixture.state.retained_selection_range.has_value() == is_quantize_setting);
    check_action(fixture.state.retained_canvas_selection_range.has_value() == is_quantize_setting);
    check_action(fixture.history.document.revision == revision);
    check_action(fixture.history.undo.empty());
    if (kind == WORM_UI_COMPOSE_ACTION_NONE) {
        check_action(message.empty());
        check_action(fixture.entries().empty());
        check_action(fixture.center.current_line() == nullptr);
    } else if (is_quantize_setting) {
        require_action(static_cast<bool>(fixture.application.project.quantize.quantize_editor));
        check_action(fixture.application.project.quantize.quantize_editor->request.divisions == 4);
    } else if (kind == WORM_UI_COMPOSE_ACTION_TOGGLE_Y_LOCK) {
        check_action(fixture.application.project.compose_view.y_lock);
    } else {
        check_action(message == "Compose action was rejected.");
        const auto entries = fixture.entries();
        require_action(entries.size() == 1);
        check_action(entries.front().count == 1);
    }
}

TEST_CASE("Compose BMS kinds retain the workspace-only view rejection",
          "[compose-action-notifications][route-parity]") {
    const auto kind = WORM_UI_COMPOSE_ACTION_BMS_PROGRAM;
    action_notification_fixture_t fixture;
    check_action(fixture.dispatch(fixture.action(kind)) ==
          "BMS branch actions must use the workspace action boundary.");
    check_action(fixture.history.undo.empty());
    const auto entries = fixture.entries();
    require_action(entries.size() == 1);
    check_action(entries.front().source == notification_source_t::format);
    check_action(entries.front().severity == notification_severity_t::warning);
    check_action(entries.front().count == 1);
}

TEST_CASE("Compose note-menu and palette routes retain their distinct session effects",
          "[compose-action-notifications][route-parity]") {
    const auto palette = GENERATE(false, true);
    action_notification_fixture_t fixture;
    auto& semantic = *fixture.application.project.semantic_layer;
    semantic.note_layer_menu_chart = fixture.state.chart;
    semantic.note_layer_menu_revision = fixture.history.document.revision;
    semantic.note_layer_menu_row_count = 5;
    semantic.semantic_layer_target = layer_id_t{42};
    semantic.semantic_layer_solo_active = true;
    fixture.workspace.song = song_id_t{99}; // Session routes must not attempt a document rebind.
    const auto message = fixture.dispatch(fixture.action(palette
        ? WORM_UI_COMPOSE_ACTION_SELECT_NO_SEMANTIC_LAYER
        : WORM_UI_COMPOSE_ACTION_CLOSE_NOTE_LAYER_MENU));
    check_action(message == (palette ? "Semantic-layer target: No layer" : ""));
    check_action(semantic.note_layer_menu_row_count == (palette ? 5 : 0));
    check_action(semantic.semantic_layer_target_none == palette);
    check_action(semantic.semantic_layer_target.has_value() == !palette);
    check_action(semantic.semantic_layer_solo_active == !palette);
    check_action(fixture.history.undo.empty());
    check_action(fixture.history.document.revision == 1);
    const auto entries = fixture.entries();
    require_action(entries.size() == (palette ? 1 : 0));
    if (palette) {
        check_action(entries.front().source == notification_source_t::input);
        check_action(entries.front().count == 1);
    }
}

TEST_CASE("Compose nested marker and resource groups retain domain rejection at the view boundary",
          "[compose-action-notifications][route-parity]") {
    const auto route = GENERATE(
        std::pair{WORM_UI_COMPOSE_ACTION_DELETE_BEAT_BOOKMARK,
                  "Choose a beat-anchored bookmark before editing it."},
        std::pair{WORM_UI_COMPOSE_ACTION_DELETE_BEAT_SECTION,
                  "Choose a beat-anchored section before editing it."},
        std::pair{WORM_UI_COMPOSE_ACTION_DELETE_AUDIO_BOOKMARK,
                  "Choose an audio-time bookmark before editing it."},
        std::pair{WORM_UI_COMPOSE_ACTION_DELETE_AUDIO_SECTION,
                  "Choose an audio-time section before editing it."},
        std::pair{WORM_UI_COMPOSE_ACTION_IMPORT_RESOURCE_ASSET,
                  "Resource import used an unknown catalog role."},
        std::pair{WORM_UI_COMPOSE_ACTION_PLACE_RESOURCE,
                  "The selected resource role cannot be placed in the chart."});
    action_notification_fixture_t fixture;
    fixture.workspace.song = song_id_t{99};
    auto action = fixture.action(route.first);
    action.compose.resource.role = static_cast<resource_role_t>(255);
    check_action(fixture.dispatch(action) == route.second);
    check_action(fixture.history.undo.empty());
    check_action(fixture.history.document.revision == 1);
    const auto entries = fixture.entries();
    require_action(entries.size() == 1);
    check_action(entries.front().message == route.second);
    check_action(entries.front().severity == notification_severity_t::warning);
    check_action(entries.front().source == (route.first == WORM_UI_COMPOSE_ACTION_IMPORT_RESOURCE_ASSET
        ? notification_source_t::import_ : notification_source_t::edit));
    check_action(entries.front().count == 1);
}

TEST_CASE("Compose finisher submits an initially accepted audition once before rebind",
          "[sys][compose-outcome][audition]") {
    action_notification_fixture_t fixture;
    auto& auditions = fixture.application.project.auditions;
    const document_edit_inputs_t document{.history = fixture.history, .workspace = fixture.workspace,
        .notifications = fixture.sink, .auditions = &auditions};
    auto outcome = compose_action_outcome_t::from({}, notification_severity_t::hint);
    outcome.audition = catalog_audition_request_t{.resource = resource_id_t{20}};
    auto finished = finish_compose_action(document, fixture.sink, std::move(outcome));
    CHECK_FALSE(finished.audition.has_value());
    CHECK(auditions.has_pending_request(catalog_audition_request_t{.resource = resource_id_t{20}}));
    auditions.submit(catalog_audition_request_t{.resource = resource_id_t{21}});
    (void)finish_compose_action(document, fixture.sink, std::move(finished));
    CHECK(auditions.has_pending_request(catalog_audition_request_t{.resource = resource_id_t{21}}));
    auto rejected = compose_action_outcome_t::blocked("Rejected");
    rejected.audition = catalog_audition_request_t{.resource = resource_id_t{22}};
    (void)finish_compose_action(document, fixture.sink, std::move(rejected));
    CHECK(auditions.has_pending_request(catalog_audition_request_t{.resource = resource_id_t{21}}));
    fixture.workspace.song = song_id_t{99};
    auto mutation = compose_action_outcome_t::from({}, notification_severity_t::success,
        notification_source_t::edit, true);
    mutation.audition = catalog_audition_request_t{.resource = resource_id_t{23}};
    finished = finish_compose_action(document, fixture.sink, std::move(mutation));
    CHECK(finished.has_rebind_failed);
    CHECK(auditions.has_pending_request(catalog_audition_request_t{.resource = resource_id_t{23}}));
}

TEST_CASE("Project edit reset discards a catalog audition retained for the next frame",
          "[sys][compose-outcome][audition]") {
    action_notification_fixture_t fixture;
    fixture.application.project.auditions.submit(catalog_audition_request_t{.resource = resource_id_t{20}});
    CHECK(fixture.application.project.auditions.has_pending_request(catalog_audition_request_t{.resource = resource_id_t{20}}));
    reset_application_project_edit_state(fixture.application);
    CHECK_FALSE(fixture.application.project.auditions.has_pending_request());
}
