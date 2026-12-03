#include "nuklear_event_harness.h"
#include "ui/nuklear/compose/compose_state.h"
#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <array>
#include <cstring>

namespace {
void check_preview_request(const wormedit::ui::preview_audio_export_action_t& request) {
    CHECK(request.filename == "short-preview.ogg");
    CHECK(request.duration_seconds == 5);
    CHECK(request.fade_out_ms == 750);
    CHECK(request.replace_existing);
    CHECK(request.begin_row == 0);
    CHECK(request.end_row == 9600);
}
void open_area_menu(nuklear_event_harness_t& harness) {
    REQUIRE(harness.ready());
    auto& state = worm_ui_nuklear_compose_state();
    state.dock_layout.layout.show(wormedit::dock_panel_t::inspector, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::sounds, false);
    state.dock_layout.layout.show(wormedit::dock_panel_t::layers, false);
    auto& view = harness.view().compose;
    view.area_range_available = true;
    view.area_rows_per_measure = 960;
    view.area_canvas_rows = 9600;
    view.area_range_begin_row = 0;
    view.area_range_end_row = 9600;
    view.preview_audio_range = wormedit::ui::preview_audio_range_view_t::from(0, 20);
    (void)harness.frame();
    const auto motion = wormedit::test::mouse_motion(900, 400);
    auto button = wormedit::test::mouse_button(true, 900, 400);
    button.button.button = SDL_BUTTON_RIGHT;
    (void)harness.frame(std::array{motion, button});
    button.type = SDL_EVENT_MOUSE_BUTTON_UP; button.button.down = false;
    (void)harness.frame(std::span{&button, 1});
    (void)harness.frame();
}
void open_preview(nuklear_event_harness_t& harness) {
    open_area_menu(harness);
    auto& state = worm_ui_nuklear_compose_state();
    const auto entry = harness.drawn_text_center("Export preview audio…");
    REQUIRE(entry);
    (void)wormedit::test::click_at(harness, entry->first, entry->second);
    (void)harness.frame();
    REQUIRE(state.preview_audio.open);
}
}

TEST_CASE("Area preview export dialog captures exact bounds duration fade filename and replacement", "[frontend-state][event-harness][preview-export]") {
    nuklear_event_harness_t harness{1280, 900};
    open_preview(harness);
    auto& state = worm_ui_nuklear_compose_state().preview_audio;
    std::strcpy(state.filename.data(), "short-preview.ogg");
    state.duration = 5;
    state.fade_out_ms = 750;
    state.replace_existing = true;
    (void)harness.frame();
    const auto button = harness.drawn_text_center("Export");
    REQUIRE(button);
    const auto actions = wormedit::test::click_at(harness, button->first, button->second);
    const auto found = std::ranges::find_if(actions, [](const auto& a) { return a.get().audio_export.preview.has_value(); });
    REQUIRE(found != actions.end());
    check_preview_request(*found->get().audio_export.preview);
    CHECK_FALSE(state.open);
}

TEST_CASE("Area preview export dialog discards stale or cancelled requests", "[frontend-state][event-harness][preview-export]") {
    nuklear_event_harness_t harness{1280, 900};
    open_preview(harness);
    SECTION("revision") { ++harness.view().compose.document_revision; }
    SECTION("Escape") {
        SDL_Event event{};
        event.type = SDL_EVENT_KEY_DOWN;
        event.key.key = SDLK_ESCAPE; event.key.scancode = SDL_SCANCODE_ESCAPE; event.key.down = true;
        CHECK_FALSE(harness.frame(std::span{&event, 1}).get().audio_export.preview);
    }
    CHECK_FALSE(harness.frame().get().audio_export.preview);
    CHECK_FALSE(worm_ui_nuklear_compose_state().preview_audio.open);
}

