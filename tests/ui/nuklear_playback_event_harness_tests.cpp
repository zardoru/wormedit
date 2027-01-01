#include "../sys/session_window_overloads.h"
#include "compose_event_fixture.h"
#include "nuklear_event_harness.h"
#include "nuklear_event_steps.h"
#include "sys/app/application_command_state.h"
#include "sys/audio/inline_preview_cursor.h"
#include "sys/audio/transport_player_actions.h"
#include "sys/commands/application_command_dispatch.h"
#include "sys/compose/compose_playhead_cursor.h"
#include "ui/frontend/compose_bga_event_view.h"
#include "ui/nuklear/app/frontend_compose_input.h"
#include "ui/nuklear/compose/compose_canvas.h"
#include "ui/nuklear/compose/compose_export_cuts.h"
#include "ui/nuklear/compose/compose_state.h"
#include <wormedit/core/command.h>
#include <wormedit/core/command_registry.h>
#include <wormedit/core/interaction_cursor_pose.h>
#include <wormedit/core/interaction_dispatch.h>
#include <wormedit/core/interaction_queries.h>
#include <wormedit/formats/native_project.h>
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

TEST_CASE("Production latched range uses the same selection for preview and commit",
          "[frontend-state][event-harness][selection-range]") {
    t422_fixture_t f{t422_song()};
    const auto begin = ctrl_space_frame(f.harness);
    expect_t422(find_compose_input(std::vector{begin}, WORM_UI_COMPOSE_INPUT_LATCHED_RANGE_SELECTION) != nullptr);
    (void)f.dispatch(begin);
    (void)f.dispatch(ctrl_space_frame(f.harness, false));
    const auto down = key_event(SDL_EVENT_KEY_DOWN, SDLK_DOWN, SDL_SCANCODE_DOWN);
    (void)f.dispatch(f.harness.frame(std::span{&down, 1}));
    const auto inspected = inspect_editor_interaction(f.history, *f.interaction);
    const auto* view = std::get_if<editor_interaction_view_model_t>(&inspected);
    expect_t422(view && view->gesture<wormedit::space_range_selection_preview_t>() && view->gesture<wormedit::space_range_selection_preview_t>()->objects);
    const auto preview = *view->gesture<wormedit::space_range_selection_preview_t>()->objects;
    expect_t422(!preview.empty());
    const auto committed = ctrl_space_frame(f.harness);
    (void)f.dispatch(committed);
    expect_t422(f.interaction->selected_object_ids() == preview);
    expect_t422(f.history.undo.empty());
}

namespace {
// Real SDL routing, command callbacks, cursor following and selection dispatch; audio
// time is supplied explicitly so these workflow checks need no device or window.
struct latched_playback_fixture_t {
    t422_fixture_t editor;
    test_transport_t transport{editor.application};
    inline_preview_cursor_t playback_cursor;
    bool playing{};
    int stops{};
    std::optional<timing_lane_pseudonote_outcome_t> timing_stage;
    command_registry_t registry;

    explicit latched_playback_fixture_t(bool downscroll = false, bool cuts = false)
        : editor(make_song(cuts)) {
        editor.application.preferences.editor_preferences.scroll_directions[0] = downscroll ? 2U : 1U;
        editor.application.project.compose_view.requested_snap_denominators[1] = 8;
        transport.read_playing = [this] { return playing; };
        transport.play = [this] {
            playback_cursor.capture(&*editor.interaction);
            playing = !playing;
            return std::string{};
        };
        transport.hard_stop = [this] { playing = false; ++stops; };
        transport.restore = [this] {
            playing = false;
            ++stops;
            expect_t422(!(playback_cursor.restore(editor.history, &*editor.interaction)));
        };
        const command_dispatch_inputs_t environment{
            .document = {.history = editor.history, .workspace = *editor.binding.value,
                         .notifications = editor.sink},
            .editor = {.commands = editor.application, .retained = editor.interaction,
                       .timing_stage = timing_stage}};
        registry = command_registry_t::from([environment](const command_invocation_context_t& context) {
            const auto command = parse_application_command(context.command.value);
            expect_t422(command.has_value());
            return invoke_application_command(*command, environment);
        });
        refresh();
    }

