#pragma once
#include "compose_lane_view.h"
#include "options_notification_actions.h"
#include "workspace_types.h"
#include <wormedit/core/vocabulary.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include <utility>

namespace wormedit {
enum class move_collision_policy_t : std::uint32_t;
namespace sys { struct options_runtime_t; }
} // namespace wormedit

namespace wormedit::ui {
struct options_diagnostic_view_t {
    WormUiOptionsField field{};
    std::string_view message;
    auto operator==(const options_diagnostic_view_t&) const -> bool = default;
};

struct lane_key_choice_view_t {
    std::uint16_t usage{};
    std::string label;
};
} // namespace wormedit::ui

namespace wormedit::ui {
struct external_player_definition_view_t {
    std::string_view name{};
    std::string_view path{};
    std::string_view start_arguments{};
    std::string_view here_arguments{};
    std::string_view stop_arguments{};
    auto operator==(const external_player_definition_view_t&) const -> bool = default;
};

struct options_view_t {
    bool visible{};
    std::uint64_t revision{};
    WormUiOptionsCategory category{};
    bool changed{}, can_apply{}, confirm_discard{};
    std::array<bool, WORM_UI_OPTIONS_CATEGORY_COUNT> changed_categories{};
    std::uint32_t autosave_minutes{}, recent_files_count{}, default_snap{}, ui_scale_percent{};
    std::array<std::uint32_t, 6> scroll_directions{};
    std::uint32_t playhead_anchor_percent{}, area_band_alpha{};
    wormedit::move_collision_policy_t move_collision_policy{};
    bool note_kind_palette_visible{}, lane_key_legend_visible{}, audition_on_click{}, invert_scroll_wheel{}, scrub_audio_on_scroll{};
    bool check_updates_on_startup{}, update_check_available{};
    bool confirm_unsaved_close{}, keep_pitch{}, frame_timing_overlay{}, snap_colored_grid{};
    bool reduced_motion{};
    std::uint32_t snap_grid_opacity_percent{}, field_waveform_opacity_percent{};
    bool minimap_click_moves_paused_playhead{};
    std::uint32_t keysound_budget_mib{};
    std::string_view osu_skin_directory;
    std::uint64_t rate_numerator{}, rate_denominator{};
    std::string_view output_device;
    std::uint32_t buffer_frames{}, metronome_volume{100}, accent_volume{100}, count_in_measures{}, audition_volume{100};
    std::int32_t preview_latency_ms{};
    std::vector<std::string> audio_devices;
    bool audio_output_pending{};
    std::uint32_t p1_scratch_position{}, p2_scratch_position{};
    std::string_view field_scheme, current_field_layout_key, current_field_layout_name;
    std::string_view current_layout_field_scheme;
    std::vector<wormedit::ui::compose_lane_view_t> current_field_layout_lanes;
    std::string_view theme, shortcut_profile_path;
    std::vector<external_player_definition_view_t> players;
    std::size_t selected_player{};
    std::string_view osu_path;
    std::vector<options_diagnostic_view_t> diagnostics;
    std::string_view status;
    std::vector<shortcut_row_view_t> shortcut_rows;
    bool shortcut_capturing{};
    std::string_view shortcut_capture_command_id;
    std::uint32_t default_lane_count{4};
    std::vector<std::uint16_t> default_lane_bindings;
    std::vector<lane_key_choice_view_t> lane_key_choices;

    void reset() {
        auto lanes = std::move(current_field_layout_lanes);
        auto retained_players = std::move(players);
        auto retained_diagnostics = std::move(diagnostics);
        auto shortcuts = std::move(shortcut_rows);
        auto devices = std::move(audio_devices);
        auto bindings = std::move(default_lane_bindings);
        auto keys = std::move(lane_key_choices);
        *this = {};
        current_field_layout_lanes = std::move(lanes);
        players = std::move(retained_players);
        diagnostics = std::move(retained_diagnostics);
        shortcut_rows = std::move(shortcuts);
        audio_devices = std::move(devices);
        default_lane_bindings = std::move(bindings);
        lane_key_choices = std::move(keys);
        current_field_layout_lanes.clear();
        players.clear();
        diagnostics.clear();
        shortcut_rows.clear();
        audio_devices.clear();
        default_lane_bindings.clear();
        lane_key_choices.clear();
    }
    void refill(wormedit::sys::options_runtime_t&);
    [[nodiscard]] static auto from(wormedit::sys::options_runtime_t&) -> options_view_t;
};
} // namespace wormedit::ui
