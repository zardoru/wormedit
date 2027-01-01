#include "../source_root.h"
#include "nuklear_event_harness.h"
#include "nuklear_event_steps.h"
#include "ui/frontend/options_view.h"
#include "ui/nuklear/app/frontend_compose_input.h"
#include "ui/nuklear/compose/compose_state.h"
#include "ui/nuklear/render/theme.h"
#include <wormedit/core/command.h>
#include <wormedit/core/lane_profiles.h>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <source_location>
#include <string>
#include <string_view>
#include <utility>

using namespace wormedit::test;
using namespace wormedit;
using namespace wormedit::sys;

namespace {
auto scope_dock_field_left(int width, bool with_branches, bool right_dock = true) -> std::pair<float, int> {
    nuklear_event_harness_t harness{width, 900};
    REQUIRE(harness.ready());
    auto& view = harness.view().compose;
    view.bms_program.available = with_branches;
    auto& docks = worm_ui_nuklear_compose_state().dock_layout;
    docks.branch_panel_visible = true;
    docks.layout.show(wormedit::dock_panel_t::inspector, right_dock);
    docks.layout.show(wormedit::dock_panel_t::sounds, right_dock);
    (void)harness.frame();
    wormedit::ui::testing_rect_view_t rect{};
    REQUIRE(worm_ui_frontend_compose_viewport_for_testing(&rect));
    return {rect.x, worm_ui_frontend_compose_left_dock_pixels()};
}
}

TEST_CASE("BMS branch dock keeps scope authoring available on a narrow window",
          "[frontend-state][event-harness][bms-branch]") {
    const auto plain = scope_dock_field_left(1280, false);
    const auto docked = scope_dock_field_left(1280, true);
    CHECK(plain.second == 0);
    CHECK(docked.second > 0);
    CHECK(docked.first >= plain.first + static_cast<float>(docked.second) - 1.0f);
    // On a narrow window the branch panel yields to the right dock and returns once the dock is hidden.
    CHECK(scope_dock_field_left(800, true).second == 0);
    CHECK(scope_dock_field_left(800, true, false).second > 0);
}

namespace {
void check_keysound_edit_action(const wormedit::ui::options_action_t& edited) {
    CHECK(edited.kind == WORM_UI_OPTIONS_EDIT_FIELD);
    CHECK(edited.field == WORM_UI_OPTIONS_FIELD_KEYSOUND_MEMORY);
    CHECK(edited.integer == 513);
}
}
TEST_CASE("Options Audio exposes and edits the keysound memory field", "[options][budget][event-harness]") {
    nuklear_event_harness_t harness{1280, 900};
    *harness.view().options = {.visible = true, .revision = 91, .category = WORM_UI_OPTIONS_AUDIO,
        .keysound_budget_mib = 512, .theme = "", .shortcut_profile_path = "", .status = ""};
    (void)harness.frame();
    // Memory follows the device/mix controls; scroll the actual Options page to its lower fields.
    SDL_Event wheel{};
    wheel.type = SDL_EVENT_MOUSE_WHEEL;
    wheel.wheel.y = -12;
    wheel.wheel.mouse_x = 850;
    wheel.wheel.mouse_y = 450;
    (void)harness.frame(std::array{mouse_motion(850, 450), wheel});
    (void)harness.frame();
    const auto label = harness.drawn_text_center("Keysound memory (MiB)");
    REQUIRE(label);
    const auto value = harness.drawn_text_center("512");
    REQUIRE(value);
    const auto clicks = click_at(harness, value->first + 28, value->second);
    const auto edited = std::ranges::find_if(clicks, [](const auto& frame) {
        return frame.get().options.kind == WORM_UI_OPTIONS_EDIT_FIELD;
    });
    REQUIRE(edited != clicks.end());
    check_keysound_edit_action(edited->get().options);
}

TEST_CASE("Input shortcuts page lists rows and Change requests a capture", "[options][shortcuts][event-harness]") {
    nuklear_event_harness_t harness{1280, 900};
    static const wormedit::ui::shortcut_row_view_t rows[]{{"play", "Play", "Space", false}, {"undo", "Undo", "Ctrl+Z", true}};
    *harness.view().options = {.visible = true, .revision = 33, .category = WORM_UI_OPTIONS_INPUT,
        .theme = "", .shortcut_profile_path = "", .status = "",
        .shortcut_rows = {std::begin(rows), std::end(rows)}};
    (void)harness.frame();
    REQUIRE(harness.drawn_text_center("Undo"));
    REQUIRE(harness.drawn_text_center("Ctrl+Z  (conflict)"));
    // Rows draw top to bottom, so the last "Change" label belongs to the second row.
    const auto change = harness.drawn_text_center("Change");
    REQUIRE(change);
    const auto clicks = click_at(harness, change->first, change->second);
    const auto requested = std::ranges::find_if(clicks, [](const auto& frame) {
        return frame.get().options.kind == WORM_UI_OPTIONS_SHORTCUT_CAPTURE;
    });
    REQUIRE(requested != clicks.end());
    CHECK(requested->get().options.shortcut_command_id == "undo");
}

TEST_CASE("Key presses during a shortcut capture reach the frame's shortcut events", "[options][shortcuts][event-harness]") {
    nuklear_event_harness_t harness{1280, 900};
    static const wormedit::ui::shortcut_row_view_t rows[]{{"play", "Play", "Space", false}};
    *harness.view().options = {.visible = true, .revision = 34, .category = WORM_UI_OPTIONS_INPUT,
        .theme = "", .shortcut_profile_path = "", .status = "",
        .shortcut_rows = {std::begin(rows), std::end(rows)}, .shortcut_capturing = true, .shortcut_capture_command_id = "play"};
    (void)harness.frame();
    REQUIRE(harness.drawn_text_center("Press a chord..."));
    const auto press = key_event(SDL_EVENT_KEY_DOWN, SDLK_K, SDL_SCANCODE_K);
    const std::array<SDL_Event, 1> events{press};
    const auto snapshot = harness.frame(events);
    REQUIRE(snapshot.get().input.shortcuts.events.size() == 1);
    CHECK(snapshot.get().input.shortcuts.events[0].hid_usage == static_cast<wormedit::shortcut_key_t>(0x0e));
}

