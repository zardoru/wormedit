#include "ui/frontend/metadata_view.h"
#include "../sys/application_dispatch_fixture.h"
#include "compose_event_fixture.h"
#include "nuklear_event_harness.h"
#include "nuklear_event_steps.h"
#include "sys/metadata/metadata_actions.h"
#include "sys/resources/resource_drop_router.h"
#include "ui/frontend/compose_sounds_view.h"
#include "ui/nuklear/app/frontend_compose_input.h"
#include "ui/nuklear/compose/compose_bga_catalog_state.h"
#include "ui/nuklear/compose/compose_state.h"
#include "ui/nuklear/resources/sound_import_runtime.h"
#include <wormedit/core/command.h>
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

namespace {
void section_import_check(bool value) { CHECK(value); }
void section_add_emits_picker_kind(std::string_view label, wormedit::ui::sound_import_kind_t kind) {
    nuklear_event_harness_t harness{1280, 900};
    auto& view = harness.view().compose;
    view.bmson_tools_available = view.sounds->show_bmson_tools = true;
    view.sounds->keysounds_available = true;
    (void)harness.frame();
    const auto button = harness.drawn_text_center(label);
    section_import_require(button.has_value());
    const auto actions = click_at(harness, button->first, button->second);
    const auto found = std::ranges::find_if(actions, [](const auto& a) {
        return a.get().sound_import.pick_requested;
    });
    section_import_require(found != actions.end());
    section_import_check(found->get().sound_import.kind == kind);
}
void section_review_submits_fixed_kind(wormedit::ui::sound_import_kind_t kind, bool stale = false) {
    nuklear_event_harness_t harness{1280, 900};
    auto& view = harness.view();
    const auto bound_revision = view.document_revision;
    const wormedit::ui::sound_import_item_t item{"/music/new.ogg", "New sound", static_cast<wormedit::sound_kind_t>(kind), true};
    section_import_require(worm_ui_frontend_stage_sound_import(view.project_id.value,
        view.selected_chart_id.value, view.document_revision, &item, 1, nullptr, 0, false, ""));
    if (stale) ++view.document_revision;
    (void)harness.frame();
    (void)harness.frame();  // A dialog fits its content on its second frame.
    section_import_check(worm_ui_nuklear_pending_sound_import().fixed_kind == kind);
    section_import_check(harness.drawn_text().find(kind == wormedit::ui::sound_import_kind_t::stem ? "Stem" : "Keysound") != std::string::npos);
    const auto confirm = harness.drawn_text_center("Confirm import");
    section_import_require(confirm.has_value());
    const auto actions = click_at(harness, confirm->first, confirm->second);
    const auto found = std::ranges::find_if(actions, [](const auto& a) {
        return a.get().compose.kind == WORM_UI_COMPOSE_ACTION_CONFIRM_SOUND_IMPORT;
    });
    section_import_require(found != actions.end());
    section_import_check(found->get().sound_import.kind == kind);
    section_import_check(found->get().stamp.document_revision == bound_revision);
    section_import_check(found->get().sound_import.items.size() == 1);

    section_import_check(found->get().sound_import.items[0].kind == static_cast<wormedit::sound_kind_t>(kind));
    section_import_check(found->get().sound_import.items[0].kind_fixed);
}
}
TEST_CASE("sound_import BMSON section buttons preserve exact picker kind", "[event-harness][sound_import]") {
    section_add_emits_picker_kind("Add stem…", wormedit::ui::sound_import_kind_t::stem);
    section_add_emits_picker_kind("Add keysound…", wormedit::ui::sound_import_kind_t::keysound);
}
TEST_CASE("sound_import section reviews submit fixed kind", "[event-harness][sound_import]") {
    section_review_submits_fixed_kind(wormedit::ui::sound_import_kind_t::stem);
    section_review_submits_fixed_kind(wormedit::ui::sound_import_kind_t::keysound);
    section_review_submits_fixed_kind(wormedit::ui::sound_import_kind_t::stem, true);
}

TEST_CASE("sound_import section controls stay BMSON only and fixed review cancels changed chart",
          "[event-harness][sound_import]") {
    nuklear_event_harness_t harness{1280, 900};
    auto& view = harness.view();
    view.compose.bmson_tools_available = view.compose.sounds->show_bmson_tools = false;
    view.compose.sounds->keysounds_available = true;
    (void)harness.frame();
    section_import_check(!harness.drawn_text_center("Add stem…").has_value());
    section_import_check(!harness.drawn_text_center("Add keysound…").has_value());
    const wormedit::ui::sound_import_item_t item{"/music/new.ogg", "New sound", wormedit::sound_kind_t::stem, true};
    section_import_require(worm_ui_frontend_stage_sound_import(view.project_id.value,
        view.selected_chart_id.value, view.document_revision, &item, 1, nullptr, 0, false, ""));
    ++view.selected_chart_id.value;
    const auto action = harness.frame();
    section_import_check(action.get().compose.kind != WORM_UI_COMPOSE_ACTION_CONFIRM_SOUND_IMPORT);
    section_import_check(!worm_ui_nuklear_sound_import_active());
}

