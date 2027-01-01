#include "../support/temporary_directory.h"
#include "sys/preferences/external_player.h"
#include "sys/preferences/options_runtime.h"
#include "sys/preferences/shortcut_editor.h"
#include "ui/frontend/frame_input.h"
#include "ui/frontend/options_view.h"
#include <wormedit/core/interaction_state.h>

#include <catch2/catch_test_macros.hpp>

using namespace wormedit;
using namespace wormedit::sys;

namespace {

const command_id_t command_id{"test.capture"};
constexpr shortcut_chord_t default_chord{.key = shortcut_key_t::s};
constexpr shortcut_chord_t captured_chord{.key = shortcut_key_t::k};

struct shortcut_editor_fixture_t {
    program_preferences_runtime_t program{.preferences = program_preferences_t::with_defaults()};
    options_runtime_t options;
    ui::options_view_t view;
    shortcut_editor_t editor;
    command_registry_t registry;
    notification_center_t center;
    notification_sink_t notifications{center};

    shortcut_editor_fixture_t() {
        REQUIRE(register_command(registry, {.definition = {
            .id = command_id, .display_name = "Capture", .localization_key = "command.test.capture",
            .default_shortcuts = {default_chord},
            .invoke = [](const command_invocation_context_t&) { return dispatch_outcome_t{.value = true}; }
        }}).value);
        open_options_category(options, program.preferences, WORM_UI_OPTIONS_INPUT);
        refill_view();
        REQUIRE(editor.handle_action({.kind = WORM_UI_OPTIONS_SHORTCUT_CAPTURE, .revision = options.revision,
                                      .shortcut_command_id = command_id.value}, options, notifications));
        refill_view();
        REQUIRE(view.shortcut_capturing);
    }

    void refill_view() {
        view.refill(options);
        editor.refill_view(view, options, registry);
    }

    void consume(std::vector<ui::shortcut_event_t>& events) {
        editor.consume_capture(events, registry, program, notifications);
    }

    void check_binding(shortcut_chord_t expected) const {
        const auto* command = find_command(registry, command_id);
        REQUIRE(command);
        CHECK(command->current_shortcuts == std::vector{expected});
    }

    auto feedback() -> notification_entry_t {
        REQUIRE(center.drain_inbox(notification_time_t{}) == 1);
        const auto entries = center.snapshot(1);
        REQUIRE(entries.size() == 1);
        return entries.front();
    }
};

} // namespace

TEST_CASE("Shortcut editor captures one chord and consumes the entire key batch", "[preferences][shortcut-editor]") {
    const auto directory = test::temporary_directory_t::from();
    REQUIRE(directory);
    shortcut_editor_fixture_t fixture;
    fixture.program.path = directory->path() / "preferences.json";
    std::vector<ui::shortcut_event_t> events{{.hid_usage = captured_chord.key}, {.hid_usage = shortcut_key_t::z}};

    fixture.consume(events);
    CHECK(events.empty());
    fixture.check_binding(captured_chord);
    CHECK(std::filesystem::is_regular_file(directory->path() / fixture.program.preferences.general.shortcut_profile_path));

    events.push_back({.hid_usage = shortcut_key_t::z});
    fixture.consume(events);
    CHECK(events.size() == 1);
    fixture.check_binding(captured_chord);
    fixture.refill_view();
    CHECK_FALSE(fixture.view.shortcut_capturing);
}

TEST_CASE("Shortcut editor cancels on Escape and reports cancellation", "[preferences][shortcut-editor]") {
    shortcut_editor_fixture_t fixture;
    std::vector<ui::shortcut_event_t> events{{.hid_usage = shortcut_key_t::escape}, {.hid_usage = captured_chord.key}};

    fixture.consume(events);
    CHECK(events.empty());
    fixture.check_binding(default_chord);
    fixture.refill_view();
    CHECK_FALSE(fixture.view.shortcut_capturing);

    const auto feedback = fixture.feedback();
    CHECK(feedback.severity == notification_severity_t::info);
    CHECK(feedback.source == notification_source_t::input);
    CHECK(feedback.message == "Shortcut change canceled.");
}

TEST_CASE("Shortcut editor drops pending capture when Options closes", "[preferences][shortcut-editor]") {
    shortcut_editor_fixture_t fixture;
    (void)apply_options_action(fixture.options, fixture.program,
        {.kind = WORM_UI_OPTIONS_CLOSE, .revision = fixture.options.revision});
    REQUIRE_FALSE(fixture.options.visible);
    fixture.refill_view();

    open_options_category(fixture.options, fixture.program.preferences, WORM_UI_OPTIONS_INPUT);
    fixture.refill_view();
    CHECK_FALSE(fixture.view.shortcut_capturing);
    std::vector<ui::shortcut_event_t> events{{.hid_usage = captured_chord.key}};
    fixture.consume(events);
    CHECK(events.size() == 1);
    fixture.check_binding(default_chord);
}

TEST_CASE("Shortcut editor drops pending capture when its row disappears", "[preferences][shortcut-editor]") {
    shortcut_editor_fixture_t fixture;
    fixture.registry.commands.clear();
    fixture.refill_view();
    CHECK_FALSE(fixture.view.shortcut_capturing);

    std::vector<ui::shortcut_event_t> events{{.hid_usage = captured_chord.key}};
    fixture.consume(events);
    CHECK(events.size() == 1);
    CHECK(fixture.center.drain_inbox(notification_time_t{}) == 0);
}

TEST_CASE("Shortcut editor retains an accepted chord if saving the profile fails", "[preferences][shortcut-editor]") {
    const auto directory = test::temporary_directory_t::from();
    REQUIRE(directory);
    shortcut_editor_fixture_t fixture;
    fixture.program.path = directory->path() / "preferences.json";
    REQUIRE(std::filesystem::create_directory(directory->path() /
                                               fixture.program.preferences.general.shortcut_profile_path));
    std::vector<ui::shortcut_event_t> events{{.hid_usage = captured_chord.key}};

    fixture.consume(events);
    fixture.check_binding(captured_chord);

    const auto feedback = fixture.feedback();
    CHECK(feedback.severity == notification_severity_t::error);
    CHECK(feedback.source == notification_source_t::system);
    CHECK(feedback.message.starts_with("Shortcut kept for this session, but the profile was not saved:"));
}

TEST_CASE("External preview finds source measures for authored and virtual cursors", "[preferences][external-player]") {
    const chart_document_t chart{
        .id = chart_id_t{1}, .source_family = format_family_t::bms, .divisions_per_standard_measure = 960,
        .measures = {{.id = measure_id_t{10}}, {.id = measure_id_t{11}}}};
    editor_interaction_state_t cursor{.chart = chart.id, .cursor = {measure_id_t{11}, 48}};
    CHECK(external_source_measure(chart, &cursor) == 1);

    cursor.virtual_bms_cursor_row = 3 * chart.divisions_per_standard_measure + 48;
    CHECK(external_source_measure(chart, &cursor) == 3);

    cursor.chart = chart_id_t{2};
    CHECK_FALSE(external_source_measure(chart, &cursor));
}
