// Command IDs, shortcut chords and stamp validation, without a dispatcher.

#include "../support/stale_action_assertions.h"
#include "sys/app/application_command_state.h"
#include "sys/app/application_timing_stage.h"
#include "sys/audio/audio_offset_actions.h"
#include "sys/commands/application_commands.h"
#include "sys/compose/input/compose_input.h"
#include "ui/frontend/actions.h"

#include <wormedit/core/command_registry.h>
#include <wormedit/core/timing_lane_controller.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <limits>
#include <optional>
#include <string>
#include <string_view>

using namespace wormedit::sys;

TEST_CASE("Application binding validation accepts current inputs and preserves missing targets",
          "[unit][sys][application-stamp]") {
    const wormedit::document_history_t history{.document = {.id = wormedit::song_id_t{1}, .revision = 7}};
    wormedit::workspace_controller_t workspace{.active_tab = wormedit::workspace_tab_t::compose,
        .selected_chart = wormedit::chart_id_t{2}};
    const wormedit::timing_lane_pseudonote_outcome_t stage{wormedit::timing_lane_pseudonote_proposal_t{.stamp = wormedit::chart_stamp_t::from(history.document, wormedit::chart_id_t{2})}};
    wormedit::ui::workspace_action_t action{};
    action.timing.chart_id = wormedit::chart_id_t{2};
    action.timing.document_revision = 7;
    action.audio_offset_drag.chart_id = wormedit::chart_id_t{2};
    action.audio_offset_drag.document_revision = 7;
    action.audio_offset_drag.sample_rate = 48'000;
    CHECK_FALSE(wormedit::sys::validate_timing_stage_binding(action.timing, history, workspace, stage));
    CHECK_FALSE(wormedit::sys::validate_audio_offset_drag_binding(action.audio_offset_drag, history.document, workspace, 48'000));
    workspace.selected_chart.reset();
    const auto timing = wormedit::sys::validate_timing_stage_binding(action.timing, history, workspace, stage);
    REQUIRE(timing.has_value());
    CHECK(*timing == "Timing event staging expired because its chart or revision changed.");
    const auto audio = wormedit::sys::validate_audio_offset_drag_binding(action.audio_offset_drag, history.document, workspace, 48'000);
    REQUIRE(audio.has_value());
    CHECK(*audio == "Audio offset drag expired after its chart or waveform changed.");
}

TEST_CASE("Application timing stage validation keeps captured identity and request stamps",
          "[unit][sys][application-stamp]") {
    const auto source = GENERATE(0, 1, 2);
    wormedit::document_history_t history{.document = {.id = wormedit::song_id_t{1}, .revision = 7}};
    wormedit::workspace_controller_t workspace{.active_tab = wormedit::workspace_tab_t::compose,
        .selected_chart = wormedit::chart_id_t{2}};
    wormedit::timing_lane_pseudonote_outcome_t stage{wormedit::timing_lane_pseudonote_proposal_t{.stamp = wormedit::chart_stamp_t::from(history.document, wormedit::chart_id_t{2}),
        .payload = {.report = {.existing_event = wormedit::object_id_t{3}}}}};
    wormedit::ui::workspace_action_t action{};
    action.timing.chart_id = wormedit::chart_id_t{2};
    action.timing.object_id = wormedit::object_id_t{3};
    action.timing.document_revision = 7;
    if (source == 0) --action.timing.document_revision;
    else if (source == 1) --stage.value->stamp.document.revision;
    else stage.value->stamp.chart = wormedit::chart_id_t{4};
    const auto failure = wormedit::sys::validate_timing_stage_binding(action.timing, history, workspace, stage);
    REQUIRE(failure.has_value());
    wormedit::test::check_stale_action_message(*failure, "Timing event staging");
}

TEST_CASE("Application audio offset validation separates stamp expiry from missing waveform",
          "[unit][sys][application-stamp]") {
    const auto source = GENERATE(0, 1);
    const wormedit::song_document_t document{.id = wormedit::song_id_t{1}, .revision = 7};
    const wormedit::workspace_controller_t workspace{.active_tab = wormedit::workspace_tab_t::metadata,
        .selected_chart = wormedit::chart_id_t{2}};
    wormedit::ui::workspace_action_t action{};
    action.audio_offset_drag.chart_id = wormedit::chart_id_t{source == 0 ? 2u : 3u};
    action.audio_offset_drag.document_revision = source == 0 ? 6 : 7;
    action.audio_offset_drag.sample_rate = 48'000;
    const auto failure = wormedit::sys::validate_audio_offset_drag_binding(action.audio_offset_drag, document, workspace, 48'000);
    REQUIRE(failure.has_value());
    wormedit::test::check_stale_action_message(*failure, "Audio offset drag");
    const auto missing = wormedit::sys::validate_audio_offset_drag_binding(action.audio_offset_drag, document, workspace, std::nullopt);
    REQUIRE(missing.has_value());
    CHECK(*missing == "Audio offset drag expired after its chart or waveform changed.");
}

TEST_CASE("Compose navigation cleanup preserves command results", "[unit][sys][commands]") {
    std::string status = "Semantic layer added.";
    // Focus loss can emit cleanup alongside a widget action or on later frames.
    for (int frame = 0; frame < 3; ++frame) {
        status = compose_input_status_with_precedence(status, "Compose navigation canceled.");
        CHECK(status == "Semantic layer added.");
    }
    status = compose_input_status_with_precedence(status, "");
    CHECK(status == "Semantic layer added.");

    status = "Semantic layer was not added.";
    status = compose_input_status_with_precedence(status, "Compose navigation canceled.");
    CHECK(status == "Semantic layer was not added.");

    status = compose_input_status_with_precedence(status, "Compose cursor moved.");
    CHECK(status == "Compose cursor moved.");
    CHECK(compose_input_status_with_precedence("", "Compose navigation canceled.") ==
          "Compose navigation canceled.");
}

TEST_CASE("application command IDs parse into typed commands", "[unit][sys][commands]") {
    CHECK(parse_application_command("document.open_project_folder") ==
          application_command_t{.kind = application_command_kind_t::document_open_project_folder});
    CHECK(parse_application_command("workspace.options") ==
          application_command_t{.kind = application_command_kind_t::workspace_options});
    CHECK(parse_application_command("history.undo") ==
          application_command_t{.kind = application_command_kind_t::history_undo});
    CHECK(parse_application_command("workspace.open_compare_validate") ==
          application_command_t{.kind = application_command_kind_t::workspace_open_compare_validate});
    CHECK(parse_application_command("semantic_layer.remove") ==
          application_command_t{.kind = application_command_kind_t::semantic_layer_remove});
    CHECK((parse_application_command("semantic_layer.select_slot_12") ==
           application_command_t{.kind = application_command_kind_t::semantic_layer_select_slot,
                                 .semantic_layer_slot = 12}));
}

TEST_CASE("Dock command IDs parse into typed commands", "[unit][sys][commands][dock-shortcuts]") {
    CHECK(parse_application_command("document.export_output_group") ==
          application_command_t{.kind = application_command_kind_t::document_export_output_group});
    CHECK(parse_application_command("view.open_layers") ==
          application_command_t{.kind = application_command_kind_t::view_open_layers});
    CHECK(parse_application_command("semantic_layer.create") ==
          application_command_t{.kind = application_command_kind_t::semantic_layer_create});
    CHECK(parse_application_command("view.toggle_sounds") ==
          application_command_t{.kind = application_command_kind_t::view_toggle_sounds});
    CHECK(parse_application_command("audio.toggle_playback_audition") ==
          application_command_t{.kind = application_command_kind_t::audio_toggle_playback_audition});
}

TEST_CASE("application command parser rejects unknown IDs and malformed slots",
          "[unit][sys][commands]") {
    CHECK_FALSE(parse_application_command("not.a.command"));
    CHECK_FALSE(parse_application_command("history.undo.extra"));

    CHECK_FALSE(parse_application_command("semantic_layer.select_slot_"));
    CHECK_FALSE(parse_application_command("semantic_layer.select_slot_0"));
    CHECK_FALSE(parse_application_command("semantic_layer.select_slot_-1"));
    CHECK_FALSE(parse_application_command("semantic_layer.select_slot_2x"));
    CHECK_FALSE(parse_application_command("semantic_layer.select_slot_1.0"));

    const auto overflow = std::to_string(std::numeric_limits<std::size_t>::max()) + "0";
    CHECK_FALSE(parse_application_command("semantic_layer.select_slot_" + overflow));
}

TEST_CASE("every built-in command ID has a typed representation", "[unit][sys][commands]") {
    const auto registry = wormedit::command_registry_t::from(
        [](const wormedit::command_invocation_context_t&) {
            return wormedit::dispatch_outcome_t{};
        });
    for (const auto& command : registry.commands) {
        INFO(command.definition.id.value);
        CHECK(parse_application_command(command.definition.id.value).has_value());
    }
}

TEST_CASE("Command menu has a stable typed application command", "[unit][sys][commands][command-menu]") {
    CHECK(parse_application_command("workspace.command_menu") ==
          application_command_t{.kind = application_command_kind_t::workspace_command_menu});
    CHECK_FALSE(parse_application_command("workspace.command_menu.extra"));
}

namespace {
void check_note_kind_command_parser(std::string_view name, wormedit::note_kind_t kind) {
    const auto id = "edit.note_kind_" + std::string(name);
    const auto command = parse_application_command(id);
    REQUIRE(command);
    CHECK(command->kind == application_command_kind_t::edit_note_kind);
    CHECK(command->note_kind == kind);
}

void check_note_kind_command_shortcut(const wormedit::command_registry_t& registry,
                                      std::string_view name, std::size_t index) {
    using namespace wormedit;
    const auto id = "edit.note_kind_" + std::string(name);
    const auto registration = std::ranges::find_if(
        registry.commands, [&](const auto& entry) { return entry.definition.id.value == id; });
    REQUIRE(registration != registry.commands.end());
    if (index < 2) {
        CHECK(registration->definition.default_shortcuts.empty());
        return;
    }
    REQUIRE(registration->definition.default_shortcuts.size() == 1);
    CHECK(registration->definition.default_shortcuts.front().key ==
          static_cast<shortcut_key_t>(static_cast<unsigned>(shortcut_key_t::digit_2) + index));
    CHECK(registration->definition.default_shortcuts.front().modifiers ==
          static_cast<shortcut_modifiers_t>(shortcut_modifier_t::alt));
}

} // namespace

TEST_CASE("Note kind commands preserve lane and layer shortcut chords", "[unit][sys][commands]") {
    using namespace wormedit;
    const auto registry = command_registry_t::from(
        [](const command_invocation_context_t&) { return dispatch_outcome_t{}; });
    const std::array names{"tap", "hold", "mine", "invisible", "lift", "fake", "roll"};
    const std::array kinds{note_kind_t::tap, note_kind_t::hold, note_kind_t::mine, note_kind_t::invisible, note_kind_t::lift, note_kind_t::fake, note_kind_t::roll};
    for (std::size_t index = 0; index < names.size(); ++index) {
        check_note_kind_command_parser(names[index], kinds[index]);
        check_note_kind_command_shortcut(registry, names[index], index);
    }
    CHECK_FALSE(parse_application_command("edit.note_kind_invalid"));
    CHECK_FALSE(parse_application_command("edit.note_kind_tap.extra"));
}

TEST_CASE("Tap timing commands parse independently of document editing", "[unit][sys][commands]") {
    CHECK(parse_application_command("timing.tap_assistant") ==
          application_command_t{.kind = application_command_kind_t::timing_tap_assistant});
    CHECK(parse_application_command("timing.tap") ==
          application_command_t{.kind = application_command_kind_t::timing_tap});
}

TEST_CASE("notification history has a stable typed application command", "[unit][sys][notifications]") {
    CHECK(parse_application_command("view.notifications") ==
          application_command_t{.kind = application_command_kind_t::view_notifications});
    CHECK_FALSE(parse_application_command("view.notifications.extra"));
}

TEST_CASE("bookmark commands parse to their application kinds", "[unit][sys][commands]") {
    using kind = application_command_kind_t;
    const auto previous = parse_application_command("navigation.previous_bookmark");
    const auto next = parse_application_command("navigation.next_bookmark");
    const auto add = parse_application_command("markers.add_bookmark");
    REQUIRE(previous);
    REQUIRE(next);
    REQUIRE(add);
    CHECK(previous->kind == kind::navigation_previous_bookmark);
    CHECK(next->kind == kind::navigation_next_bookmark);
    CHECK(add->kind == kind::markers_add_bookmark);
}