TEST_CASE("Review sound import dialog has Cancel and Confirm with Enter and no help sentence",
          "[frontend-state][event-harness][sound-import][dialog]") {
    {
        nuklear_event_harness_t harness{1280, 900};
        REQUIRE(harness.ready());
        (void)harness.frame();
        stage_grouped_import(harness);
        (void)harness.frame();
        CHECK(harness.drawn_text().find("Review sound import") != std::string::npos);
        CHECK(harness.drawn_text_center("Keysound").has_value());
        CHECK(harness.drawn_text().find("Review names, kinds") == std::string::npos);
        const auto cancel = harness.drawn_text_center("Cancel");
        REQUIRE(cancel);
        (void)click_at(harness, cancel->first, cancel->second);
        CHECK_FALSE(worm_ui_nuklear_sound_import_active());
    }
    {
        nuklear_event_harness_t harness{1280, 900};
        REQUIRE(harness.ready());
        (void)harness.frame();
        stage_grouped_import(harness);
        (void)harness.frame();
        const auto enter = key_event(SDL_EVENT_KEY_DOWN, SDLK_RETURN, SDL_SCANCODE_RETURN);
        const auto action = harness.frame(std::span{&enter, 1});
        CHECK(action.get().compose.kind == WORM_UI_COMPOSE_ACTION_CONFIRM_SOUND_IMPORT);
    }
}

TEST_CASE("Lane-less Sounds fallback menu emits the complete captured session", "[event-harness][sound-fallback]") {
    nuklear_event_harness_t harness{1280, 900};
    REQUIRE(harness.ready());
    auto& view = harness.view().compose;
    view.project_id.value = 991;
    view.chart_id.value = 77;
    view.document_revision = 23;
    view.scene_available = false;
    view.lanes.clear();
    const std::array<wormedit::ui::compose_keysound_row_view_t, 1> rows{{
        {.resource_id = wormedit::resource_id_t{1400}, .slot = "01", .name = "missing.wav", .missing = true}}};
    const std::array<wormedit::ui::keysound_fallback_view_t, 1> fallbacks{{
        {.resource_id = wormedit::resource_id_t{1400}, .outcome = wormedit::audio_fallback_outcome_t::ambiguous,
         .candidates = {"missing.ogg", "missing.flac"}}}};
    view.sounds->keysounds.assign(std::begin(rows), std::end(rows));
    view.sounds->keysounds.resize(view.sounds->keysound_total_count = rows.size());
    view.sounds->keysounds_available = true;
    view.sounds->keysound_fallbacks.assign(fallbacks.begin(), fallbacks.end());
    (void)harness.frame();
    auto& state = worm_ui_nuklear_compose_state();
    state.dock_layout.layout.show(wormedit::dock_panel_t::inspector, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::images, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::layers, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::sounds, true);
    (void)harness.frame();
    const auto row = harness.drawn_text_center("missing.wav");
    REQUIRE(row);
    (void)right_click_at(harness, row->first, row->second);
    (void)harness.frame();
    const auto candidate = harness.drawn_text_center("Use missing.flac");
    REQUIRE(candidate);
    const auto actions = click_at(harness, candidate->first, candidate->second);
    const auto action = std::ranges::find_if(actions, [](const auto& snapshot) {
        return snapshot.get().compose.kind == WORM_UI_COMPOSE_ACTION_RELINK_SOUND_FALLBACK;
    });
    REQUIRE(action != actions.end());
    CHECK(action->get().stamp.project_id.value == 991);
    CHECK(action->get().stamp.chart_id.value == 77);
    CHECK(action->get().stamp.document_revision == 23);
    CHECK(action->get().compose.resource.id.value == 1400);
    CHECK(action->get().compose.resource.fallback_candidate == 1);
}

