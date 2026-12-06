#include "nuklear_event_harness.h"
#include "ui/nuklear/compose/compose_sounds_state.h"
#include "ui/frontend/compose_sounds_view.h"
#include "ui/nuklear/compose/compose_state.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <array>
#include <source_location>
#include "ui/frontend/compose_bga_catalog_view.h"
#include "ui/nuklear/compose/compose_bga_catalog_state.h"
#include "ui/frontend/compose_semantic_layers_view.h"
#include "ui/nuklear/compose/compose_layers_state.h"
#include "ui/frontend/compose_semantic_layer_view.h"

namespace {

auto button_event(bool down, float x, float y) -> SDL_Event {
    SDL_Event event{};
    event.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
    event.button.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
    event.button.button = SDL_BUTTON_LEFT;
    event.button.down = down;
    event.button.clicks = 1;
    event.button.x = x;
    event.button.y = y;
    return event;
}

auto motion_event(float x, float y) -> SDL_Event {
    SDL_Event event{};
    event.type = SDL_EVENT_MOUSE_MOTION;
    event.motion.type = SDL_EVENT_MOUSE_MOTION;
    event.motion.x = x;
    event.motion.y = y;
    return event;
}

auto click_at(nuklear_event_harness_t& harness, float x, float y,
              SDL_Keymod modifiers = SDL_KMOD_NONE)
    -> std::vector<workspace_action_snapshot_t> {
    const std::array<event_step_t, 2> script{{
        {.events = {motion_event(x, y), button_event(true, x, y)}, .modifiers = modifiers},
        {.events = {motion_event(x, y), button_event(false, x, y)}, .modifiers = modifiers}}};
    return harness.run_script(script);
}

} // namespace

TEST_CASE("Layers dock assigns a mixed note and BGM selection with a combined object count",
          "[unit][frontend-state][event-harness][semantic-layer][bgm]") {
    nuklear_event_harness_t harness{1280, 900};
    REQUIRE(harness.ready());
    auto& state = worm_ui_nuklear_compose_state();
    state.dock_layout.layout.show(wormedit::dock_panel_t::inspector, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::sounds, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::layers, true);
    wormedit::ui::compose_semantic_layer_view_t layer{
        .layer_id = {7}, .name = "Verse", .red = 80,
        .assigned_note_count = 3, .visible = true,
        .assigned_bgm_count = 2};
    auto& view = harness.view().compose;
    view.semantic_layers->rows = {layer};
    view.semantic_layers->rows.resize(1);
    view.semantic_layers->total_count = 1;
    view.selected_note_count = 3;
    view.selected_bgm_event_count = 2;
    (void)harness.frame();
    REQUIRE(harness.drawn_text_center("Verse").has_value());
    const auto row = harness.drawn_text_center("5 objects");
    REQUIRE(row.has_value());
    const auto clicked = click_at(harness, row->first, row->second);
    REQUIRE_FALSE(clicked.empty());
    CHECK(clicked.back().get().compose.kind == WORM_UI_COMPOSE_ACTION_APPLY_SEMANTIC_LAYER);
    CHECK(clicked.back().get().compose.layer.id.value == 7);
}

