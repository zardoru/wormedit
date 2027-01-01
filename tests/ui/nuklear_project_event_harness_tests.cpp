#include "nuklear_event_harness.h"
#include "nuklear_event_steps.h"
#include "ui/frontend/audio_slices_view.h"
#include "ui/frontend/metadata_view.h"
#include "ui/frontend/setup_view.h"
#include "ui/nuklear/app/frontend_compose_input.h"
#include "ui/nuklear/audio/audio_state.h"
#include "ui/nuklear/compose/compose_state.h"
#include "ui/nuklear/project/setup_panel.h"
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <utility>

using namespace wormedit::test;
using namespace wormedit;
using namespace wormedit::sys;

namespace {
// One chart row on the Project tab, with hover actions at its right edge.
void configure_project_row(nuklear_event_harness_t& harness, wormedit::ui::project_chart_row_view_t* row) {
    harness.view().setup->visible = true;
    harness.view().setup->charts = {*row};
    harness.view().setup->chart_count = 1;
}
auto project_row_action(nuklear_event_harness_t& harness, const char* tooltip) -> std::pair<float, float> {
    const auto name = harness.drawn_text_center("Chart");
    REQUIRE(name);
    hover_overview_label(harness, *name);
    return harness.widget_center(tooltip);
}
}

TEST_CASE("Chart row button tooltip shows when no window covers it", "[tooltip][event-harness][components]") {
    wormedit::ui::project_chart_row_view_t row{.chart_id = wormedit::chart_id_t{10}, .name = "Chart", .author = "Author", .rating = "Unset",
        .mode = "7K", .output_groups = "Unassigned", .length = "2.00 s", .diagnostic = ""};
    nuklear_event_harness_t harness{1280, 720};
    configure_project_row(harness, &row);
    (void)harness.frame();
    const auto open = project_row_action(harness, "Open in Compose: Chart");
    hover_overview_label(harness, open);
    CHECK(harness.drawn_text_center("Open in Compose: Chart").has_value());
}

TEST_CASE("Chart row button tooltip stays hidden under a covering Tap timing window", "[tooltip][event-harness][components]") {
    wormedit::ui::project_chart_row_view_t row{.chart_id = wormedit::chart_id_t{10}, .name = "Chart", .author = "Author", .rating = "Unset",
        .mode = "7K", .output_groups = "Unassigned", .length = "2.00 s", .diagnostic = ""};
    nuklear_event_harness_t harness{800, 720};
    configure_project_row(harness, &row);
    (void)harness.frame();
    // Clicking empty workspace makes the workspace the active window before Tap timing opens.
    std::array<event_step_t, 2> click{};
    click[0].events = {mouse_motion(790.0f, 400.0f), mouse_button(true, 790.0f, 400.0f)};
    click[1].events = {mouse_motion(790.0f, 400.0f), mouse_button(false, 790.0f, 400.0f)};
    (void)harness.run_script(click);
    harness.view().tap_timing.visible = true;
    (void)harness.frame();
    (void)harness.frame();
    const auto open = project_row_action(harness, "Open in Compose: Chart");
    wormedit::ui::testing_rect_view_t tap{};
    REQUIRE(worm_ui_frontend_window_bounds_for_testing("Tap timing", &tap));
    // Move the compact shared dialog by its header over the current action.
    cover_with_tap_tool(harness, open, 800, 720);
    REQUIRE(worm_ui_frontend_window_bounds_for_testing("Tap timing", &tap));
    const bool inside_x = open.first >= tap.x && open.first <= tap.x + tap.width;
    const bool inside_y = open.second >= tap.y && open.second <= tap.y + tap.height;
    REQUIRE(inside_x);
    REQUIRE(inside_y);
    hover_overview_label(harness, open);
    CHECK_FALSE(harness.drawn_text_center("Open in Compose: Chart").has_value());
}

#include "ui/nuklear/compose/compose_waveform_gaps.h"

TEST_CASE("waveform strips leave out Stop and Delay bands",
          "[unit][frontend-state][compose-waveform-gap]") {
    // Bands out of order, one overlapping the next, one outside the viewport.
    const auto strips = compose_waveform_strips(0, 400, {{250, 264}, {100, 114}, {110, 120}, {500, 514}});
    REQUIRE(strips.size() == 3);
    CHECK(strips[0].top == 0);   CHECK(strips[0].bottom == 100);
    CHECK(strips[1].top == 120); CHECK(strips[1].bottom == 250);
    CHECK(strips[2].top == 264); CHECK(strips[2].bottom == 400);
    const auto none = compose_waveform_strips(0, 400, {});
    REQUIRE(none.size() == 1);
    CHECK(none[0].bottom == 400);
    CHECK(compose_waveform_strips(0, 400, {{-5, 450}}).empty());
}

TEST_CASE("Project tab Import chart button starts the import dialog",
          "[frontend-state][event-harness][chart-import]") {
    wormedit::ui::project_chart_row_view_t row{.chart_id = wormedit::chart_id_t{10}, .name = "Chart", .author = "Author", .rating = "Unset",
        .mode = "7K", .output_groups = "Unassigned", .length = "2.00 s", .diagnostic = ""};
    nuklear_event_harness_t harness{1280, 720};
    REQUIRE(harness.ready());
    harness.view().setup->visible = true;
    harness.view().setup->charts = {row};
    harness.view().setup->chart_count = 1;
    (void)harness.frame();
    const auto button = harness.drawn_text_center("Import chart…");
    REQUIRE(button);
    bool began = false;
    for (const auto& frame : click_at(harness, button->first, button->second))
        began |= frame.get().chart_import.kind == WORM_UI_CHART_IMPORT_BEGIN;
    CHECK(began);
}

