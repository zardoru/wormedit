#include "nuklear_event_harness.h"
#include "ui/nuklear/compose/compose_state.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <source_location>
#include <string>
#include <string_view>
#include "ui/frontend/compose_semantic_layers_view.h"
#include "ui/nuklear/compose/compose_layers_state.h"
#include "ui/frontend/compose_semantic_layer_view.h"

using namespace wormedit;
using namespace wormedit::test;

namespace {

void check_layers(bool value, std::source_location at = std::source_location::current()) {
    INFO("caller " << at.line());
    CHECK(value);
}

struct layers_fixture_t {
    nuklear_event_harness_t harness{1280, 900};
    std::array<ui::compose_semantic_layer_view_t, 3> layers{{
        {.layer_id = {7}, .name = "Alpha", .assigned_note_count = 3, .visible = true, .assigned_bgm_count = 2,
         .assigned_bgm_with_sound_count = 1, .catalog_index = 0},
        {.layer_id = {9}, .name = "Beta", .assigned_note_count = 2, .visible = true, .catalog_index = 1},
        {.layer_id = {11}, .name = "Gamma", .assigned_note_count = 1, .visible = true, .catalog_index = 2},
    }};

    layers_fixture_t() {
        REQUIRE(harness.ready());
        auto& state = worm_ui_nuklear_compose_state();
        state.dock_layout.layout.show(dock_panel_t::inspector, false);
        state.dock_layout.layout.show(dock_panel_t::sounds, false);
        state.dock_layout.layout.show(dock_panel_t::layers, true);
        state.layer_editor = {};
        auto& view = harness.view().compose;
        view.semantic_layers->rows.assign(layers.begin(), layers.end());
        view.semantic_layers->total_count = view.semantic_layers->catalog_count = layers.size();
        view.semantic_layers->unlink.threshold_limit = 1'000'000;
        (void)harness.frame();
    }

    auto center(const char* text) -> std::pair<float, float> {
        const auto found = harness.drawn_text_center(text);
        REQUIRE(found.has_value());
        return *found;
    }

    auto click(const char* text, SDL_Keymod modifiers = SDL_KMOD_NONE) -> std::vector<workspace_action_snapshot_t> {
        const auto [x, y] = center(text);
        std::array<event_step_t, 2> script{};
        script[0].events = {mouse_motion(x, y), mouse_button(true, x, y)};
        script[1].events = {mouse_motion(x, y), mouse_button(false, x, y)};
        script[0].modifiers = script[1].modifiers = modifiers;
        return harness.run_script(script);
    }

    auto right_click(const char* text) -> std::vector<workspace_action_snapshot_t> {
        const auto [x, y] = center(text);
        auto down = mouse_button(true, x, y);
        auto up = mouse_button(false, x, y);
        down.button.button = SDL_BUTTON_RIGHT;
        up.button.button = SDL_BUTTON_RIGHT;
        std::array<event_step_t, 2> script{};
        script[0].events = {mouse_motion(x, y), down};
        script[1].events = {mouse_motion(x, y), up};
        return harness.run_script(script);
    }

    auto state() -> worm_ui_nuklear_compose_state_t& { return worm_ui_nuklear_compose_state(); }
    auto view() -> ui::compose_view_t& { return harness.view().compose; }
};

auto last_kind(const std::vector<workspace_action_snapshot_t>& frames) -> WormUiComposeActionKind {
    for (auto frame = frames.rbegin(); frame != frames.rend(); ++frame)
        if (frame->get().compose.kind != WORM_UI_COMPOSE_ACTION_NONE) return frame->get().compose.kind;
    return WORM_UI_COMPOSE_ACTION_NONE;
}

// The frame that raised `kind`, or the last frame when none did.
auto find_action(const std::vector<workspace_action_snapshot_t>& frames, WormUiComposeActionKind kind)
    -> const workspace_action_snapshot_t& {
    for (const auto& frame : frames)
        if (frame.get().compose.kind == kind) return frame;
    return frames.back();
}

} // namespace