TEST_CASE("Appearance field colors picker emits the selected scheme as a typed draft edit",
          "[theme][options][event-harness]") {
    using namespace wormedit::ui::theme;
    load(test_source_root()/"assets/themes");
    nuklear_event_harness_t harness{1280,900};
    *harness.view().options={.visible=true,.revision=92,.category=WORM_UI_OPTIONS_DISPLAY,
        .field_scheme="wormedit",.theme="",.shortcut_profile_path="",.status=""};
    (void)harness.frame();
    REQUIRE(harness.drawn_text_center("Default field skin"));
    const auto picker=harness.drawn_text_center("Wormedit");
    REQUIRE(picker);
    (void)click_at(harness,picker->first,picker->second);
    const auto choice=harness.drawn_text_center("iBMSC · IIDX");
    REQUIRE(choice);
    const auto clicks=click_at(harness,choice->first,choice->second);
    const auto edited=std::ranges::find_if(clicks,[](const auto& frame) {
        return frame.get().options.kind==WORM_UI_OPTIONS_EDIT_FIELD;
    });
    REQUIRE(edited!=clicks.end());
    CHECK(edited->get().options.field==WORM_UI_OPTIONS_FIELD_FIELD_SCHEME);
    CHECK(std::string(edited->get().options.text)=="ibmsc-iidx");
    CHECK(edited->get().options.revision==92);
    CHECK(field_scheme_id()=="wormedit");
}

namespace {

struct external_player_fixture_t {
    nuklear_event_harness_t harness{1280, 900};
    std::array<wormedit::ui::external_player_definition_view_t, 2> players{{
        {"Alpha", "/usr/bin/alpha", "--start", "--here <measure>", "--stop"},
        {"Beta", "/usr/bin/beta", "", "", ""}}};
    external_player_fixture_t() {
        REQUIRE(harness.ready());
        *harness.view().options = {.visible = true, .revision = 3, .category = WORM_UI_OPTIONS_PLAYERS,
            .changed = true, .can_apply = true, .players = {players.begin(), players.end()}, .selected_player = 0};
        (void)harness.frame();
        (void)harness.frame();
    }
    // The first Options action across the frames of a gesture.
    static auto action_of(const std::vector<workspace_action_snapshot_t>& frames)
        -> std::optional<wormedit::ui::options_action_t> {
        for (const auto& frame : frames)
            if (frame.get().options.kind != WORM_UI_OPTIONS_NONE)
                return frame.get().options;
        return std::nullopt;
    }
    auto click_label(const char* label) {
        const auto center = harness.drawn_text_center(label);
        REQUIRE(center);
        return click_at(harness, center->first, center->second);
    }
};

} // namespace

TEST_CASE("External player preferences dialog keeps every action",
          "[frontend-state][event-harness][dialog][external-player]") {
    {
        external_player_fixture_t f;
        const auto& text = f.harness.drawn_text();
        CHECK(text.find("Player or wrapper path") != std::string::npos);
        CHECK(text.find("Templates:") == std::string::npos);
        const auto saved = external_player_fixture_t::action_of(f.click_label("Apply all"));
        REQUIRE(saved);
        CHECK(saved->kind == WORM_UI_OPTIONS_APPLY);
        CHECK(saved->category == WORM_UI_OPTIONS_PLAYERS);
        CHECK(saved->revision == 3);
    }
    {
        external_player_fixture_t f;
        const auto added = external_player_fixture_t::action_of(f.click_label("Add"));
        REQUIRE(added);
        CHECK(added->field == WORM_UI_OPTIONS_FIELD_PLAYER_ADD);
    }
    {
        external_player_fixture_t f;
        const auto removed = external_player_fixture_t::action_of(f.click_label("Remove"));
        REQUIRE(removed);
        CHECK(removed->field == WORM_UI_OPTIONS_FIELD_PLAYER_REMOVE);
    }
    {
        external_player_fixture_t f;
        const auto closed = external_player_fixture_t::action_of(f.click_label("Close"));
        REQUIRE(closed);
        CHECK(closed->kind == WORM_UI_OPTIONS_CLOSE);
    }
    {
        external_player_fixture_t f;
        const auto selected = external_player_fixture_t::action_of(f.click_label("Beta"));
        REQUIRE(selected);
        CHECK(selected->field == WORM_UI_OPTIONS_FIELD_PLAYER_SELECTED);
        CHECK(selected->player_index == 1);
    }
}

namespace {

struct project_modal_fixture_t {
    nuklear_event_harness_t harness{1280, 900};
    explicit project_modal_fixture_t(const char* audio_path) {
        REQUIRE(harness.ready());
        harness.view().pending_new_project_audio_path = audio_path;
        (void)harness.frame();
        (void)harness.frame();
        (void)harness.frame();
    }
    auto click_button(const char* label) {
        const auto center = harness.drawn_text_center(label);
        REQUIRE(center);
        return click_at(harness, center->first, center->second);
    }
    static auto kind_of(const std::vector<workspace_action_snapshot_t>& frames) -> WormUiWorkspaceActionKind {
        for (const auto& frame : frames)
            if (frame.get().kind != WORM_UI_WORKSPACE_ACTION_NONE) return frame.get().kind;
        return WORM_UI_WORKSPACE_ACTION_NONE;
    }
};

} // namespace

