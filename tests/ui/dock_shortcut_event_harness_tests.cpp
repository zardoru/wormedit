#include "ui/nuklear/app/frontend_compose_input.h"
#include "ui/frontend/compose_sounds_view.h"
#include "nuklear_event_harness.h"
#include "ui/nuklear/compose/compose_state.h"
#include "ui/nuklear/compose/compose_resources.h"
#include <wormedit/core/command_registry.h>
#include <catch2/catch_test_macros.hpp>
#include <array>
#include <source_location>
#include "ui/frontend/compose_semantic_layers_view.h"
#include "ui/nuklear/compose/compose_layers_state.h"
#include "ui/frontend/compose_semantic_layer_view.h"
#include "ui/frontend/options_view.h"

using namespace wormedit;
using wormedit::ui::nuklear::frontend::compose_input_occlusion_scope_t;

namespace {
void check_dock(bool value, std::source_location at = std::source_location::current()) { INFO("caller " << at.line()); CHECK(value); }
void require_dock(bool value, std::source_location at = std::source_location::current()) { INFO("caller " << at.line()); REQUIRE(value); }
void prepare(nuklear_event_harness_t& harness) {
    require_dock(harness.ready());
    harness.view().compose.sounds->keysounds_available = true;
    static_cast<void>(harness.frame());
}
auto registry_for_docks() -> command_registry_t {
    return command_registry_t::from([](const command_invocation_context_t& context) {
        const auto& id = context.command.value;
        const auto dock = id == "view.open_layers" ? worm_ui_targeted_action_t::dock_open_layers
            : id == "semantic_layer.create" ? worm_ui_targeted_action_t::dock_create_layer
            : worm_ui_targeted_action_t::dock_toggle_sounds;
        return dispatch_outcome_t{
            .value = worm_ui_frontend_run_targeted_action(dock, {1, 1, 1})};
    });
}
auto press_and_dispatch(nuklear_event_harness_t& harness, SDL_Keycode code,
                        SDL_Scancode scan, SDL_Keymod modifiers)
    -> command_dispatch_outcome_t {
    SDL_Event event{};
    event.type = event.key.type = SDL_EVENT_KEY_DOWN;
    event.key.key = code;
    event.key.scancode = scan;
    event.key.down = true;
    const auto frame = harness.frame(std::span{&event, 1}, modifiers);
    require_dock(frame.get().input.shortcuts.events.size() == 1);
    const auto& input = frame.get().input.shortcuts.events[0];
    const auto registry = registry_for_docks();
    return dispatch_shortcut(registry,
        {.chord = {static_cast<shortcut_key_t>(input.hid_usage), input.modifiers},
         .auto_repeat = input.repeat},
        {.workspace_active = true, .active_tab = workspace_tab_t::compose,
         .visible_tabs = {workspace_tab_t::compose}},
        (modifiers & SDL_KMOD_GUI) ? shortcut_primary_modifier_t::meta
                                  : shortcut_primary_modifier_t::control);
}
}