TEST_CASE("Layer painting can begin over a BGM event in its pane",
          "[unit][frontend-state][event-harness][semantic-layer][bgm][paint]") {
    nuklear_event_harness_t harness{1280, 900};
    REQUIRE(harness.ready());
    auto& state = worm_ui_nuklear_compose_state();
    state.dock_layout.layout.show(wormedit::dock_panel_t::inspector, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::layers, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::sounds, false);
    auto& view = harness.view().compose;
    view.semantic_layers->paint_mode_active = true;
    view.semantic_layers->target = {.layer_id = {7}, .name = "Verse", .visible = true};
    const std::array hover{motion_event(300, 400)};
    const auto pointer = harness.frame(hover);
    REQUIRE(pointer.get().input.compose_has_pointer_hover);
    const auto x = pointer.get().input.compose_pointer_hover_x_pixels;
    const auto y = pointer.get().input.compose_pointer_hover_y_pixels;
    wormedit::ui::compose_bgm_event_view_t event{};
    event.bounds = {x - 48, y - 24, x + 48, y + 24};
    event.event_id = wormedit::object_id_t{42};
    event.source_lane_id = wormedit::object_id_t{1};
    view.bgm_events = {event};

    const auto frames = click_at(harness, 300, 400);
    bool began{};
    for (const auto& frame : frames) {
        for (std::size_t index = 0; index < frame.get().input.compose_inputs.size(); ++index) {
            began = began || frame.get().input.compose_inputs[index].kind ==
                                 WORM_UI_COMPOSE_INPUT_SEMANTIC_LAYER_PAINT_BEGIN;
        }
    }
    CHECK(began);
}

namespace {
// Keep Catch assertion macro control flow out of the gesture scenario itself.
template <typename T> void require_layer_brush(const T& value) { REQUIRE(static_cast<bool>(value)); }
template <typename T> void check_layer_brush(const T& value,
    std::source_location where = std::source_location::current()) {
    INFO("gesture assertion at " << where.line());
    CHECK(static_cast<bool>(value));
}
template <typename T> void check_no_layer_brush(const T& value) { CHECK_FALSE(static_cast<bool>(value)); }
} // namespace

TEST_CASE("Alt Layer stroke emits remove intent and releases over BGM",
          "[unit][frontend-state][event-harness][semantic-layer][bgm][paint]") {
    nuklear_event_harness_t harness{1280, 900};
    require_layer_brush(harness.ready());
    auto& state = worm_ui_nuklear_compose_state();
    state.dock_layout.layout.show(wormedit::dock_panel_t::inspector, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::layers, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::sounds, false);
    auto& view = harness.view().compose;
    view.semantic_layers->paint_mode_active = true;
    view.semantic_layers->target = {.layer_id = {7}, .name = "Verse", .visible = true};
    const std::array hover{motion_event(300, 400)};
    const auto pointer = harness.frame(hover);
    wormedit::ui::compose_bgm_event_view_t bgm{};
    bgm.bounds = {pointer.get().input.compose_pointer_hover_x_pixels - 48,
                  pointer.get().input.compose_pointer_hover_y_pixels - 24,
                  pointer.get().input.compose_pointer_hover_x_pixels + 48,
                  pointer.get().input.compose_pointer_hover_y_pixels + 24};
    bgm.event_id = wormedit::object_id_t{42};
    bgm.source_lane_id = wormedit::object_id_t{1};
    view.bgm_events = {bgm};

    SDL_Event alt{};
    alt.type = SDL_EVENT_KEY_DOWN;
    alt.key.type = SDL_EVENT_KEY_DOWN;
    alt.key.key = SDLK_LALT;
    alt.key.scancode = SDL_SCANCODE_LALT;
    alt.key.mod = SDL_KMOD_ALT;
    alt.key.down = true;
    (void)harness.frame(std::array{alt}, SDL_KMOD_ALT);
    const auto frames = click_at(harness, 300, 400, SDL_KMOD_ALT);
    bool began{}, released{};
    for (const auto& frame : frames) {
        for (std::size_t index = 0; index < frame.get().input.compose_inputs.size(); ++index) {
            const auto& input = frame.get().input.compose_inputs[index];
            if (input.kind == WORM_UI_COMPOSE_INPUT_SEMANTIC_LAYER_PAINT_BEGIN) {
                began = true;
                check_layer_brush(input.paint_intent == 2);
            }
            released = released || input.kind == WORM_UI_COMPOSE_INPUT_SEMANTIC_LAYER_PAINT_RELEASE;
        }
    }
    check_layer_brush(began);
    check_layer_brush(released);
}