TEST_CASE("Create project dialog keeps its actions and drops the repeated prompt",
          "[frontend-state][event-harness][dialog][project-modal]") {
    {
        project_modal_fixture_t f{"/music/song.ogg"};
        const auto& text = f.harness.drawn_text();
        CHECK(text.find("Import audio as a new project?") != std::string::npos);
        CHECK(text.find("/music/song.ogg") != std::string::npos);
        CHECK(text.find("Choose the initial chart layout") == std::string::npos);
        const auto frames = f.click_button("Create project");
        CHECK(project_modal_fixture_t::kind_of(frames) == WORM_UI_WORKSPACE_ACTION_NEW_PROJECT);
        for (const auto& frame : frames)
            if (frame.get().kind == WORM_UI_WORKSPACE_ACTION_NEW_PROJECT) {
                CHECK(std::string(frame.get().project_open.path) == "/music/song.ogg");
                CHECK(std::string_view{frame.get().project_open.layout_id} == "osu-mania-4k");
            }
    }
    {
        project_modal_fixture_t f{"/music/song.ogg"};
        CHECK(project_modal_fixture_t::kind_of(f.click_button("Cancel")) ==
              WORM_UI_WORKSPACE_ACTION_CANCEL_AUDIO_PROJECT);
    }
    {
        project_modal_fixture_t f{"/music/song.ogg"};
        const auto escape = key_event(SDL_EVENT_KEY_DOWN, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE);
        CHECK(project_modal_fixture_t::kind_of({f.harness.frame(std::span{&escape, 1})}) ==
              WORM_UI_WORKSPACE_ACTION_CANCEL_AUDIO_PROJECT);
    }
    {
        project_modal_fixture_t f{"/music/song.ogg"};
        const auto enter = key_event(SDL_EVENT_KEY_DOWN, SDLK_RETURN, SDL_SCANCODE_RETURN);
        CHECK(project_modal_fixture_t::kind_of({f.harness.frame(std::span{&enter, 1})}) ==
              WORM_UI_WORKSPACE_ACTION_NEW_PROJECT);
    }
}

namespace {
void show_bms_import_dialog(nuklear_event_harness_t& harness, std::string_view path) {
    REQUIRE(harness.ready());
    harness.view().pending_bms_encoding_path = path;
    (void)harness.frame();
    (void)harness.frame();
    (void)harness.frame();
}
void check_bms_import(bool condition, std::source_location where = std::source_location::current()) {
    INFO("BMS import assertion at " << where.line());
    CHECK(condition);
}
}

TEST_CASE("BMS text encoding dialog keeps its actions and drops the repeated prompt",
          "[frontend-state][event-harness][dialog][project-modal]") {
    const auto make = [](nuklear_event_harness_t& harness) {
        show_bms_import_dialog(harness, "/charts/song.bms");
    };
    {
        nuklear_event_harness_t harness{1280, 900};
        make(harness);
        const auto& text = harness.drawn_text();
        CHECK(text.find("BMS text encoding") != std::string::npos);
        CHECK(text.find("/charts/song.bms") != std::string::npos);
        CHECK(text.find("Choose the BMS text encoding") == std::string::npos);
        const auto open = harness.drawn_text_center("Open chart");
        REQUIRE(open);
        const auto frames = click_at(harness, open->first, open->second);
        bool opened = false;
        for (const auto& frame : frames)
            if (frame.get().kind == WORM_UI_WORKSPACE_ACTION_OPEN_FILE) {
                opened = true;
                CHECK(std::string(frame.get().project_open.path) == "/charts/song.bms");
                CHECK(frame.get().project_open.encoding_id == wormedit::text_encoding_t::utf8);
            }
        CHECK(opened);
    }
    {
        nuklear_event_harness_t harness{1280, 900};
        make(harness);
        const auto cancel = harness.drawn_text_center("Cancel");
        REQUIRE(cancel);
        bool canceled = false;
        for (const auto& frame : click_at(harness, cancel->first, cancel->second))
            canceled |= frame.get().kind == WORM_UI_WORKSPACE_ACTION_CANCEL_BMS_ENCODING;
        CHECK(canceled);
    }
    {
        nuklear_event_harness_t harness{1280, 900};
        make(harness);
        const auto escape = key_event(SDL_EVENT_KEY_DOWN, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE);
        CHECK(harness.frame(std::span{&escape, 1}).get().kind == WORM_UI_WORKSPACE_ACTION_CANCEL_BMS_ENCODING);
    }
}

namespace {

struct chart_import_fixture_t {
    nuklear_event_harness_t harness{1280, 900};
    std::array<wormedit::ui::chart_import_row_view_t, 2> rows{{
        {.chart_id = wormedit::chart_id_t{31}, .label = "Hard · StepMania · 412 notes", .selected = false},
        {.chart_id = wormedit::chart_id_t{32}, .label = "Easy · StepMania · 120 notes", .selected = true}}};
    explicit chart_import_fixture_t(bool can_import = true, const char* error = "") {
        REQUIRE(harness.ready());
        auto& view = harness.view().chart_import;
        view.visible = true;
        view.path = "/charts/song.sm";
        view.error = error;
        view.rows.assign(rows.begin(), rows.end());
        view.summary = "1 sounds reused · 2 added · 1 missing";
        view.notes = {"Missing file: hat.wav",
            "Easy: starts at 120 BPM, the song's chart starts at 150"};
        view.can_import = can_import;
        view.document_revision = 7;
        (void)harness.frame();
        (void)harness.frame();
        (void)harness.frame();
    }
    static auto action_of(const std::vector<workspace_action_snapshot_t>& frames)
        -> std::optional<wormedit::ui::chart_import_action_t> {
        for (const auto& frame : frames)
            if (frame.get().chart_import.kind != WORM_UI_CHART_IMPORT_NONE) return frame.get().chart_import;
        return std::nullopt;
    }
    auto click_label(const char* label) {
        const auto center = harness.drawn_text_center(label);
        REQUIRE(center);
        return click_at(harness, center->first, center->second);
    }
};

} // namespace

TEST_CASE("Import chart dialog shows the difficulties, resource summary and timing notes",
          "[frontend-state][event-harness][dialog][chart-import]") {
    chart_import_fixture_t f;
    const auto& text = f.harness.drawn_text();
    CHECK(text.find("Import chart") != std::string::npos);
    CHECK(text.find("Hard · StepMania · 412 notes") != std::string::npos);
    CHECK(text.find("1 sounds reused · 2 added · 1 missing") != std::string::npos);
    CHECK(text.find("Missing file: hat.wav") != std::string::npos);
    CHECK(text.find("starts at 120 BPM") != std::string::npos);
    CHECK(text.find("/charts/song.sm") != std::string::npos);
}

