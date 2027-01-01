#include "../sys/session_window_overloads.h"
#include "compose_event_fixture.h"
#include "nuklear_event_harness.h"
#include "nuklear_event_steps.h"
#include "sys/app/application_command_state.h"
#include "sys/compose/actions/compose_audition_requests.h"
#include "sys/compose/input/compose_navigation.h"
#include "sys/compose/views/compose_view.h"
#include "sys/project/workspace_view.h"
#include "ui/nuklear/app/frontend_compose_input.h"
#include "ui/nuklear/compose/compose_canvas.h"
#include "ui/nuklear/compose/compose_export_cuts.h"
#include "ui/nuklear/compose/compose_state.h"
#include <wormedit/core/command.h>
#include <wormedit/core/interaction_cursor_pose.h>
#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/formats/native_project.h>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <string>
#include <string_view>
#include <utility>

using namespace wormedit::test;
using namespace wormedit;
using namespace wormedit::sys;

TEST_CASE("Unavailable overview tooltip stays on its row and preserves panel tooltips",
          "[unit][frontend-state][frontend][event-harness][tooltip]") {
    nuklear_event_harness_t harness{1280, 900};
    REQUIRE(harness.ready());
    auto& compose = harness.view().compose;
    compose.has_bgm_events = true;
    compose.bgm_bar_reserved = true;
    compose.bgm_bar_available = false;
    (void)harness.frame();
    (void)harness.hover_widget("Sounds panel (Shift-click to add; drag to reorder)");
    check_tooltip_text(harness, "Sounds panel (Shift-click to add; drag to reorder)");
    check_no_tooltip_text(harness, "Audio is unavailable for this chart overview.");
    (void)harness.hover_widget("Layers panel (Ctrl/Cmd+L; Shift-click to add)");
    check_tooltip_text(harness, "Layers panel (Ctrl/Cmd+L; Shift-click to add)");
    check_no_tooltip_text(harness, "Audio is unavailable for this chart overview.");
    hover_at(harness, 351, 120);
    check_tooltip_text(harness, "Audio is unavailable for this chart overview.");
    check_no_tooltip_text(harness, "Sounds panel (Shift-click to add; drag to reorder)");
}

TEST_CASE("Stopped Compose seek bar emits navigation and drag seeks",
          "[unit][frontend-state][event-harness][seek-bar]") {
    nuklear_event_harness_t harness{1280, 900};
    REQUIRE(harness.ready());
    harness.view().transport_available = true;
    harness.view().transport_end_frame = 4'410'000;
    (void)harness.frame();
    const auto clicked = click_at(harness, 640, 88);
    CHECK(clicked.front().get().kind == WORM_UI_WORKSPACE_ACTION_TRANSPORT_SEEK);
    CHECK(clicked.front().get().transport.seek_frame > 2'000'000);
    CHECK(clicked.front().get().transport.seek_frame < 2'400'000);
    const std::array down{mouse_motion(320, 88), mouse_button(true, 320, 88)};
    (void)harness.frame(down);
    const std::array moved{mouse_motion(960, 88)};
    const auto dragged = harness.frame(moved);
    CHECK(dragged.get().kind == WORM_UI_WORKSPACE_ACTION_TRANSPORT_SEEK);
    CHECK(dragged.get().transport.seek_frame > 3'000'000);
}

namespace {
// A compose view whose status-bar overview has no audio row, so the overview label is drawn.
void configure_empty_overview(nuklear_event_harness_t& harness) {
    auto& compose = harness.view().compose;
    compose.visible = true;
    compose.scene_available = true;
    compose.has_bgm_events = true;

    compose.bgm_bar_reserved = true;
}

constexpr char overview_tooltip[] = "Audio is unavailable for this chart overview.";
}

TEST_CASE("Overview tooltip shows on an uncovered overview label", "[tooltip][event-harness]") {
    nuklear_event_harness_t harness{1280, 720};
    configure_empty_overview(harness);
    (void)harness.frame();
    const auto label = harness.drawn_text_center("Overview unavailable");
    REQUIRE(label);
    hover_overview_label(harness, *label);
    CHECK(harness.drawn_text_center(overview_tooltip).has_value());
}