TEST_CASE("BGA file drops share retained POSITION and reject changed origins",
          "[frontend-state][event-harness][resource-drop-consolidation]") {
    const auto changed_project = GENERATE(false, true);
    nuklear_event_harness_t harness{1280, 900};
    expect_t422(harness.ready());
    auto& state = worm_ui_nuklear_compose_state();
    state.dock_layout.layout.show(wormedit::dock_panel_t::images, true);
    (void)harness.frame();
    expect_t422(state.bga_catalog->bga_list_valid);
    sound_drop_transaction_t transaction;
    sound_drop_origin_t origin{.project_id = 1, .chart_id = 1, .revision = 1,
        .tab = wormedit::workspace_tab_t::compose};
    SDL_Event event{};
    event.type = SDL_EVENT_DROP_BEGIN;
    expect_t422(!handle_resource_drop(event, origin, transaction).consumed);
    event.type = SDL_EVENT_DROP_POSITION;
    event.drop.x = state.bga_catalog->bga_list_x + 10;
    event.drop.y = state.bga_catalog->bga_list_y + 10;
    expect_t422(worm_ui_frontend_bga_list_contains(0, event.drop.x, event.drop.y));
    expect_t422(!handle_resource_drop(event, origin, transaction).consumed);
    event.type = SDL_EVENT_DROP_FILE;
    event.drop.x = event.drop.y = 0;
    event.drop.data = "/tmp/drop-image.png";
    const auto first = handle_resource_drop(event, origin, transaction);
    expect_t422(first.consumed && !first.completed);
    event.drop.data = "/tmp/drop-image-two.png";
    expect_t422(handle_resource_drop(event, origin, transaction).consumed);
    if (changed_project) ++origin.project_id;
    event.type = SDL_EVENT_DROP_COMPLETE;
    event.drop.data = nullptr;
    const auto result = handle_resource_drop(event, origin, transaction);
    expect_t422(result.consumed && result.completed.has_value());
    expect_t422(result.completed->is_success() == !changed_project);
    const auto& batch = *result.completed;
    expect_t422(batch.origin.project_id == 1);
    expect_t422(batch.origin.target == resource_drop_target_t::bga);
    expect_t422(batch.paths == std::vector<std::string>{"/tmp/drop-image.png", "/tmp/drop-image-two.png"});
    expect_t422(!transaction.is_active());
}

TEST_CASE("Metadata key-count preview retires when project identity changes with matching revision",
          "[frontend-state][event-harness][resource-import-consolidation]") {
    auto history = document_history_t::from(t422_song());
    auto binding = workspace_controller_t::from(history);
    expect_t422(binding.value.has_value());
    task_scheduler_t scheduler{1, 1};
    runtime::metadata_asset_t assets;
    metadata_drop_state_t drop;
    nuklear_event_harness_t harness{1280, 1400};
    expect_t422(harness.ready());
    auto& view = harness.view();
    view.active_tab = wormedit::workspace_tab_t::metadata;
    view.compose.visible = false;
    auto& metadata = *view.metadata;
    metadata.visible = metadata.has_chart = metadata.chart_fields_editable = true;
    metadata.chart_id = wormedit::chart_id_t{1};
    metadata.document_revision = history.document.revision;
    metadata.chart_name = metadata.chart_author = "";
    metadata.chart_divisions_per_standard_measure = 960;
    const std::array choices{wormedit::ui::metadata_lane_profile_choice_view_t{"1 key", true, ""}};
    metadata.lane_profile_choices.assign(choices.data(), choices.data() + choices.size());
    (void)harness.frame();
    // Key count is a collapsed card inside Difficulty.
    const auto card = harness.drawn_text_center("Key count");
    expect_t422(card.has_value());
    (void)click_at(harness, card->first, card->second);
    (void)harness.frame();
    const auto button = harness.drawn_text_center("Preview key count");
    expect_t422(button.has_value());
    SDL_Event motion{};
    motion.type = SDL_EVENT_MOUSE_MOTION;
    motion.motion.x = button->first;
    motion.motion.y = button->second;
    SDL_Event press{};
    press.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    press.button.button = SDL_BUTTON_LEFT;
    press.button.down = true;
    press.button.x = button->first;
    press.button.y = button->second;
    const auto down = harness.frame(std::array{motion, press});
    press.type = SDL_EVENT_MOUSE_BUTTON_UP;
    press.button.down = false;
    const auto up = harness.frame(std::array{motion, press});
    const auto& action = down.get().metadata.kind != WORM_UI_METADATA_EDIT_NONE ? down.get() : up.get();
    expect_t422(action.metadata.kind == WORM_UI_METADATA_EDIT_PREVIEW_LANE_PROFILE);
    expect_t422(dispatch_metadata_action(action, history, *binding.value, false,
        drop, assets, {}, scheduler, false, false).has_value());
    expect_t422(drop.lane_profile_preview.has_value());
    history.document.id = song_id_t{2};
    view.project_id.value = history.document.id.value;
    metadata.lane_profile_apply_enabled = true;
    (void)harness.frame();
    const auto apply_button = harness.drawn_text_center("Apply key count");
    expect_t422(apply_button.has_value());
    const auto apply_frames = click_at(harness, apply_button->first, apply_button->second);
    const auto apply = std::ranges::find_if(apply_frames, [](const auto& frame) {
        return frame.get().metadata.kind == WORM_UI_METADATA_EDIT_APPLY_LANE_PROFILE;
    });
    expect_t422(apply != apply_frames.end());
    expect_t422(dispatch_metadata_action(apply->get(), history, *binding.value, false,
        drop, assets, {}, scheduler, false, false).has_value());
    expect_t422(!drop.lane_profile_preview.has_value());
    expect_t422(history.undo.empty());
}