TEST_CASE("Import chart dialog emits toggle, read, import and cancel actions",
          "[frontend-state][event-harness][dialog][chart-import]") {
    {
        chart_import_fixture_t f;
        const auto toggled = chart_import_fixture_t::action_of(f.click_label("Hard · StepMania · 412 notes"));
        REQUIRE(toggled);
        CHECK(toggled->kind == WORM_UI_CHART_IMPORT_TOGGLE);
        CHECK(toggled->chart_id == wormedit::chart_id_t{31});
    }
    {
        chart_import_fixture_t f;
        const auto frames = f.click_label("Read");
        const auto read = chart_import_fixture_t::action_of(frames);
        REQUIRE(read);
        CHECK(read->kind == WORM_UI_CHART_IMPORT_LOAD);
        for (const auto& frame : frames)
            if (frame.get().chart_import.kind == WORM_UI_CHART_IMPORT_LOAD)
                CHECK(std::string(frame.get().project_open.path) == "/charts/song.sm");
    }
    {
        chart_import_fixture_t f;
        const auto imported = chart_import_fixture_t::action_of(f.click_label("Import"));
        REQUIRE(imported);
        CHECK(imported->kind == WORM_UI_CHART_IMPORT_CONFIRM);
        CHECK(imported->document_revision == 7);
    }
    {
        chart_import_fixture_t f;
        const auto canceled = chart_import_fixture_t::action_of(f.click_label("Cancel"));
        REQUIRE(canceled);
        CHECK(canceled->kind == WORM_UI_CHART_IMPORT_CANCEL);
    }
    {
        chart_import_fixture_t f;
        const auto escape = key_event(SDL_EVENT_KEY_DOWN, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE);
        const auto canceled = chart_import_fixture_t::action_of({f.harness.frame(std::span{&escape, 1})});
        REQUIRE(canceled);
        CHECK(canceled->kind == WORM_UI_CHART_IMPORT_CANCEL);
    }
}

TEST_CASE("Import chart dialog cannot import until a difficulty is ticked and shows read errors",
          "[frontend-state][event-harness][dialog][chart-import]") {
    chart_import_fixture_t f{false, "The file contains no charts."};
    CHECK(f.harness.drawn_text().find("The file contains no charts.") != std::string::npos);
    CHECK_FALSE(chart_import_fixture_t::action_of(f.click_label("Import")));
}

TEST_CASE("Appearance scratch dropdown emits a typed independent stage override", "[options][scratch-presentation][event-harness]") {
    nuklear_event_harness_t harness{1280, 900};
    *harness.view().options = {.visible = true, .revision = 93, .category = WORM_UI_OPTIONS_DISPLAY,
        .p1_scratch_position = 1, .p2_scratch_position = 0,
        .field_scheme = "wormedit", .theme = "", .shortcut_profile_path = "", .status = ""};
    (void)harness.frame();
    // The Appearance page has group breaks now, so the scratch rows start below the first view:
    // scroll the page one notch at a time until they are drawn.
    const auto scratch_rows_visible = [&] {
        return harness.drawn_text_center("Single / P1 scratch position").has_value() &&
               harness.drawn_text_center("P2 scratch position").has_value() &&
               harness.drawn_text_center("Chart layout").has_value();
    };
    for (int notch = 0; notch < 12 && !scratch_rows_visible(); ++notch) {
        SDL_Event hover{};
        hover.type = SDL_EVENT_MOUSE_MOTION;
        hover.motion.x = 700.0f;
        hover.motion.y = 450.0f;
        SDL_Event scroll{};
        scroll.type = SDL_EVENT_MOUSE_WHEEL;
        scroll.wheel.type = SDL_EVENT_MOUSE_WHEEL;
        scroll.wheel.y = -1.0f;
        scroll.wheel.mouse_x = 700.0f;
        scroll.wheel.mouse_y = 450.0f;
        (void)harness.frame(std::array{hover, scroll});
        (void)harness.frame();
    }
    REQUIRE(harness.drawn_text_center("Single / P1 scratch position"));
    REQUIRE(harness.drawn_text_center("P2 scratch position"));
    const auto picker = harness.drawn_text_center("Chart layout");
    REQUIRE(picker);
    (void)click_at(harness, picker->first, picker->second);
    const auto choice = harness.drawn_text_center("Right");
    REQUIRE(choice);
    const auto clicks = click_at(harness, choice->first, choice->second);
    const auto edited = std::ranges::find_if(clicks, [](const auto& frame) {
        return frame.get().options.kind == WORM_UI_OPTIONS_EDIT_FIELD;
    });
    REQUIRE(edited != clicks.end());
    expect_lane_key(edited->get().options.field == WORM_UI_OPTIONS_FIELD_P1_SCRATCH_POSITION);
    expect_lane_key(edited->get().options.integer == 3);
    expect_lane_key(edited->get().options.revision == 93);
}

