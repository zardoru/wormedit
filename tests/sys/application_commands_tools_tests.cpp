// Select, Draw and Layer tools, hitsounds and click audition.

#include "application_commands_timing_fixture.h"
#include "application_dispatch_fixture.h"
#include "sys/app/application_command_state.h"
#include "sys/app/semantic_layer_state.h"
#include "sys/commands/application_command_dispatch.h"
#include "sys/commands/application_commands.h"
#include "sys/compose/actions/compose_audition_requests.h"
#include "sys/compose/input/compose_input.h"
#include "sys/compose/views/compose_view.h"
#include "sys/preferences/options_runtime.h"
#include "ui/compose_screen_axis.h"
#include "ui/frontend/compose_window.h"

#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/core/notifications.h>
#include <wormedit/formats/native_project.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <filesystem>
#include <optional>
#include <utility>
#include <variant>

using namespace wormedit::sys;
using namespace wormedit::application_commands_test;

namespace {
void enable_native_hitsounds(TimingInsertFixture& fixture) {
    using namespace wormedit;
    auto& history = fixture.fixture.history;
    auto& state = *fixture.compose_state;
    REQUIRE(history.document.charts.front().source_family == format_family_t::native_project);
    CHECK_FALSE(state.has_hitsound_palette(format_family_t::native_project));
    const auto revision = history.document.revision;
    fixture.invoke(application_command_kind_t::hitsound_toggle_palette);
    CHECK(state.has_hitsound_palette(format_family_t::native_project));
    REQUIRE(state.armed_hitsample);
    CHECK(history.document.revision == revision);
}

void check_native_hitsound_placement(TimingInsertFixture& fixture) {
    using namespace wormedit;
    auto& history = fixture.fixture.history;
    auto& state = *fixture.compose_state;
    const auto placed = dispatch_editor_action(history, state,
        place_tap_action_t{.position = {measure_id_t{1}, 0}});
    REQUIRE(placed.created_note);
    const auto stored = write_native_project(history.document);
    REQUIRE(stored.value);
    const auto reopened = parse_native_project(*stored.value);
    REQUIRE(reopened.value);
    CHECK(reopened.value->charts.front().find_note(*placed.created_note)->osu_hitsample ==
          state.armed_hitsample);
    CHECK(reopened.value->charts.front().find_note(object_id_t{1})->osu_hitsample->clap);
}

} // namespace

TEST_CASE("Native projects can enable hitsounds, edit notes and arm new note defaults",
          "[unit][sys][hitsound][native_project]") {
    using namespace wormedit;
    TimingInsertFixture fixture;
    enable_native_hitsounds(fixture);
    auto& history = fixture.fixture.history;
    auto& state = *fixture.compose_state;

    const auto invoke = [&](hitsound_change_t change) {
        return invoke_application_command({.kind = application_command_kind_t::hitsound_edit,
                                           .hitsound = change},
            history, fixture.workspace, fixture.compose_state, fixture.preview,
            fixture.application_state, fixture.sink);
    };
    invoke({.field = hitsound_field_t::clap});
    REQUIRE(history.document.charts.front().find_note(object_id_t{1})->osu_hitsample);
    CHECK(history.document.charts.front().find_note(object_id_t{1})->osu_hitsample->clap);
    state.clear_object_selection();
    const auto edited_revision = history.document.revision;
    invoke({.field = hitsound_field_t::whistle});
    CHECK(history.document.revision == edited_revision);
    REQUIRE(state.armed_hitsample);
    CHECK(state.armed_hitsample->whistle);
    check_native_hitsound_placement(fixture);
}

TEST_CASE("The volume normalization command turns the chart's setting on and off", "[unit][sys][hitsound]") {
    TimingInsertFixture fixture;
    enable_native_hitsounds(fixture);
    for (const bool normalized : {true, false}) {
        fixture.invoke(application_command_kind_t::hitsound_normalize_volume);
        CHECK(fixture.fixture.history.document.charts.front().normalize_hitsound_volume == normalized);
    }
}

