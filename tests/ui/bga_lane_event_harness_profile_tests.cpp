#include "bga_lane_event_harness_fixture.h"
#include "nuklear_event_harness.h"
#include "ui/nuklear/compose/compose_state.h"
#include <wormedit/core/lane_profile_switch.h>

#include <catch2/catch_test_macros.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>

using namespace wormedit::test::bga_lane;
using wormedit::test::mouse_button;
using wormedit::test::mouse_motion;

namespace {
auto scroll_to_profile_and_select(nuklear_event_harness_t& harness,
                                  std::string_view profile_name, float x, float y)
    -> std::optional<std::array<workspace_action_snapshot_t, 2>> {
    auto row = harness.drawn_text_center(profile_name);
    for (int step = 0; step < 12 && !row; ++step) {
        const auto scroll = std::array{mouse_motion(x, y), mouse_wheel(-4, x, y)};
        (void)harness.frame(scroll);
        row = harness.drawn_text_center(profile_name);
    }
    if (!row) return std::nullopt;
    const auto settle_scroll = std::array{mouse_motion(x, y), mouse_wheel(-1, x, y)};
    (void)harness.frame(settle_scroll);
    row = harness.drawn_text_center(profile_name);
    if (!row) return std::nullopt;
    return click(harness, row->first, row->second);
}

using lane_profile_choices_t = decltype(wormedit::lane_profile_choices());

auto prepare_initial_profile_picker(nuklear_event_harness_t& harness)
    -> lane_profile_choices_t {
    auto& view = harness.view().compose;
    view.chart_id.value = 7;
    view.document_revision = 11;
    auto profiles = wormedit::lane_profile_choices();
    check_bga(!profiles.empty());
    view.lane_profile_names.resize(profiles.size());
    view.lane_profile_current = -1;
    for (std::size_t index = 0; index < profiles.size(); ++index)
        view.lane_profile_names[index] = profiles[index].layout.display_name;
    worm_ui_nuklear_compose_state().dock_layout.layout.show(wormedit::dock_panel_t::inspector, true);
    return profiles;
}

auto open_initial_profile_picker(nuklear_event_harness_t& harness)
    -> std::optional<std::pair<float, float>> {
    const auto initial = harness.frame();
    check_bga(initial.get().compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
    const auto section = harness.drawn_text_center("Quantize / Snap");
    REQUIRE(section);
    (void)click(harness, section->first, section->second);
    (void)harness.frame();
    const auto placeholder = harness.drawn_text_center("Choose a lane profile...");
    if (!placeholder) return std::nullopt;
    (void)click(harness, placeholder->first, placeholder->second);
    return placeholder;
}

void check_profile_action(const std::array<workspace_action_snapshot_t, 2>& selected,
                          std::uint32_t target_index) {
    const auto& pressed = selected[0].get();
    const auto& released = selected[1].get();
    check_bga(pressed.compose.kind == WORM_UI_COMPOSE_ACTION_SET_LANE_PROFILE);
    check_bga(pressed.compose.chart.lane_profile_index == target_index);
    check_bga(pressed.stamp.chart_id.value == 7);
    check_bga(pressed.stamp.document_revision == 11);
    check_bga(released.compose.kind == WORM_UI_COMPOSE_ACTION_NONE);
}
} // namespace

TEST_CASE("BGM-only lane profile picker exposes every built-in profile to the frontend",
          "[frontend-state][event-harness][lane-profile]") {
    nuklear_event_harness_t harness{1600, 900};
    REQUIRE(harness.ready());
    const auto profiles = prepare_initial_profile_picker(harness);
    const auto placeholder = open_initial_profile_picker(harness);
    REQUIRE(placeholder);
    const auto target = std::ranges::find(profiles, "bms-10k-scratchless", [](const auto& profile) {
        return std::string_view{profile.layout.profile_id};
    });
    REQUIRE(target != profiles.end());
    const auto target_index = static_cast<std::uint32_t>(target - profiles.begin());
    const auto selected = scroll_to_profile_and_select(
        harness, target->layout.display_name, placeholder->first,
        placeholder->second + 36.0f);
    REQUIRE(selected);
    check_profile_action(*selected, target_index);
}

TEST_CASE("Unrecognized key layout picker waits for a deliberate compatible profile choice",
          "[frontend-state][event-harness][lane-profile][compatible-layout]") {
    nuklear_event_harness_t harness{1600, 900};
    REQUIRE(harness.ready());
    auto& view = harness.view().compose;
    view.chart_id.value = 7;
    view.document_revision = 11;
    view.lane_profile_names.resize(1);
    view.lane_profile_current = -1;
    view.lane_profile_names[0] = "osu!mania 7K";
    worm_ui_nuklear_compose_state().dock_layout.layout.show(wormedit::dock_panel_t::inspector, true);
    const auto placeholder = open_initial_profile_picker(harness);
    REQUIRE(placeholder);
    const auto selected = scroll_to_profile_and_select(harness, "osu!mania 7K",
        placeholder->first, placeholder->second + 36.0f);
    REQUIRE(selected);
    check_profile_action(*selected, 0);
}