TEST_CASE("Options expands its settings and anchors actions when resized",
          "[options][dialog][resize][event-harness]") {
    nuklear_event_harness_t harness{1600, 1000};
    *harness.view().options = {.visible = true, .revision = 94, .category = WORM_UI_OPTIONS_EDITOR,
        .theme = "", .shortcut_profile_path = "", .status = ""};
    (void)harness.frame();
    (void)harness.frame();
    wormedit::ui::testing_rect_view_t before{};
    REQUIRE(worm_ui_frontend_window_bounds_for_testing("Options", &before));
    const auto close = harness.drawn_text_center("Close");
    REQUIRE(close);
    CHECK_FALSE(harness.drawn_text_center("Minimap click moves paused playhead"));
    const auto editor_rows_visible = [&] {
        int count = 0;
        for (const auto* row : {"Play sounds on note clicks", "Default snap denominator", "When a move lands on a note",
                                "Invert field scroll wheel", "Following anchor (%)", "Show note-kind palette",
                                "Show lane legend", "Area-band opacity (0–255)", "Minimap click moves paused playhead"})
            count += harness.drawn_text_center(row).has_value() ? 1 : 0;
        return count;
    };
    const auto visible_before = editor_rows_visible();
    const auto x = before.x + before.width - 5;
    const auto y = before.y + before.height - 5;
    SDL_Event motion{};
    motion.type = SDL_EVENT_MOUSE_MOTION;
    motion.motion.x = x;
    motion.motion.y = y;
    SDL_Event button{};
    button.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    button.button.button = SDL_BUTTON_LEFT;
    button.button.down = true;
    button.button.x = x;
    button.button.y = y;
    (void)harness.frame(std::array{motion, button});
    motion.motion.x += 240;
    motion.motion.y += 220;
    motion.motion.state = SDL_BUTTON_LMASK;
    (void)harness.frame(std::array{motion});
    button.type = SDL_EVENT_MOUSE_BUTTON_UP;
    button.button.down = false;
    button.button.x = motion.motion.x;
    button.button.y = motion.motion.y;
    (void)harness.frame(std::array{button});
    (void)harness.frame();
    wormedit::ui::testing_rect_view_t after{};
    REQUIRE(worm_ui_frontend_window_bounds_for_testing("Options", &after));
    const auto moved_close = harness.drawn_text_center("Close");
    REQUIRE(moved_close);
    expect_lane_key(after.width > before.width + 200);
    expect_lane_key(after.height > before.height + 150);
    expect_lane_key(std::abs((moved_close->second - close->second) - (after.height - before.height)) < 2);
    expect_lane_key(std::abs(after.y + after.height - moved_close->second - 30) < 3);
    const auto visible_after = editor_rows_visible();
    // Growing the window shows more of the page than before.
    expect_lane_key(visible_after > visible_before);
}

namespace {
void drag_options_header(nuklear_event_harness_t& harness, float dx, float dy) {
    const auto title = harness.drawn_text_center("Options");
    REQUIRE(title);
    const auto [x, y] = *title;
    (void)harness.frame(std::array{mouse_motion(x, y), mouse_button(true, x, y)});
    (void)harness.frame(std::array{mouse_motion(x + dx, y + dy)});
    (void)harness.frame(std::array{mouse_button(false, x + dx, y + dy)});
    (void)harness.frame();
}
}

TEST_CASE("Options custom grippy header moves the tool and preserves its close action",
          "[options][dialog][options-drag][event-harness]") {
    nuklear_event_harness_t harness{1600, 1000};
    *harness.view().options = {.visible = true, .revision = 94, .category = WORM_UI_OPTIONS_EDITOR,
        .theme = "", .shortcut_profile_path = "", .status = ""};
    (void)harness.frame();
    (void)harness.frame();
    wormedit::ui::testing_rect_view_t before{};
    REQUIRE(worm_ui_frontend_window_bounds_for_testing("Options", &before));
    wormedit::ui::testing_rect_view_t backdrop{};
    REQUIRE(worm_ui_frontend_window_bounds_for_testing("Options##dialog-backdrop", &backdrop));
    expect_lane_key(backdrop.x == 0 && backdrop.y == 0);
    expect_lane_key(backdrop.width == 1600 && backdrop.height == 1000);
    drag_options_header(harness, 80, 45);
    wormedit::ui::testing_rect_view_t after{};
    REQUIRE(worm_ui_frontend_window_bounds_for_testing("Options", &after));
    expect_lane_key(std::abs(after.x - before.x - 80) < 1);
    expect_lane_key(std::abs(after.y - before.y - 45) < 1);
    expect_lane_key(after.width == before.width && after.height == before.height);
    const auto close = harness.drawn_text_center("Close");
    REQUIRE(close);
    bool closed = false;
    for (const auto& frame : click_at(harness, close->first, close->second))
        closed = closed || frame.get().options.kind == WORM_UI_OPTIONS_CLOSE;
    expect_lane_key(closed);
}

TEST_CASE("Options header movement cancels on focus loss and while hidden",
          "[options][dialog][options-drag][event-harness]") {
    for (const auto lose_focus : {true, false}) {
        nuklear_event_harness_t harness{1600, 1000};
        *harness.view().options = {.visible = true, .revision = 94, .category = WORM_UI_OPTIONS_EDITOR,
            .theme = "", .shortcut_profile_path = "", .status = ""};
        (void)harness.frame();
        (void)harness.frame();
        const auto title = harness.drawn_text_center("Options");
        REQUIRE(title);
        const auto [x, y] = *title;
        (void)harness.frame(std::array{mouse_motion(x, y), mouse_button(true, x, y)});
        wormedit::ui::testing_rect_view_t before{};
        REQUIRE(worm_ui_frontend_window_bounds_for_testing("Options", &before));
        if (lose_focus) {
            SDL_Event lost{};
            lost.type = SDL_EVENT_WINDOW_FOCUS_LOST;
            (void)harness.frame(std::span{&lost, 1});
            SDL_Event gained{};
            gained.type = SDL_EVENT_WINDOW_FOCUS_GAINED;
            (void)harness.frame(std::span{&gained, 1});
        } else {
            harness.view().options->visible = false;
            (void)harness.frame();
            harness.view().options->visible = true;
        }
        (void)harness.frame(std::array{mouse_motion(x + 80, y + 45)});
        wormedit::ui::testing_rect_view_t after{};
        REQUIRE(worm_ui_frontend_window_bounds_for_testing("Options", &after));
        expect_lane_key(after.x == before.x && after.y == before.y);
        (void)harness.frame(std::array{mouse_button(false, x + 80, y + 45)});
    }
}