TEST_CASE("The BPM speed command turns the chart's setting on and off unless timing is locked", "[unit][sys][bpm-speed]") {
    TimingInsertFixture fixture;
    const auto& document = fixture.fixture.history.document;
    fixture.invoke(application_command_kind_t::timing_normalize_bpm_speed);
    CHECK(document.charts.front().normalize_bpm_speed);
    fixture.application_state.project.timing_recipe.timing_locked = true;
    fixture.invoke(application_command_kind_t::timing_normalize_bpm_speed);
    CHECK(document.charts.front().normalize_bpm_speed);
    fixture.application_state.project.timing_recipe.timing_locked = false;
    fixture.invoke(application_command_kind_t::timing_normalize_bpm_speed);
    CHECK_FALSE(document.charts.front().normalize_bpm_speed);
}

namespace {
void check_paint_cell(bool downscroll, bool snap) {
    using namespace wormedit;
    TimingInsertFixture fixture;
    auto& state = *fixture.compose_state;
    state.snap_enabled = snap;
    state.viewport_height_pixels = 600;
    state.viewport_scroll_pixels = 0;
    state.pixels_per_standard_measure = 960;
    const auto& chart = fixture.fixture.history.document.charts.front();
    const auto inspected = inspect_editor_interaction(fixture.fixture.history, state);
    const auto& view = std::get<editor_interaction_view_model_t>(inspected);
    const auto built = build_editor_hit_test_index(chart, fixture.fixture.history.document.revision);
    const auto& index = std::get<editor_hit_test_index_t>(built);
    const auto target = resolve_compose_paint_cell(chart, index, view, 50,
        downscroll ? 263 : 337, 42, 48, downscroll, edit_snap_grid(chart, state));
    REQUIRE(target);
    CHECK(target->position.row == (snap ? 240 : 337));
    state.active_lane = target->lane;
    const auto placed = dispatch_editor_action(fixture.fixture.history, state,
        place_tap_action_t{target->position});
    REQUIRE(placed.document_changed);
    const auto& notes = fixture.fixture.history.document.charts.front().measures.front().notes;
    CHECK(std::ranges::any_of(notes, [&](const auto& note) { return note.position == target->position; }));
}

} // namespace

TEST_CASE("Compose paint ghost cell equals placement with snap and either scroll direction",
          "[sys][application_commands][paint-ghost]") {
    check_paint_cell(false, false);
    check_paint_cell(false, true);
    check_paint_cell(true, false);
    check_paint_cell(true, true);
}

TEST_CASE("Note kind shortcut activates paint and keeps it active when repeated", "[sys][application_commands][palette-repro]") {
    TimingInsertFixture fixture;
    const auto result = invoke_application_command(
        {.kind = application_command_kind_t::edit_note_kind, .note_kind = wormedit::note_kind_t::hold},
        fixture.fixture.history, fixture.workspace, fixture.compose_state, fixture.preview,
        fixture.application_state, fixture.sink);
    REQUIRE(result.value);
    CHECK(fixture.compose_state->armed_note_kind == wormedit::note_kind_t::hold);
    CHECK(fixture.application_state.project.compose_gesture.is_paint_tool(wormedit::sys::paint_tool_t::note));
    CHECK(invoke_application_command(
        {.kind = application_command_kind_t::edit_note_kind, .note_kind = wormedit::note_kind_t::hold},
        fixture.fixture.history, fixture.workspace, fixture.compose_state, fixture.preview,
        fixture.application_state, fixture.sink).value);
    CHECK(fixture.application_state.project.compose_gesture.is_paint_tool(wormedit::sys::paint_tool_t::note));
}