TEST_CASE("Project charts use compact row menus and a cancellable delete dialog",
          "[frontend-state][event-harness][project-charts]") {
    wormedit::ui::project_chart_row_view_t row{.chart_id = wormedit::chart_id_t{10}, .name = "Chart", .author = "Author", .rating = "Unset",
        .mode = "7K", .output_groups = "Unassigned", .length = "2.00 s", .diagnostic = ""};
    nuklear_event_harness_t harness{1280, 720};
    REQUIRE(harness.ready());
    configure_project_row(harness, &row);
    (void)harness.frame();
    CHECK_FALSE(harness.drawn_text_center("Apply to selected charts"));
    CHECK_FALSE(harness.drawn_text_center("Duplicate"));
    const auto more = project_row_action(harness, "Chart actions");
    for (const auto& frame : click_at(harness, more.first, more.second))
        CHECK(frame.get().project_chart.kind == WORM_UI_PROJECT_CHART_NONE);
    (void)harness.frame();
    const auto erase = harness.drawn_text_center("Delete…");
    REQUIRE(erase);
    for (const auto& frame : click_at(harness, erase->first, erase->second))
        CHECK(frame.get().project_chart.kind == WORM_UI_PROJECT_CHART_NONE);
    (void)harness.frame();
    CHECK(harness.drawn_text_center("Delete chart?"));
    CHECK_FALSE(worm_ui_frontend_request_new_project());
    CHECK_FALSE(worm_ui_frontend_request_save_project(harness.view().project_id.value));
    const auto save = key_event(SDL_EVENT_KEY_DOWN, SDLK_S, SDL_SCANCODE_S);
    CHECK(harness.frame(std::span{&save, 1}, SDL_KMOD_CTRL).get().input.shortcuts.events.size() == 0);
    const auto release = key_event(SDL_EVENT_KEY_UP, SDLK_S, SDL_SCANCODE_S);
    (void)harness.frame(std::span{&release, 1});
    const auto cancel = harness.drawn_text_center("Cancel");
    REQUIRE(cancel);
    for (const auto& frame : click_at(harness, cancel->first, cancel->second))
        CHECK(frame.get().project_chart.kind == WORM_UI_PROJECT_CHART_NONE);
    (void)harness.frame();
    CHECK_FALSE(harness.drawn_text_center("Delete chart?"));
}

TEST_CASE("Project selection exposes metadata controls below compact chart rows",
          "[frontend-state][event-harness][project-charts]") {
    wormedit::ui::project_chart_row_view_t row{.chart_id = wormedit::chart_id_t{10}, .name = "Chart", .author = "Author", .rating = "Unset",
        .mode = "7K", .output_groups = "Unassigned", .length = "2.00 s", .diagnostic = ""};
    nuklear_event_harness_t harness{1280, 720};
    REQUIRE(harness.ready());
    configure_project_row(harness, &row);
    (void)harness.frame();
    CHECK_FALSE(harness.drawn_text_center("Set author…"));
    const auto name = harness.drawn_text_center("Chart");
    REQUIRE(name);
    (void)click_at(harness, name->first, name->second);
    (void)harness.frame();
    const auto author = harness.drawn_text_center("Set author…");
    REQUIRE(author);
    (void)click_at(harness, author->first, author->second);
    (void)harness.frame();
    const auto apply = harness.drawn_text_center("Apply");
    REQUIRE(apply);
    bool applied = false;
    for (const auto& frame : click_at(harness, apply->first, apply->second)) {
        if (frame.get().project_chart.kind != WORM_UI_PROJECT_CHART_BATCH_METADATA) continue;
        applied = true;
        CHECK(frame.get().project_chart.edit_author);
        CHECK_FALSE(frame.get().project_chart.edit_rating);
        CHECK(frame.get().project_chart.selected_chart_ids.size() == 1);
        CHECK(frame.get().project_chart.selected_chart_ids[0] == wormedit::chart_id_t{10});
    }
    CHECK(applied);
}

TEST_CASE("Project chart popups expire when the tab or project session changes",
          "[frontend-state][event-harness][project-charts]") {
    wormedit::ui::project_chart_row_view_t row{.chart_id = wormedit::chart_id_t{10}, .name = "Chart", .author = "Author", .rating = "Unset",
        .mode = "7K", .output_groups = "Unassigned", .length = "2.00 s", .diagnostic = ""};
    nuklear_event_harness_t harness{1280, 720};
    REQUIRE(harness.ready());
    configure_project_row(harness, &row);
    (void)harness.frame();
    const auto more = project_row_action(harness, "Chart actions");
    (void)click_at(harness, more.first, more.second);
    (void)harness.frame();
    REQUIRE(worm_ui_nuklear_setup_popup_owns_input());
    harness.view().setup->visible = false;
    (void)harness.frame();
    CHECK_FALSE(worm_ui_nuklear_setup_popup_owns_input());
    harness.view().setup->visible = true;
    (void)harness.frame();
    const auto again = project_row_action(harness, "Chart actions");
    (void)click_at(harness, again.first, again.second);
    (void)harness.frame();
    REQUIRE(worm_ui_nuklear_setup_popup_owns_input());
    ++harness.view().setup->session_generation;
    (void)harness.frame();
    CHECK_FALSE(worm_ui_nuklear_setup_popup_owns_input());
}

namespace {
struct chart_reorder_fixture_t {
    wormedit::ui::project_chart_row_view_t rows[3]{
        {.chart_id = wormedit::chart_id_t{10}, .name = "First chart", .author = "Author", .rating = "Unset", .mode = "7K",
         .output_groups = "Unassigned", .length = "2 s", .diagnostic = ""},
        {.chart_id = wormedit::chart_id_t{20}, .name = "Second chart", .author = "Author", .rating = "Unset", .mode = "7K",
         .output_groups = "Unassigned", .length = "2 s", .diagnostic = ""},
        {.chart_id = wormedit::chart_id_t{30}, .name = "Third chart", .author = "Author", .rating = "Unset", .mode = "7K",
         .output_groups = "Unassigned", .length = "2 s", .diagnostic = ""}};
    nuklear_event_harness_t harness{1280, 900};
    chart_reorder_fixture_t() {
        configure_project_row(harness, rows);
        auto& view = *harness.view().setup;
        view.song_id = wormedit::song_id_t{42};
        view.session_generation = 17;
        view.document_revision = 53;

        view.chart_count = 3;
        view.charts.assign(std::begin(rows), std::end(rows));
        (void)harness.frame();
    }
    auto name_bounds(const char* name) -> wormedit::ui::testing_drawn_text_view_t {
        const auto texts = harness.drawn_text_bounds();
        const auto found = std::ranges::find_if(texts, [name](const auto& text) {
            return std::string_view{text.text} == name;
        });
        REQUIRE(found != texts.end());
        return *found;
    }
    auto press_grip() -> std::pair<float, float> {
        const auto name = name_bounds("First chart");
        // The grip precedes the26px checkbox and the name cell with their row spacing.
        const float x = name.x - 44.0f;
        const float y = name.y + name.height * 0.5f;
        const std::array events{mouse_motion(x, y), mouse_button(true, x, y)};
        CHECK(harness.frame(events).get().project_chart.kind == WORM_UI_PROJECT_CHART_NONE);
        return {x, y};
    }
    auto release_at(float x, float y) -> workspace_action_snapshot_t {
        const auto moved = mouse_motion(x, y);
        CHECK(harness.frame(std::span{&moved, 1}).get().project_chart.kind == WORM_UI_PROJECT_CHART_NONE);
        const auto released = mouse_button(false, x, y);
        return harness.frame(std::span{&released, 1});
    }
};
}