namespace {
auto skin_test_lanes(const wormedit::lane_layout_t& layout) -> std::vector<wormedit::ui::compose_lane_view_t> {
    std::vector<wormedit::ui::compose_lane_view_t> result;
    for (const auto& lane : layout.lanes)
        result.push_back({.lane_id = lane.id, .display_order = lane.display_order,
            .role = lane.role, .stage = lane.stage, .key_color = lane.key_color});
    return result;
}
void click_skin_label(nuklear_event_harness_t& harness, const char* text) {
    const auto center = harness.drawn_text_center(text);
    REQUIRE(center);
    (void)click_at(harness, center->first, center->second);
    (void)harness.frame();
}
void expect_skin_choice(nuklear_event_harness_t& harness, const char* label, const char* id) {
    const auto center = harness.drawn_text_center(label);
    REQUIRE(center);
    bool chosen = false;
    for (const auto& frame : click_at(harness, center->first, center->second)) {
        const auto& action = frame.get().options;
        if (action.kind != WORM_UI_OPTIONS_EDIT_FIELD) continue;
        chosen = true;
        expect_lane_key(action.field == WORM_UI_OPTIONS_FIELD_LAYOUT_FIELD_SCHEME);
        expect_lane_key(action.revision == 97);
        expect_lane_key(std::string_view(action.text) == id);
    }
    expect_lane_key(chosen);
}
}

TEST_CASE("Appearance chooses a layout skin and can restore default inheritance",
          "[layout-skins][options][event-harness]") {
    wormedit::ui::theme::load(test_source_root() / "assets/themes");
    nuklear_event_harness_t harness{1600, 1000};
    const auto lanes = skin_test_lanes(wormedit::make_bms_10k_standard_profile().layout);
    *harness.view().options = {.visible = true, .revision = 97, .category = WORM_UI_OPTIONS_DISPLAY,
        .field_scheme = "wormedit", .current_field_layout_key = "bms-dp5",
        .current_field_layout_name = "BMS DP5 / 10K", .current_layout_field_scheme = "",
        .current_field_layout_lanes = {lanes.begin(), lanes.end()},
        .theme = "", .shortcut_profile_path = "", .status = ""};
    (void)harness.frame();
    (void)harness.frame();
    click_skin_label(harness, "Use default");
    expect_lane_key(harness.drawn_text().find("MyO2 4K") == std::string::npos);
    expect_skin_choice(harness, "iBMSC · BMSE", "ibmsc-bmse");
    harness.view().options->current_layout_field_scheme = "ibmsc-bmse";
    (void)harness.frame();
    click_skin_label(harness, "iBMSC · BMSE");
    expect_skin_choice(harness, "Use default", "");
}

TEST_CASE("Frontend skin bridge resolves compatibility without repeated cache invalidation",
          "[layout-skins][event-harness]") {
    wormedit::ui::theme::load(test_source_root() / "assets/themes");
    nuklear_event_harness_t harness{1280, 900};
    const auto profile = wormedit::make_osu_mania_profile(4);
    REQUIRE(profile);
    auto lanes = skin_test_lanes(profile->layout);
    REQUIRE(worm_ui_frontend_configure_field_scheme("ibmsc-myo2-4k", "ibmsc-bmse", lanes.data(), lanes.size()));
    const auto generation = wormedit::ui::theme::field_generation();
    expect_lane_key(wormedit::ui::theme::field_scheme_id() == "ibmsc-myo2-4k");
    REQUIRE(worm_ui_frontend_configure_field_scheme("ibmsc-myo2-4k", "ibmsc-bmse", lanes.data(), lanes.size()));
    expect_lane_key(wormedit::ui::theme::field_generation() == generation);
    lanes[0].key_color = wormedit::lane_key_color_t::pms_red;
    expect_lane_key(!worm_ui_frontend_configure_field_scheme("ibmsc-myo2-4k", "ibmsc-bmse", lanes.data(), lanes.size()));
    expect_lane_key(wormedit::ui::theme::field_scheme_id() == "ibmsc-bmse");
    expect_lane_key(!worm_ui_frontend_configure_field_scheme("missing", "ibmsc-myo2-4k", lanes.data(), lanes.size()));
    expect_lane_key(wormedit::ui::theme::field_scheme_id() == "wormedit");
    const auto dp5 = skin_test_lanes(wormedit::make_bms_10k_standard_profile().layout);
    REQUIRE(worm_ui_frontend_configure_field_scheme("ibmsc-bmse", "wormedit", dp5.data(), dp5.size()));
    expect_lane_key(worm_ui_frontend_field_scratch_side(2) == 0);
    const auto dp7 = skin_test_lanes(wormedit::make_bms_14k_profile().layout);
    REQUIRE(worm_ui_frontend_configure_field_scheme("ibmsc-bmse", "wormedit", dp7.data(), dp7.size()));
    expect_lane_key(worm_ui_frontend_field_scratch_side(2) == -1);
    (void)worm_ui_frontend_configure_field_scheme("wormedit", "wormedit", nullptr, 0);
}

namespace {
void click_new_project_text(nuklear_event_harness_t& harness, const char* text) {
    const auto center = harness.drawn_text_center(text);
    REQUIRE(center);
    static_cast<void>(click_at(harness, center->first, center->second));
}

void check_new_project_choice(nuklear_event_harness_t& harness) {
    const auto create = harness.drawn_text_center("Create project");
    REQUIRE(create);
    const auto actions = click_at(harness, create->first, create->second);
    CHECK(actions[0].get().kind == WORM_UI_WORKSPACE_ACTION_NEW_PROJECT);
    CHECK(std::string_view{actions[0].get().project_open.layout_id} == "pms-bme-style-18button");
}
} // namespace