    static auto make_song(bool cuts) -> song_document_t {
        auto song = t422_song();
        if (cuts) song.export_cuts = {{.id = object_id_t{9001},
            .begin_milliseconds = 500, .end_milliseconds = 1000}};
        return song;
    }

    void refresh() {
        editor.project();
        editor.harness.view().transport_available = true;
        editor.harness.view().transport_playing = playing;
        (void)editor.harness.frame();
    }

    void begin() {
        (void)editor.dispatch(ctrl_space_frame(editor.harness));
        (void)editor.dispatch(ctrl_space_frame(editor.harness, false));
        expect_t422(editor.interaction->has_latched_range());
        expect_t422(editor.interaction->active_snap_denominator == 8);
        refresh();
    }

    auto key(SDL_Keycode keycode, SDL_Scancode scan, bool repeat = false,
             bool repeat_in_frame = false) -> workspace_action_snapshot_t {
        std::vector events{key_event(SDL_EVENT_KEY_DOWN, keycode, scan, repeat)};
        if (repeat_in_frame) events.push_back(key_event(SDL_EVENT_KEY_DOWN, keycode, scan, true));
        auto frame = editor.harness.frame(events);
        const auto outcome = route_harness_shortcut(frame.get().input.shortcuts, registry);
        if (outcome.value.is_invoked()) {
            // The application uses this same policy after shortcut invocation.
            expect_t422(application_command_preserves_editor_gesture(outcome.value.command,
                                                               &*editor.interaction));
        } else {
            (void)editor.dispatch(frame);
        }
        const auto up = key_event(SDL_EVENT_KEY_UP, keycode, scan);
        (void)editor.dispatch(editor.harness.frame(std::span{&up, 1}));
        refresh();
        return frame;
    }

    void advance(double row) {
        expect_t422(playing);
        editor.application.project.transport.preview_playhead_absolute_row = row;
        expect_t422(follow_compose_playhead(editor.history, *editor.interaction, row, true));
        refresh();
    }

    auto tail() -> std::uint64_t {
        const auto inspected = inspect_editor_interaction(editor.history, *editor.interaction);
        const auto* view = std::get_if<editor_interaction_view_model_t>(&inspected);
        expect_t422(view);
        const auto* range = view->gesture<space_range_selection_preview_t>();
        expect_t422(range);
        return range->cursor_canvas_row;
    }
};
} // namespace

