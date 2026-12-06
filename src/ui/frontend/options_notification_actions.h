#pragma once
#include <cstdint>
#include <string>

typedef enum WormUiOptionsCategory {
    WORM_UI_OPTIONS_GENERAL = 0, WORM_UI_OPTIONS_EDITOR, WORM_UI_OPTIONS_AUDIO,
    WORM_UI_OPTIONS_DISPLAY, WORM_UI_OPTIONS_INPUT, WORM_UI_OPTIONS_PLAYERS,
    WORM_UI_OPTIONS_CATEGORY_COUNT
} WormUiOptionsCategory;
typedef enum WormUiOptionsField {
    WORM_UI_OPTIONS_FIELD_AUTOSAVE, WORM_UI_OPTIONS_FIELD_RECENT_FILES,
    WORM_UI_OPTIONS_FIELD_SNAP, WORM_UI_OPTIONS_FIELD_RATE,
    WORM_UI_OPTIONS_FIELD_THEME, WORM_UI_OPTIONS_FIELD_SCALE,
    WORM_UI_OPTIONS_FIELD_LAYOUT, WORM_UI_OPTIONS_FIELD_SHORTCUT_PATH,
    WORM_UI_OPTIONS_FIELD_PLAYERS, WORM_UI_OPTIONS_FIELD_PAGE,
    WORM_UI_OPTIONS_FIELD_CONFIRM_CLOSE, WORM_UI_OPTIONS_FIELD_MINIMAP_CLICK,
    WORM_UI_OPTIONS_FIELD_KEEP_PITCH, WORM_UI_OPTIONS_FIELD_KEYSOUND_MEMORY, WORM_UI_OPTIONS_FIELD_TIMING_OVERLAY,
    WORM_UI_OPTIONS_FIELD_PLAYER_NAME, WORM_UI_OPTIONS_FIELD_PLAYER_PATH,
    WORM_UI_OPTIONS_FIELD_PLAYER_START, WORM_UI_OPTIONS_FIELD_PLAYER_HERE,
    WORM_UI_OPTIONS_FIELD_PLAYER_STOP, WORM_UI_OPTIONS_FIELD_PLAYER_SELECTED,
    WORM_UI_OPTIONS_FIELD_PLAYER_ADD, WORM_UI_OPTIONS_FIELD_PLAYER_REMOVE,
    WORM_UI_OPTIONS_FIELD_SCROLL_DIRECTION, WORM_UI_OPTIONS_FIELD_ANCHOR,
    WORM_UI_OPTIONS_FIELD_NOTE_PALETTE, WORM_UI_OPTIONS_FIELD_LANE_LEGEND,
    WORM_UI_OPTIONS_FIELD_AREA_ALPHA, WORM_UI_OPTIONS_FIELD_AUDITION_ON_CLICK,
    WORM_UI_OPTIONS_FIELD_MOVE_COLLISION_POLICY, WORM_UI_OPTIONS_FIELD_FIELD_SCHEME,
    WORM_UI_OPTIONS_FIELD_SNAP_COLORED_GRID, WORM_UI_OPTIONS_FIELD_SNAP_GRID_OPACITY,
    WORM_UI_OPTIONS_FIELD_INVERT_SCROLL_WHEEL, WORM_UI_OPTIONS_FIELD_SCRUB_AUDIO_ON_SCROLL,
    WORM_UI_OPTIONS_FIELD_FIELD_WAVEFORM_OPACITY,
    WORM_UI_OPTIONS_FIELD_P1_SCRATCH_POSITION, WORM_UI_OPTIONS_FIELD_P2_SCRATCH_POSITION,
    WORM_UI_OPTIONS_FIELD_LAYOUT_FIELD_SCHEME,
    WORM_UI_OPTIONS_FIELD_OSU_SKIN_DIRECTORY,
    WORM_UI_OPTIONS_FIELD_OUTPUT_DEVICE, WORM_UI_OPTIONS_FIELD_BUFFER_FRAMES,
    WORM_UI_OPTIONS_FIELD_METRONOME_VOLUME, WORM_UI_OPTIONS_FIELD_ACCENT_VOLUME,
    WORM_UI_OPTIONS_FIELD_COUNT_IN, WORM_UI_OPTIONS_FIELD_AUDITION_VOLUME,
    WORM_UI_OPTIONS_FIELD_PREVIEW_LATENCY, WORM_UI_OPTIONS_FIELD_REDUCED_MOTION,
    WORM_UI_OPTIONS_FIELD_DEFAULT_LANE_KEY, WORM_UI_OPTIONS_FIELD_DEFAULT_LANE_NUMBER_ROW,
    WORM_UI_OPTIONS_FIELD_DEFAULT_LANE_DFJK, WORM_UI_OPTIONS_FIELD_CHECK_UPDATES
} WormUiOptionsField;