TEST_CASE("Project charts with empty imported names remain selectable",
          "[event-harness][project-charts][chart-reorder]") {
    chart_reorder_fixture_t fixture;
    fixture.harness.view().setup->charts[1].name = "";
    (void)fixture.harness.frame();
    const auto center = fixture.harness.drawn_text_center("Untitled chart");
    REQUIRE(center);
    (void)click_at(fixture.harness, center->first, center->second);
    (void)fixture.harness.frame();
    expect_lane_key(fixture.harness.drawn_text_center("Set author…").has_value());
}

TEST_CASE("Project visible grip drops relative to a stable chart row", "[event-harness][project-charts][chart-reorder]") {
    chart_reorder_fixture_t f;
    const auto third = f.name_bounds("Third chart");
    const auto start = f.press_grip();
    const auto released = f.release_at(start.first, third.y + third.height * 0.5f + 7.0f);
    const auto& action = released.get().project_chart;
    CHECK(action.kind == WORM_UI_PROJECT_CHART_REORDER);
    CHECK((action.chart_id == wormedit::chart_id_t{10} && action.target_chart_id == wormedit::chart_id_t{30} && action.insert_after));
    CHECK((action.document_revision == 53 && action.session_generation == 17));
    CHECK(f.harness.frame().get().project_chart.kind == WORM_UI_PROJECT_CHART_NONE);
}

TEST_CASE("Project chart drag cancels on Escape outside release and stale revision", "[event-harness][project-charts][chart-reorder]") {
    for (int cancellation = 0; cancellation < 3; ++cancellation) {
        chart_reorder_fixture_t f;
        const auto third = f.name_bounds("Third chart");
        const auto start = f.press_grip();
        if (cancellation == 0) {
            const auto escape = key_event(SDL_EVENT_KEY_DOWN, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE);
            (void)f.harness.frame(std::span{&escape, 1});
        }
        if (cancellation == 1) ++f.harness.view().setup->document_revision;
        const auto y = cancellation == 2 ? 880.0f : third.y + third.height * 0.5f + 7.0f;
        CHECK(f.release_at(start.first, y).get().project_chart.kind == WORM_UI_PROJECT_CHART_NONE);
    }
}

TEST_CASE("Shared export dialog opens from non-Compose tabs and stamps the chosen project group",
          "[unit][frontend-state][event-harness][project-access]") {
    const auto tab = GENERATE(wormedit::workspace_tab_t::setup, wormedit::workspace_tab_t::metadata,
        wormedit::workspace_tab_t::compose, wormedit::workspace_tab_t::audio_slices,
        wormedit::workspace_tab_t::compare_validate);
    INFO("Project tab " << static_cast<unsigned>(tab));
    nuklear_event_harness_t harness{1280, 900};
    auto& view = harness.view();
    view.active_tab = tab;
    view.setup->visible = tab == wormedit::workspace_tab_t::setup;
    view.metadata->visible = tab == wormedit::workspace_tab_t::metadata;
    view.compose.visible = tab == wormedit::workspace_tab_t::compose;
    view.audio_slices->visible = tab == wormedit::workspace_tab_t::audio_slices;
    view.compare.visible = tab == wormedit::workspace_tab_t::compare_validate;
    const wormedit::ui::compose_output_group_view_t group{.document_index = 7, .name = "Project export",
        .relative_output_path = "exports", .relative_asset_directory = "exports"};
    view.compose.output_groups = {group};
    view.compose.output_groups.resize(1);
    view.setup->chart_count = 1;
    (void)harness.frame();
    if (tab == wormedit::workspace_tab_t::setup) {
        require_project_access(harness.drawn_text_center("Export all").has_value());
    } else if (tab == wormedit::workspace_tab_t::compose) {
        require_project_access(harness.drawn_text().find("Export…") == std::string::npos);
    }
    require_project_access(!worm_ui_frontend_run_targeted_action(worm_ui_targeted_action_t::project_export,
        {view.project_id.value + 1, view.selected_chart_id.value, view.document_revision}));
    require_project_access(worm_ui_frontend_run_targeted_action(worm_ui_targeted_action_t::project_export,
        {view.project_id.value, view.selected_chart_id.value, view.document_revision}));
    (void)harness.frame();
    (void)harness.frame();
    INFO(harness.drawn_text());
    require_project_access(harness.drawn_text().find("Project export") != std::string::npos);
    const auto button = harness.drawn_text_center("Export");
    require_project_access(button.has_value());
    const auto frames = click_at(harness, button->first, button->second);
    const auto found = std::ranges::find_if(frames, [](const auto& frame) {
        return frame.get().compose.kind == WORM_UI_COMPOSE_ACTION_EXPORT_OUTPUT_GROUP;
    });
    require_project_access(found != frames.end());
    const auto& action = found->get();
    check_layer_menu(action.compose.resource.output_group_index == 7);
    check_layer_menu(action.stamp.project_id.value == view.project_id.value);
    check_layer_menu(action.stamp.chart_id.value == view.selected_chart_id.value);
    check_layer_menu(action.stamp.document_revision == view.document_revision);
}

