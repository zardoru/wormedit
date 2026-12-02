#include "nuklear_event_harness.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <array>
#include <cstdio>
#include <string>
#include <string_view>
#include <source_location>

namespace {

using wormedit::test::mouse_button;
using wormedit::test::mouse_motion;

auto hover(nuklear_event_harness_t& harness, float x, float y)
    -> workspace_action_snapshot_t {
    const std::array events{mouse_motion(x, y)};
    return harness.frame(events);
}

void check_tooltip_text(nuklear_event_harness_t& harness, std::string_view text, bool visible = true) {
    CAPTURE(text);
    CHECK((harness.drawn_text().find(text) != std::string::npos) == visible);
}

void check_minimap_hover_request(const workspace_action_snapshot_t& action,
                                 const wormedit::ui::compose_view_t& compose) {
    const auto& request = action.get().input.hover_source;
    REQUIRE(request.frame_valid);
    CHECK(request.from_minimap);
    CHECK(action.get().kind == WORM_UI_WORKSPACE_ACTION_NONE);
    CHECK(request.total_frames == compose.waveform_overview_total_frames);
    CHECK(request.sample_rate == compose.waveform_overview_sample_rate);
}

} // namespace

TEST_CASE("Seek bar reports the clicked source frame without seeking and accepts only a fresh label",
          "[unit][frontend-state][event-harness][hover-timing]") {
    nuklear_event_harness_t harness{1280, 900};
    REQUIRE(harness.ready());
    auto& view = harness.view();
    view.transport_available = true;
    view.transport_end_frame = 4'410'000;
    view.transport_sample_rate = 48'000;
    view.compose.selected_audio_asset_id.value = 12;

    const auto first = hover(harness, 640, 88);
    REQUIRE(first.get().input.hover_source.frame_valid);
    CHECK(first.get().kind == WORM_UI_WORKSPACE_ACTION_NONE);
    CHECK(first.get().input.hover_source.total_frames == view.transport_end_frame);
    CHECK(first.get().input.hover_source.sample_rate == view.transport_sample_rate);

    auto& timing = view.compose;
    timing.hover_timing_valid = true;
    timing.hover_timing_source_frame = first.get().input.hover_source.frame;
    timing.hover_timing_total_frames = view.transport_end_frame;
    timing.hover_timing_sample_rate = view.transport_sample_rate;
    timing.hover_timing_label = "Measure 12 · beat 3 · 1:23.456";
    const auto matched = hover(harness, 640, 88);
    CHECK(harness.drawn_text().find("Measure 12 · beat 3 · 1:23.456") != std::string::npos);
    const std::array down{mouse_motion(640, 88), mouse_button(true, 640, 88)};
    const auto clicked = harness.frame(down);
    CHECK(clicked.get().kind == WORM_UI_WORKSPACE_ACTION_TRANSPORT_SEEK);
    CHECK(clicked.get().transport.seek_frame == first.get().input.hover_source.frame);

    timing.hover_timing_source_frame += 1;
    (void)hover(harness, 640, 88);
    CHECK(harness.drawn_text().find("Measure 12 · beat 3 · 1:23.456") == std::string::npos);
    CHECK(matched.get().kind == WORM_UI_WORKSPACE_ACTION_NONE);
    const auto outside = hover(harness, 10, 500);
    CHECK_FALSE(outside.get().input.hover_source.frame_valid);
}