TEST_CASE("Overview tooltip stays hidden under a covering Tap timing window", "[tooltip][event-harness]") {
    nuklear_event_harness_t harness{1280, 720};
    configure_empty_overview(harness);
    harness.view().tap_timing.visible = true;
    (void)harness.frame();
    (void)harness.frame();
    const auto label = harness.drawn_text_center("Overview unavailable");
    REQUIRE(label);
    cover_with_tap_tool(harness, *label, 1280, 720);
    wormedit::ui::testing_rect_view_t tap{};
    REQUIRE(worm_ui_frontend_window_bounds_for_testing("Tap timing", &tap));
    // The label must lie inside the covering window for this case to test coverage.
    const bool inside_x = label->first >= tap.x && label->first <= tap.x + tap.width;
    const bool inside_y = label->second >= tap.y && label->second <= tap.y + tap.height;
    REQUIRE(inside_x);
    REQUIRE(inside_y);
    hover_overview_label(harness, *label);
    CHECK_FALSE(harness.drawn_text_center(overview_tooltip).has_value());
}

TEST_CASE("Production Page travel settles its owned destination when playback starts",
          "[frontend-state][event-harness][navigation-consolidation]") {
    t422_fixture_t f{t422_song()};
    f.interaction->pixels_per_standard_measure = 1536;
    f.application.preferences.editor_preferences.scroll_directions.fill(1);
    f.project(); (void)f.harness.frame();
    const auto page = key_event(SDL_EVENT_KEY_DOWN, SDLK_PAGEDOWN, SDL_SCANCODE_PAGEDOWN);
    (void)f.dispatch(f.harness.frame(std::span{&page, 1}));
    expect_t422(f.cache.navigation_travel.target.has_value());
    const auto destination = *f.cache.navigation_travel.target;
    const auto cursor = f.interaction->cursor;
    const auto previous_scroll = f.interaction->viewport_scroll_pixels;
    expect_t422(previous_scroll != destination);
    test_transport_t transport{f.application, true};
    f.project();
    (void)f.dispatch(f.harness.frame());
    expect_t422(!f.cache.navigation_travel.target);
    expect_t422(f.interaction->viewport_scroll_pixels == destination);
    expect_t422(f.interaction->cursor == cursor);
    expect_t422(f.history.undo.empty());
}

TEST_CASE("Production arrow and Alt wheel share stopped paused and playing step policy",
          "[frontend-state][event-harness][navigation-consolidation]") {
    const auto mode = GENERATE(0, 1, 2);
    const auto arrow = GENERATE(false, true);
    t422_fixture_t f{t422_song()};
    test_transport_t transport{f.application, mode == 2};
    transport.paused = [=] { return mode == 1; };
    int seeks = 0;
    transport.seek_frame = [&](std::uint64_t) {
        ++seeks;
        return compose_action_outcome_t::from(std::string{}, notification_severity_t::hint,
                                              notification_source_t::input);
    };
    f.application.project.transport.preview_playhead_absolute_row = 480;
    f.application.project.compose_view.edit_snap_enabled = true;
    f.application.project.compose_view.requested_snap_denominators[1] = 16;
    f.interaction->active_snap_denominator = 16;
    f.application.preferences.editor_preferences.scroll_directions.fill(1);
    place_cursor_at(*f.interaction, {measure_id_t{1}, 480});
    f.project(); (void)f.harness.frame();
    const auto previous_cursor = f.interaction->cursor;
    const auto viewport = compose_canvas_viewport_for_testing();
    expect_t422(viewport.has_value());
    SDL_Event event = key_event(SDL_EVENT_KEY_DOWN, SDLK_DOWN, SDL_SCANCODE_DOWN);
    if (!arrow) {
        event = {}; event.type = SDL_EVENT_MOUSE_WHEEL; event.wheel.y = -1;
        event.wheel.mouse_x = viewport->x + viewport->width / 2;
        event.wheel.mouse_y = viewport->y + viewport->height / 2;
    }
    const auto frame = f.harness.frame(std::span{&event, 1}, arrow ? SDL_KMOD_NONE : SDL_KMOD_ALT);
    CAPTURE(mode, arrow, frame.get().input.compose_inputs.size(), f.interaction->active_snap_denominator);
    expect_t422(frame.get().input.compose_inputs.size() > 0);
    (void)f.dispatch(frame);
    expect_t422(seeks == (mode == 2 ? 1 : 0));
    expect_t422(f.application.project.transport.preview_playhead_absolute_row == (mode == 2 ? 720 : 480));
    CAPTURE(f.interaction->cursor.row, f.interaction->cursor.measure.value, previous_cursor.row);
    expect_t422(f.interaction->cursor == (mode == 2 ? previous_cursor : local_position_t{previous_cursor.measure, previous_cursor.row + 60}));
    expect_t422(f.history.undo.empty());
}

