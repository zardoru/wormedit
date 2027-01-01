#include "application_dispatch_fixture.h"
#include "sys/app/project_session.h"
#include "sys/commands/command_input.h"
#include "sys/commands/platform_shortcut_profile.h"
#include "sys/commands/project_commands.h"
#include "ui/frontend/runtime.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
struct requested_dialog_t {
    WormUiWorkspaceActionKind kind{};
    std::uint64_t project{};
    bool save_as{};
    auto operator==(const requested_dialog_t&) const -> bool = default;
};
std::vector<requested_dialog_t> requested_dialogs;
bool dialog_open{};
int palettes_opened{};
} // namespace
// The frontend calls behind registered commands. Recording them here keeps the UI out of this binary.
bool worm_ui_frontend_open_command_menu() {
    ++palettes_opened;
    return true;
}
bool worm_ui_frontend_request_new_project() { return !dialog_open; }
bool worm_ui_frontend_request_file_action(WormUiWorkspaceActionKind kind, std::uint64_t project, bool save_as) {
    if (!dialog_open) requested_dialogs.push_back({.kind = kind, .project = project, .save_as = save_as});
    return !dialog_open;
}

namespace {
using namespace wormedit;
using namespace wormedit::sys;

constexpr auto delete_key = shortcut_key_t::delete_key;
constexpr auto next_snap_key = shortcut_key_t::right;

// The physical key a primary-modifier shortcut is pressed with on this platform.
constexpr auto primary_key = static_cast<shortcut_modifiers_t>(
    platform_primary_modifier() == shortcut_primary_modifier_t::meta ? shortcut_modifier_t::meta
                                                                     : shortcut_modifier_t::control);

struct command_input_fixture_t {
    notification_center_t center;
    notification_sink_t sink{center};
    project_session_t session{sink, {}};
    application_command_state_t commands;
    std::optional<editor_interaction_state_t> interaction;
    std::optional<timing_lane_pseudonote_outcome_t> timing_stage;
    std::optional<std::uint64_t> tap_event_ns;
    std::vector<std::string> ran;
    // What the handler answers, after the command is recorded.
    std::function<dispatch_outcome_t()> handle{[] { return dispatch_outcome_t{.value = true}; }};
    command_input_t input{session, commands, interaction, sink,
        [this](const command_invocation_context_t& invocation) { return record(invocation); }};

    command_input_fixture_t() {
        requested_dialogs.clear();
        dialog_open = false;
        session.history = document_history_t::from(action_notification_song());
        auto workspace = workspace_controller_t::from(session.history);
        REQUIRE(workspace.value);
        session.workspace = std::move(*workspace.value);
        session.workspace.active_tab = workspace_tab_t::compose;
        session.workspace.selected_chart = chart_id_t{1};
        constexpr std::array snaps{std::uint64_t{4}};
        auto editor = editor_interaction_state_t::from(session.history, chart_id_t{1}, lane_id_t{1},
                                                       {measure_id_t{1}, 0}, snaps, 4, 192);
        REQUIRE(editor);
        interaction = std::move(*editor.state);
    }

    auto record(const command_invocation_context_t& invocation) -> dispatch_outcome_t {
        ran.push_back(invocation.command.value);
        return handle();
    }

    [[nodiscard]] auto stamp() const -> ui::request_stamp_t {
        return {.chart_id = chart_id_t{1}, .project_id = session.history.document.id,
                .document_revision = session.history.document.revision};
    }

    void choose_in_palette(const ui::request_stamp_t& stamp, workspace_tab_t tab, ui::shortcut_input_t& shortcuts) {
        input.dispatch_palette_command("selection.select_all", stamp, tab, shortcuts);
    }

    auto posts() -> std::vector<notification_entry_t> {
        center.drain_inbox({});
        return center.snapshot(notification_capacity);
    }