TEST_CASE("Select shortcut ends note paint without changing the armed kind", "[sys][application_commands]") {
    TimingInsertFixture fixture;
    fixture.application_state.project.compose_gesture.set_paint_tool(wormedit::sys::paint_tool_t::note);
    fixture.compose_state->armed_note_kind = wormedit::note_kind_t::hold;
    REQUIRE(fixture.invoke(application_command_kind_t::edit_tool_select).value);
    CHECK_FALSE(fixture.application_state.project.compose_gesture.is_paint_tool(wormedit::sys::paint_tool_t::note));
    CHECK(fixture.compose_state->armed_note_kind == wormedit::note_kind_t::hold);
    fixture.workspace.active_tab = wormedit::workspace_tab_t::metadata;
    CHECK_FALSE(fixture.invoke(application_command_kind_t::edit_tool_select).value);
}

TEST_CASE("Disallowed note kind leaves Select and the armed kind unchanged", "[sys][application_commands]") {
    TimingInsertFixture fixture;
    fixture.fixture.history.document.charts.front().source_family = wormedit::format_family_t::bms;
    const auto result = invoke_application_command(
        {.kind = application_command_kind_t::edit_note_kind, .note_kind = wormedit::note_kind_t::roll},
        fixture.fixture.history, fixture.workspace, fixture.compose_state, fixture.preview,
        fixture.application_state, fixture.sink);
    CHECK_FALSE(result.value);
    CHECK_FALSE(fixture.application_state.project.compose_gesture.is_paint_tool(wormedit::sys::paint_tool_t::note));
    CHECK(fixture.compose_state->armed_note_kind == wormedit::note_kind_t::tap);
}

TEST_CASE("Draw and Layer shortcuts select tools without changing the armed note kind or history",
          "[sys][application_commands][draw]") {
    TimingInsertFixture fixture;
    const auto revision = fixture.fixture.history.document.revision;
    fixture.compose_state->armed_note_kind = wormedit::note_kind_t::hold;
    require_command(fixture.invoke(application_command_kind_t::edit_tool_draw).value);
    check_command(fixture.application_state.project.compose_gesture.is_paint_tool(wormedit::sys::paint_tool_t::note));
    check_command(!fixture.application_state.project.compose_gesture.is_paint_tool(wormedit::sys::paint_tool_t::semantic_layer));
    check_command(!fixture.invoke(application_command_kind_t::edit_tool_layer).value);
    check_command(fixture.application_state.project.compose_gesture.is_paint_tool(wormedit::sys::paint_tool_t::note));
    fixture.fixture.history.document.charts.front().semantic_layers = {
        {.id = wormedit::layer_id_t{7}, .name = "Brush"}};
    fixture.application_state.project.semantic_layer->semantic_layer_target = wormedit::layer_id_t{7};
    require_command(fixture.invoke(application_command_kind_t::edit_tool_layer).value);
    check_command(!fixture.application_state.project.compose_gesture.is_paint_tool(wormedit::sys::paint_tool_t::note));
    check_command(fixture.application_state.project.compose_gesture.is_paint_tool(wormedit::sys::paint_tool_t::semantic_layer));
    require_command(fixture.invoke(application_command_kind_t::edit_tool_select).value);
    check_command(!fixture.application_state.project.compose_gesture.is_paint_tool(wormedit::sys::paint_tool_t::semantic_layer));
    check_command(fixture.compose_state->armed_note_kind == wormedit::note_kind_t::hold);
    check_command(fixture.fixture.history.document.revision == revision);
    check_command(fixture.fixture.history.undo.empty());
}

