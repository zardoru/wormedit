#include "nuklear_event_harness.h"
#include "nuklear_event_steps.h"
#include "ui/nuklear/app/frontend_compose_input.h"
#include "ui/nuklear/compose/compose_canvas.h"
#include "ui/nuklear/compose/compose_inspector.h"
#include "ui/nuklear/compose/compose_state.h"
#include "ui/nuklear/render/theme.h"
#include <catch2/catch_test_macros.hpp>
#include <array>
#include <cmath>
#include <string>
#include <string_view>
#include <utility>

using namespace wormedit::test;
using namespace wormedit;
using namespace wormedit::sys;

namespace {
auto click_quantize_label(nuklear_event_harness_t& harness, std::string_view label)
    -> workspace_action_snapshot_t {
    (void)harness.frame();
    const auto center = harness.drawn_text_center(label);
    REQUIRE(center.has_value());
    const auto frames = click_at(harness, center->first, center->second);
    for (const auto& frame : frames)
        if (frame.get().compose.kind != WORM_UI_COMPOSE_ACTION_NONE)
            return frame;
    return frames.back();
}

void seed_quantize_controls(nuklear_event_harness_t& harness) {
    auto& view = harness.view().compose;
    view.project_id.value = 419;
    view.chart_id.value = 419;
    view.document_revision = 7;
    view.selected_note_count = 3;
    view.quantize_divisions = 4;
    view.quantize_preview_moved = 2;
    view.quantize_preview_halfway_notes = 2;
    view.quantize_preview_holds = 1;
    auto& state = worm_ui_nuklear_compose_state();
    state.dock_layout.layout.show(wormedit::dock_panel_t::inspector, true);
    state.dock_layout.layout.show(wormedit::dock_panel_t::sounds, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::layers, false);
}

void check_quantize_settings(const workspace_action_snapshot_t& frame, std::uint64_t grid,
                             std::uint8_t space, std::uint8_t tie) {
    const auto& action = frame.get();
    CHECK(action.compose.kind == WORM_UI_COMPOSE_ACTION_SET_QUANTIZE_SETTINGS);
    CHECK(action.compose.quantize.divisions == grid);
    CHECK(action.compose.quantize.space == static_cast<wormedit::quantization_space_t>(space));
    CHECK(action.compose.quantize.tie == static_cast<wormedit::quantization_tie_t>(tie));
    CHECK(action.stamp.chart_id.value == 419);
    CHECK(action.stamp.document_revision == 7);
}

auto quantize_popup_field_has_text(const nuklear_event_harness_t& harness,
                                   std::pair<float, float> heading, std::string_view text) -> bool {
    for (const auto& item : harness.drawn_text_bounds()) {
        if (std::string_view(item.text) == text && item.y > heading.second + 12 &&
            item.y < heading.second + 40 && item.x > heading.first - 145 &&
            item.x < heading.first + 145)
            return true;
    }
    return false;
}

void replace_quantize_popup_field(nuklear_event_harness_t& harness, std::string_view heading,
                                  std::string_view text, std::string_view current = {}) {
    (void)harness.frame();
    const auto title = harness.drawn_text_center(heading);
    REQUIRE(title.has_value());
    if (!current.empty())
        REQUIRE(quantize_popup_field_has_text(harness, *title, current));
    (void)click_at(harness, title->first, title->second + 27);
    const auto press = key_event(SDL_EVENT_KEY_DOWN, SDLK_A, SDL_SCANCODE_A);
    (void)harness.frame(std::span{&press, 1}, SDL_KMOD_CTRL);
    const auto release = key_event(SDL_EVENT_KEY_UP, SDLK_A, SDL_SCANCODE_A);
    (void)harness.frame(std::span{&release, 1}, SDL_KMOD_CTRL);
    for (const char character : text) {
        const char value[]{character, '\0'};
        SDL_Event event{};
        event.type = event.text.type = SDL_EVENT_TEXT_INPUT;
        event.text.text = value;
        (void)harness.frame(std::span{&event, 1});
    }
    INFO(harness.drawn_text());
    REQUIRE(quantize_popup_field_has_text(harness, *title, text));
}

void check_quantize_input_blocked(const std::vector<workspace_action_snapshot_t>& frames) {
    for (const auto& frame : frames) {
        CHECK(frame.get().input.compose_inputs.size() == 0);
        CHECK(frame.get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    }
}

void open_quantize_preset_menu(nuklear_event_harness_t& harness) {
    (void)harness.frame();
    const auto chip = harness.drawn_text_center("Default");
    REQUIRE(chip.has_value());
    (void)right_click_at(harness, chip->first, chip->second);
    (void)harness.frame();
    REQUIRE(compose_quantize_owns_input());
    REQUIRE(harness.drawn_text_center("Rename").has_value());
}

void seed_quantize_presets(nuklear_event_harness_t& harness) {
    seed_quantize_controls(harness);
    static const std::array<wormedit::ui::compose_quantize_preset_view_t, 2> presets{
        {{.name = "Default", .divisions = 16}, {.name = "Trills", .divisions = 24}}};
    auto& view = harness.view().compose;
    view.quantize_presets.assign(presets.begin(), presets.end());
    view.quantize_presets.resize(presets.size());
}

void check_quantize_preset_action(const workspace_action_snapshot_t& frame, WormUiComposeActionKind kind,
                                  const char* name = nullptr) {
    const auto& action = frame.get();
    CHECK(action.compose.kind == kind);
    CHECK(action.compose.quantize.preset_index == 0);
    if (name)
        CHECK(std::string_view(action.compose.quantize.preset_name) == name);
}

void check_quantize_ghost_initial_state(nuklear_event_harness_t& harness) {
    const auto grid = click_quantize_label(harness, "1/16");
    expect_draw(compose_quantize_ghosts_drawn_for_testing());
    const auto amber_draw = compose_quantize_ghost_draw_state_for_testing();
    expect_draw(amber_draw.emitted_segments > 40 && amber_draw.red == 255 &&
                amber_draw.green == 190 && amber_draw.blue == 56 && amber_draw.alpha == 190);
    check_quantize_settings(grid, 16, 0, 0);
}

void check_quantize_ghost_visibility(nuklear_event_harness_t& harness,
                                    wormedit::ui::compose_view_t& view) {
    auto& inspector_state = worm_ui_nuklear_compose_state();
    inspector_state.dock_layout.layout.show(wormedit::dock_panel_t::inspector, false);
    (void)harness.frame();
    expect_draw(compose_quantize_ghosts_drawn_for_testing());
    inspector_state.dock_layout.layout.show(wormedit::dock_panel_t::inspector, true);
    (void)harness.frame();
    expect_draw(compose_quantize_ghosts_drawn_for_testing());
    harness.view().active_tab = wormedit::workspace_tab_t::metadata;
    view.visible = false;
    (void)harness.frame();
    expect_draw(!compose_quantize_ghosts_drawn_for_testing());
    harness.view().active_tab = wormedit::workspace_tab_t::compose;
    view.visible = true;
    (void)harness.frame();
    expect_draw(compose_quantize_ghosts_drawn_for_testing());
}

void check_quantize_ghost_scroll_clipping(nuklear_event_harness_t& harness) {
    const auto quantize_label = harness.drawn_text_center("1/16");
    expect_draw(quantize_label.has_value());
    REQUIRE(wormedit::test::scroll_to_text(harness, "Transform", quantize_label->first,
                                        quantize_label->second, -1.0f, 80));
    auto transform = harness.drawn_text_center("Transform");
    REQUIRE(transform.has_value());
    (void)click_at(harness, transform->first, transform->second);
    REQUIRE(wormedit::test::scroll_to_text(harness, "Measure at cursor", quantize_label->first,
                                        quantize_label->second, -1.0f, 80));
    const auto measure = harness.drawn_text_center("Measure at cursor");
    REQUIRE(measure.has_value());
    (void)click_at(harness, measure->first, measure->second);
    REQUIRE(wormedit::test::scroll_to_text(harness, "1/16", quantize_label->first,
                                        quantize_label->second, 1.0f, 120));
    for (int tick = 0; tick < 8; ++tick)
        wormedit::test::scroll_at(harness, quantize_label->first, quantize_label->second, -1.0f);
    expect_draw(compose_quantize_ghosts_drawn_for_testing());
    harness.view().compose.quantize_preview_enabled = false;
    (void)harness.frame();
    expect_draw(!compose_quantize_ghosts_drawn_for_testing());
    harness.view().compose.quantize_preview_enabled = true;
    (void)harness.frame();
    expect_draw(compose_quantize_ghosts_drawn_for_testing());
}

void check_quantize_ghost_bounds_and_collision(nuklear_event_harness_t& harness,
                                               wormedit::ui::compose_quantize_ghost_view_t& ghost) {
    const auto original_before_y = ghost.before_head_anchor_y;
    const auto original_after_y = ghost.after_head_anchor_y;
    ghost.before_head_anchor_y = -300.0;
    ghost.after_head_anchor_y = 1700.0;
    ghost.before_head.top = -310;
    ghost.before_head.bottom = -294;
    ghost.after_head.top = 1690;
    ghost.after_head.bottom = 1706;
    (void)harness.frame();
    expect_draw(compose_quantize_ghosts_drawn_for_testing());
    ghost.before_head_anchor_y = -3000.0;
    ghost.after_head_anchor_y = -2800.0;
    ghost.before_head.top = -3010;
    ghost.before_head.bottom = -2994;
    ghost.after_head.top = -2810;
    ghost.after_head.bottom = -2794;
    (void)harness.frame();
    expect_draw(!compose_quantize_ghosts_drawn_for_testing());
    ghost.before_head_anchor_y = original_before_y;
    ghost.after_head_anchor_y = original_after_y;
    ghost.before_head = {100, 100, 500, 116};
    ghost.after_head = {600, 130, 1000, 146};
    ghost.collision = true;
    (void)harness.frame();
    const auto red_draw = compose_quantize_ghost_draw_state_for_testing();
    const auto conflict = wormedit::ui::theme::ui(wormedit::ui::theme::UiColor::conflict);
    expect_draw(red_draw.emitted_segments > 0 && red_draw.red == conflict.r &&
                red_draw.green == conflict.g && red_draw.blue == conflict.b && red_draw.alpha == 153);
    ghost.collision = false;
}

void check_quantize_ghost_overlay(nuklear_event_harness_t& harness,
                                  wormedit::ui::compose_view_t& view,
                                  wormedit::ui::compose_quantize_ghost_view_t& ghost) {
    check_quantize_ghost_initial_state(harness);
    check_quantize_ghost_visibility(harness, view);
    check_quantize_ghost_scroll_clipping(harness);
    check_quantize_ghost_bounds_and_collision(harness, ghost);
}
} // namespace

TEST_CASE("Quantize sets 1/16 Authored and Later in three clicks then applies",
          "[frontend-state][event-harness][quantize]") {
    nuklear_event_harness_t harness{1800, 1400};
    REQUIRE(harness.ready());
    seed_quantize_controls(harness);
    auto& view = harness.view().compose;
    static wormedit::ui::compose_quantize_ghost_view_t ghosts[]{{
        .object_id = {77}, .lane_id = {1},
        .before_head_glyph = wormedit::lane_glyph_t::arrow_up,
        .after_head_glyph = wormedit::lane_glyph_t::arrow_up,
        .before_head = {100, 100, 500, 116}, .after_head = {600, 130, 1000, 146},
        .before_head_anchor_x = 115, .before_head_anchor_y = 108,
        .after_head_anchor_x = 175, .after_head_anchor_y = 138,
        .moved_head = true, .head_halfway = true}};
    view.scene_available = true;
    view.viewport_width_pixels = 1800;
    view.viewport_height_pixels = 1400;
    view.quantize_ghosts.assign(ghosts, ghosts + 1);
    view.quantize_ghosts_drawable = true;
    view.quantize_preview_enabled = true;
    const auto grid = click_quantize_label(harness, "1/16");
    expect_draw(compose_quantize_ghosts_drawn_for_testing());
    check_quantize_settings(grid, 16, 0, 0);
    view.quantize_divisions = 16;
    const auto space = click_quantize_label(harness, "Authored");
    expect_draw(compose_quantize_ghosts_drawn_for_testing());
    check_quantize_settings(space, 16, 1, 0);
    view.quantize_space = static_cast<wormedit::quantization_space_t>(1);
    const auto later = click_quantize_label(harness, "Later");
    expect_draw(compose_quantize_ghosts_drawn_for_testing());
    check_quantize_settings(later, 16, 1, 1);
    view.quantize_tie = static_cast<wormedit::quantization_tie_t>(1);
    const auto applied = click_quantize_label(harness, "Quantize");
    CHECK(applied.get().compose.kind == WORM_UI_COMPOSE_ACTION_AREA_QUANTIZE);
    CHECK(applied.get().compose.quantize.divisions == 16);
    CHECK(applied.get().compose.quantize.space == wormedit::quantization_space_t::authored_measure);
    CHECK(applied.get().compose.quantize.tie == wormedit::quantization_tie_t::later);
    CHECK(harness.drawn_text().find("Presets and settings") == std::string::npos);
}

TEST_CASE("Quantize ghost overlay follows visible section, scroll clipping and collision color",
          "[frontend-state][event-harness][quantize]") {
    nuklear_event_harness_t harness{1800, 500};
    REQUIRE(harness.ready());
    seed_quantize_controls(harness);
    auto& view = harness.view().compose;
    static wormedit::ui::compose_quantize_ghost_view_t ghost{
        .object_id = {77}, .lane_id = {1},
        .before_head_glyph = wormedit::lane_glyph_t::arrow_up,
        .after_head_glyph = wormedit::lane_glyph_t::arrow_up,
        .before_head = {100, 100, 500, 116}, .after_head = {600, 130, 1000, 146},
        .before_head_anchor_x = 300, .before_head_anchor_y = 108,
        .after_head_anchor_x = 800, .after_head_anchor_y = 138,
        .moved_head = true, .head_halfway = true};
    view.scene_available = true;
    view.viewport_width_pixels = 1800;
    view.viewport_height_pixels = 600;
    view.quantize_ghosts = {ghost};
    view.quantize_ghosts_drawable = true;
    view.quantize_preview_enabled = true;
    auto& timing = harness.view().timing;
    timing.stage_active = true;
    timing.stage_lane = wormedit::timing_lane_kind_t::bpm;
    timing.stage_marker_y_pixels = 1.0;
    timing.stage_value = 120.0;
    timing.stage_pause_unit = wormedit::pause_unit_t::seconds;
    (void)harness.frame();
    check_quantize_ghost_overlay(harness, view, view.quantize_ghosts.front());
}

TEST_CASE("Quantize headings retain counts and only advertise an actual Q binding",
          "[frontend-state][event-harness][quantize]") {
    nuklear_event_harness_t harness{1800, 1400};
    seed_quantize_controls(harness);
    (void)harness.frame();
    CHECK(harness.drawn_text().find("Halfway objects · 2 in selection") != std::string::npos);
    CHECK(harness.drawn_text().find("Hold tails · 1 hold in selection") != std::string::npos);
    CHECK(harness.drawn_text().find("Quantize (Q)") == std::string::npos);
    harness.view().compose.quantize_q_bound = true;
    (void)harness.frame();
    CHECK(harness.drawn_text().find("Quantize (Q)") != std::string::npos);
    harness.view().compose.quantize_preview_blocked = 1;
    const auto applied = click_quantize_label(harness, "Quantize (Q)");
    CHECK(applied.get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
}

TEST_CASE("Quantize custom grid rejects zero and overflow then applies corrected input",
          "[frontend-state][event-harness][quantize]") {
    nuklear_event_harness_t harness{1800, 1400};
    seed_quantize_controls(harness);
    (void)click_quantize_label(harness, "custom…");
    replace_quantize_popup_field(harness, "Grid divisions", "0", "4");
    const auto invalid = click_quantize_label(harness, "Apply custom grid");
    INFO(harness.drawn_text());
    CHECK(invalid.get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    CHECK(compose_quantize_owns_input());
    CHECK(harness.drawn_text().find("Grid must be a positive whole number") != std::string::npos);
    replace_quantize_popup_field(harness, "Grid divisions", "18446744073709551616", "0");
    CHECK(click_quantize_label(harness, "Apply custom grid").get().compose.kind ==
          WORM_UI_COMPOSE_ACTION_NONE);
    replace_quantize_popup_field(harness, "Grid divisions", "12", "18446744073709551616");
    const auto applied = click_quantize_label(harness, "Apply custom grid");
    check_quantize_settings(applied, 12, 0, 0);
}

TEST_CASE("Quantize preset chips select and expose Rename and Delete on right click",
          "[frontend-state][event-harness][quantize]") {
    nuklear_event_harness_t harness{1800, 1400};
    seed_quantize_presets(harness);
    const auto selected = click_quantize_label(harness, "Default");
    check_quantize_preset_action(selected, WORM_UI_COMPOSE_ACTION_SELECT_QUANTIZE_PRESET);
    open_quantize_preset_menu(harness);
    (void)click_quantize_label(harness, "Rename");
    replace_quantize_popup_field(harness, "Rename preset", "Renamed", "Default");
    const auto renamed = click_quantize_label(harness, "Rename");
    check_quantize_preset_action(renamed, WORM_UI_COMPOSE_ACTION_RENAME_QUANTIZE_PRESET,
                                 "Renamed");
    (void)harness.frame();
    open_quantize_preset_menu(harness);
    const auto deleted = click_quantize_label(harness, "Delete");
    check_quantize_preset_action(deleted, WORM_UI_COMPOSE_ACTION_DELETE_QUANTIZE_PRESET);
}

TEST_CASE("Quantize plus chip saves a unique named preset with unchanged settings payload",
          "[frontend-state][event-harness][quantize]") {
    nuklear_event_harness_t harness{1800, 1400};
    seed_quantize_presets(harness);
    (void)click_quantize_label(harness, "+");
    replace_quantize_popup_field(harness, "Preset name", "Default");
    CHECK(click_quantize_label(harness, "Save preset").get().compose.kind ==
          WORM_UI_COMPOSE_ACTION_NONE);
    replace_quantize_popup_field(harness, "Preset name", "New preset", "Default");
    const auto saved = click_quantize_label(harness, "Save preset");
    CHECK(saved.get().compose.kind == WORM_UI_COMPOSE_ACTION_SAVE_QUANTIZE_PRESET);
    CHECK(std::string_view(saved.get().compose.quantize.preset_name) == "New preset");
    CHECK(saved.get().compose.quantize.divisions == 4);
    CHECK(saved.get().compose.quantize.space == wormedit::quantization_space_t::standard_measure);
    CHECK(saved.get().compose.quantize.tie == wormedit::quantization_tie_t::earlier);
}

TEST_CASE("Quantize popups consume outside dismissal releases and global shortcuts",
          "[frontend-state][event-harness][quantize]") {
    nuklear_event_harness_t harness{1800, 1400};
    seed_quantize_presets(harness);
    open_quantize_preset_menu(harness);
    const auto key = key_event(SDL_EVENT_KEY_DOWN, SDLK_Z, SDL_SCANCODE_Z);
    const auto keyboard = harness.frame(std::span{&key, 1}, SDL_KMOD_CTRL);
    CHECK(keyboard.get().input.shortcuts.text_entry_active);
    CHECK(keyboard.get().input.compose_inputs.size() == 0);
    check_quantize_input_blocked(click_at(harness, 500, 500));
    (void)harness.frame();
    CHECK_FALSE(compose_quantize_owns_input());
    open_quantize_preset_menu(harness);
    const auto escape = key_event(SDL_EVENT_KEY_DOWN, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE);
    CHECK(harness.frame(std::span{&escape, 1}).get().input.compose_inputs.size() == 0);
    const auto release = key_event(SDL_EVENT_KEY_UP, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE);
    CHECK(harness.frame(std::span{&release, 1}).get().input.compose_inputs.size() == 0);
    (void)harness.frame();
    CHECK_FALSE(compose_quantize_owns_input());
}

TEST_CASE("Quantize popups reject stale revision chart and preset identity",
          "[frontend-state][event-harness][quantize]") {
    nuklear_event_harness_t harness{1800, 1400};
    seed_quantize_presets(harness);
    open_quantize_preset_menu(harness);
    auto& view = harness.view().compose;
    std::array<wormedit::ui::compose_quantize_preset_view_t, 2> changed{view.quantize_presets[0],
                                                           view.quantize_presets[1]};
    SECTION("revision") {
        ++view.document_revision;
    }
    SECTION("chart") {
        ++view.chart_id.value;
    }
    SECTION("preset identity without revision") {
        view.quantize_presets.resize(1);
    }
    SECTION("preset settings without revision") {
        ++changed[0].divisions;
        view.quantize_presets.assign(changed.begin(), changed.end());
    }
    CHECK(harness.frame().get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    CHECK(harness.drawn_text_center("Rename") == std::nullopt);
    (void)harness.frame();
    CHECK_FALSE(compose_quantize_owns_input());
}

TEST_CASE("Quantize popups close for a hidden inspector tab switch and lost focus",
          "[frontend-state][event-harness][quantize]") {
    nuklear_event_harness_t harness{1800, 1400};
    seed_quantize_presets(harness);
    open_quantize_preset_menu(harness);
    SECTION("hidden inspector") {
        worm_ui_nuklear_compose_state().dock_layout.layout.show(wormedit::dock_panel_t::inspector, false);
    }
    SECTION("tab switch") {
        harness.view().active_tab = wormedit::workspace_tab_t::metadata;
        harness.view().compose.visible = false;
    }
    SECTION("lost focus") {
        SDL_Event event{};
        event.type = SDL_EVENT_WINDOW_FOCUS_LOST;
        (void)harness.frame(std::span{&event, 1});
    }
    (void)harness.frame();
    CHECK_FALSE(compose_quantize_owns_input());
}

TEST_CASE("Frontend reset clears quantize popup state even when project IDs repeat",
          "[frontend-state][event-harness][quantize]") {
    {
        nuklear_event_harness_t harness{1800, 1400};
        seed_quantize_presets(harness);
        open_quantize_preset_menu(harness);
    }
    nuklear_event_harness_t harness{1800, 1400};
    seed_quantize_presets(harness);
    (void)harness.frame();
    CHECK_FALSE(compose_quantize_owns_input());
    CHECK(harness.drawn_text_center("Rename") == std::nullopt);
}

TEST_CASE("Cancelling an invalid custom quantize draft restores current settings Apply",
          "[frontend-state][event-harness][quantize]") {
    nuklear_event_harness_t harness{1800, 1400};
    seed_quantize_controls(harness);
    (void)click_quantize_label(harness, "custom…");
    replace_quantize_popup_field(harness, "Grid divisions", "0", "4");
    REQUIRE(click_quantize_label(harness, "Apply custom grid").get().compose.kind ==
            WORM_UI_COMPOSE_ACTION_NONE);
    REQUIRE(harness.drawn_text().find("Grid must be a positive whole number") != std::string::npos);
    SECTION("outside dismissal") {
        check_quantize_input_blocked(click_at(harness, 500, 500));
    }
    SECTION("Escape dismissal") {
        const auto press = key_event(SDL_EVENT_KEY_DOWN, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE);
        (void)harness.frame(std::span{&press, 1});
        const auto release = key_event(SDL_EVENT_KEY_UP, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE);
        (void)harness.frame(std::span{&release, 1});
    }
    (void)harness.frame();
    CHECK_FALSE(compose_quantize_owns_input());
    const auto applied = click_quantize_label(harness, "Quantize");
    CHECK(applied.get().compose.kind == WORM_UI_COMPOSE_ACTION_AREA_QUANTIZE);
    CHECK(applied.get().compose.quantize.divisions == 4);
}

TEST_CASE("Quantize popup owns right clicks over underlying preset chips through dismissal",
          "[frontend-state][event-harness][quantize]") {
    nuklear_event_harness_t harness{1800, 1400};
    seed_quantize_presets(harness);
    (void)harness.frame();
    const auto preset = harness.drawn_text_center("Default");
    REQUIRE(preset.has_value());
    (void)click_quantize_label(harness, "custom…");
    check_quantize_input_blocked(right_click_at(harness, preset->first, preset->second));
    CHECK(harness.drawn_text_center("Rename") == std::nullopt);
    (void)harness.frame();
    CHECK_FALSE(compose_quantize_owns_input());
    open_quantize_preset_menu(harness);
}

TEST_CASE("Quantize chips outside the chart's snap list explain they are quantize-only",
          "[ui][event-harness][quantize-snap]") {
    nuklear_event_harness_t harness;
    seed_quantize_controls(harness);
    auto& view = harness.view().compose;
    view.supported_snap_denominators = {4, 8};
    (void)harness.frame();
    const auto center = harness.drawn_text_center("1/16");
    REQUIRE(center.has_value());
    hover_at(harness, center->first, center->second);
    check_tooltip_text(harness, "Quantize only");
    const auto supported = harness.drawn_text_center("1/8");
    REQUIRE(supported.has_value());
    hover_at(harness, supported->first, supported->second);
    INFO(harness.drawn_text());
    check_no_tooltip_text(harness, "Quantize only");
}

TEST_CASE("Quantize preview control emits a revision checked toggle without Apply", "[frontend-state][event-harness][quantize-intent]") {
    nuklear_event_harness_t harness{1600, 900};
    seed_quantize_controls(harness);
    (void)harness.frame();
    expect_draw(!harness.view().compose.quantize_preview_enabled);
    const auto toggled = click_quantize_label(harness, "Preview");
    expect_draw(toggled.get().compose.kind == WORM_UI_COMPOSE_ACTION_TOGGLE_QUANTIZE_PREVIEW);
    expect_draw(toggled.get().stamp.chart_id.value == 419);
    expect_draw(toggled.get().stamp.document_revision == 7);
}

TEST_CASE("Quantize inspector groups settings and keeps Preview beside Apply",
          "[frontend-state][event-harness][quantize][T561]") {
    nuklear_event_harness_t harness{1600, 900};
    seed_quantize_controls(harness);
    (void)harness.frame();
    REQUIRE(harness.drawn_text_center("Quantize / Snap"));
    const auto preview = harness.drawn_text_center("Preview");
    const auto apply = harness.drawn_text_center("Quantize");
    REQUIRE(preview);
    REQUIRE(apply);
    CHECK(std::abs(preview->second - apply->second) < 2);
    CHECK(preview->first < apply->first);
    const auto space = harness.drawn_text_center("Space");
    const auto halfway = harness.drawn_text_center("Halfway objects · 2 in selection");
    const auto tails = harness.drawn_text_center("Hold tails · 1 hold in selection");
    const auto presets = harness.drawn_text_center("Presets");
    REQUIRE(space);
    REQUIRE(halfway);
    REQUIRE(tails);
    REQUIRE(presets);
    CHECK(halfway->second - space->second > 50);
    CHECK(tails->second - halfway->second > 50);
    CHECK(presets->second - tails->second > 50);
    (void)click_quantize_label(harness, "Quantize / Snap");
    CHECK_FALSE(harness.drawn_text_center("Preview"));
    CHECK_FALSE(compose_quantize_section_visible());
    (void)click_quantize_label(harness, "Quantize / Snap");
    CHECK(harness.drawn_text_center("Preview"));
}