TEST_CASE("Search popup release guards retire while Compose is hidden",
          "[frontend-state][event-harness][release-latch-consolidation]") {
    const auto sound = GENERATE(false, true);
    nuklear_event_harness_t harness{1600, 1100};
    expect_t422(harness.ready());
    auto& view = harness.view();
    view.compose.bookmark_chooser.project_id.value = view.compose.project_id.value;
    view.compose.bookmark_chooser.chart_id.value = view.compose.chart_id.value;
    view.compose.bookmark_chooser.document_revision = view.compose.document_revision;
    (void)harness.frame();
    if (sound) expect_t422(worm_ui_frontend_run_targeted_action(worm_ui_targeted_action_t::sound_picker, {1, 1, 1}));
    else expect_t422(worm_ui_frontend_run_targeted_action(worm_ui_targeted_action_t::bookmark_chooser, {1, 1, 1}));
    (void)harness.frame();
    auto& state = worm_ui_nuklear_compose_state();
    auto& pending = sound ? state.sound_picker_ui.sound_picker.release_pending : state.bookmark_ui.bookmark_chooser.release_pending;
    const auto escape = key_event(SDL_EVENT_KEY_DOWN, SDLK_ESCAPE, SDL_SCANCODE_ESCAPE);
    (void)harness.frame(std::span{&escape, 1});
    expect_t422(pending);
    view.compose.visible = false;
    view.active_tab = wormedit::workspace_tab_t::metadata;
    auto release = escape;
    release.type = release.key.type = SDL_EVENT_KEY_UP;
    release.key.down = false;
    (void)harness.frame(std::span{&release, 1});
    expect_t422(pending);
    (void)harness.frame();
    expect_t422(!pending);
}

TEST_CASE("BGM count Enter retains ownership through held and released frames",
          "[frontend-state][event-harness][release-latch-consolidation]") {
    nuklear_event_harness_t harness{1600, 1100};
    expect_t422(harness.ready());
    auto& view = harness.view().compose;
    view.bgm_column_count = 3;
    view.bgm_column_count_editable = true;
    (void)harness.frame();
    const auto count = harness.drawn_text_center("3");
    expect_t422(count.has_value());
    (void)click_at(harness, count->first, count->second);
    auto& draft = worm_ui_nuklear_compose_state().inline_offset.bgm_column_count_edit;
    expect_t422(draft.input_owned);
    const auto enter = key_event(SDL_EVENT_KEY_DOWN, SDLK_RETURN, SDL_SCANCODE_RETURN);
    const auto finish = harness.frame(std::span{&enter, 1});
    expect_t422(finish.get().compose.kind == WORM_UI_COMPOSE_ACTION_SET_BGM_COLUMN_COUNT);
    expect_t422(draft.release_pending && draft.input_owned);
    (void)harness.frame();
    expect_t422(draft.release_pending && draft.input_owned);
    auto release = enter;
    release.type = release.key.type = SDL_EVENT_KEY_UP;
    release.key.down = false;
    (void)harness.frame(std::span{&release, 1});
    expect_t422(draft.release_pending && draft.input_owned);
    (void)harness.frame();
    expect_t422(!draft.release_pending && !draft.input_owned);
}

TEST_CASE("Project session transitions discard sound import requests without repeated unloaded resets",
          "[frontend-state][event-harness][sound-import]") {
    nuklear_event_harness_t harness;
    auto& view = harness.view();
    view.project_loaded = true;
    view.project_id.value = 51;
    view.selected_chart_id.value = 7;
    view.document_revision = 1;
    stage_grouped_import(harness);
    REQUIRE(worm_ui_nuklear_sound_import_active());
    worm_ui_frontend_begin_project_session();
    CHECK_FALSE(worm_ui_nuklear_sound_import_active());
    CHECK(worm_ui_nuklear_pending_sound_import().items.empty());
    view.project_loaded = false;
    (void)harness.frame();
    (void)harness.frame();
    CHECK_FALSE(worm_ui_nuklear_sound_import_active());
    view.project_loaded = true;
    stage_grouped_import(harness);
    CHECK(worm_ui_nuklear_sound_import_active());
    worm_ui_frontend_begin_project_session();
    CHECK_FALSE(worm_ui_nuklear_sound_import_active());
}