TEST_CASE("Production latched range follows playback and Escape stops before cancelling",
          "[frontend-state][event-harness][latched-playback]") {
    const auto downscroll = GENERATE(false, true);
    const auto cuts = GENERATE(false, true);
    latched_playback_fixture_t f{downscroll, cuts};
    const auto selected = f.editor.interaction->selected_object_ids();
    const auto revision = f.editor.history.document.revision;
    place_cursor_at(*f.editor.interaction, {measure_id_t{1}, 600});
    f.refresh();
    if (cuts) {
        f.editor.interaction->retained_selection_range = position_span_t{
            {measure_id_t{1}, 0}, {measure_id_t{1}, 120}};
        f.editor.interaction->retained_canvas_selection_range = canvas_row_span_t{0, 120};
        f.refresh();
    }
    f.begin();
    expect_t422(f.editor.harness.drawn_text().find("Range latched") != std::string_view::npos);
    const auto anchor = f.editor.interaction->gesture<pending_space_range_selection_t>()->anchor;
    (void)f.key(SDLK_SPACE, SDL_SCANCODE_SPACE);
    expect_t422(f.playing);
    if (cuts) {
        f.advance(480); // Right edge of the removed interval: keep source row identity.
        expect_t422(f.tail() == 480);
    }
    f.advance(720.5);
    expect_t422(f.tail() == 720);
    expect_t422(f.editor.interaction->gesture<pending_space_range_selection_t>()->anchor == anchor);
    expect_t422(f.editor.harness.drawn_text().find("Range follows playback") != std::string_view::npos);
    // Reverse seeks change the endpoint, rather than accumulating a high-water mark.
    f.advance(120.5);
    expect_t422(f.tail() == 120);
    f.advance(1080.5);
    expect_t422(f.tail() == 1080);
    const auto endpoint = capture_cursor_pose(*f.editor.interaction);
    const auto stopped = f.key(SDLK_ESCAPE, SDL_SCANCODE_ESCAPE, false, true);
    expect_t422(stopped.get().input.shortcuts.events.size() == 1);
    expect_t422(stopped.get().input.compose_inputs.empty());
    expect_t422(!(f.playing));
    expect_t422(f.stops == 1);
    expect_t422(f.editor.interaction->has_latched_range());
    expect_t422(capture_cursor_pose(*f.editor.interaction) == endpoint);
    (void)f.key(SDLK_ESCAPE, SDL_SCANCODE_ESCAPE, true);
    expect_t422(f.editor.interaction->has_latched_range());
    (void)f.key(SDLK_ESCAPE, SDL_SCANCODE_ESCAPE);
    expect_t422(!(f.editor.interaction->is_pending()));
    expect_t422(!(worm_ui_nuklear_compose_state().range_selection.space_range_latched));
    expect_t422(f.editor.interaction->selected_object_ids() == selected);
    expect_t422(f.editor.history.document.revision == revision);
    expect_t422(f.editor.history.undo.empty());
}

TEST_CASE("Production Space stop and playback end retain a range for continuation and commit",
          "[frontend-state][event-harness][latched-playback]") {
    const auto natural_end = GENERATE(false, true);
    latched_playback_fixture_t f;
    f.begin();
    (void)f.key(SDLK_SPACE, SDL_SCANCODE_SPACE);
    f.advance(720.25);
    if (natural_end) {
        f.playing = false;
        // An ended/reset transport must not pull the range back to its origin.
        f.editor.application.project.transport.preview_playhead_absolute_row = 0;
        f.refresh();
    } else {
        (void)f.key(SDLK_SPACE, SDL_SCANCODE_SPACE);
    }
    expect_t422(!(f.playing));
    expect_t422(f.tail() == 720);
    (void)f.key(SDLK_UP, SDL_SCANCODE_UP);
    expect_t422(f.tail() > 720);
    (void)f.key(SDLK_SPACE, SDL_SCANCODE_SPACE);
    expect_t422(f.playing);
    f.advance(1080.75);
    (void)f.key(SDLK_SPACE, SDL_SCANCODE_SPACE, true);
    expect_t422(f.playing);
    expect_t422(f.tail() == 1080);
    const auto inspected = inspect_editor_interaction(f.editor.history, *f.editor.interaction);
    const auto& preview = *std::get<editor_interaction_view_model_t>(inspected)
        .gesture<space_range_selection_preview_t>()->objects;
    (void)f.editor.dispatch(ctrl_space_frame(f.editor.harness));
    expect_t422(!(f.editor.interaction->is_pending()));
    expect_t422(f.editor.interaction->selected_object_ids() == preview);
    expect_t422(f.editor.interaction->retained_selection_range.has_value());
    expect_t422(f.editor.history.undo.empty());
}