namespace {
auto make_rounded_cut_navigation_song() -> song_document_t {
    auto song = make_timing_placement_song(false);
    auto& chart = song.charts.front();
    for (std::uint64_t id = 13; id <= 128; ++id)
        chart.measures.push_back({.id = measure_id_t{id}});
    chart.bpms.front().beats_per_minute = {381024000, 2880079};
    chart.beat_zero_audio_offset_seconds = {5539, 44100};
    chart.measures[64].notes.push_back({.id = object_id_t{7001},
        .position = {measure_id_t{65}, 0}, .lane = lane_id_t{1}});
    const auto timing = timing_index_t::from(chart);
    expect_t422(timing.value.has_value());
    const auto cut = export_cut_interval_t::from_rows(*timing.value, 57600, 61440);
    expect_t422(cut.has_value());
    song.export_cuts = {{.id = object_id_t{9001},
        .begin_milliseconds = cut->begin_milliseconds, .end_milliseconds = cut->end_milliseconds}};
    return song;
}
}

TEST_CASE("Stopped arrow steps align with the projected snap grid across rounded audio cuts",
          "[frontend-state][event-harness][cut-snap-navigation]") {
    const auto downscroll = GENERATE(false, true);
    const auto denominator = GENERATE(8ULL, 16ULL, 24ULL);
    t422_fixture_t f{make_rounded_cut_navigation_song()};
    f.application.preferences.editor_preferences.scroll_directions.fill(downscroll ? 2 : 1);
    f.application.project.compose_view.requested_snap_denominators[1] = denominator;
    f.project();
    const auto& chart = *f.history.read_chart(chart_id_t{1});
    const auto& index = *f.history.indices(chart.id)->measures;
    const auto step = 960 / denominator;
    const auto origin = downscroll ? 57600 - step : 61440 + step;
    const auto target = 61440;
    const auto position = index.position_at(origin);
    expect_t422(position.has_value());
    expect_t422(dispatch_editor_action(f.history, *f.interaction,
        jump_edit_cursor_action_t{*position, f.history.document.revision}).accepted);
    f.project();
    (void)f.harness.frame();
    const auto up = key_event(SDL_EVENT_KEY_DOWN, SDLK_UP, SDL_SCANCODE_UP);
    (void)f.dispatch(f.harness.frame(std::span{&up, 1}));
    f.project();
    CAPTURE(downscroll, denominator, origin, target, f.interaction->cursor.row);
    expect_t422(index.row_of(f.interaction->cursor) == target);
    expect_t422(f.interaction->cursor_subrow == 0.0);
    const auto& grid = f.flattened.compose.grid.row;
    const auto line = std::ranges::find(grid, target, &exact_chart_row_t::whole_rows);
    expect_t422(line != grid.end());
    const auto offset = static_cast<std::size_t>(line - grid.begin());
    const auto& view = f.harness.view().compose;
    expect_t422(std::abs(view.grid_lines[offset].y_pixels -
        *f.interaction->fixed_cursor_screen_y_pixels) < 0.000001);
    expect_t422(t422_note_screen_center(f, 7001).has_value());
    expect_t422(f.history.undo.empty());
}