TEST_CASE("Layers row selects the brush target without assigning the selected objects",
          "[unit][frontend-state][event-harness][semantic-layer][paint]") {
    nuklear_event_harness_t harness{1280, 900};
    require_layer_brush(harness.ready());
    auto& state = worm_ui_nuklear_compose_state();
    state.dock_layout.layout.show(wormedit::dock_panel_t::inspector, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::sounds, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::layers, true);
    wormedit::ui::compose_semantic_layer_view_t layer{.layer_id = {7}, .name = "Verse", .visible = true};
    auto& view = harness.view().compose;
    view.semantic_layers->rows = {layer};
    view.semantic_layers->rows.resize(view.semantic_layers->total_count = 1);
    view.selected_note_count = 1;
    view.semantic_layers->paint_mode_active = true;
    (void)harness.frame();
    const auto row = harness.drawn_text_center("Verse");
    require_layer_brush(row.has_value());
    const auto frames = click_at(harness, row->first, row->second);
    REQUIRE_FALSE(frames.empty());
    check_layer_brush(frames.back().get().compose.kind == WORM_UI_COMPOSE_ACTION_SELECT_SEMANTIC_LAYER);
    check_layer_brush(frames.back().get().compose.layer.id.value == 7);
}

namespace {
void initialize_chip(nuklear_event_harness_t& harness, wormedit::ui::draw_source_t source,
                     const char* label) {
    auto& state = worm_ui_nuklear_compose_state();
    state.dock_layout.layout.show(wormedit::dock_panel_t::inspector, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::layers, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::sounds, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::images, false);
    auto& view = harness.view().compose;
    view.note_paint_mode_active = true;
    view.sounds->keysounds_available = true;
    view.draw_source = source;
    view.sounds->draw_sound_resource = source.is_sound() ? std::optional{source.id} : std::nullopt;
    view.bga_catalog->draw_bga_resource = source.is_bga() ? std::optional{source.id} : std::nullopt;
    view.draw_source_label = label;
}

auto click_chip(nuklear_event_harness_t& harness, const char* label)
    -> std::vector<workspace_action_snapshot_t> {
    (void)harness.frame();
    const auto source = harness.drawn_text_center(label);
    require_layer_brush(source.has_value());
    return click_at(harness, source->first, source->second);
}

void check_chip_inputs_empty(const std::vector<workspace_action_snapshot_t>& frames) {
    for (const auto& frame : frames) check_layer_brush(frame.get().input.compose_inputs.size() == 0);
}
}