TEST_CASE("Ctrl-click toggles layers and Shift-click picks a range without moving the target",
          "[frontend-state][event-harness][layers-panel]") {
    layers_fixture_t f;
    const auto ctrl = static_cast<SDL_Keymod>(primary_modifier);
    for (const auto& frame : f.click("Alpha", ctrl)) check_layers(frame.get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    check_layers(f.state().layer_editor->multi_selected_layers == std::vector<std::uint64_t>{7});
    for (const auto& frame : f.click("Gamma", SDL_KMOD_SHIFT)) check_layers(frame.get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    check_layers(f.state().layer_editor->multi_selected_layers == std::vector<std::uint64_t>{7, 9, 11});
    for (const auto& frame : f.click("Beta", ctrl)) check_layers(frame.get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    check_layers(f.state().layer_editor->multi_selected_layers == std::vector<std::uint64_t>{7, 11});
    // A plain click chooses the target and drops the picks.
    const auto plain = f.click("Gamma");
    check_layers(last_kind(plain) == WORM_UI_COMPOSE_ACTION_SELECT_SEMANTIC_LAYER);
    check_layers(f.state().layer_editor->multi_selected_layers.empty());
}

TEST_CASE("Merge entries appear on a picked row and carry stable IDs and the chosen destination",
          "[frontend-state][event-harness][layers-panel]") {
    layers_fixture_t f;
    const auto ctrl = static_cast<SDL_Keymod>(primary_modifier);
    (void)f.click("Alpha", ctrl);
    (void)f.click("Gamma", ctrl);
    const auto opened = f.right_click("Gamma");
    check_layers(last_kind(opened) == WORM_UI_COMPOSE_ACTION_SELECT_SEMANTIC_LAYER);
    f.view().semantic_layers->target = f.layers[2];
    (void)f.harness.frame();
    check_layers(f.harness.drawn_text().find("Merge 2 into the first") != std::string::npos);
    const auto merged = f.click("Merge 2 into this layer");
    const auto& action = find_action(merged, WORM_UI_COMPOSE_ACTION_MERGE_SEMANTIC_LAYERS).get();
    check_layers(action.compose.kind == WORM_UI_COMPOSE_ACTION_MERGE_SEMANTIC_LAYERS);
    check_layers(action.compose.layer.merge_ids == std::vector{layer_id_t{7}, layer_id_t{11}});
    check_layers(action.compose.layer.merge_destination == layer_id_t{11});
    check_layers(f.state().layer_editor->multi_selected_layers.empty());
}

TEST_CASE("Merge is not offered for a single pick", "[frontend-state][event-harness][layers-panel]") {
    layers_fixture_t f;
    (void)f.click("Alpha", static_cast<SDL_Keymod>(primary_modifier));
    (void)f.right_click("Alpha");
    f.view().semantic_layers->target = f.layers[0];
    (void)f.harness.frame();
    check_layers(f.state().layer_editor->layers_menu.open);
    check_layers(f.harness.drawn_text().find("Merge") == std::string::npos);
}

TEST_CASE("Delete notes in layer asks first and shows both BGM counts",
          "[frontend-state][event-harness][layers-panel]") {
    layers_fixture_t f;
    (void)f.right_click("Alpha");
    f.layers[0].selected = true;
    f.view().semantic_layers->target = f.layers[0];
    (void)f.harness.frame();
    const auto clicks = f.click("Delete notes in layer…");
    check_layers(last_kind(clicks) == WORM_UI_COMPOSE_ACTION_NONE);
    check_layers(f.state().layer_editor->delete_notes_confirmation_visible);
    (void)f.harness.frame();
    const auto& text = f.harness.drawn_text();
    check_layers(text.find("Delete 3 notes and 1 BGM events without a sound") != std::string::npos);
    check_layers(text.find("1 BGM events with a sound stay") != std::string::npos);
    const auto confirmed = f.click("Delete notes");
    const auto& action = find_action(confirmed, WORM_UI_COMPOSE_ACTION_DELETE_SEMANTIC_LAYER_NOTES).get();
    check_layers(action.compose.kind == WORM_UI_COMPOSE_ACTION_DELETE_SEMANTIC_LAYER_NOTES);
    check_layers(action.compose.layer.id.value == 7);
    check_layers(!f.state().layer_editor->delete_notes_confirmation_visible);
}

TEST_CASE("Cancelling the delete notes confirmation sends nothing",
          "[frontend-state][event-harness][layers-panel]") {
    layers_fixture_t f;
    (void)f.right_click("Alpha");
    f.layers[0].selected = true;
    f.view().semantic_layers->target = f.layers[0];
    (void)f.harness.frame();
    (void)f.click("Delete notes in layer…");
    (void)f.harness.frame();
    for (const auto& frame : f.click("Cancel")) check_layers(frame.get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    check_layers(!f.state().layer_editor->delete_notes_confirmation_visible);
}

TEST_CASE("The layer filter field is sent to the document and shows matches of total",
          "[frontend-state][event-harness][layers-panel]") {
    layers_fixture_t f;
    auto& editor = *f.state().layer_editor;
    std::snprintf(editor.layers_filter_text.data(), editor.layers_filter_text.size(), "al");
    const auto frame = f.harness.frame();
    check_layers(frame.get().compose.kind == WORM_UI_COMPOSE_ACTION_SET_SEMANTIC_LAYER_FILTER);
    check_layers(frame.get().compose.layer.filter == "al");
    f.view().semantic_layers->filter = "al";
    f.view().semantic_layers->rows.assign(f.layers.begin(), f.layers.begin() + 1);
    f.view().semantic_layers->total_count = 1;
    f.view().semantic_layers->catalog_count = 3;
    check_layers(f.harness.frame().get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    check_layers(f.harness.drawn_text().find("Layers  1 of 3") != std::string::npos);
    const auto cleared = f.harness.click_widget("Clear the layer filter");
    check_layers(editor.layers_filter_text[0] == '\0');
    check_layers(cleared.size() >= 1);
    const auto next = f.harness.frame();
    check_layers(next.get().compose.kind == WORM_UI_COMPOSE_ACTION_SET_SEMANTIC_LAYER_FILTER);
    check_layers(next.get().compose.layer.filter.empty());
}

TEST_CASE("A filter with no matches shows an empty state and keeps the No layer row",
          "[frontend-state][event-harness][layers-panel]") {
    layers_fixture_t f;
    f.view().semantic_layers->filter = "zzz";
    f.view().semantic_layers->rows.clear();
    f.view().semantic_layers->total_count = 0;
    f.view().semantic_layers->catalog_count = 3;
    std::snprintf(f.state().layer_editor->layers_filter_text.data(), 256, "zzz");
    (void)f.harness.frame();
    const auto& text = f.harness.drawn_text();
    check_layers(text.find("No layers match the filter") != std::string::npos);
    check_layers(text.find("No layer") != std::string::npos);
    check_layers(text.find("Layers  0 of 3") != std::string::npos);
}

TEST_CASE("Unlink small layers previews the effect and confirms the threshold",
          "[frontend-state][event-harness][layers-panel]") {
    layers_fixture_t f;
    (void)f.click("Unlink…");
    check_layers(f.state().layer_editor->unlink_dialog_open);
    const auto requested = f.harness.frame();
    check_layers(requested.get().compose.kind == WORM_UI_COMPOSE_ACTION_SET_SEMANTIC_LAYER_UNLINK_THRESHOLD);
    check_layers(requested.get().compose.layer.minimum_elements == 2);
    f.view().semantic_layers->unlink.threshold = 2;
    f.view().semantic_layers->unlink.layer_count = 2;
    f.view().semantic_layers->unlink.element_count = 3;
    f.view().semantic_layers->unlink.locked_skipped = 1;
    (void)f.harness.frame();
    check_layers(f.harness.drawn_text().find("2 layer(s), 3 element(s) will be unlinked.") != std::string::npos);
    check_layers(f.harness.drawn_text().find("1 locked layer(s) skipped.") != std::string::npos);
    const auto confirmed = f.click("Unlink");
    const auto& action = find_action(confirmed, WORM_UI_COMPOSE_ACTION_UNLINK_SMALL_SEMANTIC_LAYERS).get();
    check_layers(action.compose.kind == WORM_UI_COMPOSE_ACTION_UNLINK_SMALL_SEMANTIC_LAYERS);
    check_layers(action.compose.layer.minimum_elements == 2);
    check_layers(!f.state().layer_editor->unlink_dialog_open);
}

TEST_CASE("Cancelling Unlink small layers closes the preview threshold",
          "[frontend-state][event-harness][layers-panel]") {
    layers_fixture_t f;
    (void)f.click("Unlink…");
    (void)f.harness.frame();
    f.view().semantic_layers->unlink.threshold = 2;
    (void)f.harness.frame();
    for (const auto& frame : f.click("Cancel")) check_layers(frame.get().compose.kind != WORM_UI_COMPOSE_ACTION_UNLINK_SMALL_SEMANTIC_LAYERS);
    check_layers(!f.state().layer_editor->unlink_dialog_open);
    const auto reset = f.harness.frame();
    check_layers(reset.get().compose.kind == WORM_UI_COMPOSE_ACTION_SET_SEMANTIC_LAYER_UNLINK_THRESHOLD);
    check_layers(reset.get().compose.layer.minimum_elements == 0);
}

TEST_CASE("The dock rail has a standalone Layers button that mirrors the panel",
          "[frontend-state][event-harness][layers-panel]") {
    nuklear_event_harness_t harness{1280, 900};
    REQUIRE(harness.ready());
    auto& layout = worm_ui_nuklear_compose_state().dock_layout.layout;
    layout.show(dock_panel_t::layers, false);
    (void)harness.frame();
    constexpr auto tip = "Layers panel (Ctrl/Cmd+L; Shift-click to add)";
    const auto revision = harness.view().compose.document_revision;
    (void)harness.click_widget(tip);
    check_layers(layout.is_visible(dock_panel_t::layers));
    (void)harness.frame();
    (void)harness.click_widget(tip);
    check_layers(!layout.is_visible(dock_panel_t::layers));
    check_layers(harness.view().compose.document_revision == revision);
}

TEST_CASE("Typing in the layer filter field keeps Compose shortcuts out",
          "[frontend-state][event-harness][layers-panel]") {
    layers_fixture_t f;
    const auto [unlink_x, unlink_y] = f.center("Unlink…");
    (void)click_at(f.harness, unlink_x - 160.0f, unlink_y);
    std::array<SDL_Event, 2> typed{};
    typed[0].type = typed[0].key.type = SDL_EVENT_KEY_DOWN;
    typed[0].key.key = SDLK_K;
    typed[0].key.scancode = SDL_SCANCODE_K;
    typed[0].key.down = true;
    typed[1].type = typed[1].text.type = SDL_EVENT_TEXT_INPUT;
    typed[1].text.text = "k";
    const auto frame = f.harness.frame(typed);
    // The key still reaches the shortcut list, flagged so the dispatcher ignores it.
    check_layers(frame.get().input.shortcuts.text_entry_active);
    check_layers(std::string_view{f.state().layer_editor->layers_filter_text.data()} == "k");
}

TEST_CASE("Shift-click resolves a range whose anchor has scrolled out of the loaded rows",
          "[frontend-state][event-harness][layers-panel]") {
    layers_fixture_t f;
    // Layer 4 was picked earlier and is no longer among the loaded rows.
    f.state().layer_editor->multi_selected_layers = {4};
    f.state().layer_editor->multi_selection_anchor = 4;
    (void)f.click("Beta", SDL_KMOD_SHIFT);
    const auto requested = f.harness.frame();
    check_layers(requested.get().compose.kind == WORM_UI_COMPOSE_ACTION_SELECT_SEMANTIC_LAYER_RANGE);
    check_layers(requested.get().compose.layer.range_anchor == layer_id_t{4});
    check_layers(requested.get().compose.layer.range_target == layer_id_t{9});
    // The old pick stays until the answer arrives.
    check_layers(f.state().layer_editor->multi_selected_layers == std::vector<std::uint64_t>{4});
    f.view().semantic_layers->range.anchor = layer_id_t{4};
    f.view().semantic_layers->range.target = layer_id_t{9};
    f.view().semantic_layers->range.revision = f.view().document_revision;
    f.view().semantic_layers->range.ids = {layer_id_t{4}, layer_id_t{5}, layer_id_t{7}, layer_id_t{9}};
    (void)f.harness.frame();
    check_layers(f.state().layer_editor->multi_selected_layers == std::vector<std::uint64_t>{4, 5, 7, 9});
    check_layers(f.state().layer_editor->pending_range_anchor == 0);
}

TEST_CASE("Unlink small layers refuses a threshold above the object cap in preview and commit",
          "[frontend-state][event-harness][layers-panel]") {
    layers_fixture_t f;
    (void)f.click("Unlink…");
    auto& text = f.state().layer_editor->unlink_threshold_text;
    text.fill('\0');
    std::string_view{"1000001"}.copy(text.data(), 7);
    // Even a stale preview for that value must not enable the button.
    f.view().semantic_layers->unlink.threshold = 1'000'001;
    f.view().semantic_layers->unlink.layer_count = 1;
    for (const auto& frame : f.harness.run_script(std::array<event_step_t, 2>{}))
        check_layers(frame.get().compose.kind != WORM_UI_COMPOSE_ACTION_SET_SEMANTIC_LAYER_UNLINK_THRESHOLD ||
                     frame.get().compose.layer.minimum_elements != 1'000'001);
    check_layers(f.harness.drawn_text().find("at most 1000000") != std::string::npos);
    for (const auto& frame : f.click("Unlink"))
        check_layers(frame.get().compose.kind != WORM_UI_COMPOSE_ACTION_UNLINK_SMALL_SEMANTIC_LAYERS);
    check_layers(f.state().layer_editor->unlink_dialog_open);
}

TEST_CASE("A Shift-click range answered before an edit is not reused after a layer reorder",
          "[frontend-state][event-harness][layers-panel]") {
    layers_fixture_t f;
    f.view().document_revision = 5;
    f.state().layer_editor->multi_selected_layers = {4};
    f.state().layer_editor->multi_selection_anchor = 4;
    (void)f.click("Beta", SDL_KMOD_SHIFT);
    (void)f.harness.frame();
    f.view().semantic_layers->range.anchor = layer_id_t{4};
    f.view().semantic_layers->range.target = layer_id_t{9};
    f.view().semantic_layers->range.revision = 5;
    f.view().semantic_layers->range.ids = {layer_id_t{4}, layer_id_t{5}, layer_id_t{7}, layer_id_t{9}};
    (void)f.harness.frame();
    check_layers(f.state().layer_editor->multi_selected_layers == std::vector<std::uint64_t>{4, 5, 7, 9});
    // Layer 5 moves out of the range; the answer still names both endpoints but is now stale.
    f.view().document_revision = 6;
    f.state().layer_editor->multi_selection_anchor = 4;
    (void)f.click("Beta", SDL_KMOD_SHIFT);
    const auto requested = f.harness.frame();
    check_layers(requested.get().compose.kind == WORM_UI_COMPOSE_ACTION_SELECT_SEMANTIC_LAYER_RANGE);
    check_layers(f.state().layer_editor->pending_range_anchor == 4);
    check_layers(f.state().layer_editor->multi_selected_layers == std::vector<std::uint64_t>{4, 5, 7, 9});
    f.view().semantic_layers->range.revision = 6;
    f.view().semantic_layers->range.ids = {layer_id_t{4}, layer_id_t{7}, layer_id_t{9}};
    (void)f.harness.frame();
    check_layers(f.state().layer_editor->multi_selected_layers == std::vector<std::uint64_t>{4, 7, 9});
}