TEST_CASE("Drawn export cut grips resize through production input with one Undo",
          "[frontend-state][event-harness][export-cut][cut-grip-workflow]") {
    const auto downscroll = GENERATE(false, true);
    const auto edge = GENERATE(wormedit::span_handle_t::begin, wormedit::span_handle_t::end);
    auto song = t422_song();
    song.export_cuts = {{.id = object_id_t{9001}, .begin_milliseconds = 500, .end_milliseconds = 1500}};
    t422_fixture_t f{std::move(song)};
    f.application.project.compose_view.compose_timing_focus = true;
    f.application.project.compose_view.requested_snap_denominators[1] = 16;
    f.application.preferences.editor_preferences.scroll_directions.fill(downscroll ? 2 : 1);
    set_cursor_scale(*f.interaction, 960);
    f.project();
    (void)f.harness.frame();
    const auto viewport = compose_canvas_viewport_for_testing();
    expect_t422(viewport.has_value());
    const auto& view = f.harness.view().compose;
    const auto grip = ui::compose_export_cut_handle_t::from(view, view.export_cuts.front(), edge);
    expect_t422(grip.has_value());
    const auto x = viewport->x + static_cast<float>((grip->bounds.left + grip->bounds.right) / 2 *
        viewport->width / view.viewport_width_pixels);
    const auto y = viewport->y + static_cast<float>((grip->bounds.top + 4) *
        viewport->height / view.viewport_height_pixels);
    (void)f.dispatch(f.harness.frame(std::array{mouse_motion(x, y), mouse_button(true, x, y)}));
    expect_t422(worm_ui_nuklear_compose_state().audio_span_drag.candidate_active);
    const auto destination = y + static_cast<float>((downscroll ? -120 : 120) *
        viewport->height / view.viewport_height_pixels);
    const auto motion = mouse_motion(x, destination);
    (void)f.dispatch(f.harness.frame(std::span{&motion, 1}));
    const auto release = mouse_button(false, x, destination);
    (void)f.dispatch(f.harness.frame(std::span{&release, 1}));
    const auto cut = f.history.document.export_cuts.front();
    expect_t422(cut.begin_milliseconds == (edge == wormedit::span_handle_t::begin ? 750 : 500));
    expect_t422(cut.end_milliseconds == (edge == wormedit::span_handle_t::end ? 1750 : 1500));
    expect_t422(f.history.undo.size() == 1);
    expect_t422(!worm_ui_nuklear_compose_state().audio_span_drag.candidate_active);
    expect_t422(static_cast<bool>(undo_document_command(f.history)));
    f.project();
    expect_t422(f.history.document.export_cuts.front().begin_milliseconds == 500);
    expect_t422(f.history.document.export_cuts.front().end_milliseconds == 1500);
    expect_t422(static_cast<bool>(redo_document_command(f.history)));
    f.project();
    expect_t422(f.history.document.export_cuts.front() == cut);
}

namespace {
void prepare_navigation_overview(t422_fixture_t& f, wormedit::ui::compose_waveform_overview_row_view_t& row) {
    auto& v = f.harness.view().compose;
    v.bgm_bar_reserved = true; v.bgm_bar_rows = {row};
    v.bgm_bar_begin_fraction = 0; v.bgm_bar_end_fraction = 1;
    v.waveform_overview_visible_begin_fraction = 0.1;
    v.waveform_overview_visible_end_fraction = 0.3;
    v.selected_audio_asset_id.value = 1;
    v.waveform_overview_total_frames = 192000;
    v.waveform_overview_sample_rate = 48000;
    f.cache.waveform.waveform_overview_total_frames = 192000;
    f.cache.waveform.waveform_overview_sample_rate = 48000;
    (void)f.harness.frame();
}
}