TEST_CASE("Draw chip opens a hidden Sounds dock and waits for the exact unrestricted projection",
          "[unit][event-harness][tool-chip]") {
    nuklear_event_harness_t harness{1280, 900};
    require_layer_brush(harness.ready());
    initialize_chip(harness, {wormedit::ui::draw_source_kind_t::sound, {179}}, "0A 音楽.wav");
    auto& state = worm_ui_nuklear_compose_state();
    auto& view = harness.view().compose;
    state.sounds->catalog.keysound_search[0] = 'z';
    state.sounds->filters.keysound_slots_mode = true;
    view.sounds->keysound_section_projection_available = true;
    view.sounds->keysound_projected_primary_resource_id.value = 100;
    view.sounds->keysound_primary_display_index_valid = true;
    view.sounds->keysound_primary_display_index = 2;
    check_chip_inputs_empty(click_chip(harness, "0A 音楽.wav"));
    (void)harness.frame();
    wormedit::ui::keysound_dock_request_t request{};
    worm_ui_frontend_keysound_dock_request(&request);
    check_layer_brush(state.dock_layout.layout.is_visible(wormedit::dock_panel_t::sounds) && state.sounds->catalog.keysound_selection.primary == 179);
    check_layer_brush(request.primary_resource_id == wormedit::resource_id_t{179} && !request.slots_mode);
    check_layer_brush(request.automatic_search.empty() && !request.group_filter_active);
    check_layer_brush(request.include_ungrouped && request.layer_filter_kind == wormedit::keysound_layer_filter_kind_t::any);
    check_layer_brush(state.sounds->catalog.chip_reveal && state.sounds->catalog.chip_reveal->resource.value == 179 && state.sounds->catalog.keysound_reveal_primary);
    view.sounds->keysound_projected_primary_resource_id.value = request.primary_resource_id.value;
    view.sounds->keysound_projected_filters_unrestricted = true;
    view.sounds->keysound_primary_display_index = 80;
    view.sounds->keysound_display_total_count = 81;
    (void)harness.frame();
    worm_ui_frontend_keysound_dock_request(&request);
    check_layer_brush(request.automatic_first_row > 8);
    check_layer_brush(state.sounds->catalog.chip_reveal && state.sounds->catalog.chip_reveal->resource.value == 179 && state.sounds->catalog.keysound_reveal_primary);
    const uint64_t id{179};
    wormedit::ui::compose_keysound_row_view_t row{.resource_id = wormedit::resource_id_t{id}, .slot = "0A", .name = "音楽.wav"};
    wormedit::ui::compose_keysound_display_row_view_t display{.kind = WORM_UI_COMPOSE_KEYSOUND_SOUND_ROW,
                                               .resource_id = wormedit::resource_id_t{id}};
    view.sounds->keysounds = {row};
    view.sounds->keysounds.resize(1);
    view.sounds->keysound_listed_resource_ids = {id};
    view.sounds->keysound_listed_resource_ids.resize(1);
    view.sounds->keysound_display_rows = {display};
    view.sounds->keysound_display_rows.resize(1);
    view.sounds->keysound_display_first_row = 80;
    (void)harness.frame();
    check_layer_brush(harness.drawn_text_center("音楽.wav").has_value());
    check_layer_brush(!state.sounds->catalog.chip_reveal && !state.sounds->catalog.keysound_reveal_primary);
}

TEST_CASE("Draw chip opens hidden BGA and retains reveal until its exact off-page resource arrives",
          "[unit][event-harness][tool-chip][bga]") {
    nuklear_event_harness_t harness{1280, 900};
    require_layer_brush(harness.ready());
    initialize_chip(harness, {wormedit::ui::draw_source_kind_t::bga, {501}}, "501 preview image");
    auto& state = worm_ui_nuklear_compose_state();
    auto& view = harness.view().compose;
    state.bga_catalog->bga_search[0] = 'z';
    view.bga_catalog->search = "z";
    check_chip_inputs_empty(click_chip(harness, "501 preview image"));
    (void)harness.frame();
    wormedit::ui::bga_dock_request_t request{};
    worm_ui_frontend_bga_dock_request(&request);
    check_layer_brush(state.dock_layout.layout.is_visible(wormedit::dock_panel_t::images) && state.bga_catalog->bga_selection.primary == 501);
    check_layer_brush(request.search.empty() && state.bga_catalog->chip_reveal && state.bga_catalog->chip_reveal->resource.value == 501);
    std::array<uint64_t, 80> ids{};
    for (std::size_t index = 0; index < ids.size(); ++index) ids[index] = index + 100;
    ids.back() = 501;
    view.bga_catalog->search = request.search;
    view.bga_catalog->matching_ids.assign(std::begin(ids), std::end(ids));
    view.bga_catalog->total_matching = ids.size();
    (void)harness.frame();
    check_layer_brush(state.bga_catalog->chip_reveal && state.bga_catalog->chip_reveal->resource.value == 501);
    wormedit::ui::compose_bga_row_view_t row{.resource_id = wormedit::resource_id_t{501}, .slot = "0A", .name = "preview image"};
    view.bga_catalog->rows = {row};
    view.bga_catalog->rows.resize(1);
    view.bga_catalog->first_row = 79;
    (void)harness.frame();
    check_layer_brush(!state.bga_catalog->chip_reveal && !state.bga_catalog->bga_reveal_primary);
    check_layer_brush(harness.drawn_text().find("preview") != std::string::npos);
}

