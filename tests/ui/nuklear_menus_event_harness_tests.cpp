#include "../sys/compose_area_dispatch_fixture.h"
#include "../sys/session_window_overloads.h"
#include "compose_event_fixture.h"
#include "nuklear_event_harness.h"
#include "nuklear_event_steps.h"
#include "sys/compose/actions/compose_area_actions.h"
#include "ui/frontend/compose_semantic_layers_view.h"
#include "ui/frontend/metadata_view.h"
#include "ui/nuklear/app/frontend_compose_input.h"
#include "ui/nuklear/compose/compose_area_menu.h"
#include "ui/nuklear/compose/compose_canvas.h"
#include "ui/nuklear/compose/compose_layers_state.h"
#include "ui/nuklear/compose/compose_note_menu.h"
#include "ui/nuklear/compose/compose_state.h"
#include <wormedit/core/command.h>
#include <wormedit/formats/native_project.h>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <algorithm>
#include <array>
#include <cstdio>
#include <source_location>
#include <string>
#include <string_view>
#include <utility>

using namespace wormedit::test;
using namespace wormedit;
using namespace wormedit::sys;

namespace {
void check_layer_row_action(const workspace_action_snapshot_t& snapshot,
                            WormUiComposeActionKind kind, std::uint64_t layer,
                            const std::source_location location =
                                std::source_location::current()) {
    INFO("assertion caller line " << location.line());
    REQUIRE(snapshot.get().compose.kind == kind);
    CHECK(snapshot.get().compose.layer.id.value == layer);
}
} // namespace

TEST_CASE("Layers dock rows choose the target and send eye and lock actions for that row",
          "[unit][frontend-state][frontend][event-harness]") {
    nuklear_event_harness_t harness{1280, 900};
    REQUIRE(harness.ready());
    auto& state = worm_ui_nuklear_compose_state();
    state.dock_layout.layout.show(wormedit::dock_panel_t::inspector, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::sounds, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::layers, true);
    std::array<wormedit::ui::compose_semantic_layer_view_t, 2> layers{{
        {.layer_id = {7}, .name = "Lead", .red = 255, .assigned_note_count = 3, .visible = true, .locked = true},
        {.layer_id = {9}, .name = "Hidden", .blue = 255, .assigned_note_count = 2, .visible = false},
    }};
    auto& view = harness.view().compose;
    view.semantic_layers->rows.assign(layers.begin(), layers.end());
    view.semantic_layers->rows.resize(layers.size());
    view.semantic_layers->total_count = layers.size();
    (void)harness.frame();
    CHECK(harness.drawn_text().find("3 objects") != std::string::npos);
    const auto row = harness.drawn_text_center("Lead");
    REQUIRE(row.has_value());
    const auto chosen = click_at(harness, row->first, row->second);
    check_layer_row_action(chosen.back(), WORM_UI_COMPOSE_ACTION_SELECT_SEMANTIC_LAYER, 7);
    layers.front().selected = true;
    view.semantic_layers->target = layers.front();
    (void)harness.frame();
    const auto hidden_row = harness.drawn_text_center("Hidden");
    REQUIRE(hidden_row.has_value());
    const auto eye = harness.click_widget("Show layer");
    check_layer_row_action(eye[0], WORM_UI_COMPOSE_ACTION_TOGGLE_SEMANTIC_LAYER_VISIBILITY, 9);
    const auto lock = harness.click_widget("Lock layer");
    check_layer_row_action(lock[0], WORM_UI_COMPOSE_ACTION_TOGGLE_SEMANTIC_LAYER_LOCK, 9);
}

TEST_CASE("Layers dock No layer row requests clear assignment without eye or lock actions",
          "[unit][frontend-state][frontend][event-harness]") {
    nuklear_event_harness_t harness{1280, 900};
    REQUIRE(harness.ready());
    auto& state = worm_ui_nuklear_compose_state();
    state.dock_layout.layout.show(wormedit::dock_panel_t::inspector, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::sounds, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::layers, true);
    auto& view = harness.view().compose;
    view.semantic_layers->unassigned_note_count = 4;
    view.selected_note_count = 2;
    const auto revision = view.document_revision;
    (void)harness.frame();
    const auto no_layer = harness.drawn_text_center("No layer");
    REQUIRE(no_layer.has_value());
    const auto clicked = click_at(harness, no_layer->first, no_layer->second);
    check_layer_row_action(clicked.back(), WORM_UI_COMPOSE_ACTION_SELECT_NO_SEMANTIC_LAYER, 0);
    CHECK(view.document_revision == revision);
    view.semantic_layers->target_none = true;
    (void)harness.frame();
    const auto no_layer_row = harness.drawn_text_center("No layer");
    REQUIRE(no_layer_row.has_value());
    const auto no_eye = click_at(harness, no_layer_row->first, no_layer_row->second);
    check_layer_row_action(no_eye.back(), WORM_UI_COMPOSE_ACTION_SELECT_NO_SEMANTIC_LAYER, 0);
}