TEST_CASE("New project wizard reads view labels and emits a PMS catalog identity",
          "[frontend-state][event-harness][catalog-wiring]") {
    nuklear_event_harness_t harness;
    REQUIRE(harness.ready());
    static const std::array entries{
        new_project_layout_entry_view_t{.id = "osu-mania-7k",
                                        .label = "Catalog default seven",
                                        .game = "osu!mania",
                                        .lane_shape = "Seven keys",
                                        .variant = "Standard",
                                        .preview_lane_roles = {wormedit::lane_role_t::playable}},
        new_project_layout_entry_view_t{.id = "pms-bme-style-18button",
                                        .label = "Catalog PMS eighteen",
                                        .game = "PMS",
                                        .lane_shape = "Eighteen buttons",
                                        .variant = "BME-style",
                                        .preview_lane_roles = {wormedit::lane_role_t::playable}}};
    harness.view().new_project_layouts = {.entries = entries};
    REQUIRE(worm_ui_frontend_request_new_project());
    static_cast<void>(harness.frame());
    static_cast<void>(harness.frame());
    click_new_project_text(harness, "PMS");
    check_new_project_choice(harness);
}

TEST_CASE("New project picker selects one stable identity from every game family",
          "[frontend-state][event-harness][catalog-wiring]") {
    const auto [game, expected] =
        GENERATE(table<const char*, const char*>({{"osu!mania", "osu-mania-7k"},
                                                  {"BMS / BME", "bms-5k-outside-scratch"},
                                                  {"PMS", "pms-standard-5button"},
                                                  {"StepMania", "stepmania:pump-single"},
                                                  {"BMSON", "bmson-generic-24keys"}}));
    nuklear_event_harness_t harness{1280, 900};
    REQUIRE(harness.ready());
    REQUIRE(worm_ui_frontend_request_new_project());
    (void)harness.frame();
    (void)harness.frame();
    if (std::string_view{game} != "osu!mania")
        click_new_project_text(harness, game);
    const auto create = harness.drawn_text_center("Create project");
    REQUIRE(create);
    const auto actions = click_at(harness, create->first, create->second);
    CHECK(std::string_view{actions[0].get().project_open.layout_id} == expected);
}

TEST_CASE("New project picker switches variants without changing its lane-shape group",
          "[frontend-state][event-harness][catalog-wiring]") {
    nuklear_event_harness_t harness{1280, 900};
    REQUIRE(harness.ready());
    REQUIRE(worm_ui_frontend_request_new_project());
    (void)harness.frame();
    (void)harness.frame();
    click_new_project_text(harness, "BMS / BME");
    click_new_project_text(harness, "Inside + pedal");
    click_new_project_text(harness, "BME 7K");
    click_new_project_text(harness, "BMS 5K");
    const auto create = harness.drawn_text_center("Create project");
    REQUIRE(create);
    const auto actions = click_at(harness, create->first, create->second);
    CHECK(std::string_view{actions[0].get().project_open.layout_id} ==
          "bms-5k-inside-scratch-foot-pedal");
}

TEST_CASE("New project picker bounds game card and variant keyboard navigation",
          "[frontend-state][event-harness][catalog-wiring]") {
    nuklear_event_harness_t harness{800, 700};
    REQUIRE(harness.ready());
    REQUIRE(worm_ui_frontend_request_new_project());
    (void)harness.frame();
    (void)harness.frame();
    for (const auto [key, scan] : std::array{std::pair{SDLK_DOWN, SDL_SCANCODE_DOWN},
                                             std::pair{SDLK_RIGHT, SDL_SCANCODE_RIGHT},
                                             std::pair{SDLK_TAB, SDL_SCANCODE_TAB}}) {
        const auto down = key_event(SDL_EVENT_KEY_DOWN, key, scan);
        (void)harness.frame(std::span{&down, 1});
        const auto up = key_event(SDL_EVENT_KEY_UP, key, scan);
        (void)harness.frame(std::span{&up, 1});
    }
    const auto create = harness.drawn_text_center("Create project");
    REQUIRE(create);
    const auto actions = click_at(harness, create->first, create->second);
    CHECK(std::string_view{actions[0].get().project_open.layout_id} == "bme-7k-inside-scratch");
}

TEST_CASE("New project picker disables creation when the selected stable identity disappears",
          "[frontend-state][event-harness][catalog-wiring]") {
    nuklear_event_harness_t harness;
    REQUIRE(harness.ready());
    static const std::array entries{new_project_layout_entry_view_t{
        .id = "pms-standard-5button",
        .label = "PMS five",
        .game = "PMS",
        .lane_shape = "Five buttons",
        .variant = "Standard",
        .preview_lane_roles = {wormedit::lane_role_t::playable}}};
    harness.view().new_project_layouts = {.entries = entries};
    REQUIRE(worm_ui_frontend_request_new_project());
    (void)harness.frame();
    (void)harness.frame();
    const auto create = harness.drawn_text_center("Create project");
    REQUIRE(create);
    const auto actions = click_at(harness, create->first, create->second);
    CHECK(actions[0].get().kind == WORM_UI_WORKSPACE_ACTION_NONE);
    const auto enter = key_event(SDL_EVENT_KEY_DOWN, SDLK_RETURN, SDL_SCANCODE_RETURN);
    CHECK(harness.frame(std::span{&enter, 1}).get().kind == WORM_UI_WORKSPACE_ACTION_NONE);
}

TEST_CASE("BMS encoding dialog sends the offered identity independently of position",
          "[frontend-state][event-harness][catalog-wiring]") {
    nuklear_event_harness_t harness{1280, 900};
    REQUIRE(harness.ready());
    static constexpr wormedit::ui::kind_descriptor_view_t<wormedit::text_encoding_t> entries[]{
        {.id = wormedit::text_encoding_t::windows_1252, .label = "Western choice"},
        {.id = wormedit::text_encoding_t::utf8, .label = "Unicode choice"}};
    harness.view().bms_encodings = {.entries = {std::begin(entries), std::end(entries)}};
    show_bms_import_dialog(harness, "/charts/catalog.bms");
    CHECK(harness.drawn_text().find("Western choice") != std::string::npos);
    const auto open = harness.drawn_text_center("Open chart");
    REQUIRE(open);
    bool opened = false;
    for (const auto& frame : click_at(harness, open->first, open->second)) {
        if (frame.get().kind != WORM_UI_WORKSPACE_ACTION_OPEN_FILE) continue;
        opened = true;
        CHECK(frame.get().project_open.encoding_id == entries[0].id);
    }
    CHECK(opened);
}