TEST_CASE("Ask conflict confirmation dispatches replace or cancel without changing target policy",
          "[unit][frontend-state][event-harness][project-access]") {
    const auto tab = GENERATE(wormedit::workspace_tab_t::setup, wormedit::workspace_tab_t::metadata,
        wormedit::workspace_tab_t::compose, wormedit::workspace_tab_t::audio_slices,
        wormedit::workspace_tab_t::compare_validate);
    const auto choice = GENERATE(std::pair{"Replace", WORM_UI_COMPOSE_ACTION_CONFIRM_OUTPUT_EXPORT},
                                 std::pair{"Cancel", WORM_UI_COMPOSE_ACTION_CANCEL_OUTPUT_EXPORT});
    nuklear_event_harness_t harness{960, 720};
    auto& view = harness.view();
    view.active_tab = tab;
    view.setup->visible = tab == wormedit::workspace_tab_t::setup;
    view.metadata->visible = tab == wormedit::workspace_tab_t::metadata;
    view.compose.visible = tab == wormedit::workspace_tab_t::compose;
    view.audio_slices->visible = tab == wormedit::workspace_tab_t::audio_slices;
    view.compare.visible = tab == wormedit::workspace_tab_t::compare_validate;
    view.compose.export_confirmation_required = true;
    view.compose.export_confirmation_message = "Replace existing files?";
    view.compose.export_confirmation_detail = "BMS: exports/chart.bms";
    (void)harness.frame();
    (void)harness.frame();
    require_project_access(harness.drawn_text_center("Replace existing files?").has_value());
    require_project_access(!worm_ui_frontend_run_targeted_action(worm_ui_targeted_action_t::project_export,
        {view.project_id.value, view.selected_chart_id.value, view.document_revision}));
    const auto button = harness.drawn_text_center(choice.first);
    require_project_access(button.has_value());
    const auto frames = click_at(harness, button->first, button->second);
    require_project_access(std::ranges::any_of(
        frames, [&](const auto& frame) { return frame.get().compose.kind == choice.second; }));
}

TEST_CASE("Metadata wheel scroll leaves its embedded waveform zoom and audio offset unchanged",
          "[unit][frontend-state][event-harness][project-access]") {
    nuklear_event_harness_t harness{1280, 900};
    auto& view = harness.view();
    view.active_tab = wormedit::workspace_tab_t::metadata;
    view.compose.visible = false;
    auto& metadata = *view.metadata;
    metadata.visible = metadata.has_chart = metadata.audio_waveform_has_selected_asset = true;
    metadata.chart_id = wormedit::chart_id_t{1};
    metadata.document_revision = 1;
    metadata.audio_waveform_selected_asset_id = wormedit::asset_id_t{1};
    metadata.audio_offset_denominator = 1;
    metadata.audio_waveform_available = true;
    metadata.audio_waveform_total_frames = 441000;
    metadata.audio_waveform_sample_rate = 44100;
    const std::array<wormedit::ui::waveform_row_view_t, 2> columns{};
    metadata.audio_waveform_rows.assign(columns.data(), columns.data() + columns.size());
    (void)harness.frame();
    // Collapse Song so the waveform overview fits; its header also carries a summary.
    if (const auto center = harness.drawn_text_center("Song · "))
        (void)click_at(harness, center->first, center->second);
    (void)harness.frame();
    auto& audio = worm_ui_nuklear_audio_state();
    const auto before = audio.waveform_viewport.frames_per_pixel;
    require_project_access(audio.waveform_asset_id == 1);
    require_project_access(audio.waveform_viewport.total_frames == 441000);
    const auto labels = harness.drawn_text_bounds();
    const auto overview = std::ranges::find_if(labels, [](const auto& label) {
        return std::string_view{label.text}.find("10.00 s · 44100 Hz") != std::string_view::npos;
    });
    require_project_access(overview != labels.end());
    const float wheel_y = overview->y + 80.0f;
    require_project_access(wheel_y < 840);
    SDL_Event wheel{};
    wheel.type = wheel.wheel.type = SDL_EVENT_MOUSE_WHEEL;
    wheel.wheel.y = -5;
    wheel.wheel.mouse_x = 640;
    wheel.wheel.mouse_y = wheel_y;
    const std::array events{mouse_motion(640, wheel_y), wheel};
    const auto frame = harness.frame(events);
    check_layer_menu(audio.waveform_viewport.frames_per_pixel == before);
    check_layer_menu(frame.get().audio_offset_drag.action == WORM_UI_AUDIO_OFFSET_DRAG_NONE);
    check_layer_menu(frame.get().metadata.kind == WORM_UI_METADATA_EDIT_NONE);
    (void)harness.frame();
    check_layer_menu(harness.drawn_text().find("Audio and export") != std::string::npos);
}

namespace {
struct output_group_fixture_t {
    nuklear_event_harness_t harness{1280, 1000};
    std::array<wormedit::ui::project_chart_row_view_t, 2> charts{{
        {.chart_id = wormedit::chart_id_t{10}, .name = "First difficulty", .author = "Author", .rating = "Unset", .mode = "7K", .output_groups = "SSC", .length = "1 s", .diagnostic = ""},
        {.chart_id = wormedit::chart_id_t{11}, .name = "Second difficulty", .author = "Author", .rating = "Unset", .mode = "7K", .output_groups = "Unassigned", .length = "1 s", .diagnostic = ""}}};
    const wormedit::chart_id_t included{10};
    std::array<wormedit::ui::output_plan_row_view_t, 2> plan{{
        {.path = "exports/song.ssc", .action = WORM_UI_OUTPUT_PLAN_NEW, .bytes = 123},
        {.path = "exports/assets/music.ogg", .action = WORM_UI_OUTPUT_PLAN_COPY, .bytes = 456},
    }};
    std::array<wormedit::ui::output_diagnostic_row_view_t, 1> diagnostics{{
        {.message = "A complete conversion warning", .severity = wormedit::diagnostic_severity_t::warning},
    }};
    wormedit::ui::project_output_group_view_t group{
        .document_index = 3,
        .name = "SSC release",
        .family = wormedit::format_family_t::stepmania,
        .path = "exports/song.ssc",
        .destination_kind = wormedit::output_destination_kind_t::file,
        .chart_ids = {included},
        .preview_status = "Preview not run",
        .stepmania = wormedit::stepmania_export_policy_t{wormedit::stepmania_profile_t::ssc,
            wormedit::stepmania_timing_syntax_t::native_warps,
            wormedit::stepmania_implementation_profile_t::unspecified},
        .plan_rows = {plan.begin(), plan.end()},
        .diagnostics = {diagnostics.begin(), diagnostics.end()}};
    wormedit::ui::project_output_suggestion_view_t suggestion{
        .name = "osu!mania folder", .family = wormedit::format_family_t::osu_mania, .path = "exports/osu"};
    explicit output_group_fixture_t(bool existing) {
        for (auto& chart : charts) chart.compatible_output_families = 0x1f;
        auto& view = harness.view();
        view.active_tab = wormedit::workspace_tab_t::setup;
        view.compose.visible = false;
        view.setup->visible = true;
        view.setup->project_has_native_path = true;
        view.setup->song_id = view.project_id;
        view.setup->document_revision = view.document_revision;
        view.setup->session_generation = 8;
        view.setup->selected_chart_id = wormedit::chart_id_t{10};
        view.setup->charts.assign(charts.begin(), charts.end());
        view.setup->chart_count = charts.size();

        if (existing) view.setup->output_groups = {group};
        view.setup->output_suggestions = {suggestion};
        (void)harness.frame();
    }
    auto click(const char* label) {
        const auto point = harness.drawn_text_center(label);
        require_project_access(point.has_value());
        return click_at(harness, point->first, point->second);
    }
};
}