namespace {

void check_layer_menu_no_actions(const std::vector<workspace_action_snapshot_t>& frames,
                                 const std::source_location location =
                                     std::source_location::current()) {
    for (const auto& frame : frames) {
        INFO("assertion caller line " << location.line() << ", compose action "
             << frame.get().compose.kind << ", compose inputs "
             << frame.get().input.compose_inputs.size() << ", viewport inputs "
             << frame.get().input.compose_viewport_inputs.size());
        CHECK(frame.get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
        CHECK(frame.get().input.compose_inputs.size() == 0);
        CHECK(frame.get().input.compose_viewport_inputs.size() == 0);
    }
}

struct layer_menu_fixture_t {
    nuklear_event_harness_t harness{1280, 900};
    std::array<wormedit::ui::compose_semantic_layer_view_t, 2> layers{{
        {.layer_id = {7}, .name = "Lead", .red = 255, .assigned_note_count = 3, .visible = true},
        {.layer_id = {9}, .name = "Locked", .blue = 255, .assigned_note_count = 2,
         .visible = true, .locked = true},
    }};

    layer_menu_fixture_t() {
        REQUIRE(harness.ready());
        auto& state = worm_ui_nuklear_compose_state();
        state.dock_layout.layout.show(wormedit::dock_panel_t::inspector, false);
        state.dock_layout.layout.show(wormedit::dock_panel_t::sounds, false);
        state.dock_layout.layout.show(wormedit::dock_panel_t::layers, true);
        state.input_queue.color_view = worm_ui_nuklear_compose_color_view_t::normal;
        auto& view = harness.view().compose;
        view.semantic_layers->rows.assign(layers.begin(), layers.end());
        view.semantic_layers->rows.resize(layers.size());
        view.semantic_layers->total_count = layers.size();
        view.selected_note_count = 3;
        (void)harness.frame();
    }

    void open(std::size_t index = 0) {
        const auto row =
            harness.drawn_text_center(index == 0 ? "Lead" : "Locked");
        REQUIRE(row.has_value());
        const auto clicks = right_click_at(harness, row->first, row->second);
        check_layer_row_action(clicks.front(), WORM_UI_COMPOSE_ACTION_SELECT_SEMANTIC_LAYER,
                               layers[index].layer_id.value);
        layers[index].selected = true;
        harness.view().compose.semantic_layers->target = layers[index];
        (void)harness.frame();
        check_layer_menu(worm_ui_nuklear_compose_state().layer_editor->layers_menu.open);
    }
};

} // namespace

TEST_CASE("Layer row menu hides its captured target without assigning selected notes",
          "[unit][frontend-state][frontend][event-harness]") {
    layer_menu_fixture_t fixture;
    fixture.open();
    const auto hide_center = fixture.harness.drawn_text_center("Hide");
    REQUIRE(hide_center.has_value());
    const auto hide = click_at(fixture.harness, hide_center->first, hide_center->second);
    check_layer_row_action(hide.front(), WORM_UI_COMPOSE_ACTION_TOGGLE_SEMANTIC_LAYER_VISIBILITY, 7);
    fixture.layers.front().visible = false;
    fixture.harness.view().compose.semantic_layers->rows.front().visible = false;
    fixture.harness.view().compose.semantic_layers->target = fixture.layers.front();
    ++fixture.harness.view().compose.document_revision;
    (void)fixture.harness.frame();
    check_layer_menu(!worm_ui_nuklear_compose_state().layer_editor->layers_menu.open);
    const auto eye = fixture.harness.click_widget("Show layer");
    check_layer_row_action(eye.front(), WORM_UI_COMPOSE_ACTION_TOGGLE_SEMANTIC_LAYER_VISIBILITY, 7);
}

TEST_CASE("Layer row menu carries the retired inspector layer buttons",
          "[unit][frontend-state][frontend][event-harness]") {
    const std::array<std::pair<const char*, WormUiComposeActionKind>, 2> entries{{
        {"Add/remove selected notes", WORM_UI_COMPOSE_ACTION_TOGGLE_SEMANTIC_LAYER},
        {"Stop targeting this layer", WORM_UI_COMPOSE_ACTION_CLEAR_SEMANTIC_LAYER}}};
    for (const auto& [label, kind] : entries) {
        INFO(label);
        layer_menu_fixture_t fixture;
        fixture.open();
        const auto center = fixture.harness.drawn_text_center(label);
        REQUIRE(center.has_value());
        const auto clicked = click_at(fixture.harness, center->first, center->second);
        check_layer_row_action(clicked.front(), kind, 7);
    }
}

TEST_CASE("Layer row menu disables Add/remove selected notes without a selection",
          "[unit][frontend-state][frontend][event-harness]") {
    layer_menu_fixture_t fixture;
    fixture.harness.view().compose.selected_note_count = 0;
    fixture.open();
    const auto center = fixture.harness.drawn_text_center("Add/remove selected notes");
    REQUIRE(center.has_value());
    const auto clicked = click_at(fixture.harness, center->first, center->second);
    check_layer_menu_no_actions(clicked);
}

TEST_CASE("Layer row menu captures keyboard shortcuts and Escape closes without an action",
          "[unit][frontend-state][frontend][event-harness]") {
    layer_menu_fixture_t fixture;
    fixture.open();
    const std::array undo{key_event(SDL_EVENT_KEY_DOWN, SDLK_Z, SDL_SCANCODE_Z)};
    const auto suppressed = fixture.harness.frame(undo, SDL_KMOD_CTRL);
    check_layer_menu(suppressed.get().input.shortcuts.text_entry_active);
    check_layer_menu(suppressed.get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    const std::array release{key_event(SDL_EVENT_KEY_UP, SDLK_Z, SDL_SCANCODE_Z)};
    (void)fixture.harness.frame(release);
    SDL_Event plus{};
    plus.type = SDL_EVENT_TEXT_INPUT;
    plus.text.text = "+";
    const std::array text{plus};
    const auto blocked_text = fixture.harness.frame(text);
    check_layer_menu(blocked_text.get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    const std::array escape{key_event(SDL_EVENT_KEY_DOWN, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE)};
    const auto closed = fixture.harness.frame(escape);
    check_layer_menu(!worm_ui_nuklear_compose_state().layer_editor->layers_menu.open);
    check_layer_menu(closed.get().input.shortcuts.text_entry_active);
    check_layer_menu(closed.get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    check_layer_menu(closed.get().input.compose_inputs.size() == 0);
}

TEST_CASE("Layer row menu discards both halves of an outside click",
          "[unit][frontend-state][frontend][event-harness]") {
    layer_menu_fixture_t fixture;
    fixture.open();
    const auto outside = click_at(fixture.harness, 500, 400);
    check_layer_menu_no_actions(outside);
    check_layer_menu(!worm_ui_nuklear_compose_state().layer_editor->layers_menu.open);
    (void)fixture.harness.frame();
    check_layer_menu(!worm_ui_nuklear_compose_state().layer_editor->layers_menu.release_pending);
}

TEST_CASE("Layer row menu owns Escape and outside clicks ahead of notification toasts",
          "[unit][frontend-state][frontend][event-harness]") {
    layer_menu_fixture_t fixture;
    auto& notifications = fixture.harness.view().notifications;
    notifications.toasts.resize(1);
    notifications.toasts[0] = {.id = 42, .severity = wormedit::notification_severity_t::error,
                               .message = "Keep this notification", .repeat_count = 1};
    (void)fixture.harness.frame();
    fixture.open();
    const std::array escape{key_event(SDL_EVENT_KEY_DOWN, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE)};
    const auto closed = fixture.harness.frame(escape);
    check_layer_menu(!worm_ui_nuklear_compose_state().layer_editor->layers_menu.open);
    check_layer_menu(closed.get().notifications.kind == WORM_UI_NOTIFICATION_ACTION_NONE);
    const std::array release{key_event(SDL_EVENT_KEY_UP, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE)};
    (void)fixture.harness.frame(release);
    (void)fixture.harness.frame();
    fixture.open();
    const auto outside = click_at(fixture.harness, 1200, 820);
    check_layer_menu_no_actions(outside);
    for (const auto& frame : outside)
        check_layer_menu(frame.get().notifications.kind == WORM_UI_NOTIFICATION_ACTION_NONE);
    check_layer_menu(!worm_ui_nuklear_compose_state().layer_editor->layers_menu.open);
}

TEST_CASE("Layer row menu releases its popup after a stale revision or hidden panel",
          "[unit][frontend-state][frontend][event-harness]") {
    layer_menu_fixture_t fixture;
    fixture.open();
    ++fixture.harness.view().compose.document_revision;
    (void)fixture.harness.frame();
    check_layer_menu(!worm_ui_nuklear_compose_state().layer_editor->layers_menu.open);
    (void)fixture.harness.frame();
    fixture.open();
    worm_ui_nuklear_compose_state().dock_layout.layout.show(wormedit::dock_panel_t::layers, false);
    (void)fixture.harness.frame();
    check_layer_menu(!worm_ui_nuklear_compose_state().layer_editor->layers_menu.open);
    check_layer_menu(!worm_ui_nuklear_compose_state().layer_editor->layers_menu.close_pending);
    (void)fixture.harness.frame();
    (void)fixture.harness.click_widget("Snap view: beat snap colors");
    check_layer_menu(worm_ui_nuklear_compose_state().input_queue.color_view ==
                     worm_ui_nuklear_compose_color_view_t::snap);
}

TEST_CASE("Locked layer row menu disables Rename and Color",
          "[unit][frontend-state][frontend][event-harness]") {
    layer_menu_fixture_t fixture;
    fixture.open(1);
    const auto rename_center = fixture.harness.drawn_text_center("Rename…");
    REQUIRE(rename_center.has_value());
    const auto rename = click_at(fixture.harness, rename_center->first, rename_center->second);
    check_layer_menu_no_actions(rename);
    check_layer_menu(worm_ui_nuklear_compose_state().layer_editor->layers_menu.open);
    check_layer_menu(!worm_ui_nuklear_compose_state().layer_editor->semantic_layer_name_editor_visible);
    check_layer_menu(!worm_ui_nuklear_compose_state().layer_editor->semantic_layer_color_editor_visible);
}

TEST_CASE("Layer row Rename editor keeps its captured ID after target and window changes",
          "[unit][frontend-state][frontend][event-harness]") {
    layer_menu_fixture_t fixture;
    fixture.open();
    const auto rename_center = fixture.harness.drawn_text_center("Rename…");
    REQUIRE(rename_center.has_value());
    const auto rename = click_at(fixture.harness, rename_center->first, rename_center->second);
    check_layer_menu_no_actions(rename);
    auto& state = worm_ui_nuklear_compose_state();
    check_layer_menu(state.layer_editor->semantic_layer_name_editor_visible);
    std::snprintf(state.layer_editor->semantic_layer_name.data(), state.layer_editor->semantic_layer_name.size(), "Renamed");
    fixture.harness.view().compose.semantic_layers->target = fixture.layers.back();
    fixture.harness.view().compose.semantic_layers->rows = {fixture.layers.back()};
    fixture.harness.view().compose.semantic_layers->first_row = 1;
    fixture.harness.view().compose.semantic_layers->rows.resize(1);
    const auto apply_center = fixture.harness.drawn_text_center("Apply");
    REQUIRE(apply_center);
    const auto applied = click_at(fixture.harness, apply_center->first, apply_center->second);
    check_layer_row_action(applied.front(), WORM_UI_COMPOSE_ACTION_RENAME_SEMANTIC_LAYER, 7);
    check_layer_menu(std::string{applied.front().get().compose.layer.name} == "Renamed");
    check_layer_menu(!state.layer_editor->semantic_layer_name_editor_visible);
}

namespace {
struct note_menu_fixture_t {
    nuklear_event_harness_t harness{1280, 900};
    wormedit::ui::compose_hold_view_t note{.bounds = {200, 0, 500, 900}, .note_id = {42}, .lane_id = {1}};
    std::array<wormedit::ui::compose_semantic_layer_view_t, 2> layers{{
        {.layer_id = {7}, .name = "Lead", .red = 255, .visible = true},
        {.layer_id = {9}, .name = "Locked", .blue = 255, .visible = false, .locked = true},
    }};
    note_menu_fixture_t() {
        initialize();
    }
    void initialize() {
        REQUIRE(harness.ready());
        auto& state = worm_ui_nuklear_compose_state();
        state.dock_layout.layout.show(wormedit::dock_panel_t::inspector, false);
        state.dock_layout.layout.show(wormedit::dock_panel_t::sounds, false);
        state.dock_layout.layout.show(wormedit::dock_panel_t::layers, false);
        auto& view = harness.view().compose;
        view.hold_bodies = {note};
        view.semantic_layers->note_menu.rows.assign(layers.begin(), layers.end());
        view.semantic_layers->note_menu.rows.resize(layers.size());
        view.semantic_layers->note_menu.total_count = layers.size();
        view.selected_note_count = 2;
        (void)harness.frame();
    }
    void open() {
        const auto clicks = right_click_at(harness, 300, 300);
        check_layer_menu(clicks.front().get().compose.kind == WORM_UI_COMPOSE_ACTION_OPEN_NOTE_LAYER_MENU);
        check_layer_menu(clicks.front().get().compose.marker.note_context_id.value == 42);
        check_layer_menu(compose_note_menu_open());
        (void)click_at(harness, 350, 315);
        (void)harness.frame();
    }
};
} // namespace

auto t422_note_hint_bounds(const nuklear_event_harness_t& harness)
    -> std::optional<wormedit::ui::testing_drawn_text_view_t> {
    constexpr std::string_view hint{"Shift + lane key moves one, then deselects"};
    const auto bounds = harness.drawn_text_bounds();
    const auto found = std::ranges::find_if(bounds, [hint](const auto& item) {
        return std::string_view(item.text) == hint;
    });
    if (found == bounds.end())
        return std::nullopt;
    return *found;
}

void t422_check_note_hint_fits_view(const nuklear_event_harness_t& harness,
                                    const wormedit::ui::testing_rect_view_t& viewport) {
    const auto bounds = t422_note_hint_bounds(harness);
    REQUIRE(bounds.has_value());
    CHECK(bounds->x >= viewport.x);
    CHECK(bounds->x + bounds->width <= viewport.x + viewport.width);
    CHECK(bounds->y >= viewport.y);
    CHECK(bounds->y + bounds->height <= viewport.y + viewport.height);
}

void t422_click_hint_without_action(note_menu_fixture_t& fixture,
                                    std::pair<float, float> center) {
    const auto clicked = click_at(fixture.harness, center.first, center.second);
    CHECK(clicked.front().get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    CHECK(compose_note_menu_open());
    const auto escape = key_event(SDL_EVENT_KEY_DOWN, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE);
    (void)fixture.harness.frame(std::span{&escape, 1});
    CHECK_FALSE(compose_note_menu_open());
}

TEST_CASE("Note actions expose a nonclickable Shift lane-key move hint",
          "[frontend-state][event-harness][lane-key-move-and-deselect]") {
    note_menu_fixture_t fixture;
    fixture.harness.view().compose.hold_bodies.front().bounds = {0, 0, 1280, 900};
    (void)fixture.harness.frame();
    const auto viewport = compose_canvas_viewport_for_testing();
    REQUIRE(viewport.has_value());
    const auto strip = wormedit::ui::dock_geometry_t::from(viewport->width, viewport->height,
        worm_ui_nuklear_compose_state().dock_layout.layout, {}).reserved_width;
    const auto opened = right_click_at(fixture.harness,
        viewport->x + viewport->width - strip - 20, viewport->y + viewport->height - 3);
    CHECK(opened.front().get().compose.kind == WORM_UI_COMPOSE_ACTION_OPEN_NOTE_LAYER_MENU);
    CHECK(compose_note_menu_open());
    constexpr std::string_view hint{"Shift + lane key moves one, then deselects"};
    CHECK(fixture.harness.drawn_text().find(hint) != std::string::npos);
    t422_check_note_hint_fits_view(fixture.harness, *viewport);
    const auto center = fixture.harness.drawn_text_center(hint);
    REQUIRE(center.has_value());
    t422_click_hint_without_action(fixture, *center);
}

TEST_CASE("Note right click opens Layer submenu and assigns its captured selection",
          "[unit][frontend-state][frontend][event-harness]") {
    note_menu_fixture_t fixture;
    fixture.open();
    const auto chosen = click_at(fixture.harness, 490, 347);
    check_layer_row_action(chosen.front(), WORM_UI_COMPOSE_ACTION_ASSIGN_NOTE_MENU_LAYER, 7);
    check_layer_menu(chosen.front().get().compose.marker.note_context_id.value == 42);
    check_layer_menu(!compose_note_menu_open());
    check_layer_menu(chosen.back().get().input.compose_inputs.size() == 0);
}

TEST_CASE("Note Layer submenu clears through No layer and disables locked rows",
          "[unit][frontend-state][frontend][event-harness]") {
    note_menu_fixture_t fixture;
    fixture.open();
    const auto locked = click_at(fixture.harness, 490, 375);
    check_layer_menu(locked.front().get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    check_layer_menu(compose_note_menu_open());
    const auto clear = click_at(fixture.harness, 490, 320);
    check_layer_row_action(clear.front(), WORM_UI_COMPOSE_ACTION_ASSIGN_NOTE_MENU_LAYER, 0);
}

TEST_CASE("Note menu captures shortcuts and retires stale revisions",
          "[unit][frontend-state][frontend][event-harness]") {
    note_menu_fixture_t fixture;
    fixture.open();
    const std::array undo{key_event(SDL_EVENT_KEY_DOWN, SDLK_Z, SDL_SCANCODE_Z)};
    const auto suppressed = fixture.harness.frame(undo, SDL_KMOD_CTRL);
    check_layer_menu(suppressed.get().input.shortcuts.text_entry_active);
    check_layer_menu(suppressed.get().input.compose_inputs.size() == 0);
    ++fixture.harness.view().compose.document_revision;
    (void)fixture.harness.frame();
    check_layer_menu(!compose_note_menu_open());
}

TEST_CASE("Empty area band keeps its right click menu when no note was hit",
          "[unit][frontend-state][frontend][event-harness]") {
    note_menu_fixture_t fixture;
    auto& view = fixture.harness.view().compose;
    view.area_range_available = true;
    view.area_rows_per_measure = 960;
    view.area_canvas_rows = 9600;
    view.area_range_begin_row = 0;
    view.area_range_end_row = 9600;
    (void)fixture.harness.frame();
    const auto clicked = right_click_at(fixture.harness, 900, 400);
    check_layer_menu(!compose_note_menu_open());
    check_layer_menu(compose_area_capture_active());
    check_layer_menu(clicked.front().get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
}

TEST_CASE("Area menu Add SV recipe emits the edit and opens its inspector",
          "[event-harness][recipe-areas]") {
    note_menu_fixture_t fixture;
    auto& view = fixture.harness.view().compose;
    view.area_range_available = true;
    view.area_rows_per_measure = 960;
    view.area_canvas_rows = 9600;
    view.area_range_begin_row = 0;
    view.area_range_end_row = 9600;
    auto& layout = worm_ui_nuklear_compose_state().dock_layout.layout;
    layout.activate(wormedit::dock_panel_t::sounds, false);
    (void)fixture.harness.frame();
    (void)right_click_at(fixture.harness, 900, 400);
    (void)fixture.harness.frame();
    const auto target = fixture.harness.drawn_text_center("Add SV recipe");
    REQUIRE(target);
    const auto clicked = click_at(fixture.harness, target->first, target->second);
    const auto emitted = std::ranges::find_if(clicked, [](const auto& frame) {
        return frame.get().compose.kind == WORM_UI_COMPOSE_ACTION_AREA_ADD_SV_RECIPE;
    });
    REQUIRE(emitted != clicked.end());
    CHECK(emitted->get().stamp.chart_id == view.chart_id);
    CHECK(emitted->get().stamp.document_revision == view.document_revision);
    CHECK(layout.is_visible(wormedit::dock_panel_t::inspector));
    CHECK_FALSE(layout.is_visible(wormedit::dock_panel_t::sounds));
}

TEST_CASE("Area band menu stays drawn and dismissal returns Compose input",
          "[unit][frontend-state][frontend][event-harness]") {
    note_menu_fixture_t fixture;
    auto& view = fixture.harness.view().compose;
    view.area_range_available = true;
    view.area_rows_per_measure = 960;
    view.area_canvas_rows = 9600;
    view.area_range_begin_row = 0;
    view.area_range_end_row = 9600;
    (void)fixture.harness.frame();
    (void)right_click_at(fixture.harness, 900, 400);
    (void)fixture.harness.frame();
    (void)fixture.harness.frame();
    // The popup must survive past its opening frame, not flicker once.
    CHECK(compose_area_menu_open());
    CHECK(fixture.harness.drawn_text_center("Quantize selection").has_value());
    (void)click_at(fixture.harness, 100, 650);
    (void)fixture.harness.frame();
    CHECK_FALSE(compose_area_menu_open());
    CHECK_FALSE(compose_area_menu_consumed());
    // A dismissed menu must not leave the canvas latched.
    (void)click_at(fixture.harness, 900, 400);
    CHECK_FALSE(compose_area_menu_consumed());
}

TEST_CASE("Note submenu requests a bounded scrolling window independent of hidden Layers dock",
          "[unit][frontend-state][frontend][event-harness]") {
    note_menu_fixture_t fixture;
    std::array<wormedit::ui::compose_semantic_layer_view_t, wormedit::ui::note_layer_window_limit> rows{};
    for (std::size_t index = 0; index < rows.size(); ++index)
        rows[index] = {.layer_id = {index + 1}, .name = "Layer", .visible = true};
    auto& view = fixture.harness.view().compose;
    view.semantic_layers->note_menu.rows.assign(rows.begin(), rows.end());
    view.semantic_layers->note_menu.rows.resize(rows.size());
    view.semantic_layers->note_menu.total_count = 30;
    view.semantic_layers->first_row = 12;
    view.semantic_layers->total_count = 30;
    fixture.open();
    SDL_Event wheel{};
    wheel.type = SDL_EVENT_MOUSE_WHEEL;
    wheel.wheel.type = SDL_EVENT_MOUSE_WHEEL;
    wheel.wheel.y = -8;
    wheel.wheel.mouse_x = 490;
    wheel.wheel.mouse_y = 500;
    const std::array events{mouse_motion(490, 500), wheel};
    (void)fixture.harness.frame(events);
    const auto request = fixture.harness.frame();
    check_layer_menu(request.get().compose.kind == WORM_UI_COMPOSE_ACTION_SET_NOTE_LAYER_MENU_WINDOW);
    check_layer_menu(request.get().compose.layer.first_row > 0);
    check_layer_menu(request.get().compose.layer.row_count <= wormedit::ui::note_layer_window_limit);
    check_layer_menu(view.semantic_layers->first_row == 12);
}

TEST_CASE("Note menu closes on Escape and focus loss without leaking canvas input",
          "[unit][frontend-state][frontend][event-harness]") {
    note_menu_fixture_t fixture;
    fixture.open();
    const std::array escape{key_event(SDL_EVENT_KEY_DOWN, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE)};
    const auto closed = fixture.harness.frame(escape);
    check_layer_menu(!compose_note_menu_open());
    check_layer_menu(closed.get().input.compose_inputs.size() == 0);
    check_layer_menu(closed.get().input.shortcuts.text_entry_active);
    const std::array released{key_event(SDL_EVENT_KEY_UP, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE)};
    (void)fixture.harness.frame(released);
    (void)fixture.harness.frame();
    fixture.open();
    SDL_Event lost{};
    lost.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    lost.window.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    (void)fixture.harness.frame(std::span{&lost, 1});
    check_layer_menu(!compose_note_menu_open());
}

TEST_CASE("Note menu owns Escape and outside presses ahead of notification toasts",
          "[unit][frontend-state][frontend][event-harness]") {
    note_menu_fixture_t fixture;
    auto& notifications = fixture.harness.view().notifications;
    notifications.toasts.resize(1);
    notifications.toasts[0] = {.id = 42, .severity = wormedit::notification_severity_t::error,
                               .message = "Keep this notification", .repeat_count = 1};
    (void)fixture.harness.frame();
    fixture.open();
    const std::array escape{key_event(SDL_EVENT_KEY_DOWN, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE)};
    const auto closed = fixture.harness.frame(escape);
    check_layer_menu(!compose_note_menu_open());
    check_layer_menu(closed.get().notifications.kind == WORM_UI_NOTIFICATION_ACTION_NONE);
    const std::array release{key_event(SDL_EVENT_KEY_UP, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE)};
    (void)fixture.harness.frame(release);
    (void)fixture.harness.frame();
    fixture.open();
    const auto outside = click_at(fixture.harness, 1200, 820);
    for (const auto& frame : outside) {
        check_layer_menu(frame.get().notifications.kind == WORM_UI_NOTIFICATION_ACTION_NONE);
        check_layer_menu(frame.get().input.compose_inputs.size() == 0);
    }
    check_layer_menu(!compose_note_menu_open());
}

TEST_CASE("Note menu retires chart and project changes without a lingering popup lock",
          "[unit][frontend-state][frontend][event-harness]") {
    note_menu_fixture_t fixture;
    fixture.open();
    ++fixture.harness.view().compose.chart_id.value;
    (void)fixture.harness.frame();
    check_layer_menu(!compose_note_menu_open());
    (void)fixture.harness.frame();
    fixture.open();
    ++fixture.harness.view().compose.project_id.value;
    (void)fixture.harness.frame();
    check_layer_menu(!compose_note_menu_open());
    (void)fixture.harness.frame();
    (void)fixture.harness.click_widget("Snap view: beat snap colors");
    check_layer_menu(worm_ui_nuklear_compose_state().input_queue.color_view ==
                     worm_ui_nuklear_compose_color_view_t::snap);
}

namespace {
void check_note_click_emitted_once(bool selected) {
    nuklear_event_harness_t harness{1280, 900};
    REQUIRE(harness.ready());
    const std::array motion{mouse_motion(300, 400)};
    const auto hovered = harness.frame(motion);
    REQUIRE(hovered.get().input.compose_has_pointer_hover);
    const auto x = hovered.get().input.compose_pointer_hover_x_pixels;
    const auto y = hovered.get().input.compose_pointer_hover_y_pixels;
    wormedit::ui::compose_note_view_t note{};
    note.bounds = {x - 15, y - 5, x + 15, y + 5};
    note.note_id.value = 1;
    note.lane_id.value = 1;
    note.sound_label = "01";
    note.sound_detail = "keysound.ogg";
    note.selected = selected;
    harness.view().compose.note_endpoints = {note};
    (void)harness.frame(motion);
    const auto clicked = click_at(harness, 300, 400);
    size_t count = 0;
    for (const auto& frame : clicked)
        for (size_t index = 0; index < frame.get().input.compose_inputs.size(); ++index)
            count += frame.get().input.compose_inputs[index].kind == WORM_UI_COMPOSE_INPUT_POINTER_CLICK;
    CHECK(count == 1);
}
} // namespace
TEST_CASE("Clicking selected and unselected notes emits one audition selection",
          "[unit][frontend-state][event-harness][audition][regression]") {
    check_note_click_emitted_once(false);
    check_note_click_emitted_once(true);
}

TEST_CASE("Draw opens the note menu on right click but erases only after right drag",
          "[frontend-state][event-harness][draw]") {
    {
    note_menu_fixture_t fixture;
    auto& view = fixture.harness.view().compose;
    view.note_paint_mode_active = true;
    (void)fixture.harness.frame();
    const auto click = right_click_at(fixture.harness, 300, 300);
    expect_draw(click.size() == 2);
    expect_draw(click[0].get().compose.kind != WORM_UI_COMPOSE_ACTION_OPEN_NOTE_LAYER_MENU);
    expect_draw(click[1].get().compose.kind == WORM_UI_COMPOSE_ACTION_OPEN_NOTE_LAYER_MENU);
    expect_draw(find_compose_input(click, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN) == nullptr);
    expect_draw(compose_note_menu_open());

    }
    note_menu_fixture_t dragged_fixture;
    auto& dragged_view = dragged_fixture.harness.view().compose;
    dragged_view.note_paint_mode_active = true;
    dragged_view.viewport_width_pixels = 1600.5;
    dragged_view.viewport_height_pixels = 1100.25;
    (void)dragged_fixture.harness.frame();
    const auto drag = right_draw_script(dragged_fixture.harness, 300, 300, 304, 340);
    expect_draw(has_draw_input(drag, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN, 2));
    expect_draw(has_draw_input(drag, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_UPDATE, 2));
    expect_draw(has_draw_input(drag, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_RELEASE, 2));
    expect_draw(!compose_note_menu_open());
}

TEST_CASE("Right drag threshold uses screen pixels with fractional scene dimensions",
          "[frontend-state][event-harness][draw]") {
    note_menu_fixture_t fixture;
    auto& view = fixture.harness.view().compose;
    view.note_paint_mode_active = true;
    view.viewport_width_pixels = 1600.5;
    view.viewport_height_pixels = 1100.25;
    (void)fixture.harness.frame();
    const auto press = draw_right_event(true, 300, 300);
    (void)fixture.harness.frame(std::span{&press, 1});
    const auto small_motion = mouse_motion(302.5f, 300);
    const auto under_threshold = fixture.harness.frame(std::span{&small_motion, 1});
    expect_draw(find_compose_input(std::vector<workspace_action_snapshot_t>{under_threshold},
                                   WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN) == nullptr);
    const auto release = draw_right_event(false, 302.5f, 300);
    const auto clicked = fixture.harness.frame(std::span{&release, 1});
    expect_draw(clicked.get().compose.kind == WORM_UI_COMPOSE_ACTION_OPEN_NOTE_LAYER_MENU);
}

TEST_CASE("Draw rejects Timing focus and cancels a stroke on focus, tab, or occlusion changes",
          "[frontend-state][event-harness][draw]") {
    {
    nuklear_event_harness_t timing{1280, 900};
    REQUIRE(timing.ready());
    timing.view().compose.timing_focus = true;
    (void)timing.frame();
    hover_at(timing, 163, 120);
    INFO(timing.drawn_text());
    expect_draw(timing.drawn_text().find("Draw unavailable:") != std::string::npos);
    const auto timed_click = click_at(timing, 300, 400);
    expect_draw(find_compose_input(timed_click, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN) == nullptr);

    }
    const auto cancel_capture = [](int transition) {
        INFO("Transition " << transition);
        nuklear_event_harness_t harness;
        REQUIRE(harness.ready());
        auto& workspace = harness.view();
        workspace.compose.note_paint_mode_active = true;
        (void)harness.frame();
        const auto down = mouse_button(true, 300, 400);
        const auto started = harness.frame(std::span{&down, 1});
        expect_draw(has_draw_input(std::vector<workspace_action_snapshot_t>{started},
                                   WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN, 1));
        if (transition == 0) {
            SDL_Event lost{};
            lost.type = SDL_EVENT_WINDOW_FOCUS_LOST;
            lost.window.type = SDL_EVENT_WINDOW_FOCUS_LOST;
            (void)harness.frame(std::span{&lost, 1});
        } else if (transition == 1) {
            workspace.active_tab = wormedit::workspace_tab_t::metadata;
            workspace.compose.visible = false;
            workspace.metadata->visible = true;
            (void)harness.frame();
        } else {
            const wormedit::ui::nuklear::frontend::compose_input_occlusion_scope_t occlusion{workspace.compose};
            (void)harness.frame();
        }
        expect_draw(!worm_ui_nuklear_compose_state().pointer_capture.note_paint_pointer_active);
        expect_draw(!worm_ui_nuklear_compose_state().pointer_capture.draw_erase_pointer_active);
        const auto up = mouse_button(false, 300, 400);
        const auto finished = harness.frame(std::span{&up, 1});
        expect_draw(find_compose_input(std::vector<workspace_action_snapshot_t>{finished},
                                       WORM_UI_COMPOSE_INPUT_NOTE_PAINT_RELEASE) == nullptr);
    };
    for (int transition = 0; transition != 3; ++transition) cancel_capture(transition);
}

TEST_CASE("Batched right press motion and release erases from the original press without opening a menu",
          "[frontend-state][event-harness][draw]") {
    note_menu_fixture_t fixture;
    auto& view = fixture.harness.view().compose;
    view.note_paint_mode_active = true;
    view.viewport_width_pixels = 1600.5;
    view.viewport_height_pixels = 1100.25;
    (void)fixture.harness.frame();
    const std::array events{draw_right_event(true, 300, 300), mouse_motion(304, 340),
        draw_right_event(false, 304, 340)};
    const auto frame = fixture.harness.frame(events);
    const auto& action = frame.get();
    const std::vector frames{frame};
    expect_draw(action.compose.kind != WORM_UI_COMPOSE_ACTION_OPEN_NOTE_LAYER_MENU);
    expect_draw(has_draw_input(frames,
        WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN, 2));
    expect_draw(has_draw_input(frames,
        WORM_UI_COMPOSE_INPUT_NOTE_PAINT_RELEASE, 2));
    const auto* begin = find_compose_input(frames,
        WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN);
    REQUIRE(begin);
    const auto begin_y = begin->y_pixels;
    const auto release = std::ranges::find(std::span(action.input.compose_inputs),
        WORM_UI_COMPOSE_INPUT_NOTE_PAINT_RELEASE, &wormedit::ui::compose_input_action_t::kind);
    REQUIRE(release != std::span(action.input.compose_inputs).end());
    expect_draw(begin_y < release->y_pixels);
    expect_draw(!compose_note_menu_open());
}

TEST_CASE("Note menu exposes the BGM action with its projected shortcut and disabled gate",
          "[frontend-state][event-harness][t424]") {
    note_menu_fixture_t fixture;
    auto& view = fixture.harness.view().compose;
    view.move_to_bgm_available = true;
    view.move_to_bgm_shortcut = "`";
    (void)right_click_at(fixture.harness, 300, 300);
    const auto center = fixture.harness.drawn_text_center("Move to BGM  `");
    REQUIRE(center);
    const auto clicked = click_at(fixture.harness, center->first, center->second);
    CHECK(std::ranges::any_of(clicked, [](const auto& frame) {
        return std::string_view{frame.get().menu_command_id} == "edit.move_to_bgm";
    }));
}

TEST_CASE("Note menu sends same sound scope and stable source ID", "[frontend-state][event-harness][select-same-sound]") {
    const bool visible = GENERATE(true, false);
    note_menu_fixture_t fixture;
    (void)right_click_at(fixture.harness, 300, 300);
    (void)fixture.harness.frame();
    const auto center = fixture.harness.drawn_text_center(visible ? "Select same sound (visible)" : "Select same sound (whole chart)");
    REQUIRE(center);
    const auto frames = click_at(fixture.harness, center->first, center->second);
    bool found{};
    for (const auto& frame : frames) {
        for (std::size_t i = 0; i < frame.get().input.compose_inputs.size(); ++i) {
            const auto& input = frame.get().input.compose_inputs[i];
            if (input.kind != (visible ? WORM_UI_COMPOSE_INPUT_SELECT_SAME_SOUND_VISIBLE : WORM_UI_COMPOSE_INPUT_SELECT_SAME_SOUND_CHART)) continue;
            expect_lane_key(input.object_id.value == 42);
            expect_lane_key(input.selection_mode == wormedit::editor_area_selection_mode_t::add);
            found = true;
        }
    }
    expect_lane_key(found);
}

TEST_CASE("Area menu loops a committed selection and rejects virtual or unavailable audio", "[frontend-state][event-harness][loop-selection]") {
    const bool virtual_range = GENERATE(false, true);
    const bool output_available = GENERATE(false, true);
    note_menu_fixture_t fixture;
    auto& view = fixture.harness.view().compose;
    view.area_range_available = true;
    view.area_rows_per_measure = 960;
    view.area_canvas_rows = 9600;
    view.area_range_begin_row = 0;
    view.area_range_end_row = 9600;
    view.area_range_virtual = virtual_range;
    view.transport_loop_selection_available = output_available;
    (void)fixture.harness.frame();
    (void)right_click_at(fixture.harness, 900, 400);
    (void)fixture.harness.frame();
    const auto center = fixture.harness.drawn_text_center("Loop playback");
    REQUIRE(center.has_value());
    bool emitted{};
    for (const auto& snapshot : click_at(fixture.harness, center->first, center->second)) {
        const auto& action = snapshot.get();
        if (std::string_view{action.menu_command_id} != "transport.loop_selection") continue;
        emitted = true;
        check_layer_menu(action.stamp.chart_id.value == view.chart_id.value);
        check_layer_menu(action.stamp.document_revision == view.document_revision);
        check_layer_menu(action.compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    }
    check_layer_menu(emitted == (output_available && !virtual_range));
}

TEST_CASE("Area conversion menu offers both pause sides and explicit measure policies", "[frontend][event-harness][range-pause][T560]") {
    const auto kind = GENERATE(WORM_UI_COMPOSE_ACTION_AREA_CONVERT_TO_STOP,
        WORM_UI_COMPOSE_ACTION_AREA_CONVERT_TO_DELAY,
        WORM_UI_COMPOSE_ACTION_AREA_CONVERT_TO_STOP_RESIZE,
        WORM_UI_COMPOSE_ACTION_AREA_CONVERT_TO_DELAY_RESIZE);
    note_menu_fixture_t fixture;
    auto& view = fixture.harness.view().compose;
    view.area_range_available = true;
    view.area_rows_per_measure = 960;
    view.area_canvas_rows = 9600;
    view.area_range_begin_row = 0;
    view.area_range_end_row = 9600;
    (void)fixture.harness.frame();
    (void)right_click_at(fixture.harness, 900, 400);
    (void)fixture.harness.frame();
    const std::array labels{"Convert to Stop", "Convert to Delay", "Convert to Stop · shorten measures", "Convert to Delay · shorten measures"};
    const auto target = fixture.harness.drawn_text_center(labels[kind - WORM_UI_COMPOSE_ACTION_AREA_CONVERT_TO_STOP]);
    REQUIRE(target.has_value());
    const auto clicked = click_at(fixture.harness, target->first, target->second);
    const auto emitted = std::ranges::find_if(clicked, [kind](const auto& snapshot) { return snapshot.get().compose.kind == kind; });
    REQUIRE(emitted != clicked.end());
    check_layer_menu(emitted->get().stamp.project_id.value == view.project_id.value);
    check_layer_menu(emitted->get().stamp.chart_id.value == view.chart_id.value);
    check_layer_menu(emitted->get().stamp.document_revision == view.document_revision);
}

TEST_CASE("Area pause conversion is disabled while locked or virtual and retires stale menus", "[frontend-state][event-harness][range-pause][T560]") {
    const auto guard = GENERATE(0, 1, 2);
    note_menu_fixture_t fixture;
    auto& view = fixture.harness.view().compose;
    view.area_range_available = true;
    view.area_rows_per_measure = 960;
    view.area_canvas_rows = 9600;
    view.area_range_begin_row = 0;
    view.area_range_end_row = 9600;
    view.waveform_timing_locked = guard == 0;
    view.area_range_virtual = guard == 1;
    (void)fixture.harness.frame();
    (void)right_click_at(fixture.harness, 900, 400);
    (void)fixture.harness.frame();
    const auto target = fixture.harness.drawn_text_center("Convert to Stop");
    REQUIRE(target);
    if (guard == 2) { ++view.document_revision; (void)fixture.harness.frame(); }
    const auto actions = click_at(fixture.harness, target->first, target->second);
    check_layer_menu(std::ranges::none_of(actions, [](const auto& snapshot) {
        return snapshot.get().compose.kind == WORM_UI_COMPOSE_ACTION_AREA_CONVERT_TO_STOP;
    }));
}

TEST_CASE("Production area Delete enablement agrees with its scoped dispatch",
          "[frontend-state][event-harness][gesture-delete][area]") {
    const bool timing = GENERATE(false, true);
    note_menu_fixture_t fixture;
    auto song = t422_song();
    if (timing) song.charts.front().bpms.push_back({.id = object_id_t{400},
        .position = {measure_id_t{1}, 240}, .beats_per_minute = {150, 1}});
    auto history = document_history_t::from(std::move(song));
    const std::array snaps{std::uint64_t{4}};
    auto setup = editor_interaction_state_t::from(history, chart_id_t{1}, lane_id_t{1}, {measure_id_t{1}, 120}, snaps, 4);
    section_import_require(setup.state.has_value());
    auto state = *setup.state;
    state.retained_selection_range = position_span_t{{measure_id_t{1}, 120}, {measure_id_t{2}, 0}};
    const auto& chart = history.document.charts.front();
    const auto index = measure_index_t::from(chart).value();
    auto& view = fixture.harness.view().compose;
    view.project_id.value = history.document.id.value; view.chart_id.value = state.chart.value;
    view.document_revision = history.document.revision;
    view.area_range_available = true; view.area_rows_per_measure = 960; view.area_canvas_rows = 9600;
    view.area_range_begin_row = 120; view.area_range_end_row = 960;
    view.area_delete_supported = compose_area_delete_supported(chart, index, state);
    expect_draw(view.area_delete_supported == !timing);
    expect_draw(view.area_delete_supported == compose_area_delete_supported(history, state));
    (void)fixture.harness.frame();
    wormedit::ui::testing_rect_view_t viewport{};
    section_import_require(worm_ui_frontend_compose_viewport_for_testing(&viewport));
    const auto y = viewport.y + static_cast<float>(compose_area_y(view, 540) *
        viewport.height / view.viewport_height_pixels);
    (void)right_click_at(fixture.harness, 900, y);
    (void)fixture.harness.frame();
    const auto target = fixture.harness.drawn_text_center("Delete contents");
    section_import_require(target.has_value());
    const auto actions = click_at(fixture.harness, target->first, target->second);
    const auto emitted = std::ranges::find_if(actions, [](const auto& snapshot) {
        return snapshot.get().compose.kind == WORM_UI_COMPOSE_ACTION_AREA_DELETE;
    });
    expect_draw((emitted != actions.end()) == !timing);
    if (emitted == actions.end()) return;
    const auto status = dispatch_compose_area_action(emitted->get(), history, state);
    section_import_require(status.has_value());
    expect_draw(*status == "Selected area contents deleted.");
    expect_draw(history.undo.size() == 1);
    expect_draw(history.document.charts.front().measures.front().notes.empty());
}

TEST_CASE("Area Quantize activates the registered verb instead of a fallback grid",
          "[frontend-state][event-harness][gesture-verbs]") {
    note_menu_fixture_t f;
    auto& v = f.harness.view().compose;
    v.area_range_available = true;
    v.area_rows_per_measure = 960;
    v.area_canvas_rows = v.area_range_end_row = 9600;
    (void)f.harness.frame();
    (void)right_click_at(f.harness, 900, 400);
    const auto point = f.harness.drawn_text_center("Quantize selection");
    REQUIRE(point);
    bool emitted{};
    for (const auto& frame : click_at(f.harness, point->first, point->second))
        if (std::string_view{frame.get().menu_command_id} == "edit.apply_quantize") {
            emitted = true;
            auto action = frame.get();
            auto history = wormedit::document_history_t::from(t422_song());
            const auto binding = wormedit::workspace_controller_t::from(history);
            auto workspace = *binding.value;
            workspace.active_tab = wormedit::workspace_tab_t::compose;
            check_layer_menu(action.compose.menu_command);
            check_layer_menu(wormedit::sys::compose_menu_command_is_current(action, history, workspace));
            ++history.document.revision;
            check_layer_menu(!wormedit::sys::compose_menu_command_is_current(action, history, workspace));
            --history.document.revision;
            action.input.shortcuts.ime_composition_active = true;
            check_layer_menu(!wormedit::sys::compose_menu_command_is_current(action, history, workspace));
        }
    check_layer_menu(emitted);
}

TEST_CASE("Draw right capture has one reset on interruption and late release",
          "[frontend-state][event-harness][release-latch-consolidation]") {
    note_menu_fixture_t fixture;
    auto& view = fixture.harness.view().compose;
    view.note_paint_mode_active = true;
    (void)fixture.harness.frame();
    const auto press = draw_right_event(true, 300, 300);
    (void)fixture.harness.frame(std::span{&press, 1});
    const auto motion = mouse_motion(310, 340);
    (void)fixture.harness.frame(std::span{&motion, 1});
    auto& state = worm_ui_nuklear_compose_state();
    expect_t422(state.pointer_capture.draw_erase_pointer_active);
    SDL_Event interrupted{};
    interrupted.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    (void)fixture.harness.frame(std::span{&interrupted, 1});
    expect_t422(!state.pointer_capture.draw_right_candidate && !state.pointer_capture.draw_erase_pointer_active);
    expect_t422(!state.pointer_capture.draw_right_native_down && !state.pointer_capture.draw_right_press_pending && !state.pointer_capture.draw_right_release_pending);
    expect_t422(!state.pointer_capture.draw_right_dragged && state.pointer_capture.draw_right_anchor_x == 0 && state.pointer_capture.draw_right_anchor_y == 0);
    const auto release = draw_right_event(false, 310, 340);
    const auto late = fixture.harness.frame(std::span{&release, 1});
    expect_t422(!find_compose_input(std::vector<workspace_action_snapshot_t>{late}, WORM_UI_COMPOSE_INPUT_NOTE_PAINT_RELEASE));
    expect_t422(late.get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
}