TEST_CASE("Production latched range cancels on canvas outside lanes but survives transport toolbar",
          "[frontend-state][event-harness][latched-playback]") {
    const auto right_side = GENERATE(false, true);
    latched_playback_fixture_t f;
    f.begin();
    const auto selected = f.editor.interaction->selected_object_ids();
    const auto frames = f.editor.harness.click_widget("Play from cursor (Space)");
    for (const auto& frame : frames) {
        (void)dispatch_transport_player_action(frame.get(), f.editor.application, f.editor.sink);
        (void)f.editor.dispatch(frame);
    }
    expect_t422(f.playing);
    expect_t422(f.editor.interaction->has_latched_range());
    expect_t422(worm_ui_nuklear_compose_state().range_selection.space_range_latched);
    f.advance(720);
    const auto viewport = compose_canvas_viewport_for_testing();
    expect_t422(viewport.has_value());
    const auto& view = f.editor.harness.view().compose;
    const auto lane_edge = right_side ? view.playable_field_right_pixels + 12
                                     : view.playable_field_left_pixels - 12;
    const auto x = viewport->x + static_cast<float>(lane_edge * viewport->width / view.viewport_width_pixels);
    const auto y = viewport->y + viewport->height * 0.5f;
    const std::array down{mouse_motion(x, y), mouse_button(true, x, y)};
    const auto cancelled = f.editor.harness.frame(down);
    expect_t422(find_compose_input(std::vector{cancelled}, WORM_UI_COMPOSE_INPUT_CANCEL_GESTURE) != nullptr);
    (void)f.editor.dispatch(cancelled);
    const auto up = mouse_button(false, x, y);
    (void)f.editor.dispatch(f.editor.harness.frame(std::span{&up, 1}));
    expect_t422(!(f.editor.interaction->is_pending()));
    expect_t422(!(worm_ui_nuklear_compose_state().range_selection.space_range_latched));
    expect_t422(f.editor.interaction->selected_object_ids() == selected);
    expect_t422(f.editor.history.undo.empty());
}

TEST_CASE("Production off grid note drag commits its preview position and lane",
          "[frontend-state][event-harness][selection-move-parity]") {
    const auto row = GENERATE(100, 160, 300);
    const auto selection_kind = GENERATE(0, 1, 2, 3, 4);
    t422_fixture_t f{t422_song()};
    std::vector<editor_selection_object_t> selection;
    if (selection_kind == 0) selection.push_back({editor_selection_object_kind_t::note, object_id_t{101}});
    if (selection_kind == 2 || selection_kind == 4)
        selection.push_back({editor_selection_object_kind_t::note, object_id_t{102}});
    if (selection_kind >= 3)
        selection.push_back({editor_selection_object_kind_t::bar_line, object_id_t{2}});
    expect_t422(dispatch_editor_action(f.history, *f.interaction,
        select_editor_objects_action_t{selection}).accepted);
    f.project();
    const auto note = t422_note_screen_center(f, 101);
    expect_t422(note.has_value());
    const auto target = placement_point(f, row, 2);
    const std::array press{mouse_motion(note->first, note->second), mouse_button(true, note->first, note->second)};
    (void)f.dispatch(f.harness.frame(press));
    const auto motion = mouse_motion(target.first, target.second);
    const auto moved = f.harness.frame(std::span{&motion, 1});
    expect_t422(find_compose_input(std::vector{moved}, WORM_UI_COMPOSE_INPUT_NOTE_MOVE_BEGIN) != nullptr);
    expect_t422(find_compose_input(std::vector{moved}, WORM_UI_COMPOSE_INPUT_NOTE_MOVE_UPDATE) != nullptr);
    (void)f.dispatch(moved);
    expect_t422(f.interaction->gesture<wormedit::pending_note_move_gesture_t>() != nullptr);
    const auto preview = f.interaction->gesture<wormedit::pending_note_move_gesture_t>()->preview;
    expect_t422(preview.size() == 1);
    const auto up = mouse_button(false, target.first, target.second);
    (void)f.dispatch(f.harness.frame(std::span{&up, 1}));
    expect_t422(!f.interaction->gesture<wormedit::pending_note_move_gesture_t>());
    const auto* changed = t422_note(f.history, 101);
    expect_t422(changed != nullptr);
    expect_t422(changed->position == preview.front().position);
    expect_t422(changed->lane == preview.front().lane);
    expect_t422(t422_note(f.history, 102)->position == local_position_t{measure_id_t{1}, 360});
    expect_t422(t422_note(f.history, 103)->position == local_position_t{measure_id_t{2}, 120});
    expect_t422(f.history.indices(chart_id_t{1})->measures->row_of({measure_id_t{2}, 0}) == 960);
    expect_t422(!worm_ui_nuklear_compose_state().note_move.note_move_active);
    expect_t422(f.history.undo.size() == 1);
}