TEST_CASE("Project output groups remain visible when empty and create a stamped group with selected membership",
          "[frontend-state][event-harness][output-groups]") {
    output_group_fixture_t f{false};
    require_project_access(f.harness.drawn_text().find("Exports · 0") != std::string::npos);
    require_project_access(f.harness.drawn_text_center("Export all").has_value());
    require_project_access(f.harness.drawn_text_center(
        "No export targets yet. Start with a target suggested for this layout:").has_value());
    require_project_access(f.harness.drawn_text_center("osu!mania folder").has_value());
    (void)f.click("+ New");
    (void)f.harness.frame();
    require_project_access(f.harness.drawn_text_center("Create export target").has_value());
    const auto frames = f.click("Save");
    const auto found = std::ranges::find_if(frames, [](const auto& frame) {
        return frame.get().project_output_group.kind == WORM_UI_PROJECT_OUTPUT_GROUP_CREATE;
    });
    require_project_access(found != frames.end());
    const auto& action = found->get().project_output_group;
    require_project_access(action.project_id == f.harness.view().project_id);
    require_project_access(action.document_revision == f.harness.view().document_revision);
    require_project_access(action.session_generation == 8);
    require_project_access(std::string_view{action.name} == "New export target");
    require_project_access(std::string_view{action.path} == "exports/bmson");
    require_project_access(action.family == wormedit::format_family_t::bmson &&
                           action.destination_kind == wormedit::output_destination_kind_t::directory &&
                           action.chart_ids.size() == 1 && action.chart_ids[0] == wormedit::chart_id_t{10});
    require_project_access(action.existing_files == wormedit::existing_files_policy_t::ask);
}

TEST_CASE("Project Export all button emits a stamped batch export action",
          "[frontend-state][event-harness][output-groups]") {
    output_group_fixture_t f{true};
    const auto frames = f.click("Export all");
    const auto found = std::ranges::find_if(frames, [](const auto& frame) {
        return frame.get().compose.kind == WORM_UI_COMPOSE_ACTION_EXPORT_ALL_OUTPUT_GROUPS;
    });
    require_project_access(found != frames.end());
    const auto& action = found->get();
    const auto& view = *f.harness.view().setup;
    require_project_access(action.stamp.project_id == view.song_id);
    require_project_access(action.stamp.chart_id == view.selected_chart_id);
    require_project_access(action.stamp.document_revision == view.document_revision);
}

TEST_CASE("Project empty-state suggestion opens a normal draft and waits for Save",
          "[frontend-state][event-harness][output-groups][output-compatibility]") {
    output_group_fixture_t f{false};
    const auto opened = f.click("osu!mania folder");
    require_project_access(std::ranges::none_of(opened, [](const auto& frame) {
        return frame.get().project_output_group.kind != WORM_UI_PROJECT_OUTPUT_GROUP_NONE;
    }));
    (void)f.harness.frame();
    require_project_access(f.harness.drawn_text_center("Create export target").has_value());
    require_project_access(f.harness.drawn_text_center("osu!mania folder").has_value());
    const auto saved = f.click("Save");
    const auto found = std::ranges::find_if(saved, [](const auto& frame) {
        return frame.get().project_output_group.kind == WORM_UI_PROJECT_OUTPUT_GROUP_CREATE;
    });
    require_project_access(found != saved.end());
    require_project_access(found->get().project_output_group.family == wormedit::format_family_t::osu_mania);
    require_project_access(std::string_view{found->get().project_output_group.path} == "exports/osu");
}

TEST_CASE("Export target audio controls save OGG quality and explicit MP3 bitrate", "[frontend-state][event-harness][output-groups]") {
    output_group_fixture_t f{false};
    (void)f.click("+ New");
    (void)f.harness.frame();
    require_project_access(f.harness.drawn_text_center("Cut audio").has_value());
    (void)f.click("Auto");
    (void)f.harness.frame();
    (void)f.click("320 kbps");
    (void)f.harness.frame();
    (void)f.click("MP3");
    (void)f.harness.frame();
    (void)f.click("Ogg Vorbis");
    (void)f.harness.frame();
    require_project_access(f.harness.drawn_text_center("Vorbis quality").has_value());
    const auto saved = f.click("Save");
    const auto found = std::ranges::find_if(saved, [](const auto& frame) {
        return frame.get().project_output_group.kind == WORM_UI_PROJECT_OUTPUT_GROUP_CREATE;
    });
    require_project_access(found != saved.end());
    CHECK(found->get().project_output_group.audio.codec == wormedit::export_audio_codec_t::ogg);
    CHECK(found->get().project_output_group.audio.mp3_bitrate_kbps == 320);
    CHECK(found->get().project_output_group.audio.ogg_quality == 0.4F);
}

TEST_CASE("Project target chips remove membership with one complete update",
          "[frontend-state][event-harness][output-groups][output-compatibility]") {
    output_group_fixture_t f{true};
    const auto removed = f.click("First difficulty");
    const auto found = std::ranges::find_if(removed, [](const auto& frame) {
        return frame.get().project_output_group.kind == WORM_UI_PROJECT_OUTPUT_GROUP_UPDATE;
    });
    require_project_access(found != removed.end());
    require_project_access(found->get().project_output_group.group_index == 3);
    require_project_access(found->get().project_output_group.chart_ids.size() == 0);
    require_project_access(std::string_view{found->get().project_output_group.name} == "SSC release");
    require_project_access(std::string_view{found->get().project_output_group.path} ==
                           "exports/song.ssc");
}