TEST_CASE("BMS import profile choice submits its stable identity after explicit selection", "[frontend-state][event-harness][bms-public-cutover]") {
    nuklear_event_harness_t harness{1280, 900};
    harness.view().pending_bms_profile_required = true;
    show_bms_import_dialog(harness, "/charts/choose-profile.bms");
    check_bms_import(harness.drawn_text().find("BMS import options") != std::string::npos);
    const auto open = harness.drawn_text_center("Open chart");
    require_project_access(open.has_value());
    const auto disabled = click_at(harness, open->first, open->second);
    check_bms_import(std::ranges::none_of(disabled, [](const auto& frame) {
        return frame.get().kind == WORM_UI_WORKSPACE_ACTION_OPEN_FILE;
    }));
    const auto choose = harness.drawn_text_center("Choose lane layout");
    require_project_access(choose.has_value());
    (void)click_at(harness, choose->first, choose->second);
    require_project_access(!harness.view().bms_lane_profiles.entries.empty());
    const auto expected = harness.view().bms_lane_profiles.entries.front();
    const auto offered = harness.drawn_text_center(expected.label);
    require_project_access(offered.has_value());
    (void)click_at(harness, offered->first, offered->second);
    const auto ready = harness.drawn_text_center("Open chart");
    require_project_access(ready.has_value());
    const auto frames = click_at(harness, ready->first, ready->second);
    check_bms_import(std::ranges::any_of(frames, [&](const auto& frame) {
        return frame.get().kind == WORM_UI_WORKSPACE_ACTION_OPEN_FILE &&
            frame.get().project_open.lane_profile_id == expected.id &&
            frame.get().project_open.path == "/charts/choose-profile.bms";
    }));
}

TEST_CASE("Options dismissal consumes Escape without clearing the canvas selection",
          "[options][event-harness][escape]") {
    nuklear_event_harness_t harness;
    harness.view().compose.selected_note_count = 1;
    *harness.view().options = {.visible = true, .revision = 94, .category = WORM_UI_OPTIONS_EDITOR,
        .theme = "", .shortcut_profile_path = "", .status = ""};
    (void)harness.frame();
    const auto down = key_event(SDL_EVENT_KEY_DOWN, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE);
    const auto closed = harness.frame(std::span{&down, 1});
    CHECK(closed.get().options.kind == WORM_UI_OPTIONS_CLOSE);
    CHECK(closed.get().input.shortcuts.events.empty());
    CHECK(closed.get().input.compose_inputs.empty());
    harness.view().options->visible = false;
    const auto up = key_event(SDL_EVENT_KEY_UP, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE);
    const auto released = harness.frame(std::span{&up, 1});
    CHECK(released.get().input.shortcuts.events.empty());
    CHECK(released.get().input.compose_inputs.empty());
}

TEST_CASE("Options hides notification toasts until the dialog closes",
          "[options][notification][event-harness]") {
    nuklear_event_harness_t harness;
    auto& view = harness.view();
    view.notifications.toasts = {{.id = 42, .severity = wormedit::notification_severity_t::error,
        .message = "Unique toast behind Options", .repeat_count = 1}};
    (void)harness.frame();
    CHECK(harness.drawn_text().find("Unique toast behind Options") != std::string::npos);
    *view.options = {.visible = true, .revision = 94, .category = WORM_UI_OPTIONS_EDITOR,
        .theme = "", .shortcut_profile_path = "", .status = ""};
    (void)harness.frame();
    CHECK(harness.drawn_text().find("Unique toast behind Options") == std::string::npos);
    view.options->visible = false;
    (void)harness.frame();
    CHECK(harness.drawn_text().find("Unique toast behind Options") != std::string::npos);
}

TEST_CASE("Queued file close and quit reuse the normal workspace lifecycle actions",
          "[event-harness][file-shortcuts]") {
    for (const auto kind : {WORM_UI_WORKSPACE_ACTION_CLOSE_PROJECT, WORM_UI_WORKSPACE_ACTION_QUIT}) {
        nuklear_event_harness_t harness;
        auto& view = harness.view();
        (void)harness.frame();
        CHECK(worm_ui_frontend_request_file_action(kind, view.project_id.value));
        CHECK(harness.frame().get().kind == kind);
        CHECK(harness.frame().get().kind == WORM_UI_WORKSPACE_ACTION_NONE);
    }
}

TEST_CASE("Escape cancels shortcut capture before dismissing Options",
          "[options][shortcuts][event-harness][escape]") {
    nuklear_event_harness_t harness{1280, 900};
    *harness.view().options = {.visible = true, .revision = 34, .category = WORM_UI_OPTIONS_INPUT,
        .theme = "", .shortcut_profile_path = "", .status = "",
        .shortcut_capturing = true, .shortcut_capture_command_id = "play"};
    (void)harness.frame();
    const auto down = key_event(SDL_EVENT_KEY_DOWN, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE);
    const auto captured = harness.frame(std::span{&down, 1});
    require_project_access(captured.get().input.shortcuts.events.size() == 1);
    require_project_access(captured.get().input.shortcuts.events[0].hid_usage == wormedit::shortcut_key_t::escape);
    require_project_access(captured.get().options.kind == WORM_UI_OPTIONS_NONE);
    harness.view().options->shortcut_capturing = false;
    const auto repeated = key_event(SDL_EVENT_KEY_DOWN, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE, true);
    const auto held = harness.frame(std::span{&repeated, 1});
    require_project_access(held.get().options.kind == WORM_UI_OPTIONS_NONE);
    const auto up = key_event(SDL_EVENT_KEY_UP, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE);
    const auto released = harness.frame(std::span{&up, 1});
    require_project_access(released.get().input.shortcuts.events.empty());
    require_project_access(released.get().options.kind == WORM_UI_OPTIONS_NONE);
}