TEST_CASE("Dock shortcut opens Layers in a narrow window without creating a layer",
          "[frontend-state][event-harness][dock-shortcuts]") {
    nuklear_event_harness_t harness{960, 720};
    prepare(harness);
    check_dock(press_and_dispatch(harness, SDLK_L, SDL_SCANCODE_L, SDL_KMOD_CTRL).value.status ==
               command_dispatch_status_t::invoked);
    const auto action = harness.frame();
    check_dock(worm_ui_nuklear_compose_state().dock_layout.layout.is_visible(wormedit::dock_panel_t::layers));
    check_dock(!worm_ui_nuklear_compose_state().dock_layout.layout.is_visible(wormedit::dock_panel_t::sounds));
    check_dock(harness.drawn_text().find("Layers") != std::string::npos);
    check_dock(action.get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    check_dock(press_and_dispatch(harness, SDLK_L, SDL_SCANCODE_L, SDL_KMOD_CTRL).value.status ==
               command_dispatch_status_t::invoked);
    static_cast<void>(harness.frame());
    check_dock(!worm_ui_nuklear_compose_state().dock_layout.layout.is_visible(wormedit::dock_panel_t::layers));
}

TEST_CASE("Dock shortcut creation emits one existing Add layer action with its context stamp",
          "[frontend-state][event-harness][dock-shortcuts]") {
    nuklear_event_harness_t harness{1280, 800};
    prepare(harness);
    check_dock(press_and_dispatch(harness, SDLK_L, SDL_SCANCODE_L,
        SDL_KMOD_GUI | SDL_KMOD_SHIFT).value.status == command_dispatch_status_t::invoked);
    check_dock(harness.frame().get().compose.kind != WORM_UI_COMPOSE_ACTION_ADD_SEMANTIC_LAYER);
    check_dock(worm_ui_nuklear_compose_state().layer_editor->layer_creation_context.has_value());
    static_cast<void>(harness.frame());
    SDL_Event text{};
    text.type = SDL_EVENT_TEXT_INPUT;
    text.text.text = "Chorus";
    static_cast<void>(harness.frame({&text, 1}));
    SDL_Event enter{};
    enter.type = enter.key.type = SDL_EVENT_KEY_DOWN;
    enter.key.down = true;
    enter.key.key = SDLK_RETURN;
    enter.key.scancode = SDL_SCANCODE_RETURN;
    const auto action = harness.frame({&enter, 1});
    check_dock(action.get().compose.kind == WORM_UI_COMPOSE_ACTION_ADD_SEMANTIC_LAYER);
    check_dock(std::string_view(action.get().compose.layer.name) == "Chorus");
    check_dock(action.get().stamp.project_id.value == 1);
    check_dock(action.get().stamp.chart_id.value == 1);
    check_dock(action.get().stamp.document_revision == 1);
    check_dock(worm_ui_nuklear_compose_state().dock_layout.layout.is_visible(wormedit::dock_panel_t::layers));
    check_dock(!worm_ui_nuklear_compose_state().layer_editor->layer_creation_request);
    check_dock(harness.frame().get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
}

TEST_CASE("Dock shortcut toggles Sounds without opening the Go to sound picker",
          "[frontend-state][event-harness][dock-shortcuts]") {
    nuklear_event_harness_t harness{1280, 800};
    prepare(harness);
    const bool visible = worm_ui_nuklear_compose_state().dock_layout.layout.is_visible(wormedit::dock_panel_t::sounds);
    check_dock(press_and_dispatch(harness, SDLK_K, SDL_SCANCODE_K,
        SDL_KMOD_CTRL | SDL_KMOD_SHIFT).value.status == command_dispatch_status_t::invoked);
    check_dock(worm_ui_nuklear_compose_state().dock_layout.layout.is_visible(wormedit::dock_panel_t::sounds) != visible);
    check_dock(!worm_ui_nuklear_compose_state().sound_picker_ui.sound_picker.open);
    check_dock(worm_ui_frontend_run_targeted_action(worm_ui_targeted_action_t::dock_toggle_sounds, {1, 1, 1}));
    check_dock(worm_ui_nuklear_compose_state().dock_layout.layout.is_visible(wormedit::dock_panel_t::sounds) == visible);
}

TEST_CASE("Queued layer creation is discarded on stale contexts focus loss and modal input",
          "[frontend-state][event-harness][dock-shortcuts]") {
    for (int cause = 0; cause < 7; ++cause) {
        INFO("cause " << cause);
        nuklear_event_harness_t harness{1280, 800};
        prepare(harness);
        require_dock(worm_ui_frontend_run_targeted_action(worm_ui_targeted_action_t::dock_create_layer, {1, 1, 1}));
        std::vector<SDL_Event> events;
        if (cause == 0) ++harness.view().compose.document_revision;
        if (cause == 1) ++harness.view().compose.chart_id.value;
        if (cause == 2) ++harness.view().compose.project_id.value;
        if (cause == 3) harness.view().active_tab = wormedit::workspace_tab_t::metadata;
        if (cause == 4) harness.view().close_confirmation.visible = true;
        const compose_input_occlusion_scope_t occlusion{harness.view().compose, cause == 5};
        if (cause == 6) {
            SDL_Event lost{};
            lost.type = SDL_EVENT_WINDOW_FOCUS_LOST;
            events.push_back(lost);
        }
        check_dock(harness.frame(events).get().compose.kind != WORM_UI_COMPOSE_ACTION_ADD_SEMANTIC_LAYER);
        check_dock(!worm_ui_nuklear_compose_state().layer_editor->layer_creation_request);
    }
}

TEST_CASE("Dock requests cannot bypass stale stamps or popup and IME ownership",
          "[frontend-state][event-harness][dock-shortcuts]") {
    nuklear_event_harness_t harness{1280, 800};
    prepare(harness);
    check_dock(!worm_ui_frontend_run_targeted_action(worm_ui_targeted_action_t::dock_create_layer, {1, 1, 2}));
    require_dock(worm_ui_frontend_run_targeted_action(worm_ui_targeted_action_t::sound_picker, {1, 1, 1}));
    for (const auto dock : {worm_ui_targeted_action_t::dock_open_layers, worm_ui_targeted_action_t::dock_create_layer,
                           worm_ui_targeted_action_t::dock_toggle_sounds})
        check_dock(!worm_ui_frontend_run_targeted_action(dock, {1, 1, 1}));
    cancel_compose_sound_picker(worm_ui_nuklear_compose_state().sound_picker_ui.sound_picker);
    static_cast<void>(harness.frame());
    SDL_Event composition{};
    composition.type = SDL_EVENT_TEXT_EDITING;
    composition.edit.text = "x";
    static_cast<void>(harness.frame(std::span{&composition, 1}));
    check_dock(!worm_ui_frontend_run_targeted_action(worm_ui_targeted_action_t::dock_create_layer, {1, 1, 1}));
}

TEST_CASE("Creating a layer reveals the appended target beyond the visible layer window",
          "[frontend-state][event-harness][dock-shortcuts]") {
    nuklear_event_harness_t harness{1280, 800};
    prepare(harness);
    auto& view = harness.view().compose;
    view.semantic_layers->total_count = 200;
    require_dock(worm_ui_frontend_run_targeted_action(worm_ui_targeted_action_t::dock_open_layers, {1, 1, 1}));
    static_cast<void>(harness.frame());
    require_dock(worm_ui_frontend_run_targeted_action(worm_ui_targeted_action_t::dock_create_layer, {1, 1, 1}));
    static_cast<void>(harness.frame());
    static_cast<void>(harness.frame());
    SDL_Event enter{};
    enter.type = enter.key.type = SDL_EVENT_KEY_DOWN;
    enter.key.down = true;
    enter.key.key = SDLK_RETURN;
    enter.key.scancode = SDL_SCANCODE_RETURN;
    require_dock(harness.frame({&enter, 1}).get().compose.kind == WORM_UI_COMPOSE_ACTION_ADD_SEMANTIC_LAYER);
    ++view.document_revision;
    view.semantic_layers->total_count = 201;
    view.semantic_layers->target_row = 200;
    view.semantic_layers->target = {.layer_id = {900}, .name = "Layer"};
    const auto requested = harness.frame();
    check_dock(requested.get().compose.kind == WORM_UI_COMPOSE_ACTION_SET_SEMANTIC_LAYER_WINDOW);
    check_dock(requested.get().compose.layer.first_row > 180);
    const auto first = requested.get().compose.layer.first_row;
    view.semantic_layers->first_row = first;
    view.semantic_layers->rows.resize(201 - first);
    std::vector<wormedit::ui::compose_semantic_layer_view_t> layers(view.semantic_layers->rows.size());
    for (std::size_t index = 0; index < layers.size(); ++index)
        layers[index] = {.layer_id = {900 - index}, .name = "Layer"};
    view.semantic_layers->rows.assign(layers.begin(), layers.end());
    static_cast<void>(harness.frame());
    check_dock(harness.drawn_text().find("Layer") != std::string::npos);
}

TEST_CASE("Create layer from a closed populated dock takes priority over list projection requests",
          "[frontend-state][event-harness][dock-shortcuts]") {
    nuklear_event_harness_t harness{1280, 800};
    prepare(harness);
    harness.view().compose.semantic_layers->total_count = 200;
    require_dock(!worm_ui_nuklear_compose_state().dock_layout.layout.is_visible(wormedit::dock_panel_t::layers));
    require_dock(worm_ui_frontend_run_targeted_action(worm_ui_targeted_action_t::dock_create_layer, {1, 1, 1}));
    static_cast<void>(harness.frame());
    static_cast<void>(harness.frame());
    SDL_Event enter{};
    enter.type = enter.key.type = SDL_EVENT_KEY_DOWN;
    enter.key.down = true;
    enter.key.key = SDLK_RETURN;
    enter.key.scancode = SDL_SCANCODE_RETURN;
    check_dock(harness.frame({&enter, 1}).get().compose.kind == WORM_UI_COMPOSE_ACTION_ADD_SEMANTIC_LAYER);
    check_dock(!worm_ui_nuklear_compose_state().layer_editor->layer_creation_request);
}

TEST_CASE("Compact dock shortcuts switch panels and close the active panel", "[frontend-state][event-harness][dock-shortcuts]") {
    nuklear_event_harness_t harness{960, 720};
    prepare(harness);
    auto& state = worm_ui_nuklear_compose_state();
    require_dock(worm_ui_frontend_run_targeted_action(worm_ui_targeted_action_t::dock_open_layers, {1, 1, 1}));
    static_cast<void>(harness.frame());
    check_dock(state.dock_layout.layout.is_visible(wormedit::dock_panel_t::layers));
    require_dock(worm_ui_frontend_run_targeted_action(worm_ui_targeted_action_t::dock_toggle_sounds, {1, 1, 1}));
    static_cast<void>(harness.frame());
    check_dock(state.dock_layout.layout.is_visible(wormedit::dock_panel_t::sounds));
    check_dock(!state.dock_layout.layout.is_visible(wormedit::dock_panel_t::layers));
    require_dock(worm_ui_frontend_run_targeted_action(worm_ui_targeted_action_t::dock_toggle_sounds, {1, 1, 1}));
    static_cast<void>(harness.frame());
    check_dock(!state.dock_layout.layout.is_visible(wormedit::dock_panel_t::sounds));
    check_dock(!state.dock_layout.layout.is_visible(wormedit::dock_panel_t::layers));
}

namespace {
auto dialog_key(SDL_Keycode code, SDL_Scancode scan) -> SDL_Event {
    SDL_Event event{};
    event.type = event.key.type = SDL_EVENT_KEY_DOWN;
    event.key.key = code;
    event.key.scancode = scan;
    event.key.down = true;
    return event;
}
}

TEST_CASE("Layer naming Escape cancels and blank names cannot create",
          "[frontend-state][event-harness][compose-dialogs]") {
    nuklear_event_harness_t harness{960, 720};
    prepare(harness);
    require_dock(worm_ui_frontend_run_targeted_action(worm_ui_targeted_action_t::dock_create_layer, {1, 1, 1}));
    static_cast<void>(harness.frame());
    static_cast<void>(harness.frame());
    auto& state = worm_ui_nuklear_compose_state();
    SDL_Event text{};
    text.type = SDL_EVENT_TEXT_INPUT;
    text.text.text = "   ";
    static_cast<void>(harness.frame({&text, 1}));
    const auto enter = dialog_key(SDLK_RETURN, SDL_SCANCODE_RETURN);
    check_dock(harness.frame({&enter, 1}).get().compose.kind != WORM_UI_COMPOSE_ACTION_ADD_SEMANTIC_LAYER);
    check_dock(state.layer_editor->layer_creation_context.has_value());
    const auto escape = dialog_key(SDLK_ESCAPE, SDL_SCANCODE_ESCAPE);
    const auto action = harness.frame({&escape, 1});
    check_dock(action.get().compose.kind != WORM_UI_COMPOSE_ACTION_ADD_SEMANTIC_LAYER);
    check_dock(action.get().input.shortcuts.events.size() == 0);
    check_dock(!state.layer_editor->layer_creation_context);
}

TEST_CASE("Export dialog fits a small viewport and submits the saved target policy",
          "[frontend-state][event-harness][compose-dialogs]") {
    nuklear_event_harness_t harness{640, 480};
    prepare(harness);
    wormedit::ui::compose_output_group_view_t group{};
    group.document_index = 7;
    group.name = "BMS output";
    group.relative_output_path = "exports/chart.bms";
    group.relative_asset_directory = "exports";
    harness.view().compose.output_groups = {group};
    harness.view().compose.output_groups.resize(1);
    auto& state = worm_ui_nuklear_compose_state();
    worm_ui_nuklear_open_export_dialog(harness.view().compose, state);
    static_cast<void>(harness.frame());
    static_cast<void>(harness.frame());
    check_dock(state.dialogs.export_dialog.bounds.x >= 0 && state.dialogs.export_dialog.bounds.y >= 0);
    check_dock(state.dialogs.export_dialog.bounds.y + state.dialogs.export_dialog.bounds.h <= 480);
    check_dock(harness.drawn_text_center("Export").has_value());
    const auto enter = dialog_key(SDLK_RETURN, SDL_SCANCODE_RETURN);
    const auto action = harness.frame({&enter, 1});
    check_dock(action.get().compose.kind == WORM_UI_COMPOSE_ACTION_EXPORT_OUTPUT_GROUP);
    check_dock(action.get().compose.resource.output_group_index == 7);
    check_dock(action.get().compose.resource.existing_files == WORM_UI_EXISTING_FILES_SAVED);
    check_dock(action.get().stamp.project_id.value == 1);
    check_dock(!state.dialogs.export_dialog_open);
}

TEST_CASE("Open compose dialogs cancel on context changes and external modals",
          "[frontend-state][event-harness][compose-dialogs]") {
    for (int cause = 0; cause < 7; ++cause) {
        nuklear_event_harness_t harness{960, 720};
        prepare(harness);
        auto& state = worm_ui_nuklear_compose_state();
        worm_ui_nuklear_open_layer_creation(harness.view().compose, state);
        static_cast<void>(harness.frame());
        if (cause == 0) ++harness.view().compose.document_revision;
        if (cause == 1) ++harness.view().compose.chart_id.value;
        if (cause == 2) ++harness.view().compose.project_id.value;
        if (cause == 3) harness.view().active_tab = wormedit::workspace_tab_t::metadata;
        if (cause == 4) {
            harness.view().close_confirmation.visible = true;
            // Enter exercises close confirmation without opening an OS Save As dialog.
            harness.view().close_confirmation.has_native_path = true;
        }
        const compose_input_occlusion_scope_t occlusion{harness.view().compose, cause == 5};
        if (cause == 6) harness.view().options->visible = true;
        const auto enter = dialog_key(SDLK_RETURN, SDL_SCANCODE_RETURN);
        check_dock(harness.frame({&enter, 1}).get().compose.kind != WORM_UI_COMPOSE_ACTION_ADD_SEMANTIC_LAYER);
        check_dock(!state.layer_editor->layer_creation_context);
    }
}