TEST_CASE("Tool chip owns a held click across source change without painting on release",
          "[unit][event-harness][tool-chip]") {
    nuklear_event_harness_t harness{1280, 900};
    require_layer_brush(harness.ready());
    initialize_chip(harness, {wormedit::ui::draw_source_kind_t::sound, {179}}, "0A sample");
    (void)harness.frame();
    const auto source = harness.drawn_text_center("0A sample");
    require_layer_brush(source.has_value());
    const auto pressed = harness.frame(std::array{motion_event(source->first, source->second),
        button_event(true, source->first, source->second)});
    check_chip_inputs_empty({pressed});
    harness.view().compose.draw_source.id.value = 180;
    harness.view().compose.document_revision = 2;
    const auto held = harness.frame(std::array{motion_event(300, 400)});
    check_layer_brush(held.get().input.compose_inputs.size() == 0);
    check_layer_brush(worm_ui_nuklear_compose_state().pointer_capture.tool_chip_pointer_canceled);
    const auto released = harness.frame(std::array{button_event(false, 300, 400)});
    check_layer_brush(released.get().input.compose_inputs.size() == 0);
    check_no_layer_brush(worm_ui_nuklear_compose_state().pointer_capture.tool_chip_pointer_active);
}

TEST_CASE("Layer chip opens hidden Layers for its off-page target and ignores an absent target",
          "[unit][event-harness][tool-chip][semantic-layer]") {
    nuklear_event_harness_t harness{1280, 900};
    require_layer_brush(harness.ready());
    initialize_chip(harness, {}, "no sound resource");
    auto& view = harness.view().compose;
    view.note_paint_mode_active = false;
    view.semantic_layers->paint_mode_active = true;
    view.semantic_layers->target = {.layer_id = {100}, .name = "Drums 99", .visible = true};
    view.semantic_layers->target_row = 99;
    view.semantic_layers->total_count = 100;
    check_chip_inputs_empty(click_chip(harness, "Drums 99"));
    const auto revealed = harness.frame();
    auto& state = worm_ui_nuklear_compose_state();
    check_layer_brush(state.dock_layout.layout.is_visible(wormedit::dock_panel_t::layers) && !state.layer_editor->chip_reveal);
    check_layer_brush(revealed.get().compose.layer.first_row > 8);
    state.dock_layout.layout.show(wormedit::dock_panel_t::layers, false);
    view.semantic_layers->target = {.name = "Pick a layer"};
    check_chip_inputs_empty(click_chip(harness, "Pick a layer"));
    check_no_layer_brush(state.dock_layout.layout.is_visible(wormedit::dock_panel_t::layers));
}

TEST_CASE("Tool chip leaves outside canvas presses available and missing source does not paint",
          "[unit][event-harness][tool-chip]") {
    nuklear_event_harness_t harness{1280, 900};
    require_layer_brush(harness.ready());
    initialize_chip(harness, {}, "no sound resource");
    const auto outside = click_at(harness, 300, 400);
    bool began{};
    for (const auto& frame : outside) {
        for (std::size_t index = 0; index < frame.get().input.compose_inputs.size(); ++index)
            began |= frame.get().input.compose_inputs[index].kind == WORM_UI_COMPOSE_INPUT_NOTE_PAINT_BEGIN;
    }
    check_layer_brush(began);
    harness.view().compose.draw_source = {wormedit::ui::draw_source_kind_t::sound, {179}};
    harness.view().compose.draw_source_label = "missing source";
    harness.view().compose.draw_source_missing = true;
    check_chip_inputs_empty(click_chip(harness, "missing source"));
    check_no_layer_brush(worm_ui_nuklear_compose_state().dock_layout.layout.is_visible(wormedit::dock_panel_t::sounds));
    check_chip_inputs_empty(click_at(harness, 300, 400));
}

