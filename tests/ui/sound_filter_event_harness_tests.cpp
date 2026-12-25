#include "nuklear_event_harness.h"
#include "ui/nuklear/compose/compose_sounds_state.h"
#include "ui/frontend/compose_sounds_view.h"
#include "sys/app/frame_timing.h"
#include "ui/nuklear/compose/compose_state.h"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <source_location>

namespace {
void check_filter(bool condition, const std::source_location location =
    std::source_location::current()) {
    INFO("assertion caller line " << location.line());
    CHECK(condition);
}
void require_filter(bool condition, const std::source_location location =
    std::source_location::current()) {
    INFO("assertion caller line " << location.line());
    REQUIRE(condition);
}

void seed_sound_filter_view(wormedit::ui::compose_view_t& view) {
    static const std::array groups{
        wormedit::ui::compose_sound_group_view_t{.group_id = wormedit::sound_group_id_t{80}, .name = "Percussion"},
        wormedit::ui::compose_sound_group_view_t{.group_id = wormedit::sound_group_id_t{81}, .name = "Piano"}};
    static const std::array rows{
        wormedit::ui::compose_keysound_row_view_t{.resource_id = wormedit::resource_id_t{5}, .slot = "01", .name = "Kick",
                                     .sound_group_id = wormedit::sound_group_id_t{80}},
        wormedit::ui::compose_keysound_row_view_t{.resource_id = wormedit::resource_id_t{9}, .slot = "02", .name = "Snare",
                                     .sound_group_id = wormedit::sound_group_id_t{80}}};
    static const std::array display{
        wormedit::ui::compose_keysound_display_row_view_t{.kind = WORM_UI_COMPOSE_KEYSOUND_GROUP_HEADER,
            .group_id = wormedit::sound_group_id_t{80}, .group_name = "Percussion", .group_sound_count = 2, .expanded = true},
        wormedit::ui::compose_keysound_display_row_view_t{.kind = WORM_UI_COMPOSE_KEYSOUND_SOUND_ROW,
            .group_id = wormedit::sound_group_id_t{80}, .resource_id = wormedit::resource_id_t{5}},
        wormedit::ui::compose_keysound_display_row_view_t{.kind = WORM_UI_COMPOSE_KEYSOUND_SOUND_ROW,
            .group_id = wormedit::sound_group_id_t{80}, .resource_id = wormedit::resource_id_t{9}}};
    static const std::array<std::uint64_t, 2> ids{5, 9};
    static const std::array layers{
        wormedit::ui::compose_keysound_layer_view_t{.layer_id = wormedit::layer_id_t{501}, .name = "Blue"}};
    view.sounds->keysounds_available = true;
    view.project_id.value = 31;
    view.chart_id.value = 7;
    view.sounds->keysounds.assign(std::begin(rows), std::end(rows));
    view.sounds->keysounds.resize(rows.size());
    view.sounds->keysound_total_count = rows.size();
    view.sounds->keysound_display_rows.assign(std::begin(display), std::end(display));
    view.sounds->keysound_display_rows.resize(display.size());
    view.sounds->keysound_display_total_count = display.size();
    view.sounds->keysound_section_projection_available = true;
    view.sounds->keysound_listed_resource_ids.assign(std::begin(ids), std::end(ids));
    view.sounds->keysound_listed_resource_ids.resize(ids.size());
    view.sounds->keysound_all_resource_ids.assign(std::begin(ids), std::end(ids));
    view.sounds->keysound_all_resource_ids.resize(ids.size());
    view.sounds->compose_sound_groups.assign(std::begin(groups), std::end(groups));
    view.sounds->compose_sound_groups.resize(groups.size());
    view.sounds->keysound_layers.assign(std::begin(layers), std::end(layers));
    view.sounds->keysound_layers.resize(layers.size());
    view.sounds->keysound_filter_layers.assign(std::begin(layers), std::end(layers));
    view.sounds->keysound_filter_layers.resize(layers.size());
    view.sounds->keysound_filter_layer_total = layers.size();
    view.sounds->keysound_filter_selected_layer_valid = true;
    view.sounds->keysound_filter_selected_layer_name = "Blue";
}

auto click_filter(nuklear_event_harness_t& harness, float x, float y)
    -> std::array<workspace_action_snapshot_t, 2> {
    SDL_Event down{};
    down.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    down.button.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    down.button.button = SDL_BUTTON_LEFT;
    down.button.down = true;
    down.button.clicks = 1;
    down.button.x = x;
    down.button.y = y;
    SDL_Event up = down;
    up.type = SDL_EVENT_MOUSE_BUTTON_UP;
    up.button.type = SDL_EVENT_MOUSE_BUTTON_UP;
    up.button.down = false;
    SDL_Event motion{};
    motion.type = SDL_EVENT_MOUSE_MOTION;
    motion.motion.type = SDL_EVENT_MOUSE_MOTION;
    motion.motion.x = x;
    motion.motion.y = y;
    const std::array down_events{motion, down};
    const std::array up_events{motion, up};
    return {harness.frame(down_events), harness.frame(up_events)};
}
} // namespace

