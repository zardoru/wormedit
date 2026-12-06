#pragma once

#include "common.h"
#include <wormedit/core/vocabulary.h>

#include <algorithm>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

typedef enum WormUiWorkspaceActionKind {
    WORM_UI_WORKSPACE_ACTION_NONE = 0,
    WORM_UI_WORKSPACE_ACTION_NEW_PROJECT,
    WORM_UI_WORKSPACE_ACTION_OPEN_FILE,
    WORM_UI_WORKSPACE_ACTION_CANCEL_BMS_ENCODING,
    WORM_UI_WORKSPACE_ACTION_CLOSE_PROJECT,
    WORM_UI_WORKSPACE_ACTION_SAVE_PROJECT,
    WORM_UI_WORKSPACE_ACTION_SWITCH_TAB,
    WORM_UI_WORKSPACE_ACTION_QUIT,
    WORM_UI_WORKSPACE_ACTION_TRANSPORT_PLAY_PAUSE,
    WORM_UI_WORKSPACE_ACTION_TRANSPORT_STOP,
    WORM_UI_WORKSPACE_ACTION_TRANSPORT_TOGGLE_METRONOME,
    WORM_UI_WORKSPACE_ACTION_TRANSPORT_SEEK,
    WORM_UI_WORKSPACE_ACTION_TRANSPORT_SET_RATE,
    WORM_UI_WORKSPACE_ACTION_TRANSPORT_SET_KEEP_PITCH,
    WORM_UI_WORKSPACE_ACTION_SELECT_AUDIO_ASSET,
    WORM_UI_WORKSPACE_ACTION_SELECT_SOUND_RESOURCE,
    WORM_UI_WORKSPACE_ACTION_SOUND_USAGE_ACTIVATE,
    WORM_UI_WORKSPACE_ACTION_BGA_USAGE_ACTIVATE,
    WORM_UI_WORKSPACE_ACTION_SELECT_VISUAL_ASSET,
    WORM_UI_WORKSPACE_ACTION_TOGGLE_PLAYER_PREVIEW,
    WORM_UI_WORKSPACE_ACTION_SET_PLAYER_PREVIEW_SETTINGS,
    WORM_UI_WORKSPACE_ACTION_NAVIGATE_PREVIOUS_MARKER,
    WORM_UI_WORKSPACE_ACTION_NAVIGATE_NEXT_MARKER,
    WORM_UI_WORKSPACE_ACTION_RECOVERY_INSPECT,
    WORM_UI_WORKSPACE_ACTION_RECOVERY_RECOVER,
    WORM_UI_WORKSPACE_ACTION_RECOVERY_SAVE_AS,
    WORM_UI_WORKSPACE_ACTION_RECOVERY_DISCARD,
    WORM_UI_WORKSPACE_ACTION_RECOVERY_QUARANTINE,
    WORM_UI_WORKSPACE_ACTION_CANCEL_AUDIO_PROJECT,
    WORM_UI_WORKSPACE_ACTION_COMPARE_SELECT_CHART,
    WORM_UI_WORKSPACE_ACTION_COMPARE_SCROLL,
    WORM_UI_WORKSPACE_ACTION_COMPARE_DIAGNOSTIC_JUMP,
    /* The native picker returned a chart file for the chart import dialog (project_path). */
    WORM_UI_WORKSPACE_ACTION_IMPORT_CHART_FILE,
} WormUiWorkspaceActionKind;

typedef enum WormUiWorkspaceTab {
    WORM_UI_WORKSPACE_TAB_SETUP = 0,
    WORM_UI_WORKSPACE_TAB_METADATA,
    WORM_UI_WORKSPACE_TAB_TIMING,
    WORM_UI_WORKSPACE_TAB_COMPOSE,
    WORM_UI_WORKSPACE_TAB_STORYBOARD,
    WORM_UI_WORKSPACE_TAB_AUDIO_SLICES,
    WORM_UI_WORKSPACE_TAB_COMPARE_VALIDATE,
} WormUiWorkspaceTab;

namespace wormedit::ui {
struct compose_view_t;
struct workspace_view_t;
}

enum class new_project_lane_role_t {
    playable,
    scratch,
    autoplay,
    invisible,
    mine,
    free_zone,
    foot_pedal,
};

struct new_project_layout_entry_view_t {
    std::string_view id;
    std::string_view label;
    std::string_view game;
    std::string_view lane_shape;
    std::string_view variant;
    std::vector<new_project_lane_role_t> preview_lane_roles;
};

struct new_project_layout_catalog_view_t {
    std::span<const new_project_layout_entry_view_t> entries;

    [[nodiscard]] auto find(std::string_view id) const -> const new_project_layout_entry_view_t* {
        for (const auto& entry : entries)
            if (entry.id == id)
                return &entry;
        return nullptr;
    }
};

typedef enum WormUiCloseDecision {
    WORM_UI_CLOSE_NONE = 0, WORM_UI_CLOSE_CANCEL, WORM_UI_CLOSE_DISCARD, WORM_UI_CLOSE_SAVE
} WormUiCloseDecision;
namespace wormedit::ui {

struct close_confirmation_view_t {
    bool visible, application, has_native_path;
    wormedit::song_id_t project_id;
    uint64_t revision;
    std::string_view status_text;

    auto operator==(const close_confirmation_view_t&) const -> bool = default;
};
struct compare_chart_view_t {
    wormedit::chart_id_t id;
    std::string_view label;

    auto operator==(const compare_chart_view_t&) const -> bool = default;
};
struct compare_diagnostic_view_t {
    std::string_view label;
    uint64_t row{};
    wormedit::measure_id_t measure;
    bool has_row{};

    auto operator==(const compare_diagnostic_view_t&) const -> bool = default;
};
struct compare_view_t {
    bool visible{};
    bool has_two_difficulties{};
    wormedit::chart_id_t first_chart_id, second_chart_id;
    std::string_view first_difficulty, second_difficulty;
    const wormedit::ui::compose_view_t* first_pane{};
    const wormedit::ui::compose_view_t* second_pane{};
    std::vector<compare_chart_view_t> charts;
    double scroll_pixels{};
    std::vector<compare_diagnostic_view_t> diagnostics;
    wormedit::chart_id_t diagnostic_chart_id;

    auto operator==(const compare_view_t&) const -> bool = default;
};

// Input & shortcuts rows: one per registry command, at most the registry's command cap.
struct shortcut_row_view_t {
    std::string_view command_id, label, chord;
    bool conflict{};
    auto operator==(const shortcut_row_view_t&) const -> bool = default;
};

struct menu_command_view_t {
    std::string_view id;
    std::string_view label;
    std::string_view shortcut;
    bool enabled;
    bool checked;

    auto operator==(const menu_command_view_t&) const -> bool = default;
};

struct recent_file_view_t {
    std::string_view label;
    std::string_view path;

    auto operator==(const recent_file_view_t&) const -> bool = default;
};

struct command_menu_row_view_t {
    std::string_view id;
    std::string_view label;
    std::string_view shortcut; /* platform chord text; empty when the command has no key */
    bool enabled;

    auto operator==(const command_menu_row_view_t&) const -> bool = default;
};

} // namespace wormedit::ui