TEST_CASE("Production Ctrl Alt A resolves the separate Select All Objects command",
          "[frontend-state][event-harness][selection-all-objects]") {
    nuklear_event_harness_t h;
    (void)h.frame();
    const auto key = key_event(SDL_EVENT_KEY_DOWN, SDLK_A, SDL_SCANCODE_A);
    const auto frame = h.frame(std::span{&key, 1}, static_cast<SDL_Keymod>(SDL_KMOD_CTRL | SDL_KMOD_ALT));
    std::string invoked;
    const auto registry = command_registry_t::from([&](const command_invocation_context_t& context) {
        invoked = context.command.value;
        return dispatch_outcome_t{.value = true};
    });
    const auto result = route_harness_shortcut(frame.get().input.shortcuts, registry);
    expect_t422(result.value.command == command_id_t{"selection.select_all_objects"});
    expect_t422(invoked == "selection.select_all_objects");
}

TEST_CASE("Production marquee selects a BGA tile through shared projected geometry",
          "[frontend-state][event-harness][selection-marquee]") {
    auto song = t422_song();
    song.visual_assets.push_back({.id = asset_id_t{2}, .kind = asset_kind_t::image});
    song.resources.push_back({.id = resource_id_t{2}, .name = "Selection image",
        .asset = asset_id_t{2}, .roles = {resource_role_t::bga}});
    song.charts.front().bga_events.push_back({.id = object_id_t{501},
        .position = {measure_id_t{1}, 480}, .resource = resource_id_t{2}});
    t422_fixture_t f{std::move(song)};
    (void)f.harness.frame();
    const auto& view = f.harness.view().compose;
    expect_t422(view.bga_events.size() == 1);
    const auto viewport = compose_canvas_viewport_for_testing();
    expect_t422(viewport.has_value());
    const auto bounds = view.bga_events[0].bounds;
    const auto first = placement_point(f, 60, 4);
    const auto x2 = viewport->x + (bounds.left + 1) * viewport->width / view.viewport_width_pixels;
    const auto y2 = viewport->y + (bounds.top - 12) * viewport->height / view.viewport_height_pixels;
    const std::array press{mouse_motion(first.first, first.second), mouse_button(true, first.first, first.second)};
    (void)f.dispatch(f.harness.frame(press));
    const auto move = mouse_motion(x2, y2);
    const auto moved = f.harness.frame(std::span{&move, 1});
    expect_t422(find_compose_input(std::vector{moved}, WORM_UI_COMPOSE_INPUT_AREA_SELECTION_BEGIN) != nullptr);
    (void)f.dispatch(moved);
    const auto up = mouse_button(false, x2, y2);
    (void)f.dispatch(f.harness.frame(std::span{&up, 1}));
    INFO("BGA bounds " << bounds.left << "," << bounds.top << " -> " << bounds.right << "," << bounds.bottom
         << " drag " << first.first << "," << first.second << " -> " << x2 << "," << y2);
    const auto object = editor_selection_object_t{editor_selection_object_kind_t::bga_event, object_id_t{501}};
    expect_t422(std::ranges::find(f.interaction->selected_object_ids(), object) != f.interaction->selected_object_ids().end());
    expect_t422(f.history.undo.empty());
}