TEST_CASE("Production overview drag synchronizes the fixed edit cursor anchor",
          "[frontend-state][event-harness][navigation-consolidation]") {
    t422_fixture_t f{t422_song()};
    f.interaction->pixels_per_standard_measure = 1536;
    f.project();
    wormedit::ui::compose_waveform_overview_row_view_t row{};
    prepare_navigation_overview(f, row);
    const auto cursor = f.interaction->cursor;
    const auto previous_scroll = f.interaction->viewport_scroll_pixels;
    const std::array press{mouse_motion(351, 120), mouse_button(true, 351, 120)};
    (void)f.dispatch(f.harness.frame(press));
    const auto capture = worm_ui_nuklear_compose_state().waveform_drag.waveform_overview_capture;
    expect_t422(capture.width > 0);
    const auto x = static_cast<float>(capture.left + capture.width * 0.8);
    const auto move = mouse_motion(x, 120);
    const auto frame = f.harness.frame(std::span{&move, 1});
    expect_t422(frame.get().input.compose_inputs.size() == 1);
    expect_t422(frame.get().input.compose_inputs[0].kind == WORM_UI_COMPOSE_INPUT_WAVEFORM_OVERVIEW_SEEK);
    (void)f.dispatch(frame);
    expect_t422(f.interaction->viewport_scroll_pixels != previous_scroll);
    expect_t422(f.interaction->cursor != cursor);
    expect_t422(f.history.undo.empty());
}

TEST_CASE("Production Escape and modal open clear the fractional Alt wheel navigation latch",
          "[frontend-state][event-harness][navigation-consolidation]") {
    const auto modal = GENERATE(false, true);
    nuklear_event_harness_t h;
    (void)h.frame();
    SDL_Event wheel{};
    wheel.type = SDL_EVENT_MOUSE_WHEEL; wheel.wheel.y = 0.125f;
    wheel.wheel.mouse_x = 480; wheel.wheel.mouse_y = 400;
    expect_t422(h.frame(std::span{&wheel, 1}, SDL_KMOD_ALT).get().input.compose_inputs.size() == 1);
    expect_t422(worm_ui_nuklear_compose_state().range_selection.alt_wheel_last_event_ms.has_value());
    const auto cancel = modal ? key_event(SDL_EVENT_KEY_DOWN, SDLK_G, SDL_SCANCODE_G)
                              : key_event(SDL_EVENT_KEY_DOWN, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE);
    (void)h.frame(std::span{&cancel, 1}, modal ? SDL_KMOD_CTRL : SDL_KMOD_ALT);
    expect_t422(!worm_ui_nuklear_compose_state().range_selection.alt_wheel_last_event_ms);
    if (modal) {
        expect_t422(worm_ui_nuklear_compose_state().dialogs.go_to_measure_open);
        const auto escape = key_event(SDL_EVENT_KEY_DOWN, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE);
        (void)h.frame(std::span{&escape, 1});
    }
    wheel.wheel.y = -0.125f;
    expect_t422(h.frame(std::span{&wheel, 1}, SDL_KMOD_ALT).get().input.compose_inputs.size() == 1);
}

TEST_CASE("Production Go to measure modal shares playing position navigation",
          "[frontend-state][event-harness][navigation-measure]") {
    const auto mode = GENERATE(0, 1, 2, 3);
    t422_fixture_t f{t422_song()};
    int seeks = 0;
    test_transport_t transport{f.application, mode >= 2};
    transport.paused = [=] { return mode == 1; };
    transport.seek_frame = [&](std::uint64_t) {
        ++seeks;
        if (mode == 3)
            return compose_action_outcome_t::blocked("Seek rejected.", notification_source_t::audio);
        return compose_action_outcome_t::from(std::string{}, notification_severity_t::hint,
                                              notification_source_t::input);
    };
    f.project(); (void)f.harness.frame();
    const auto previous = f.interaction->cursor;
    const auto go = key_event(SDL_EVENT_KEY_DOWN, SDLK_G, SDL_SCANCODE_G);
    (void)f.harness.frame(std::span{&go, 1}, SDL_KMOD_CTRL);
    expect_t422(worm_ui_nuklear_compose_state().dialogs.go_to_measure_open);
    SDL_Event text{}; text.type = SDL_EVENT_TEXT_INPUT; text.text.text = "2";
    (void)f.harness.frame(std::span{&text, 1});
    const auto enter = key_event(SDL_EVENT_KEY_DOWN, SDLK_RETURN, SDL_SCANCODE_RETURN);
    const auto frame = f.harness.frame(std::span{&enter, 1});
    expect_t422(frame.get().compose.kind == WORM_UI_COMPOSE_ACTION_GO_TO_MEASURE);
    expect_t422(frame.get().compose.measure.number == 2);
    const auto outcome = navigate_compose_measure(f.history, *f.interaction, f.application,
                                                 frame.get().compose.measure.number);
    expect_t422(outcome.accepted);
    expect_t422((outcome.severity == notification_severity_t::warning) == (mode == 3));
    expect_t422(seeks == (mode >= 2 ? 1 : 0));
    expect_t422((f.interaction->cursor == previous) == (mode >= 2));
    expect_t422(f.history.undo.empty());
}