TEST_CASE("A short Compose viewport never exposes an invisible tool-chip hit target",
          "[unit][event-harness][tool-chip]") {
    nuklear_event_harness_t harness{1280, 180};
    require_layer_brush(harness.ready());
    initialize_chip(harness, {wormedit::ui::draw_source_kind_t::sound, {179}}, "0A sample");
    (void)harness.frame();
    check_no_layer_brush(harness.drawn_text_center("0A sample").has_value());
    (void)click_at(harness, 250, 170);
    check_no_layer_brush(worm_ui_nuklear_compose_state().pointer_capture.tool_chip_pointer_active);
    check_no_layer_brush(worm_ui_nuklear_compose_state().dock_layout.layout.is_visible(wormedit::dock_panel_t::sounds));
}

TEST_CASE("BMSON armed source chip distinguishes stems and packed keysounds",
          "[unit][event-harness][tool-chip][stem-reassign]") {
    const auto stem = GENERATE(false, true);
    nuklear_event_harness_t harness{1280, 900};
    require_layer_brush(harness.ready());
    initialize_chip(harness, {wormedit::ui::draw_source_kind_t::sound, {179}}, "voice.wav");
    auto& view = harness.view().compose;
    view.bmson_tools_available = true;
    view.draw_source_is_stem = stem;
    (void)harness.frame();
    check_layer_brush(harness.drawn_text().find(stem ? "Draw stem" : "Draw packed keysound") != std::string::npos);
    check_chip_inputs_empty(click_chip(harness, "voice.wav"));
    check_layer_brush(worm_ui_nuklear_compose_state().dock_layout.layout.is_visible(wormedit::dock_panel_t::sounds));
}

TEST_CASE("Adding a layer to a short Layers list keeps every row visible",
          "[unit][frontend-state][event-harness][semantic-layer]") {
    nuklear_event_harness_t harness{1280, 900};
    REQUIRE(harness.ready());
    auto& state = worm_ui_nuklear_compose_state();
    state.dock_layout.layout.show(wormedit::dock_panel_t::inspector, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::sounds, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::layers, true);
    auto& view = harness.view().compose;
    const std::array<const char*, 4> names{"Verse", "Chorus", "Bridge", "Added"};
    for (std::size_t index = 0; index < 3; ++index)
        view.semantic_layers->rows.push_back({.layer_id = {index + 1}, .name = names[index], .visible = true});
    view.semantic_layers->total_count = 3;
    (void)harness.frame();
    (void)harness.frame();
    REQUIRE(harness.drawn_text_center("Verse").has_value());
    // The new layer becomes the target; the panel reveals its row, which must not scroll the rest away.
    view.semantic_layers->rows.push_back({.layer_id = {4}, .name = names[3], .visible = true, .selected = true});
    view.semantic_layers->total_count = 4;
    view.semantic_layers->target = view.semantic_layers->rows.back();
    view.semantic_layers->target_row = 3;
    (void)harness.frame();
    (void)harness.frame();
    CHECK(harness.drawn_text_center("No layer").has_value());
    for (const auto* name : names) CHECK(harness.drawn_text_center(name).has_value());
}

namespace {
auto raises_layer_row_action(const std::vector<workspace_action_snapshot_t>& frames) -> bool {
    return std::ranges::any_of(frames, [](const auto& frame) {
        const auto kind = frame.get().compose.kind;
        return kind == WORM_UI_COMPOSE_ACTION_APPLY_SEMANTIC_LAYER || kind == WORM_UI_COMPOSE_ACTION_SELECT_SEMANTIC_LAYER ||
               kind == WORM_UI_COMPOSE_ACTION_SELECT_NO_SEMANTIC_LAYER;
    });
}
} // namespace

