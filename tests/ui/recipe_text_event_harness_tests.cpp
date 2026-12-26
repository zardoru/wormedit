#include "nuklear_event_harness.h"
#include "ui/nuklear/compose/compose_state.h"
#include "ui/frontend/compose_recipe_form_view.h"
#include "ui/nuklear/chrome/text_input.h"

#include <wormedit/core/numeric_text.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <array>
#include <cstdio>
#include <source_location>
#include <string_view>

namespace {

void check_recipe(bool condition, const std::source_location location = std::source_location::current()) {
    INFO("assertion caller line " << location.line());
    CHECK(condition);
}

auto key_event(SDL_Keycode key, SDL_Scancode scancode, bool down = true, bool repeat = false) -> SDL_Event {
    SDL_Event event{};
    const auto type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    event.type = type;
    event.key.type = type;
    event.key.key = key;
    event.key.scancode = scancode;
    event.key.down = down;
    event.key.repeat = repeat;
    return event;
}

void click_text(nuklear_event_harness_t& harness, std::string_view text) {
    const auto center = harness.drawn_text_center(text);
    REQUIRE(center);
    (void)wormedit::test::click_at(harness, center->first, center->second);
}

void press_key(nuklear_event_harness_t& harness, SDL_Keycode key, SDL_Scancode scancode) {
    (void)harness.frame(std::array{key_event(key, scancode)});
    (void)harness.frame(std::array{key_event(key, scancode, false)});
}

void type_text(nuklear_event_harness_t& harness, const char* text) {
    SDL_Event event{};
    event.type = SDL_EVENT_TEXT_INPUT;
    event.text.type = SDL_EVENT_TEXT_INPUT;
    event.text.text = text;
    (void)harness.frame(std::array{event});
}

void prepare_recipe(nuklear_event_harness_t& harness) {
    auto& view = harness.view().compose;
    view.recipe_form->visible = true;
    view.recipe_form->enabled = true;
    view.recipe_form->recipe_id = {42};
    view.recipe_form->name = "Recipe 42";
    view.recipe_form->form.curve = wormedit::sv_recipe_curve_t::linear;
    std::snprintf(view.recipe_form->form.value_from.text, sizeof(view.recipe_form->form.value_from.text), "1.2345");
    std::snprintf(view.recipe_form->form.value_to.text, sizeof(view.recipe_form->form.value_to.text), "0.7");
    std::snprintf(view.recipe_form->form.fixed_point_count, sizeof(view.recipe_form->form.fixed_point_count), "16");
    worm_ui_nuklear_compose_state().dock_layout.layout.activate(wormedit::dock_panel_t::inspector, false);
    (void)harness.frame();
}

} // namespace

TEST_CASE("SV recipe text deletion owns shortcuts while its tooltip is visible",
          "[frontend-state][event-harness][recipe-text]") {
    const bool opened_dropdown = GENERATE(false, true);
    const bool backspace = GENERATE(false, true);
    const bool repeat = GENERATE(false, true);
    nuklear_event_harness_t harness{1280, 1000};
    REQUIRE(harness.ready());
    prepare_recipe(harness);
    if (opened_dropdown) {
        click_text(harness, "Linear");
        click_text(harness, "Exponential");
    }
    click_text(harness, "1.2345");
    check_recipe(harness.drawn_text().find("The value at the start") != std::string::npos);
    const auto position = key_event(SDLK_HOME, SDL_SCANCODE_HOME);
    const auto positioned = harness.frame(std::array{position});
    check_recipe(positioned.get().input.shortcuts.text_entry_active);
    check_recipe(positioned.get().input.compose_inputs.empty());
    (void)harness.frame(std::array{key_event(position.key.key, position.key.scancode, false)});
    if (backspace) {
        (void)harness.frame(std::array{key_event(SDLK_RIGHT, SDL_SCANCODE_RIGHT)});
        (void)harness.frame(std::array{key_event(SDLK_RIGHT, SDL_SCANCODE_RIGHT, false)});
    }

    const auto erase = key_event(backspace ? SDLK_BACKSPACE : SDLK_DELETE,
                                backspace ? SDL_SCANCODE_BACKSPACE : SDL_SCANCODE_DELETE, true, repeat);
    const auto edited = harness.frame(std::array{erase});
    check_recipe(edited.get().input.shortcuts.text_entry_active);
    REQUIRE(edited.get().input.shortcuts.events.size() == 1);
    check_recipe(edited.get().input.shortcuts.events.front().hid_usage ==
          (backspace ? wormedit::shortcut_key_t::backspace : wormedit::shortcut_key_t::delete_key));
    check_recipe(edited.get().input.shortcuts.events.front().repeat == repeat);
    check_recipe(edited.get().input.compose_inputs.empty());
    check_recipe(edited.get().compose.kind == WORM_UI_COMPOSE_ACTION_PREVIEW_SV_RECIPE_FORM);
    check_recipe(std::string_view{edited.get().compose.recipe.form.value_from.text} == ".2345");
    (void)harness.frame(std::array{key_event(erase.key.key, erase.key.scancode, false)});

    // Returning to the canvas must restore ordinary selection deletion.
    (void)wormedit::test::click_at(harness, 300, 300);
    const auto canvas = harness.frame(std::array{erase});
    check_recipe(!canvas.get().input.shortcuts.text_entry_active);
    REQUIRE(canvas.get().input.shortcuts.events.size() == 1);
}