TEST_CASE("Project chart Exports cell adds compatible membership through the same update",
          "[frontend-state][event-harness][output-groups][output-compatibility]") {
    output_group_fixture_t f{true};
    (void)f.click("Unassigned");
    (void)f.harness.frame();
    require_project_access(f.harness.drawn_text_center("Edit chart exports").has_value());
    const auto added = f.click("SSC release");
    const auto found = std::ranges::find_if(added, [](const auto& frame) {
        return frame.get().project_output_group.kind == WORM_UI_PROJECT_OUTPUT_GROUP_UPDATE;
    });
    require_project_access(found != added.end());
    require_project_access(found->get().project_output_group.chart_ids.size() == 2);
    require_project_access(found->get().project_output_group.chart_ids[0] == wormedit::chart_id_t{10});
    require_project_access(found->get().project_output_group.chart_ids[1] == wormedit::chart_id_t{11});
}

TEST_CASE("Project target editor disables incompatible charts and keeps their reason visible",
          "[frontend-state][event-harness][output-groups][output-compatibility]") {
    output_group_fixture_t f{true};
    f.harness.view().setup->charts[1].compatible_output_families &= ~(std::uint32_t{1} << 2);
    f.harness.view().setup->charts[1].output_incompatibility_reasons[2] =
        "No truthful StepMania step type exists for this lane count.";
    (void)f.harness.frame();
    (void)f.click("⋯");
    (void)f.harness.frame();
    (void)f.click("Edit");
    (void)f.harness.frame();
    require_project_access(f.harness.drawn_text_center(
        "No truthful StepMania step type exists for this lane count.").has_value());
    (void)f.click("Second difficulty");
    const auto saved = f.click("Save");
    const auto found = std::ranges::find_if(saved, [](const auto& frame) {
        return frame.get().project_output_group.kind == WORM_UI_PROJECT_OUTPUT_GROUP_UPDATE;
    });
    require_project_access(found != saved.end());
    require_project_access(found->get().project_output_group.chart_ids.size() == 1);
    require_project_access(found->get().project_output_group.chart_ids[0] == wormedit::chart_id_t{10});
}

TEST_CASE("Project output group editor updates checkbox membership and confirms deletion",
          "[frontend-state][event-harness][output-groups]") {
    output_group_fixture_t f{true};
    require_project_access(f.harness.drawn_text_center("SSC").has_value());
    require_project_access(f.harness.drawn_text_center("First difficulty").has_value());
    require_project_access(f.harness.drawn_text_center("→ File · exports/song.ssc").has_value());
    (void)f.click("⋯");
    (void)f.harness.frame();
    (void)f.click("Edit");
    (void)f.harness.frame();
    require_project_access(f.harness.drawn_text_center("Edit export · SSC release").has_value());
    require_project_access(f.harness.drawn_text_center("File profile").has_value());
    require_project_access(f.harness.drawn_text_center("Timing syntax").has_value());
    require_project_access(f.harness.drawn_text_center("Implementation").has_value());
    require_project_access(f.harness.drawn_text_center("Save to").has_value());
    require_project_access(f.harness.drawn_text_center("Browse…").has_value());
    (void)f.click("Second difficulty");
    const auto saved = f.click("Save");
    const auto found = std::ranges::find_if(saved, [](const auto& frame) {
        return frame.get().project_output_group.kind == WORM_UI_PROJECT_OUTPUT_GROUP_UPDATE;
    });
    require_project_access(found != saved.end());
    const auto& action = found->get().project_output_group;
    require_project_access(action.group_index == 3 && action.family == wormedit::format_family_t::stepmania);
    require_project_access(action.stepmania.has_value() &&
                           action.stepmania->file_profile == wormedit::stepmania_profile_t::ssc);
    require_project_access(action.chart_ids.size() == 2 && action.chart_ids[0] == wormedit::chart_id_t{10} && action.chart_ids[1] == wormedit::chart_id_t{11});
    (void)f.harness.frame();
    (void)f.click("⋯");
    (void)f.harness.frame();
    (void)f.click("Delete…");
    (void)f.harness.frame();
    require_project_access(f.harness.drawn_text_center("Delete export target?").has_value());
    const auto deleted = f.click("Delete");
    require_project_access(std::ranges::any_of(deleted, [](const auto& frame) {
        return frame.get().project_output_group.kind == WORM_UI_PROJECT_OUTPUT_GROUP_DELETE &&
            frame.get().project_output_group.group_index == 3;
    }));
}

TEST_CASE("Project output group rows expose worker previews and the shared export action",
          "[frontend-state][event-harness][output-groups]") {
    output_group_fixture_t f{true};
    (void)f.click("⋯");
    (void)f.harness.frame();
    const auto preview = f.click("Preview");
    require_project_access(std::ranges::any_of(preview, [](const auto& frame) {
        return frame.get().project_output_group.kind == WORM_UI_PROJECT_OUTPUT_GROUP_PREVIEW &&
            frame.get().project_output_group.group_index == 3;
    }));
    (void)f.harness.frame();
    require_project_access(f.harness.drawn_text_center("new").has_value());
    require_project_access(f.harness.drawn_text_center("copy").has_value());
    require_project_access(f.harness.drawn_text_center("123 bytes").has_value());
    require_project_access(
        f.harness.drawn_text_center("A complete conversion warning").has_value());
    const auto exported = f.click("Export");
    const auto found = std::ranges::find_if(exported, [](const auto& frame) {
        return frame.get().compose.kind == WORM_UI_COMPOSE_ACTION_EXPORT_OUTPUT_GROUP;
    });
    require_project_access(found != exported.end());
    const auto& action = found->get();
    require_project_access(action.compose.resource.output_group_index == 3);
    require_project_access(action.stamp.project_id.value == f.harness.view().project_id.value);
    require_project_access(action.stamp.document_revision == f.harness.view().document_revision);
    require_project_access(action.stamp.chart_id.value == 10);
    require_project_access(action.compose.resource.existing_files == WORM_UI_EXISTING_FILES_SAVED);

    (void)f.harness.frame();
    (void)f.click("⋯");
    (void)f.harness.frame();
    const auto replaced = f.click("Export · Replace existing");
    require_project_access(std::ranges::any_of(replaced, [](const auto& frame) {
        return frame.get().compose.kind == WORM_UI_COMPOSE_ACTION_EXPORT_OUTPUT_GROUP &&
               frame.get().compose.resource.existing_files == WORM_UI_EXISTING_FILES_REPLACE;
    }));

    (void)f.harness.frame();
    (void)f.click("⋯");
    (void)f.harness.frame();
    (void)f.click("Duplicate");
    (void)f.harness.frame();
    require_project_access(f.harness.drawn_text_center("Create export target").has_value());
    const auto duplicated = f.click("Save");
    const auto copy = std::ranges::find_if(duplicated, [](const auto& frame) {
        return frame.get().project_output_group.kind == WORM_UI_PROJECT_OUTPUT_GROUP_CREATE;
    });
    require_project_access(copy != duplicated.end());
    require_project_access(std::string_view{copy->get().project_output_group.name} == "SSC release copy");
    require_project_access(std::string_view{copy->get().project_output_group.path} == "exports/song.ssc");
    require_project_access(copy->get().project_output_group.family == wormedit::format_family_t::stepmania);
    require_project_access(copy->get().project_output_group.stepmania.has_value());
    require_project_access(copy->get().project_output_group.chart_ids.size() == 1 &&
                           copy->get().project_output_group.chart_ids[0] == wormedit::chart_id_t{10});
}