TEST_CASE("Production Reset editor view menu keeps cursor synchronized with its viewport",
          "[frontend-state][event-harness][navigation-reset]") {
    t422_fixture_t f{t422_song()};
    place_cursor_at(*f.interaction, {measure_id_t{2}, 720});
    f.interaction->viewport_scroll_pixels = 1200;
    f.interaction->pixels_per_standard_measure = 768;
    f.project(); (void)f.harness.frame();
    const auto previous = f.interaction->cursor;
    const auto view = f.harness.drawn_text_center("View");
    expect_t422(view.has_value());
    (void)click_at(f.harness, view->first, view->second);
    const auto reset = f.harness.drawn_text_center("Reset editor view");
    expect_t422(reset.has_value());
    const auto frames = click_at(f.harness, reset->first, reset->second);
    expect_t422(std::ranges::any_of(frames, [](const auto& frame) {
        return frame.get().compose.kind == WORM_UI_COMPOSE_ACTION_RESET_VIEW;
    }));
    const auto result = reset_compose_navigation_view(f.history, *f.interaction);
    expect_t422(result.accepted);
    expect_t422(f.interaction->viewport_scroll_pixels == 0);
    expect_t422(f.interaction->cursor != previous);
    expect_t422(f.history.undo.empty());
}

TEST_CASE("Production overview clicks preserve playing paused and stopped preferences",
          "[frontend-state][event-harness][navigation-minimap]") {
    const auto mode = GENERATE(0, 1, 2, 3);
    const auto primary = GENERATE(false, true);
    t422_fixture_t f{t422_song()};
    bool paused = mode == 1 || mode == 2;
    int seeks = 0, stops = 0;
    std::uint64_t sought_frame = 0;
    test_transport_t transport{f.application, mode == 3};
    transport.paused = [&] { return paused; };
    transport.seek_frame = [&](std::uint64_t frame) {
        sought_frame = frame;
        ++seeks;
        return compose_action_outcome_t::from(std::string{}, notification_severity_t::hint,
                                              notification_source_t::input);
    };
    transport.hard_stop = [&] { ++stops; paused = false; };
    f.application.preferences.minimap_click_moves_paused_playhead = mode == 2;
    f.project();
    wormedit::ui::compose_waveform_overview_row_view_t row{};
    prepare_navigation_overview(f, row);
    const auto previous = f.interaction->cursor;
    const auto modifiers = primary ? wormedit::test::primary_modifier : SDL_KMOD_NONE;
    const std::array press{mouse_motion(351, 120), mouse_button(true, 351, 120)};
    (void)f.dispatch(f.harness.frame(press, modifiers));
    const auto up = mouse_button(false, 351, 120);
    const auto frame = f.harness.frame(std::span{&up, 1}, modifiers);
    const std::vector frames{frame};
    const auto* click = find_compose_input(frames, WORM_UI_COMPOSE_INPUT_WAVEFORM_OVERVIEW_CLICK);
    expect_t422(click != nullptr);
    (void)f.dispatch(frame);
    const auto seeks_expected = mode == 3 || ((mode == 1 || mode == 2) && (primary != (mode == 2)));
    expect_t422(seeks == (seeks_expected ? 1 : 0));
    expect_t422(stops == ((mode == 1 || mode == 2) && !seeks_expected ? 1 : 0));
    expect_t422(f.interaction->cursor != previous);
    expect_t422(f.history.undo.empty());
    if (seeks_expected) expect_t422(sought_frame > 0 && sought_frame % 24000 != 0);
}