typedef enum WormUiOptionsActionKind {
    WORM_UI_OPTIONS_NONE = 0, WORM_UI_OPTIONS_OPEN, WORM_UI_OPTIONS_CLOSE,
    WORM_UI_OPTIONS_SELECT_CATEGORY, WORM_UI_OPTIONS_APPLY,
    WORM_UI_OPTIONS_REVERT, WORM_UI_OPTIONS_DEFAULTS, WORM_UI_OPTIONS_EDIT_FIELD,
    WORM_UI_OPTIONS_KEEP_EDITING, WORM_UI_OPTIONS_DISCARD_AND_CLOSE,
    WORM_UI_OPTIONS_SHORTCUT_CAPTURE, WORM_UI_OPTIONS_SHORTCUT_CANCEL,
    WORM_UI_OPTIONS_REFRESH_AUDIO_DEVICES, WORM_UI_OPTIONS_SELECT_LANE_COUNT
} WormUiOptionsActionKind;
// EDIT_FIELD payload is consumed immediately; strings are bounded and owned.
namespace wormedit::ui {
/* Update check and first-run answers. */
struct updates_request_t {
    enum class kind_t { none, check_now, first_run_answer, open_download } kind{};
    // first_run_answer: the step id and the chosen value ("yes"/"no" for "updates").
    std::string step;
    std::string choice;
    auto operator==(const updates_request_t&) const -> bool = default;
};

struct options_action_t {
    WormUiOptionsActionKind kind{};
    std::uint64_t revision{};
    WormUiOptionsCategory category{};
    WormUiOptionsField field{};
    std::uint64_t integer{}, denominator{};
    std::int64_t signed_integer{};
    bool boolean{};
    std::uint32_t player_index{}, family_index{};
    std::uint32_t lane_count{}, lane_index{};
    std::string shortcut_command_id;
    std::string text;
    updates_request_t updates;
    auto operator==(const options_action_t&) const -> bool = default;
};
} // namespace wormedit::ui

typedef enum WormUiNotificationSeverity {
    WORM_UI_NOTIFICATION_HINT = 0,
    WORM_UI_NOTIFICATION_INFO,
    WORM_UI_NOTIFICATION_SUCCESS,
    WORM_UI_NOTIFICATION_WARNING,
    WORM_UI_NOTIFICATION_ERROR
} WormUiNotificationSeverity;

typedef enum WormUiNotificationProducerSource {
    WORM_UI_NOTIFICATION_PRODUCER_INPUT,
    WORM_UI_NOTIFICATION_PRODUCER_SYSTEM
} WormUiNotificationProducerSource;

typedef void (*WormUiNotificationPostCallback)(void* context, WormUiNotificationSeverity severity,
    WormUiNotificationProducerSource source, const char* message);

typedef enum WormUiNotificationTargetAvailability {
    WORM_UI_NOTIFICATION_NO_TARGET = 0,
    WORM_UI_NOTIFICATION_TARGET_POSITION,
    WORM_UI_NOTIFICATION_TARGET_NONPOSITIONAL,
    WORM_UI_NOTIFICATION_TARGET_MISSING
} WormUiNotificationTargetAvailability;

typedef enum WormUiNotificationActionKind {
    WORM_UI_NOTIFICATION_ACTION_NONE = 0,
    WORM_UI_NOTIFICATION_ACTION_DISMISS,
    WORM_UI_NOTIFICATION_ACTION_OPEN_HISTORY,
    WORM_UI_NOTIFICATION_ACTION_CLOSE_HISTORY,
    WORM_UI_NOTIFICATION_ACTION_COPY_DETAILS,
    WORM_UI_NOTIFICATION_ACTION_GO_TO,
    WORM_UI_NOTIFICATION_ACTION_DISMISS_ALL
} WormUiNotificationActionKind;

namespace wormedit::ui {
struct notification_action_t {
    WormUiNotificationActionKind kind{};
    std::uint64_t id{};
    auto operator==(const notification_action_t&) const -> bool = default;
};
} // namespace wormedit::ui

// Called by frontend producers on the UI thread; the callback copies text before
// returning and must not throw. Shutdown clears the non-owning callback.
void worm_ui_frontend_set_notification_sink(void* context, WormUiNotificationPostCallback callback);
void worm_ui_frontend_notify(WormUiNotificationSeverity severity,
    WormUiNotificationProducerSource source, const char* message);