TEST_CASE("Project export target dialogs cancel and retire on stale context",
          "[frontend-state][event-harness][output-groups]") {
    output_group_fixture_t f{true};
    (void)f.click("⋯");
    (void)f.harness.frame();
    (void)f.click("Edit");
    (void)f.harness.frame();
    require_project_access(f.harness.drawn_text_center("Edit export · SSC release").has_value());
    const std::array escape{key_event(SDL_EVENT_KEY_DOWN, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE)};
    const auto cancelled = f.harness.frame(escape);
    require_project_access(cancelled.get().project_output_group.kind == WORM_UI_PROJECT_OUTPUT_GROUP_NONE);
    (void)f.harness.frame();
    require_project_access(!f.harness.drawn_text_center("Edit export · SSC release").has_value());

    (void)f.click("⋯");
    (void)f.harness.frame();
    (void)f.click("Edit");
    (void)f.harness.frame();
    ++f.harness.view().setup->document_revision;
    (void)f.harness.frame();
    require_project_access(!f.harness.drawn_text_center("Edit export · SSC release").has_value());

    --f.harness.view().setup->document_revision;
    (void)f.click("⋯");
    (void)f.harness.frame();
    (void)f.click("Delete…");
    (void)f.harness.frame();
    require_project_access(f.harness.drawn_text_center("Delete export target?").has_value());
    ++f.harness.view().setup->session_generation;
    (void)f.harness.frame();
    require_project_access(!f.harness.drawn_text_center("Delete export target?").has_value());
}

TEST_CASE("Double-clicking a stem note arms it without opening its label editor",
          "[frontend-state][event-harness][scratchpad-stem-arm]") {
    const auto kind = GENERATE(0, 1, 2);
    nuklear_event_harness_t harness{1280, 900};
    section_import_require(harness.ready());
    auto& view = harness.view().compose;
    const std::array motion{mouse_motion(300, 400)};
    const auto hover = harness.frame(motion);
    section_import_require(hover.get().input.compose_has_pointer_hover);
    const auto x = hover.get().input.compose_pointer_hover_x_pixels;
    const auto y = hover.get().input.compose_pointer_hover_y_pixels;
    wormedit::ui::compose_note_view_t note{};
    note.bounds = {x - 15, y - 5, x + 15, y + 5};
    note.note_id.value = 5;
    note.lane_id.value = 1;
    note.sound_resource_id.value = 40;
    note.sound_label = "01";
    note.sound_detail = "stem.wav";
    note.sound_is_stem = kind != 0;
    note.sound_missing = kind == 2;
    view.note_endpoints = {note};
    (void)harness.frame();
    const auto clicks = click_at(harness, 300, 400, true);
    const auto* source = find_compose_input(clicks, WORM_UI_COMPOSE_INPUT_DRAW_SOURCE);
    const auto* label = find_compose_input(clicks, WORM_UI_COMPOSE_INPUT_NOTE_DOUBLE_CLICK);
    if (kind == 1) {
        section_import_require(source != nullptr);
        expect_draw(source->resource_id.value == 40);
        expect_draw(!label);
        view.draw_source = {wormedit::ui::draw_source_kind_t::sound, {40}};
        const auto& state = worm_ui_nuklear_compose_state();
        expect_draw(worm_ui_nuklear_armed_dock_sound(state, view) == 40);
        view.draw_source_missing = true;
        expect_draw(worm_ui_nuklear_armed_dock_sound(state, view) == 0);
    } else {
        expect_draw(!source);
        expect_draw(label != nullptr);
    }
}

TEST_CASE("File Save project can queue through its own menu release capture",
          "[frontend-state][event-harness][save-shortcut][save-menu]") {
    nuklear_event_harness_t harness{1280, 900};
    auto& view = harness.view();
    view.project_has_native_path = true;
    view.menu_commands.resize(1);
    view.menu_commands[0] = {.id = "document.save_project", .enabled = true};
    (void)harness.frame();
    const auto file = harness.drawn_text_center("File");
    section_import_require(file.has_value());
    (void)click_at(harness, file->first, file->second);
    const auto save = harness.drawn_text_center("Save project");
    section_import_require(save.has_value());
    const auto frames = click_at(harness, save->first, save->second);
    section_import_require(std::ranges::any_of(frames, [](const auto& frame) {
        return std::string_view{frame.get().menu_command_id} == "document.save_project";
    }));
    expect_draw(worm_ui_frontend_request_save_project(view.project_id.value));
    expect_draw(harness.frame().get().kind == WORM_UI_WORKSPACE_ACTION_SAVE_PROJECT);
}

namespace {
void select_two_project_charts(nuklear_event_harness_t& harness) {
    click_label(harness, "First chart");
    const auto second = harness.drawn_text_center("Second chart");
    REQUIRE(second);
    for (const bool down : {true, false}) {
        const std::array events{mouse_motion(second->first, second->second),
            mouse_button(down, second->first, second->second)};
        (void)harness.frame(events, SDL_KMOD_SHIFT);
    }
    (void)harness.frame();
    REQUIRE(harness.drawn_text_center("2 selected"));
}
}