TEST_CASE("Sounds group filter updates request before paging without editing the chart",
          "[frontend-state][event-harness][sound-groups]") {
    nuklear_event_harness_t harness{1280, 900};
    auto& view = harness.view().compose;
    seed_sound_filter_view(view);
    require_filter(harness.ready());
    (void)harness.frame();
    wormedit::ui::keysound_dock_request_t request{};
    worm_ui_frontend_keysound_dock_request(&request);
    check_filter(!request.group_filter_active);
    check_filter(request.include_ungrouped);

    const auto group_filter = harness.drawn_text_center("Groups: all");
    require_filter(group_filter.has_value());
    (void)click_filter(harness, group_filter->first, group_filter->second);
    const auto choice = harness.drawn_text_center("Piano");
    require_filter(choice.has_value());
    auto actions = click_filter(harness, choice->first, choice->second);
    auto ungrouped = harness.drawn_text_center("Ungrouped");
    require_filter(ungrouped.has_value());
    const auto ungrouped_actions = click_filter(harness, ungrouped->first, ungrouped->second);
    INFO("Ungrouped action codes down/up: " << ungrouped_actions[0].get().compose.kind << "/"
         << ungrouped_actions[1].get().compose.kind);
    check_filter(actions[0].get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    check_filter(actions[1].get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    check_filter(ungrouped_actions[0].get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    check_filter(ungrouped_actions[1].get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    worm_ui_frontend_keysound_dock_request(&request);
    check_filter(request.group_filter_active);
    require_filter(request.group_filter_ids.size() == 1);
    check_filter(request.group_filter_ids[0].value == 80);
    check_filter(!request.include_ungrouped);
    check_filter(request.automatic_first_row == 0);
    view.project_id.value = 32;
    (void)harness.frame();
    worm_ui_frontend_keysound_dock_request(&request);
    check_filter(!request.group_filter_active);
    view.project_id.value = 31;
    (void)harness.frame();
    worm_ui_frontend_keysound_dock_request(&request);
    check_filter(request.group_filter_active);
    // The open Groups popup is wider than its button and covers Clear filters; its header closes it.
    if (worm_ui_nuklear_compose_state().sounds->filters.is_popup_open()) {
        const auto header = harness.drawn_text_center("Groups: custom");
        require_filter(header.has_value());
        (void)click_filter(harness, header->first, header->second);
    }
    (void)harness.frame();
    check_filter(!worm_ui_nuklear_compose_state().sounds->filters.is_popup_open());
    auto clear = harness.drawn_text_center("Clear filters");
    require_filter(clear.has_value());
    (void)click_filter(harness, clear->first, clear->second);
    worm_ui_frontend_keysound_dock_request(&request);
    check_filter(!request.group_filter_active);
    check_filter(request.include_ungrouped);
}

TEST_CASE("Sounds filter popup closes on Escape without a compose action",
          "[frontend-state][event-harness][sound-groups]") {
    nuklear_event_harness_t harness{1280, 900};
    seed_sound_filter_view(harness.view().compose);
    REQUIRE(harness.ready());
    (void)harness.frame();
    const auto group_filter = harness.drawn_text_center("Groups: all");
    REQUIRE(group_filter.has_value());
    (void)click_filter(harness, group_filter->first, group_filter->second);
    REQUIRE(worm_ui_nuklear_compose_state().sounds->filters.is_popup_open());

    SDL_Event escape_down{};
    escape_down.type = SDL_EVENT_KEY_DOWN;
    escape_down.key.type = SDL_EVENT_KEY_DOWN;
    escape_down.key.key = SDLK_ESCAPE;
    escape_down.key.scancode = SDL_SCANCODE_ESCAPE;
    escape_down.key.down = true;
    const auto down_action = harness.frame(std::span{&escape_down, 1});
    SDL_Event escape_up = escape_down;
    escape_up.type = SDL_EVENT_KEY_UP;
    escape_up.key.type = SDL_EVENT_KEY_UP;
    escape_up.key.down = false;
    const auto up_action = harness.frame(std::span{&escape_up, 1});
    CHECK_FALSE(worm_ui_nuklear_compose_state().sounds->filters.is_popup_open());
    CHECK(down_action.get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    CHECK(up_action.get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
}

TEST_CASE("Sounds layer filter offers no layer and Clear filters resets it",
          "[frontend-state][event-harness][sound-groups]") {
    nuklear_event_harness_t harness{1280, 900};
    seed_sound_filter_view(harness.view().compose);
    require_filter(harness.ready());
    (void)harness.frame();
    auto layer = harness.drawn_text_center("Layer: any");
    require_filter(layer.has_value());
    (void)click_filter(harness, layer->first, layer->second);
    auto blue = harness.drawn_text_center("Blue");
    require_filter(blue.has_value());
    const auto blue_actions = click_filter(harness, blue->first, blue->second);
    INFO("Blue action codes down/up: " << blue_actions[0].get().compose.kind << "/"
         << blue_actions[1].get().compose.kind << "; layer kind/id: "
         << static_cast<int>(worm_ui_nuklear_compose_state().sounds->filters.keysound_filters.layer_filter_kind) << "/"
         << worm_ui_nuklear_compose_state().sounds->filters.keysound_filters.layer_filter_id);
    wormedit::ui::keysound_dock_request_t request{};
    worm_ui_frontend_keysound_dock_request(&request);
    check_filter(request.layer_filter_kind == wormedit::keysound_layer_filter_kind_t::specific);
    check_filter(request.layer_filter_id.value == 501);
    (void)harness.frame();
    layer = harness.drawn_text_center("Blue");
    require_filter(layer.has_value());
    (void)click_filter(harness, layer->first, layer->second);
    auto no_layer = harness.drawn_text_center("No layer");
    require_filter(no_layer.has_value());
    (void)click_filter(harness, no_layer->first, no_layer->second);
    worm_ui_frontend_keysound_dock_request(&request);
    check_filter(request.layer_filter_kind == wormedit::keysound_layer_filter_kind_t::no_layer);
    auto clear = harness.drawn_text_center("Clear filters");
    require_filter(clear.has_value());
    (void)click_filter(harness, clear->first, clear->second);
    (void)harness.frame();
    // The button takes a row only while there is a filter to clear.
    check_filter(!harness.drawn_text_center("Clear filters"));
    worm_ui_frontend_keysound_dock_request(&request);
    check_filter(request.layer_filter_kind == wormedit::keysound_layer_filter_kind_t::any);
    auto& filters = worm_ui_nuklear_compose_state().sounds->filters.keysound_filters;
    filters.layer_filter_kind = wormedit::keysound_layer_filter_kind_t::specific;
    filters.layer_filter_id = 999;
    filters.layer_chart_id = harness.view().compose.chart_id.value;
    harness.view().compose.sounds->keysound_filter_selected_layer_valid = false;
    harness.view().compose.sounds->keysound_filter_selected_layer_name.clear();
    (void)harness.frame();
    worm_ui_frontend_keysound_dock_request(&request);
    check_filter(request.layer_filter_kind == wormedit::keysound_layer_filter_kind_t::any);
}

TEST_CASE("Sounds filter layer paging keeps its release off the sound rows",
          "[frontend-state][event-harness][sound-groups]") {
    static const std::array choices{
        wormedit::ui::compose_keysound_layer_view_t{.layer_id = wormedit::layer_id_t{601}, .name = "Layer 1"},
        wormedit::ui::compose_keysound_layer_view_t{.layer_id = wormedit::layer_id_t{602}, .name = "Layer 2"},
        wormedit::ui::compose_keysound_layer_view_t{.layer_id = wormedit::layer_id_t{603}, .name = "Layer 3"},
        wormedit::ui::compose_keysound_layer_view_t{.layer_id = wormedit::layer_id_t{604}, .name = "Layer 4"},
        wormedit::ui::compose_keysound_layer_view_t{.layer_id = wormedit::layer_id_t{605}, .name = "Layer 5"}};
    nuklear_event_harness_t harness{1280, 900};
    seed_sound_filter_view(harness.view().compose);
    auto& view = harness.view().compose;
    view.sounds->keysound_filter_layers.assign(std::begin(choices), std::end(choices));
    view.sounds->keysound_filter_layers.resize(choices.size());
    view.sounds->keysound_filter_layer_total = choices.size() + 1;
    require_filter(harness.ready());
    (void)harness.frame();
    const auto layer = harness.drawn_text_center("Layer: any");
    require_filter(layer.has_value());
    (void)click_filter(harness, layer->first, layer->second);
    const auto more = harness.drawn_text_center("More layers...");
    require_filter(more.has_value());
    const auto actions = click_filter(harness, more->first, more->second);
    (void)harness.frame();
    check_filter(actions[0].get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    check_filter(actions[1].get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    check_filter(worm_ui_nuklear_compose_state().sounds->filters.keysound_filter_layer_first == choices.size());
    check_filter(worm_ui_nuklear_compose_state().sounds->catalog.keysound_selection.selected.empty());
}

TEST_CASE("Sounds group headers collapse by stable group ID",
          "[frontend-state][event-harness][sound-groups]") {
    nuklear_event_harness_t harness{1280, 900};
    seed_sound_filter_view(harness.view().compose);
    REQUIRE(harness.ready());
    (void)harness.frame();
    const auto header = harness.drawn_text_center("Percussion (2)");
    REQUIRE(header.has_value());
    (void)click_filter(harness, header->first, header->second);
    wormedit::ui::keysound_dock_request_t request{};
    worm_ui_frontend_keysound_dock_request(&request);
    REQUIRE(request.collapsed_group_ids.size() == 1);
    CHECK(request.collapsed_group_ids[0].value == 80);
}

TEST_CASE("Dock requests retain typed selection and group buffers on warmed reads",
          "[frontend-state][event-harness][sound-filter][allocation]") {
    nuklear_event_harness_t harness{1280, 900};
    REQUIRE(harness.ready());
    auto& state = worm_ui_nuklear_compose_state();
    state.sounds->catalog.keysound_selection.selected = {7, 9};
    state.sounds->catalog.keysound_selection.primary = 9;
    state.sounds->filters.keysound_filters.group_ids = {80, 81};
    state.sounds->filters.keysound_filters.collapsed_group_ids = {81};
    wormedit::ui::keysound_dock_request_t request;
    worm_ui_frontend_keysound_dock_request(&request);
    const auto before = wormedit::sys::frame_heap_allocation_snapshot();
    worm_ui_frontend_keysound_dock_request(&request);
    const auto after = wormedit::sys::frame_heap_allocation_snapshot();
    check_filter(after.count == before.count);
    check_filter(after.bytes == before.bytes);
    check_filter(request.selected_resource_ids == std::vector{wormedit::resource_id_t{7}, wormedit::resource_id_t{9}});
    check_filter(request.primary_resource_id == wormedit::resource_id_t{9});
    check_filter(request.group_filter_ids == std::vector{wormedit::sound_group_id_t{80}, wormedit::sound_group_id_t{81}});
    check_filter(request.collapsed_group_ids == std::vector{wormedit::sound_group_id_t{81}});
}

namespace {
// Centre of the "Only" button on the same filter row as label.
auto only_button_beside(const nuklear_event_harness_t& harness, std::string_view label)
    -> std::optional<std::pair<float, float>> {
    const auto row = harness.drawn_text_center(label);
    if (!row) return std::nullopt;
    for (const auto& text : harness.drawn_text_bounds()) {
        const auto y = text.y + text.height * 0.5f;
        if (text.text == "Only" && y > row->second - 4.0f && y < row->second + 4.0f)
            return std::pair{text.x + text.width * 0.5f, y};
    }
    return std::nullopt;
}
} // namespace

TEST_CASE("Sounds group filter Only narrows the search to one group or to the ungrouped sounds",
          "[frontend-state][event-harness][sound-groups]") {
    nuklear_event_harness_t harness{1280, 900};
    seed_sound_filter_view(harness.view().compose);
    require_filter(harness.ready());
    (void)harness.frame();
    const auto group_filter = harness.drawn_text_center("Groups: all");
    require_filter(group_filter.has_value());
    (void)click_filter(harness, group_filter->first, group_filter->second);
    auto only = only_button_beside(harness, "Piano");
    require_filter(only.has_value());
    const auto actions = click_filter(harness, only->first, only->second);
    check_filter(actions[1].get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    wormedit::ui::keysound_dock_request_t request{};
    worm_ui_frontend_keysound_dock_request(&request);
    check_filter(request.group_filter_active && !request.include_ungrouped);
    require_filter(request.group_filter_ids.size() == 1);
    check_filter(request.group_filter_ids[0].value == 81);
    (void)harness.frame();
    only = only_button_beside(harness, "Ungrouped");
    require_filter(only.has_value());
    (void)click_filter(harness, only->first, only->second);
    worm_ui_frontend_keysound_dock_request(&request);
    check_filter(request.group_filter_active && request.include_ungrouped);
    check_filter(request.group_filter_ids.size() == 0);
}

namespace {
void seed_group_members(wormedit::ui::compose_view_t& view) {
    static const std::array advance{
        wormedit::ui::compose_keysound_advance_row_view_t{.resource_id = wormedit::resource_id_t{5},
                                                          .group_id = wormedit::sound_group_id_t{80}},
        wormedit::ui::compose_keysound_advance_row_view_t{.resource_id = wormedit::resource_id_t{9},
                                                          .group_id = wormedit::sound_group_id_t{80}},
        wormedit::ui::compose_keysound_advance_row_view_t{.resource_id = wormedit::resource_id_t{12}}};
    view.sounds->keysound_advance_rows.assign(std::begin(advance), std::end(advance));
    view.sounds->keysound_advance_rows.resize(advance.size());
}
} // namespace

TEST_CASE("Sounds group header selects every sound in its group and opens their layers",
          "[frontend-state][event-harness][sound-groups]") {
    nuklear_event_harness_t harness{1280, 900};
    auto& view = harness.view().compose;
    seed_sound_filter_view(view);
    seed_group_members(view);
    require_filter(harness.ready());
    auto& state = worm_ui_nuklear_compose_state();
    state.sounds->catalog.keysound_selection.selected = {12};
    state.sounds->catalog.keysound_selection.primary = 12;
    state.sounds->dock.sounds_layers_open = false;
    (void)harness.frame();
    const auto clicked = harness.click_widget("Select every sound in this group");
    check_filter(clicked.back().get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    check_filter(state.sounds->catalog.keysound_selection.selected == std::vector<std::uint64_t>{5, 9});
    check_filter(state.sounds->catalog.keysound_selection.primary == 5);
    check_filter(!state.sounds->dock.sounds_layers_open);
    worm_ui_keysound_clear(state.sounds->catalog.keysound_selection);
    (void)harness.frame();
    (void)harness.click_widget(
        "Select this group's sounds and set their layers, so notes painted from them join the layers");
    check_filter(state.sounds->catalog.keysound_selection.selected == std::vector<std::uint64_t>{5, 9});
    check_filter(state.sounds->dock.sounds_layers_open);
    (void)harness.frame();
    check_filter(harness.drawn_text_center("Blue").has_value());
}

TEST_CASE("Sounds group header stays pinned above its scrolled sounds",
          "[frontend-state][event-harness][sound-groups]") {
    nuklear_event_harness_t harness{1280, 900};
    auto& view = harness.view().compose;
    seed_sound_filter_view(view);
    constexpr std::size_t sounds = 60;
    view.sounds->keysounds.clear();
    view.sounds->keysound_display_rows.clear();
    view.sounds->keysound_listed_resource_ids.clear();
    view.sounds->keysound_display_rows.push_back({.kind = WORM_UI_COMPOSE_KEYSOUND_GROUP_HEADER,
        .group_id = wormedit::sound_group_id_t{80}, .group_name = "Percussion", .group_sound_count = sounds,
        .expanded = true});
    for (std::size_t index = 0; index < sounds; ++index) {
        const std::uint64_t id = 100 + index;
        view.sounds->keysounds.push_back({.resource_id = wormedit::resource_id_t{id}, .slot = "01",
            .name = "Hit " + std::to_string(index), .sound_group_id = wormedit::sound_group_id_t{80}});
        view.sounds->keysound_display_rows.push_back({.kind = WORM_UI_COMPOSE_KEYSOUND_SOUND_ROW,
            .group_id = wormedit::sound_group_id_t{80}, .group_name = "Percussion", .group_sound_count = sounds,
            .expanded = true, .resource_id = wormedit::resource_id_t{id}});
        view.sounds->keysound_listed_resource_ids.push_back(id);
    }
    view.sounds->keysound_total_count = sounds;
    view.sounds->keysound_display_total_count = sounds + 1;
    require_filter(harness.ready());
    (void)harness.frame();
    const auto header = harness.drawn_text_center("Percussion (60)");
    const auto first = harness.drawn_text_center("Hit 0");
    require_filter(header.has_value() && first.has_value());
    SDL_Event wheel{};
    wheel.type = SDL_EVENT_MOUSE_WHEEL;
    wheel.wheel.type = SDL_EVENT_MOUSE_WHEEL;
    wheel.wheel.y = -3.0F;
    wheel.wheel.mouse_x = first->first;
    wheel.wheel.mouse_y = first->second;
    SDL_Event motion{};
    motion.type = SDL_EVENT_MOUSE_MOTION;
    motion.motion.type = SDL_EVENT_MOUSE_MOTION;
    motion.motion.x = first->first;
    motion.motion.y = first->second;
    const std::array events{motion, wheel};
    (void)harness.frame(events);
    (void)harness.frame();
    (void)harness.frame();
    check_filter(!harness.drawn_text_center("Hit 0").has_value());
    const auto pinned = harness.drawn_text_center("Percussion (60)");
    require_filter(pinned.has_value());
    check_filter(pinned->second == header->second);
}

TEST_CASE("Sounds layer strip keeps to a share of the dock so the list stays usable",
          "[frontend-state][event-harness][sound-groups]") {
    nuklear_event_harness_t harness{1280, 600};
    auto& view = harness.view().compose;
    seed_sound_filter_view(view);
    worm_ui_nuklear_compose_state().dock_layout.layout.show(wormedit::dock_panel_t::inspector, false);
    std::vector<wormedit::ui::compose_keysound_layer_view_t> layers;
    for (std::uint64_t index = 0; index < 12; ++index)
        layers.push_back({.layer_id = wormedit::layer_id_t{600 + index}, .name = "Strip " + std::to_string(index)});
    view.sounds->keysound_layers.assign(layers.begin(), layers.end());
    view.sounds->keysound_layers.resize(layers.size());
    require_filter(harness.ready());
    worm_ui_nuklear_compose_state().sounds->dock.sounds_layers_open = true;
    (void)harness.frame();
    (void)harness.frame();
    check_filter(harness.drawn_text_center("Strip 0").has_value());
    check_filter(!harness.drawn_text_center("Strip 4").has_value());
    check_filter(harness.drawn_text_center("Kick").has_value());
}

TEST_CASE("Opening the layer strip from a group header ignores the release over a layer row",
          "[frontend-state][event-harness][sound-groups]") {
    nuklear_event_harness_t harness{1280, 900};
    auto& view = harness.view().compose;
    seed_sound_filter_view(view);
    seed_group_members(view);
    require_filter(harness.ready());
    auto& state = worm_ui_nuklear_compose_state();
    state.sounds->dock.sounds_layers_open = false;
    (void)harness.frame();
    const auto [x, y] = harness.widget_center(
        "Select this group's sounds and set their layers, so notes painted from them join the layers");
    const auto pointer = [](SDL_EventType type, float px, float py) {
        SDL_Event event{};
        event.type = type;
        if (type == SDL_EVENT_MOUSE_MOTION) {
            event.motion.type = type;
            event.motion.x = px;
            event.motion.y = py;
        } else {
            event.button.type = type;
            event.button.button = SDL_BUTTON_LEFT;
            event.button.down = type == SDL_EVENT_MOUSE_BUTTON_DOWN;
            event.button.clicks = 1;
            event.button.x = px;
            event.button.y = py;
        }
        return event;
    };
    const std::array press{pointer(SDL_EVENT_MOUSE_MOTION, x, y), pointer(SDL_EVENT_MOUSE_BUTTON_DOWN, x, y)};
    const auto pressed = harness.frame(press);
    const auto settled = harness.frame();
    require_filter(state.sounds->dock.sounds_layers_open);
    const auto blue = harness.drawn_text_center("Blue");
    require_filter(blue.has_value());
    // The strip pushed the list down, so the held pointer now drags onto a layer row and lets go.
    const std::array drag{pointer(SDL_EVENT_MOUSE_MOTION, blue->first, blue->second)};
    const auto dragged = harness.frame(drag);
    const std::array release{pointer(SDL_EVENT_MOUSE_MOTION, blue->first, blue->second),
                             pointer(SDL_EVENT_MOUSE_BUTTON_UP, blue->first, blue->second)};
    const auto released = harness.frame(release);
    const auto after = harness.frame();
    for (const auto* frame : {&pressed, &settled, &dragged, &released, &after})
        check_filter(frame->get().compose.kind != WORM_UI_COMPOSE_ACTION_ADD_SOUND_LAYER);
    check_filter(state.sounds->catalog.keysound_selection.selected == std::vector<std::uint64_t>{5, 9});
    // A fresh click on the row still assigns the layer.
    const auto clicked = click_filter(harness, blue->first, blue->second);
    check_filter(clicked[0].get().compose.kind == WORM_UI_COMPOSE_ACTION_ADD_SOUND_LAYER ||
                 clicked[1].get().compose.kind == WORM_UI_COMPOSE_ACTION_ADD_SOUND_LAYER);
}

namespace {
auto raises_sound_layer_action(std::span<const workspace_action_snapshot_t> frames) -> bool {
    return std::ranges::any_of(frames, [](const auto& frame) {
        const auto kind = frame.get().compose.kind;
        return kind == WORM_UI_COMPOSE_ACTION_ADD_SOUND_LAYER || kind == WORM_UI_COMPOSE_ACTION_REMOVE_SOUND_LAYER ||
               kind == WORM_UI_COMPOSE_ACTION_CLEAR_SOUND_LAYERS;
    });
}

auto strip_row_at(const nuklear_event_harness_t& harness, float y) -> bool {
    return std::ranges::any_of(harness.drawn_text_bounds(), [y](const auto& text) {
        return text.text.starts_with("Strip ") && y > text.y - 4.0f && y < text.y + text.height + 4.0f;
    });
}
} // namespace

TEST_CASE("A still click on a group's layers button ignores the layer row that opens under it",
          "[frontend-state][event-harness][sound-groups]") {
    // Tall enough that the strip shows several rows and one of them opens under the pointer.
    nuklear_event_harness_t harness{1280, 1500};
    auto& view = harness.view().compose;
    seed_sound_filter_view(view);
    seed_group_members(view);
    std::vector<wormedit::ui::compose_keysound_layer_view_t> layers;
    for (std::uint64_t index = 0; index < 5; ++index)
        layers.push_back({.layer_id = wormedit::layer_id_t{700 + index}, .name = "Strip " + std::to_string(index)});
    view.sounds->keysound_layers.assign(layers.begin(), layers.end());
    view.sounds->keysound_layers.resize(layers.size());
    require_filter(harness.ready());
    auto& state = worm_ui_nuklear_compose_state();
    state.sounds->dock.sounds_layers_open = false;
    (void)harness.frame();
    const auto [x, y] = harness.widget_center(
        "Select this group's sounds and set their layers, so notes painted from them join the layers");
    SDL_Event motion{};
    motion.type = SDL_EVENT_MOUSE_MOTION;
    motion.motion.type = SDL_EVENT_MOUSE_MOTION;
    motion.motion.x = x;
    motion.motion.y = y;
    SDL_Event down{};
    down.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    down.button.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    down.button.button = SDL_BUTTON_LEFT;
    down.button.down = true;
    down.button.clicks = 1;
    down.button.x = x;
    down.button.y = y;
    SDL_Event up = down;
    up.type = SDL_EVENT_MOUSE_BUTTON_UP;
    up.button.type = SDL_EVENT_MOUSE_BUTTON_UP;
    up.button.down = false;
    const std::array press{motion, down};
    const std::array release{motion, up};
    std::vector<workspace_action_snapshot_t> frames;
    frames.push_back(harness.frame(press));
    frames.push_back(harness.frame());
    require_filter(state.sounds->dock.sounds_layers_open);
    // The strip opened where the header was, so the unmoved pointer now rests on it.
    require_filter(strip_row_at(harness, y));
    frames.push_back(harness.frame(release));
    frames.push_back(harness.frame());
    check_filter(!raises_sound_layer_action(frames));
    check_filter(state.sounds->catalog.keysound_selection.selected == std::vector<std::uint64_t>{5, 9});
}