TEST_CASE("Only a live popup overrides its parent text editor", "[frontend-state][recipe-text]") {
    using wormedit::ui::chrome::has_active_text_edit;
    nk_context context{};
    nk_window window{}, popup{};
    check_recipe(!has_active_text_edit(nullptr));
    check_recipe(!has_active_text_edit(&context));
    context.active = &window;
    window.edit.active = 1;
    check_recipe(has_active_text_edit(&context));
    window.popup.win = &popup;
    check_recipe(has_active_text_edit(&context));
    window.popup.active = 1;
    check_recipe(!has_active_text_edit(&context));
    popup.edit.active = 1;
    check_recipe(has_active_text_edit(&context));
    window.popup.active = 0;
    window.edit.active = 0;
    check_recipe(!has_active_text_edit(&context));
}

TEST_CASE("Teleport is one choice in the Curve list and shows only its own values",
          "[frontend-state][event-harness][recipe-text]") {
    nuklear_event_harness_t harness{1280, 1000};
    REQUIRE(harness.ready());
    prepare_recipe(harness);
    click_text(harness, "Linear");
    click_text(harness, "Teleport");
    const auto& form = worm_ui_nuklear_compose_state().recipe_editor.recipe_edit_form;
    check_recipe(form.curve == wormedit::sv_recipe_curve_t::bump);
    check_recipe(form.repeat == wormedit::sv_recipe_repeat_kind_t::note_to_note);
    REQUIRE(form.postprocess.size() == 1);
    (void)harness.frame();
    const auto text = std::string{harness.drawn_text()};
    check_recipe(text.contains("Teleport") && text.contains("Freeze") && text.contains("Note to note"));
    check_recipe(!text.contains("Base value") && !text.contains("Impulses"));

    click_text(harness, "Last");
    check_recipe(std::string_view{form.bump_start.text} == "10/11");
    check_recipe(std::string{harness.drawn_text()}.contains("Freeze"));

    // Typing passes through 1/1 and texts that are no number; the jump stays last.
    click_text(harness, "1/11");
    for (int press = 0; press < 4; ++press) press_key(harness, SDLK_RIGHT, SDL_SCANCODE_RIGHT);
    for (int press = 0; press < 4; ++press) {
        press_key(harness, SDLK_BACKSPACE, SDL_SCANCODE_BACKSPACE);
        check_recipe(std::string{harness.drawn_text()}.contains("Freeze"));
    }
    for (const auto* text : {"0", ".", "2"}) type_text(harness, text);
    check_recipe(std::string_view{form.bump_length.text} == "0.2");
    check_recipe(wormedit::parse_exact_rational(form.bump_start.text) == wormedit::signed_rational_t{4, 5});
    check_recipe(std::string{harness.drawn_text()}.contains("Freeze"));

    click_text(harness, "Teleport");
    click_text(harness, "Linear");
    check_recipe(form.curve == wormedit::sv_recipe_curve_t::linear);
    check_recipe(form.repeat == wormedit::sv_recipe_repeat_kind_t::none && form.postprocess.empty());
}
