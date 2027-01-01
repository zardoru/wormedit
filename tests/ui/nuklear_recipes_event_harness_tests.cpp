#include "compose_event_fixture.h"
#include "nuklear_event_harness.h"
#include "nuklear_event_steps.h"
#include "sys/app/application_command_state.h"
#include "sys/commands/application_command_dispatch.h"
#include "sys/compose/compose_clipboard_selection.h"
#include "ui/frontend/compose_recipe_form_view.h"
#include "ui/nuklear/app/frontend_compose_input.h"
#include "ui/nuklear/compose/compose_state.h"
#include <wormedit/core/command.h>
#include <wormedit/core/command_registry.h>
#include <wormedit/formats/native_project.h>
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <string>
#include <string_view>
#include <utility>

using namespace wormedit::test;
using namespace wormedit;
using namespace wormedit::sys;

namespace {
auto recipe_management_song() -> song_document_t {
    auto song = t422_song();
    const auto measure = song.charts.front().measures.front().id;
    sv_recipe_t first{.id = recipe_id_t{7001}, .name = "first",
        .range = {{measure, 0}, {measure, 480}}, .output = sv_recipe_output_t::speeds,
        .curve = sv_recipe_curve_t::constant, .transition_duration = rational_t{1, 1}, .transition_is_seconds = false};
    auto second = first;
    second.id = recipe_id_t{7002};
    second.name = "second";
    song.charts.front().sv_recipes = {first, second};
    return song;
}
void prepare_recipe_inspector(t422_fixture_t& fixture) {
    worm_ui_nuklear_compose_state().dock_layout.layout.show(wormedit::dock_panel_t::inspector, true);
    fixture.application.project.timing_recipe.recipe_selected = 7001;
    fixture.project();
    (void)fixture.harness.frame();
}
auto click_recipe(nuklear_event_harness_t& harness, const char* text,
                   WormUiComposeInputKind kind = WORM_UI_COMPOSE_INPUT_RECIPE_COMMAND)
    -> std::optional<workspace_action_snapshot_t> {
    std::optional<std::pair<float, float>> center;
    if (std::string_view{text} == "Earlier" || std::string_view{text} == "Later") {
        const auto order = harness.drawn_text_center("Order");
        REQUIRE(order);
        const auto label = std::ranges::find_if(harness.drawn_text_bounds(), [&](const auto& item) {
            return item.text == text && item.y + item.height > order->second;
        });
        REQUIRE(label != harness.drawn_text_bounds().end());
        center = std::pair{label->x + label->width * 0.5f, label->y + label->height * 0.5f};
    } else {
        center = harness.drawn_text_center(text);
    }
    REQUIRE(center);
    const auto frames = wormedit::test::click_at(harness, center->first, center->second);
    for (const auto& frame : frames)
        if (std::ranges::any_of(frame.get().input.compose_inputs, [kind](const auto& input) { return input.kind == kind; }))
            return frame;
    return std::nullopt;
}
}
TEST_CASE("Selected SV recipe controls appear before general inspector tools",
          "[event-harness][recipe-areas]") {
    t422_fixture_t fixture{recipe_management_song()};
    prepare_recipe_inspector(fixture);
    const auto recipe = fixture.harness.drawn_text_center("first");
    const auto quantize = fixture.harness.drawn_text_center("Quantize / Snap");
    REQUIRE(recipe);
    REQUIRE(quantize);
    CHECK(recipe->second < quantize->second);
}