TEST_CASE("Drawing and keysound painting arm osu hitsounds without editing selected notes",
          "[unit][sys][resource-paint]") {
    using namespace wormedit;
    TimingInsertFixture fixture;
    enable_native_hitsounds(fixture);
    const auto original = write_native_project(fixture.fixture.history.document).value;
    fixture.compose_state->set_selected_notes({fixture.fixture.history.document.charts.front().measures.front().notes.front().id});
    const auto tool = GENERATE(application_command_kind_t::audio_paint_hitsound, application_command_kind_t::edit_tool_draw);
    require_command(fixture.invoke(tool).value);
    const auto edited = invoke_application_command(
        {.kind = application_command_kind_t::hitsound_edit, .hitsound = hitsound_change_t{.field = hitsound_field_t::clap}},
        fixture.fixture.history, fixture.workspace, fixture.compose_state, fixture.preview,
        fixture.application_state, fixture.sink);
    require_command(edited.value);
    CHECK(fixture.compose_state->armed_hitsample->clap);
    CHECK(write_native_project(fixture.fixture.history.document).value == original);
    CHECK(fixture.fixture.history.undo.empty());
    require_command(fixture.invoke(application_command_kind_t::edit_tool_select).value);
    CHECK_FALSE(fixture.application_state.project.compose_gesture.is_paint_tool(wormedit::sys::paint_tool_t::resource));
}

TEST_CASE("Draw shortcut rejects a retained interaction without editable chart geometry",
          "[sys][application_commands][draw]") {
    TimingInsertFixture fixture;
    auto& history = fixture.fixture.history;
    history.document.charts.front().lane_layouts.clear();
    const auto revision = history.document.revision;
    check_command(!fixture.invoke(application_command_kind_t::edit_tool_draw).value);
    check_command(!fixture.application_state.project.compose_gesture.is_paint_tool(wormedit::sys::paint_tool_t::note));
    check_command(history.document.revision == revision);
    check_command(history.undo.empty());
    check_command(fixture.latest_message() ==
                             "Draw and Layer require editable chart geometry.");
}

namespace {
// Placement audition needs the compose input path, which only the frame-timing executable links.
auto click_audition_song() -> wormedit::song_document_t {
    using namespace wormedit;
    song_document_t song;
    song.id = song_id_t{1};
    song.revision = 1;
    chart_document_t chart;
    chart.id = chart_id_t{1};
    chart.divisions_per_standard_measure = 960;
    chart.lane_layouts = {{.id = object_id_t{1}, .position = {measure_id_t{1}, 0},
        .layout = {.profile_id = "click-audition", .display_name = "Click audition",
                   .lanes = {{.id = lane_id_t{1}, .name = "Key", .role = lane_role_t::playable}}}}};
    chart.bpms = {{.id = object_id_t{2}, .position = {measure_id_t{1}, 0},
                   .beats_per_minute = {120, 1}}};
    measure_chunk_t measure;
    measure.id = measure_id_t{1};
    chart.measures.push_back(std::move(measure));
    song.charts.push_back(std::move(chart));
    return song;
}

// Clicking empty playable space in note paint mode places one note; it auditions only when enabled.
void check_placement_audition(bool enabled) {
    using namespace wormedit;
    document_history_t history{document_history_t::from(click_audition_song())};
    auto binding = workspace_controller_t::from(history);
    REQUIRE(binding.value.has_value());
    binding.value->active_tab = workspace_tab_t::compose;
    binding.value->selected_chart = chart_id_t{1};
    compose_scene_cache_t cache;
    application_command_state_t application;
    application.preferences.editor_preferences.audition_on_click = enabled;
    application.project.compose_gesture.set_paint_tool(wormedit::sys::paint_tool_t::note);
    std::optional<editor_interaction_state_t> interaction;
    frontend_workspace_view_t flattened;
    flattened.view.compose.visible = true;
    populate_compose_view(flattened, history, *binding.value, cache, 1280, 980, interaction,
                          application, nullptr);
    REQUIRE(flattened.view.compose.scene_available);
    REQUIRE(interaction.has_value());
    interaction->armed_hitsample = osu_hitsample_t{.clap = true};
    const auto& compose = flattened.view.compose;
    const auto& chart = history.document.charts.front();
    const local_position_t position{chart.measures.front().id, 240};
    const auto view = inspect_editor_interaction(history, *interaction);
    const auto y = editor_position_y_pixels(chart, std::get<editor_interaction_view_model_t>(view), position);
    REQUIRE(y.has_value());
    wormedit::ui::frame_input_t input{};
    wormedit::ui::compose_request_t request{};
    wormedit::ui::request_stamp_t stamp{.chart_id = interaction->chart,
                                        .project_id = {},
                                        .document_revision = history.document.revision};
    wormedit::ui::audio_offset_drag_request_t audio_offset_drag{};
    input.shortcuts.window_focused = true;
    input.compose_input_viewport_width_pixels = compose.viewport_width_pixels;
    input.compose_inputs.resize(1);
    input.compose_inputs[0] = {.kind = WORM_UI_COMPOSE_INPUT_POINTER_CLICK,
        .x_pixels = compose.playable_field_left_pixels + 20,
        .y_pixels = wormedit::ui::compose_source_y(*y, interaction->viewport_height_pixels,
            compose_field_downscroll(chart, application.preferences.editor_preferences))};
    viewport_input_controller_t viewport;
    editor_navigation_input_controller_t navigation;
    auto notifications = notification_sink_t::muted();
    const compose_input_inputs_t environment{
        .document = {.history = history, .workspace = *binding.value, .notifications = notifications,
                     .auditions = &application.project.auditions},
        .commands = application, .controls = {cache, viewport, navigation}};
    wormedit::ui::compose_input_window_t window{input, request, stamp, audio_offset_drag};
    (void)dispatch_compose_input_action(window, environment, *interaction, 0.016, false);
    REQUIRE(history.document.charts.front().measures.front().notes.size() == 1);
    CHECK(application.project.auditions.has_pending_request() == enabled);
}

} // namespace