TEST_CASE("Production Ctrl click auditions only a note remaining selected",
          "[frontend-state][event-harness][selection-consolidation]") {
    const auto initially_selected = GENERATE(false, true);
    t422_fixture_t f{t422_song()};
    if (!initially_selected) {
        f.interaction->erase_selected_objects_if([](const auto& object) {
            return object == editor_selection_object_t{editor_selection_object_kind_t::note, object_id_t{101}};
        });
    }
    f.application.preferences.editor_preferences.audition_on_click = true;
    f.project(); (void)f.harness.frame();
    const auto note = t422_note_screen_center(f, 101);
    expect_t422(note.has_value());
    const std::array press{mouse_motion(note->first, note->second),
        mouse_button(true, note->first, note->second)};
    const auto down = f.harness.frame(press, SDL_KMOD_CTRL);
    (void)f.dispatch(down);
    const auto up = mouse_button(false, note->first, note->second);
    const auto released = f.harness.frame(std::span{&up, 1}, SDL_KMOD_CTRL);
    (void)f.dispatch(released);
    expect_t422((std::ranges::find(f.interaction->selected_note_ids(), object_id_t{101}) ==
                 f.interaction->selected_note_ids().end()) == initially_selected);
    expect_t422(f.application.project.auditions.has_pending_request() == !initially_selected);
    expect_t422(f.history.undo.empty());
}

TEST_CASE("Production marquee includes visible beat markers in its mixed selection",
          "[frontend-state][event-harness][selection-marquee]") {
    auto song = t422_song();
    song.charts.front().bookmarks.push_back({.id = object_id_t{501}, .label = "Selection marker", .anchor = marker_anchor_t::beat,
        .position = local_position_t{measure_id_t{1}, 240}});
    song.charts.front().sections.push_back({.id = object_id_t{502}, .label = "Selection section",
        .beat_span = position_span_t{{measure_id_t{1}, 300}, {measure_id_t{1}, 600}}});
    t422_fixture_t f{std::move(song)};
    const auto first = placement_point(f, 60, 4);
    const auto last = placement_point(f, 800, 1);
    const std::array press{mouse_motion(first.first, first.second), mouse_button(true, first.first, first.second)};
    (void)f.dispatch(f.harness.frame(press));
    const auto move = mouse_motion(last.first, last.second);
    const auto moved = f.harness.frame(std::span{&move, 1});
    expect_t422(find_compose_input(std::vector{moved}, WORM_UI_COMPOSE_INPUT_AREA_SELECTION_BEGIN) != nullptr);
    (void)f.dispatch(moved);
    const auto up = mouse_button(false, last.first, last.second);
    (void)f.dispatch(f.harness.frame(std::span{&up, 1}));
    const auto marker = editor_selection_object_t{editor_selection_object_kind_t::bookmark, object_id_t{501}};
    expect_t422(std::ranges::find(f.interaction->selected_object_ids(), marker) != f.interaction->selected_object_ids().end());
    const auto section = editor_selection_object_t{editor_selection_object_kind_t::section, object_id_t{502}};
    expect_t422(std::ranges::find(f.interaction->selected_object_ids(), section) != f.interaction->selected_object_ids().end());
    expect_t422(!f.interaction->selected_note_ids().empty());
    expect_t422(editor_quantize_selection(*f.interaction).notes == f.interaction->selected_note_ids());
    expect_t422(f.history.undo.empty());
}

TEST_CASE("Transport rate label comes from the view and is selected by stable id",
          "[frontend-state][event-harness][catalog-wiring]") {
    nuklear_event_harness_t harness;
    REQUIRE(harness.ready());
    static constexpr wormedit::ui::kind_descriptor_view_t<wormedit::audio::playback_rate_id_t> entries[]{
        {.id = wormedit::audio::playback_rate_id_t::normal, .label = "R@"},
        {.id = wormedit::audio::playback_rate_id_t::nine_tenths, .label = "S@"}};
    harness.view().playback_rates = {.entries = {std::begin(entries), std::end(entries)}};
    harness.view().transport_rate_id = wormedit::audio::playback_rate_id_t::normal;
    harness.view().transport_rate_index = 255;
    harness.view().transport_available = true;
    static_cast<void>(harness.frame());
    CHECK(harness.drawn_text().find("R@") != std::string::npos);
}