    void check_posted_once(std::string_view message) {
        const auto posted = posts();
        REQUIRE(posted.size() == 1);
        CHECK(posted.front().message == message);
        CHECK(posted.front().count == 1);
    }
};

auto press(shortcut_key_t key, shortcut_modifiers_t modifiers = 0) -> ui::shortcut_event_t {
    return {.hid_usage = key, .modifiers = modifiers, .timestamp_ns = 1};
}

auto pressed(std::vector<ui::shortcut_event_t> events) -> ui::shortcut_input_t {
    ui::shortcut_input_t shortcuts{};
    shortcuts.events = std::move(events);
    shortcuts.window_focused = true;
    return shortcuts;
}

using ids_t = std::vector<std::string>;

TEST_CASE("A menu command does not run again from the key press that chose it", "[command-input]") {
    command_input_fixture_t fixture;
    auto shortcuts = pressed({press(shortcut_key_t::a, primary_key), press(next_snap_key)});
    fixture.input.dispatch_menu_command("selection.select_all", {}, {}, shortcuts);
    CHECK(fixture.input.dispatch_shortcuts(shortcuts, fixture.tap_event_ns).handled);
    CHECK(fixture.ran == ids_t{"selection.select_all", "navigation.next_snap"});
}

TEST_CASE("A palette command leaves the frame's key presses alone", "[command-input]") {
    command_input_fixture_t fixture;
    auto shortcuts = pressed({press(shortcut_key_t::a, primary_key)});
    fixture.choose_in_palette(fixture.stamp(), workspace_tab_t::compose, shortcuts);
    CHECK(shortcuts.events.size() == 1);
    CHECK(fixture.ran == ids_t{"selection.select_all"});
}

TEST_CASE("Edit shortcuts are refused silently while a focus preview covers Compose", "[command-input]") {
    command_input_fixture_t fixture;
    auto& view = fixture.commands.project.compose_view;
    view.player_preview_visible = true;
    view.player_preview_settings.layout = player_preview_layout_t::focus;
    const auto shortcuts = pressed({press(delete_key), press(next_snap_key)});
    CHECK(fixture.input.dispatch_shortcuts(shortcuts, fixture.tap_event_ns).handled);
    CHECK(fixture.ran == ids_t{"navigation.next_snap"});
    CHECK(fixture.posts().empty());

    view.player_preview_settings.layout = player_preview_layout_t::floating;
    fixture.ran.clear();
    (void)fixture.input.dispatch_shortcuts(shortcuts, fixture.tap_event_ns);
    CHECK(fixture.ran == ids_t{"edit.delete", "navigation.next_snap"});
}

TEST_CASE("Any other unavailable command says why it did not run", "[command-input]") {
    command_input_fixture_t fixture;
    CHECK(fixture.input.dispatch_shortcuts(pressed({press(shortcut_key_t::z, primary_key)}), fixture.tap_event_ns)
              .handled);
    CHECK(fixture.ran.empty());
    fixture.check_posted_once("Command is currently unavailable: Undo");
}

TEST_CASE("A palette command chosen against another state does nothing", "[command-input]") {
    command_input_fixture_t fixture;
    auto stamp = fixture.stamp();
    auto tab = workspace_tab_t::compose;
    auto shortcuts = pressed({});
    SECTION("project") { stamp.project_id = song_id_t{99}; }
    SECTION("chart") { stamp.chart_id = chart_id_t{99}; }
    SECTION("revision") { ++stamp.document_revision; }
    SECTION("tab") { tab = workspace_tab_t::metadata; }
    SECTION("window focus") { shortcuts.window_focused = false; }
    SECTION("IME composition") { shortcuts.ime_composition_active = true; }
    fixture.choose_in_palette(stamp, tab, shortcuts);
    CHECK(fixture.ran.empty());
    CHECK(fixture.posts().empty());
}

TEST_CASE("Too many shortcut events post one warning and run nothing", "[command-input]") {
    command_input_fixture_t fixture;
    const std::vector events(ui::shortcut_event_admission_limit + 1, press(next_snap_key));
    const auto result = fixture.input.dispatch_shortcuts(pressed(events), fixture.tap_event_ns);
    CHECK(result.handled);
    CHECK_FALSE(result.preserves_editor_gesture);
    CHECK(fixture.ran.empty());
    fixture.check_posted_once("Shortcut input exceeded its per-frame capacity and was discarded.");
}

TEST_CASE("A handler's refusal is posted once, by the handler", "[command-input]") {
    command_input_fixture_t fixture;
    fixture.handle = [&fixture] {
        return reject_application_command(fixture.sink, "No room.", notification_severity_t::warning,
                                          notification_source_t::edit);
    };
    auto shortcuts = pressed({press(next_snap_key)});
    SECTION("shortcut") { (void)fixture.input.dispatch_shortcuts(shortcuts, fixture.tap_event_ns); }
    SECTION("menu") { fixture.input.dispatch_menu_command("navigation.next_snap", {}, {}, shortcuts); }
    CHECK(fixture.ran == ids_t{"navigation.next_snap"});
    fixture.check_posted_once("No room.");
}

TEST_CASE("An unknown menu command is refused once, by the input side", "[command-input]") {
    command_input_fixture_t fixture;
    auto shortcuts = pressed({});
    fixture.input.dispatch_menu_command("missing.command", {}, {}, shortcuts);
    CHECK(fixture.ran.empty());
    fixture.check_posted_once("cannot invoke an unknown command");
}

TEST_CASE("Shortcuts stop with one refusal when the command states cannot be refreshed", "[command-input]") {
    command_input_fixture_t fixture;
    std::erase_if(fixture.input.registry().commands,
                  [](const command_t& command) { return command.definition.id.value == "history.undo"; });
    const auto result = fixture.input.dispatch_shortcuts(pressed({press(next_snap_key), press(next_snap_key)}),
                                                         fixture.tap_event_ns);
    CHECK(result.handled);
    CHECK_FALSE(result.preserves_editor_gesture);
    CHECK(fixture.ran.empty());
    const auto posted = fixture.posts();
    REQUIRE(posted.size() == 1);
    CHECK(posted.front().count == 1);
    CHECK(posted.front().message.starts_with("Command 'history.undo': "));
}

TEST_CASE("A tap sees its own event time, and nothing keeps it afterwards", "[command-input]") {
    command_input_fixture_t fixture;
    std::vector<std::optional<std::uint64_t>> seen;
    fixture.handle = [&fixture, &seen] {
        seen.push_back(fixture.tap_event_ns);
        return dispatch_outcome_t{.value = true};
    };
    REQUIRE(update_command_state(fixture.input.registry(), {"timing.tap"}, true, std::nullopt).value);
    auto shortcuts = pressed({press(shortcut_key_t::space), press(next_snap_key)});
    shortcuts.events[0].tap_timing_space = true;
    shortcuts.events[0].timestamp_ns = 700;
    shortcuts.events[1].timestamp_ns = 900;
    CHECK_FALSE(fixture.input.dispatch_shortcuts(shortcuts, fixture.tap_event_ns).preserves_editor_gesture);
    fixture.input.dispatch_menu_command("timing.tap", {}, {}, shortcuts);
    CHECK(fixture.ran == ids_t{"timing.tap", "navigation.next_snap", "timing.tap"});
    CHECK(seen == std::vector<std::optional<std::uint64_t>>{700, 900, std::nullopt});
    CHECK_FALSE(fixture.tap_event_ns);
}

TEST_CASE("Only a menu command that changed the document makes the frame's input stale", "[command-input]") {
    command_input_fixture_t fixture;
    auto shortcuts = pressed({});
    fixture.input.dispatch_menu_command("selection.select_all", {}, {}, shortcuts);
    CHECK_FALSE(fixture.input.has_menu_revised_document());

    fixture.handle = [&fixture] {
        ++fixture.session.history.document.revision;
        return dispatch_outcome_t{.value = true};
    };
    fixture.choose_in_palette(fixture.stamp(), workspace_tab_t::compose, shortcuts);
    CHECK(fixture.input.has_menu_revised_document());
    // The next frame, with nothing chosen.
    fixture.input.dispatch_menu_command("", {}, {}, shortcuts);
    CHECK_FALSE(fixture.input.has_menu_revised_document());
}

TEST_CASE("The command palette opens without asking the application", "[command-input]") {
    command_input_fixture_t fixture;
    auto shortcuts = pressed({});
    const auto opened_before = palettes_opened;
    fixture.input.dispatch_menu_command("workspace.command_menu", {}, {}, shortcuts);
    CHECK(palettes_opened == opened_before + 1);
    CHECK(fixture.ran.empty());
}

TEST_CASE("File commands ask for their own dialog and refuse while another is open", "[command-input]") {
    using kind_t = application_command_kind_t;
    command_input_fixture_t fixture;
    const command_dispatch_inputs_t inputs{{fixture.session.history, fixture.session.workspace, fixture.sink},
                                           {fixture.commands, fixture.interaction, fixture.timing_stage}};
    const auto invoke = [&](kind_t kind) {
        return invoke_project_command(kind, inputs, fixture.session.project_identity);
    };
    for (const auto kind : {kind_t::document_open, kind_t::document_save_project, kind_t::document_save_as,
                            kind_t::document_close, kind_t::app_quit})
        CHECK(invoke(kind).value().value);
    CHECK(requested_dialogs == std::vector<requested_dialog_t>{
        {.kind = WORM_UI_WORKSPACE_ACTION_OPEN_FILE, .project = 1},
        {.kind = WORM_UI_WORKSPACE_ACTION_SAVE_PROJECT, .project = 1},
        {.kind = WORM_UI_WORKSPACE_ACTION_SAVE_PROJECT, .project = 1, .save_as = true},
        {.kind = WORM_UI_WORKSPACE_ACTION_CLOSE_PROJECT, .project = 1},
        {.kind = WORM_UI_WORKSPACE_ACTION_QUIT, .project = 1}});
    CHECK_FALSE(invoke(kind_t::edit_delete));
    CHECK(fixture.posts().empty());

    dialog_open = true;
    CHECK_FALSE(invoke(kind_t::document_open).value().value);
    fixture.check_posted_once("Finish the open dialog first.");
}
} // namespace