TEST_CASE("Recipe-only Copy and Paste shortcuts use shared availability and commit a linked placement",
          "[frontend-state][event-harness][recipe-areas][clipboard]") {
    t422_fixture_t fixture{recipe_management_song()};
    fixture.interaction->clear_object_selection();
    prepare_recipe_inspector(fixture);
    expect_t422(fixture.harness.view().compose.clipboard_copy_available);
    std::optional<timing_lane_pseudonote_outcome_t> timing_stage;
    const command_dispatch_inputs_t environment{
        .document = {.history = fixture.history, .workspace = *fixture.binding.value,
                     .notifications = fixture.sink},
        .editor = {.commands = fixture.application, .retained = fixture.interaction,
                   .timing_stage = timing_stage}};
    auto registry = command_registry_t::from([environment](const command_invocation_context_t& context) {
        const auto command = parse_application_command(context.command.value);
        expect_t422(command.has_value());
        return invoke_application_command(*command, environment);
    });
    (void)update_command_state(registry, {"edit.copy"},
        can_copy_compose_selection(*fixture.interaction, fixture.application), std::nullopt);
    const auto copy = key_event(SDL_EVENT_KEY_DOWN, SDLK_C, SDL_SCANCODE_C);
    const auto copied = fixture.harness.frame(std::span{&copy, 1}, SDL_KMOD_CTRL);
    expect_t422(route_harness_shortcut(copied.get().input.shortcuts, registry).value.is_invoked());
    expect_t422(fixture.application.project.clipboard.chart_clipboard.has_value());
    expect_t422(fixture.application.project.clipboard.chart_clipboard->recipes.size() == 1);
    const auto copy_up = key_event(SDL_EVENT_KEY_UP, SDLK_C, SDL_SCANCODE_C);
    (void)fixture.harness.frame(std::span{&copy_up, 1});
    fixture.interaction->cursor = {measure_id_t{1}, 480};
    fixture.project();
    (void)update_command_state(registry, {"edit.paste"}, fixture.harness.view().compose.clipboard_paste_available, std::nullopt);
    const auto paste = key_event(SDL_EVENT_KEY_DOWN, SDLK_V, SDL_SCANCODE_V);
    const auto pasted = fixture.harness.frame(std::span{&paste, 1}, SDL_KMOD_CTRL);
    expect_t422(route_harness_shortcut(pasted.get().input.shortcuts, registry).value.is_invoked());
    expect_t422(fixture.application.project.clipboard.paste_session.has_value());
    const auto paste_up = key_event(SDL_EVENT_KEY_UP, SDLK_V, SDL_SCANCODE_V);
    (void)fixture.harness.frame(std::span{&paste_up, 1});
    fixture.project();
    const auto enter = key_event(SDL_EVENT_KEY_DOWN, SDLK_RETURN, SDL_SCANCODE_RETURN);
    (void)fixture.dispatch(fixture.harness.frame(std::span{&enter, 1}));
    const auto& recipes = fixture.history.document.charts.front().sv_recipes;
    expect_t422(recipes.size() == 3);
    expect_t422(recipes.front().definition == recipes.back().definition);
    expect_t422(static_cast<bool>(recipes.front().definition));
}

TEST_CASE("Compose recipe inspector duplicates and disables the first order boundary",
          "[ui][event-harness][recipe-areas]") {
    t422_fixture_t fixture{recipe_management_song()};
    const auto chart = fixture.history.document.charts.front().id;
    const auto measure = fixture.history.document.charts.front().measures.front().id;
    const editor_interaction_state_t selection{.chart = chart};
    const auto clipboard = chart_clipboard_t::from(fixture.history.document, selection, fixture.history.document.revision, {}, recipe_id_t{7001});
    expect_t422(clipboard.has_value());
    expect_t422(paste_chart_clipboard(fixture.history, chart, *clipboard, {measure, 480}).applied);
    fixture.interaction->clear_object_selection();
    prepare_recipe_inspector(fixture);
    expect_t422(fixture.harness.view().compose.clipboard_copy_available);
    expect_t422(fixture.harness.view().compose.recipe_form->definition_id == recipe_id_t{7001});
    CHECK_FALSE(click_recipe(fixture.harness, "Earlier"));
    (void)click_button(fixture.harness, "More");
    (void)fixture.harness.frame();
    const auto duplicated = click_recipe(fixture.harness, "Duplicate as independent");
    REQUIRE(duplicated);
    CHECK(fixture.dispatch(*duplicated) == "SV recipe duplicated.");
    CHECK(fixture.history.document.charts.front().sv_recipes.size() == 4);
    expect_t422(!fixture.history.document.charts.front().sv_recipes[1].definition);
}
TEST_CASE("Compose recipe selector exposes overlapping recipes and their evaluation order",
          "[ui][event-harness][recipe-areas]") {
    t422_fixture_t fixture{recipe_management_song()};
    prepare_recipe_inspector(fixture);
    expect_t422(fixture.harness.drawn_text_center("Transition from 2. second").has_value());
    const auto selection = click_recipe(fixture.harness, "2. second", WORM_UI_COMPOSE_INPUT_RECIPE_SELECT);
    REQUIRE(selection);
    expect_t422(fixture.dispatch(*selection) == "SV recipe selected.");
    fixture.project();
    (void)fixture.harness.frame();
    expect_t422(!click_recipe(fixture.harness, "Later"));
    const auto earlier = click_recipe(fixture.harness, "Earlier");
    REQUIRE(earlier);
    expect_t422(fixture.dispatch(*earlier) == "SV recipe reordered.");
    expect_t422(fixture.history.document.charts.front().sv_recipes.front().id == recipe_id_t{7002});
}
