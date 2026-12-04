#include "nuklear_event_harness.h"
#include "sys/app/project_transition.h"

#include <algorithm>
#include <catch2/catch_test_macros.hpp>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace {
auto saving_dialog(nuklear_event_harness_t& harness) -> void {
    REQUIRE(harness.ready());
    auto& view = harness.view();
    view.close_confirmation = {.visible = true, .has_native_path = true,
                               .project_id = wormedit::song_id_t{5}, .revision = 9};
    view.file_jobs.saving = {.active = true, .label = "Saving project…"};
    (void)harness.frame();
    (void)harness.frame();
}
auto any_decision(const std::vector<workspace_action_snapshot_t>& frames) -> bool {
    for (const auto& frame : frames)
        if (frame.get().close.decision != WORM_UI_CLOSE_NONE) return true;
    return false;
}
auto press_return(nuklear_event_harness_t& harness) -> std::vector<workspace_action_snapshot_t> {
    SDL_Event key{};
    key.type = SDL_EVENT_KEY_DOWN;
    key.key.key = SDLK_RETURN;
    key.key.scancode = SDL_SCANCODE_RETURN;
    key.key.down = true;
    std::vector<workspace_action_snapshot_t> frames{harness.frame(std::span{&key, 1})};
    key.type = SDL_EVENT_KEY_UP;
    key.key.down = false;
    frames.push_back(harness.frame(std::span{&key, 1}));
    return frames;
}
} // namespace

TEST_CASE("Unsaved changes says the project is saving and holds Save and Discard meanwhile",
          "[frontend-state][event-harness][dialog][close-confirmation]") {
    nuklear_event_harness_t harness{1280, 900};
    saving_dialog(harness);
    const auto text = harness.drawn_text();
    CHECK(text.find("Saving project…") != std::string::npos);
    const auto saving = harness.drawn_text_center("Saving…");
    REQUIRE(saving);
    CHECK_FALSE(any_decision(wormedit::test::click_at(harness, saving->first, saving->second)));
    const auto discard = harness.drawn_text_center("Discard changes");
    REQUIRE(discard);
    CHECK_FALSE(any_decision(wormedit::test::click_at(harness, discard->first, discard->second)));
    CHECK_FALSE(any_decision(press_return(harness)));
}

TEST_CASE("Close confirmation forwards Save Discard and Cancel with the captured project",
          "[frontend-state][event-harness][dialog][close-confirmation]") {
    using namespace wormedit;
    using namespace wormedit::sys;
    nuklear_event_harness_t harness{1280, 900};
    REQUIRE(harness.ready());
    const project_open_identity_t origin{.document = {.project = song_id_t{5}, .revision = 9},
                                         .session_generation = 2};
    project_transition_t transition;
    transition.begin(close_project_t{}, origin);
    harness.view().close_confirmation = transition.close_view(true);
    (void)harness.frame();
    (void)harness.frame();

    std::string_view label;
    SECTION("Save") { label = "Save"; }
    SECTION("Discard") { label = "Discard changes"; }
    SECTION("Cancel") { label = "Cancel"; }
    if (label.empty()) return;
    const auto button = harness.drawn_text_center(label);
    REQUIRE(button);
    const auto frames = wormedit::test::click_at(harness, button->first, button->second);
    const auto submitted = std::ranges::find_if(frames, [](const auto& frame) {
        return frame.get().close.decision != WORM_UI_CLOSE_NONE;
    });
    REQUIRE(submitted != frames.end());
    const auto response = transition.respond(submitted->get().close, origin);
    if (label == "Save") CHECK(transition.is_choosing_save_path());
    if (label == "Discard") CHECK(response == project_transition_t::response_t::discard);
    if (label == "Cancel") CHECK_FALSE(transition.close_view(true).visible);
}