TEST_CASE("Placement auditions the placed note only while click audition is on",
          "[sys][application_commands][audition]") {
    check_placement_audition(false);
    check_placement_audition(true);
}

TEST_CASE("Click audition command flips the preference through the program save path",
          "[sys][application_commands][audition]") {
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / "wormedit-t268-click-audition";
    fs::create_directories(dir);
    program_preferences_runtime_t program;
    program.path = dir / "preferences.json";
    bool enabled = program.preferences.editor.audition_on_click;
    REQUIRE(enabled);
    CHECK(toggle_editor_preference(program, &wormedit::editor_preferences_t::audition_on_click, enabled).empty());
    CHECK(!enabled);
    CHECK(!program.preferences.editor.audition_on_click);
    CHECK(fs::exists(program.path));
    CHECK(toggle_editor_preference(program, &wormedit::editor_preferences_t::audition_on_click, enabled).empty());
    CHECK(enabled);
    CHECK(program.preferences.editor.audition_on_click);
    fs::remove_all(dir);
}

namespace {
void check_playback_preference(bool condition) { CHECK(condition); }

} // namespace

TEST_CASE("Playback hitsound monitoring persists independently from click audition",
          "[sys][application_commands][audition]") {
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() / "wormedit-playback-hitsound-preference";
    fs::create_directories(dir);
    program_preferences_runtime_t program;
    program.path = dir / "preferences.json";
    bool enabled = program.preferences.editor.audition_on_playback;
    REQUIRE(enabled);
    check_playback_preference(toggle_editor_preference(program, &wormedit::editor_preferences_t::audition_on_playback, enabled).empty());
    check_playback_preference(!enabled);
    check_playback_preference(program.preferences.editor.audition_on_click);
    const auto stored = wormedit::load_program_preferences(program.path);
    check_playback_preference(!stored.contents.preferences.editor.audition_on_playback);
    check_playback_preference(stored.contents.preferences.editor.audition_on_click);
    check_playback_preference(toggle_editor_preference(program, &wormedit::editor_preferences_t::audition_on_playback, enabled).empty());
    check_playback_preference(enabled);
    fs::remove_all(dir);
}