TEST_CASE("Minimap hover updates timing without hiding the tooltip between frames",
          "[unit][frontend-state][event-harness][hover-timing]") {
    nuklear_event_harness_t harness{1280, 900};
    REQUIRE(harness.ready());
    auto& view = harness.view();
    auto& compose = view.compose;
    wormedit::ui::compose_waveform_overview_row_view_t bar_row{};
    compose.bgm_bar_reserved = true;

    compose.bgm_bar_rows = {bar_row};
    compose.bgm_bar_begin_fraction = 0.0;
    compose.bgm_bar_end_fraction = 1.0;
    compose.selected_audio_asset_id.value = 5;
    compose.waveform_overview_total_frames = 480'001;
    compose.waveform_overview_sample_rate = 48'000;

    const auto first = hover(harness, 351, 120);
    check_minimap_hover_request(first, compose);
    check_tooltip_text(harness, "Song overview");

    compose.hover_timing_valid = true;
    compose.hover_timing_source_frame = first.get().input.hover_source.frame;
    compose.hover_timing_total_frames = compose.waveform_overview_total_frames;
    compose.hover_timing_sample_rate = compose.waveform_overview_sample_rate;
    compose.hover_timing_label = "Measure 2 · beat 4 · 0:08.000";
    (void)hover(harness, 351, 120);
    check_tooltip_text(harness, "Measure 2 · beat 4 · 0:08.000", false);
    compose.hover_timing_from_minimap = first.get().input.hover_source.from_minimap;
    (void)hover(harness, 351, 120);
    check_tooltip_text(harness, "Measure 2 · beat 4 · 0:08.000");

    compose.bgm_bar_nps = {1, 3};
    const auto moved = hover(harness, 850, 120);
    CHECK(moved.get().input.hover_source.frame != first.get().input.hover_source.frame);
    check_tooltip_text(harness, "Measure 2 · beat 4 · 0:08.000");
    check_tooltip_text(harness, "3 NPS");
    compose.hover_timing_source_frame = moved.get().input.hover_source.frame;
    compose.hover_timing_label = "Measure 4 · beat 2 · 0:12.000";
    (void)hover(harness, 860, 120);
    check_tooltip_text(harness, "Measure 4 · beat 2 · 0:12.000");
    (void)hover(harness, 860, 500);
    check_tooltip_text(harness, "Measure 4 · beat 2 · 0:12.000", false);

    compose.bgm_bar_nps.clear();
    compose.hover_timing_sample_rate += 1;
    (void)hover(harness, 860, 120);
    check_tooltip_text(harness, "Measure 4 · beat 2 · 0:12.000", false);
    check_tooltip_text(harness, "Song overview");

    compose.selected_audio_asset_id.value = 0;
    const auto no_audio = hover(harness, 860, 120);
    CHECK_FALSE(no_audio.get().input.hover_source.frame_valid);
    check_tooltip_text(harness, "Song overview", false);
}

TEST_CASE("Seek bar hover uses Nuklear's padded one-third click position",
          "[unit][frontend-state][event-harness][hover-timing]") {
    nuklear_event_harness_t harness{1280, 900};
    REQUIRE(harness.ready());
    auto& view = harness.view();
    view.transport_available = true;
    view.transport_end_frame = 9'600'000;
    view.transport_sample_rate = 48'000;
    view.compose.selected_audio_asset_id.value = 12;
    constexpr float x = 430.0f;
    const auto hovered = hover(harness, x, 88);
    REQUIRE(hovered.get().input.hover_source.frame_valid);
    const std::array down{mouse_motion(x, 88), mouse_button(true, x, 88)};
    const auto clicked = harness.frame(down);
    CHECK(clicked.get().kind == WORM_UI_WORKSPACE_ACTION_TRANSPORT_SEEK);
    CHECK(clicked.get().transport.seek_frame == hovered.get().input.hover_source.frame);
}

namespace {
void check_native_toolbar(bool value, std::source_location location = std::source_location::current()) {
    INFO("Toolbar expectation at " << location.line());
    CHECK(value);
}
}

TEST_CASE("Song bar native toolbar availability controls exactly one toggle",
          "[frontend-state][event-harness][native-icon-toolbar]") {
    nuklear_event_harness_t harness{1280, 900};
    REQUIRE(harness.ready());
    const bool available = GENERATE(false, true);
    harness.view().compose.bgm_bar_available = available;
    harness.view().compose.bgm_bar_nps_available = available;
    (void)harness.frame();
    const auto* tooltip = available ? "Show song overview · Right-click overview for NPS"
                                    : "Song overview is unavailable";
    (void)harness.hover_widget(tooltip);
    const auto [x, y] = harness.widget_center(tooltip);
    if (!available)
        check_native_toolbar(harness.drawn_text().find("Song overview is unavailable") != std::string::npos);
    const std::array down{mouse_motion(x, y), mouse_button(true, x, y)};
    const auto clicked = harness.frame(down);
    const auto& action = clicked.get();
    check_native_toolbar(action.input.compose_inputs.size() == (available ? 1 : 0));
    if (available)
        check_native_toolbar(action.input.compose_inputs[0].kind == WORM_UI_COMPOSE_INPUT_BGM_BAR_TOGGLE);
    check_native_toolbar(action.compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    check_native_toolbar(action.kind == WORM_UI_WORKSPACE_ACTION_NONE);
    const std::array up{mouse_button(false, x, y)};
    const auto released = harness.frame(up);
    check_native_toolbar(released.get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    for (std::size_t index = 0; index < released.get().input.compose_inputs.size(); ++index)
        check_native_toolbar(released.get().input.compose_inputs[index].kind != WORM_UI_COMPOSE_INPUT_BGM_BAR_TOGGLE);
}