TEST_CASE("Project selection popovers apply author and unset rating to two charts", "[event-harness][project-selection]") {
    const auto rating = GENERATE(false, true);
    chart_reorder_fixture_t f;
    select_two_project_charts(f.harness);
    click_label(f.harness, rating ? "Set rating…" : "Set author…");
    if (rating) click_label(f.harness, "Unset rating");
    else {
        SDL_Event text{};
        text.type = SDL_EVENT_TEXT_INPUT;
        text.text.text = "Batch Author";
        (void)f.harness.frame(std::span{&text, 1});
    }
    bool applied = false;
    for (const auto& frame : click_button(f.harness, "Apply")) {
        const auto& action = frame.get().project_chart;
        if (action.kind != WORM_UI_PROJECT_CHART_BATCH_METADATA) continue;
        applied = true;
        expect_lane_key(action.selected_chart_ids == std::vector{wormedit::chart_id_t{10}, wormedit::chart_id_t{20}});
        expect_lane_key(action.edit_author == !rating && action.edit_rating == rating);
        expect_lane_key(rating ? action.unset_rating : action.author == "Batch Author");
        expect_lane_key(action.document_revision == 53 && action.session_generation == 17);
    }
    expect_lane_key(applied);
    (void)f.harness.frame();
    expect_lane_key(!f.harness.drawn_text_center("Apply"));
}

TEST_CASE("Project rating popover explains invalid input and cancels on revision change", "[event-harness][project-selection]") {
    chart_reorder_fixture_t f;
    select_two_project_charts(f.harness);
    click_label(f.harness, "Set rating…");
    SDL_Event text{};
    text.type = SDL_EVENT_TEXT_INPUT;
    text.text.text = "bad";
    (void)f.harness.frame(std::span{&text, 1});
    REQUIRE(f.harness.drawn_text().find("Enter an integer numerator") != std::string::npos);
    for (const auto& frame : click_button(f.harness, "Apply"))
        expect_lane_key(frame.get().project_chart.kind == WORM_UI_PROJECT_CHART_NONE);
    (void)f.harness.frame();
    expect_lane_key(f.harness.drawn_text_center("Apply").has_value());
    ++f.harness.view().setup->document_revision;
    expect_lane_key(f.harness.frame().get().project_chart.kind == WORM_UI_PROJECT_CHART_NONE);
    (void)f.harness.frame();
    expect_lane_key(!f.harness.drawn_text_center("Apply"));
    click_label(f.harness, "Set author…");
    click_label(f.harness, "Cancel");
    click_label(f.harness, "Set rating…");
    const auto escape = key_event(SDL_EVENT_KEY_DOWN, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE);
    expect_lane_key(f.harness.frame(std::span{&escape, 1}).get().project_chart.kind == WORM_UI_PROJECT_CHART_NONE);
    const auto released = key_event(SDL_EVENT_KEY_UP, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE);
    (void)f.harness.frame(std::span{&released, 1});
    (void)f.harness.frame();
    expect_lane_key(!f.harness.drawn_text_center("Apply"));
    click_label(f.harness, "×");
    expect_lane_key(!f.harness.drawn_text_center("Set author…"));
}

TEST_CASE("Project selection bar duplicates the selection and confirms its deletion", "[event-harness][project-selection]") {
    const auto erase = GENERATE(false, true);
    chart_reorder_fixture_t f;
    select_two_project_charts(f.harness);
    if (erase) {
        for (const auto& frame : click_button(f.harness, "Delete…"))
            expect_lane_key(frame.get().project_chart.kind == WORM_UI_PROJECT_CHART_NONE);
        (void)f.harness.frame();
        REQUIRE(f.harness.drawn_text_center("2 selected charts"));
    }
    bool applied = false;
    for (const auto& frame : click_button(f.harness, erase ? "Delete" : "Duplicate")) {
        const auto& action = frame.get().project_chart;
        if (action.kind == WORM_UI_PROJECT_CHART_NONE) continue;
        applied = true;
        expect_lane_key(action.kind == (erase ? WORM_UI_PROJECT_CHART_DELETE : WORM_UI_PROJECT_CHART_DUPLICATE));
        expect_lane_key(action.selected_chart_ids == std::vector{wormedit::chart_id_t{10}, wormedit::chart_id_t{20}});
    }
    expect_lane_key(applied);
}

TEST_CASE("Unsaved export targets offer Save without publishing an export",
          "[event-harness][output-groups][export-onboarding]") {
    output_group_fixture_t fixture{true};
    fixture.harness.view().setup->project_has_native_path = false;
    (void)fixture.harness.frame();
    require_project_access(fixture.harness.drawn_text_center("Save project…").has_value());
    const auto frames = fixture.click("Save project…");
    require_project_access(std::ranges::any_of(frames, [](const auto& frame) {
        return frame.get().kind == WORM_UI_WORKSPACE_ACTION_SAVE_PROJECT;
    }));
    for (const auto& frame : frames) {
        require_project_access(frame.get().compose.kind != WORM_UI_COMPOSE_ACTION_EXPORT_OUTPUT_GROUP);
        require_project_access(frame.get().project_output_group.kind == WORM_UI_PROJECT_OUTPUT_GROUP_NONE);
    }
}

TEST_CASE("Saved export targets expose a stamped Preview beside Export",
          "[event-harness][output-groups][export-onboarding]") {
    output_group_fixture_t fixture{true};
    const auto frames = fixture.click("Preview");
    const auto found = std::ranges::find_if(frames, [](const auto& frame) {
        return frame.get().project_output_group.kind == WORM_UI_PROJECT_OUTPUT_GROUP_PREVIEW;
    });
    require_project_access(found != frames.end());
    const auto& action = found->get().project_output_group;
    require_project_access(action.project_id == fixture.harness.view().project_id);
    require_project_access(action.document_revision == fixture.harness.view().document_revision);
    require_project_access(action.session_generation == 8);
    require_project_access(action.group_index == 3);
    (void)fixture.harness.frame();
    require_project_access(fixture.harness.drawn_text_center("123 bytes").has_value());
    require_project_access(fixture.harness.drawn_text_center("A complete conversion warning").has_value());
}