TEST_CASE("A Layers row ignores a release whose press began elsewhere as in a color-picker drag",
          "[unit][frontend-state][event-harness][semantic-layer]") {
    nuklear_event_harness_t harness{1280, 900};
    REQUIRE(harness.ready());
    auto& state = worm_ui_nuklear_compose_state();
    state.dock_layout.layout.show(wormedit::dock_panel_t::inspector, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::sounds, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::layers, true);
    auto& view = harness.view().compose;
    view.semantic_layers->rows.push_back({.layer_id = {7}, .name = "Verse", .visible = true});
    view.semantic_layers->total_count = 1;
    view.selected_note_count = 3;
    (void)harness.frame();
    const auto row = harness.drawn_text_center("Verse");
    REQUIRE(row.has_value());
    // Pressed well below the rows (the picker in the bug), dragged up and let go over the row.
    const float start_y = row->second + 200.0f;
    const std::array<event_step_t, 3> drag{{
        {.events = {motion_event(row->first, start_y), button_event(true, row->first, start_y)}},
        {.events = {motion_event(row->first, row->second)}},
        {.events = {motion_event(row->first, row->second), button_event(false, row->first, row->second)}}}};
    CHECK_FALSE(raises_layer_row_action(harness.run_script(drag)));
    const auto clicked = click_at(harness, row->first, row->second);
    REQUIRE_FALSE(clicked.empty());
    CHECK(clicked.back().get().compose.kind == WORM_UI_COMPOSE_ACTION_APPLY_SEMANTIC_LAYER);
}

namespace {
// Opens the layer color editor for layer the way its row menu does.
void open_layer_color_editor(const wormedit::ui::compose_view_t& view,
                             const wormedit::ui::compose_semantic_layer_view_t& layer) {
    auto& editor = *worm_ui_nuklear_compose_state().layer_editor;
    editor.layers_menu.stamp = wormedit::ui::chrome::PopupContextStamp::from(view, layer.layer_id.value);
    editor.layers_menu_layer = layer;
    editor.layers_menu_layer_name = layer.name.data();
    editor.semantic_layer_color_editor_visible = true;
}

auto layer_row_at(const nuklear_event_harness_t& harness, float y) -> bool {
    return std::ranges::any_of(harness.drawn_text_bounds(), [y](const auto& text) {
        return text.text.ends_with(" objects") && y > text.y - 22.0f && y < text.y + 18.0f;
    });
}
} // namespace

TEST_CASE("Applying a layer color does not click the row that slides under the held pointer",
          "[unit][frontend-state][event-harness][semantic-layer]") {
    nuklear_event_harness_t harness{1280, 900};
    REQUIRE(harness.ready());
    auto& state = worm_ui_nuklear_compose_state();
    state.dock_layout.layout.show(wormedit::dock_panel_t::inspector, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::sounds, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::layers, true);
    auto& view = harness.view().compose;
    view.scene_available = true;
    for (std::uint64_t index = 1; index <= 8; ++index)
        view.semantic_layers->rows.push_back({.layer_id = {index}, .name = "Part " + std::to_string(index), .visible = true});
    view.semantic_layers->total_count = view.semantic_layers->rows.size();
    view.selected_note_count = 2;
    (void)harness.frame();
    open_layer_color_editor(view, view.semantic_layers->rows[0]);
    (void)harness.frame();
    const auto apply = harness.drawn_text_center("Apply");
    REQUIRE(apply.has_value());
    const auto [x, y] = *apply;
    const std::array<event_step_t, 2> press{{
        {.events = {motion_event(x, y), button_event(true, x, y)}},
        {.events = {motion_event(x, y)}}}};
    const auto pressed = harness.run_script(press);
    CHECK(pressed.front().get().compose.kind == WORM_UI_COMPOSE_ACTION_SET_SEMANTIC_LAYER_COLOR);
    // The editor closed on the press, so a layer row now sits under the pointer.
    REQUIRE(layer_row_at(harness, y));
    const std::array<event_step_t, 2> release{{
        {.events = {motion_event(x, y), button_event(false, x, y)}},
        {.events = {motion_event(x, y)}}}};
    const auto released = harness.run_script(release);
    CHECK_FALSE(raises_layer_row_action(released));
}