TEST_CASE("Preview dialog occlusion keeps Compose cleanup stamped to the visible chart", "[frontend-state][event-harness][preview-export]") {
    nuklear_event_harness_t harness{1280, 900};
    open_preview(harness);
    const auto frame = harness.frame();
    const auto& view = harness.view().compose;
    CHECK(frame.get().stamp.project_id.value == view.project_id.value);
    CHECK(frame.get().stamp.chart_id.value == view.chart_id.value);
    CHECK(frame.get().stamp.document_revision == view.document_revision);
    CHECK(frame.get().input.compose_input_viewport_width_pixels == view.viewport_width_pixels);
}

TEST_CASE("The area menu sets the song preview from the selection", "[frontend-state][event-harness][song-preview]") {
    nuklear_event_harness_t harness{1280, 900};
    open_area_menu(harness);
    const auto entry = harness.drawn_text_center("Set song preview from selection");
    REQUIRE(entry);
    const auto actions = wormedit::test::click_at(harness, entry->first, entry->second);
    CHECK(std::ranges::any_of(actions, [](const auto& action) {
        return action.get().compose.kind == WORM_UI_COMPOSE_ACTION_SET_PREVIEW_FROM_SELECTION;
    }));
}

namespace {
void click_text(nuklear_event_harness_t& harness, const char* text) {
    const auto found = harness.drawn_text_center(text);
    REQUIRE(found);
    (void)wormedit::test::click_at(harness, found->first, found->second);
}
auto open_chart_audio(nuklear_event_harness_t& harness) -> wormedit::ui::chart_audio_dialog_t& {
    REQUIRE(harness.ready());
    auto& view = harness.view();
    view.compose.chart_audio_codecs.available = {false, true, true};
    REQUIRE(view.project_loaded);
    REQUIRE(view.selected_chart_id.value != 0);
    (void)harness.frame();
    click_text(harness, "File");
    click_text(harness, "Export chart audio…");
    (void)harness.frame();
    auto& state = worm_ui_nuklear_compose_state().chart_audio;
    REQUIRE(state.open);
    return state;
}
auto click_export(nuklear_event_harness_t& harness) -> std::optional<wormedit::ui::chart_audio_export_action_t> {
    const auto button = harness.drawn_text_center("Export");
    REQUIRE(button);
    const auto actions = wormedit::test::click_at(harness, button->first, button->second);
    const auto found = std::ranges::find_if(actions, [](const auto& a) { return a.get().audio_export.chart.has_value(); });
    if (found == actions.end()) return std::nullopt;
    return found->get().audio_export.chart;
}
void switch_to_ogg(nuklear_event_harness_t& harness, wormedit::ui::chart_audio_dialog_t& state) {
    CHECK(state.draft.encoding.codec == wormedit::export_audio_codec_t::wav);
    CHECK(std::string_view{state.filename.data()} == "chart_audio.wav");
    CHECK_FALSE(harness.drawn_text_center("MP3"));
    click_text(harness, "WAV (32-bit float)");
    click_text(harness, "Ogg Vorbis");
    (void)harness.frame();
    CHECK(std::string_view{state.filename.data()} == "chart_audio.ogg");
}
void check_chart_request(const wormedit::ui::chart_audio_export_action_t& request, std::uint64_t chart) {
    CHECK(request.filename == "chart_audio.ogg");
    CHECK(request.encoding.codec == wormedit::export_audio_codec_t::ogg);
    CHECK(request.replace_existing);
    CHECK(request.chart == chart);
}
}

TEST_CASE("File Export chart audio emits the chosen format and keeps the filename extension in step", "[frontend-state][event-harness][chart-audio-export]") {
    nuklear_event_harness_t harness{1280, 900};
    auto& state = open_chart_audio(harness);
    switch_to_ogg(harness, state);
    state.replace_existing = true;
    (void)harness.frame();
    const auto request = click_export(harness);
    REQUIRE(request);
    check_chart_request(*request, harness.view().compose.chart_id.value);
    CHECK_FALSE(state.open);
}
