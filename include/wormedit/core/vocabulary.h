#pragma once

// Core vocabulary both sides of the frontend boundary may use (code-style.md, "Frontend
// boundary"): enums, strong IDs, rationals and small pure queries over them. Documents, history,
// indices and editor state stay out, so the frontend and C++ view types can include this alone.

#include <wormedit/core/id.h>
#include <wormedit/core/result.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace wormedit {
// Navigation is intentionally expressed independently from SDL, keyboard
// repeat settings, and the editor document. The application maps these to
// cursor actions after checking its current Compose binding.
enum class editor_navigation_action_t {
    cursor_backward,
    cursor_forward,
    page_backward,
    page_forward,
    double_page_backward,
    double_page_forward,
};

enum class editor_area_selection_mode_t {
    replace,
    add,
    toggle,
};

[[nodiscard]] constexpr auto is_editor_area_selection_mode_valid(editor_area_selection_mode_t mode)
    noexcept -> bool {
    using enum editor_area_selection_mode_t;
    return mode == replace || mode == add || mode == toggle;
}

// The geometry handles of an existing span.
enum class span_handle_t {
    begin,
    end,
    body,
};

enum class bookmark_sort_t { custom, position, name };

// Step direction along the chart's source order, independent of the scroll direction.
enum class interaction_direction_t {
    backward,
    forward,
};

// A named sound group; the song's catalog owns the list.
struct sound_group_t {
    sound_group_id_t id;
    std::string name;
    auto operator==(const sound_group_t&) const -> bool = default;
};

// Line terminator a BMS source used (or an export writes).
enum class bms_line_ending_t {
    none,
    lf,
    crlf,
    cr,
};
struct bookmark_reorder_t {
    object_id_t bookmark;
    object_id_t target;
    bool place_after{};
    bookmark_sort_t sort{bookmark_sort_t::custom};
    bool descending{};
    auto operator==(const bookmark_reorder_t&) const -> bool = default;
};

enum class project_setting_field_t { default_snap, audio_directory, visual_directory };
inline constexpr std::uint32_t maximum_default_lane_count = 10;

// A playable note can appear in the field, the player and the audio schedule.
inline constexpr std::size_t default_maximum_playable_notes = 200'000;
inline constexpr std::size_t maximum_batch_chart_metadata_charts = 256;
inline constexpr std::size_t maximum_quantization_presets = 256;
inline constexpr std::size_t maximum_external_players = 64;
inline constexpr std::size_t maximum_preference_string_bytes = 4096;
inline constexpr std::size_t maximum_project_path_bytes = 4096;
inline constexpr std::size_t maximum_recovery_destination_bytes = 511;

// Instrument color class; append only because native projects store the integer value.
enum class lane_key_color_t {
    generic, white, black, scratch, foot_pedal, free_zone,
    pms_white, pms_yellow, pms_green, pms_blue, pms_red,
};

struct signed_rational_t {
    std::int64_t numerator{};
    std::uint64_t denominator{1};

    auto operator==(const signed_rational_t&) const -> bool = default;
};

enum class note_kind_t {
    tap,
    hold,
    roll,
    invisible,
    mine,
    lift,
    fake,
};

enum class visual_event_kind_t {
    background,
    poor,
    layer,
    video,
    storyboard,
    layer2,
};

enum class resource_role_t {
    sample,
    bgm,
    bga,
    music,
    preview,
};

// How the user classifies a sound in the Sounds tab. Unspecified keeps the
// kind implied by the resource roles; it never affects exported files.
enum class sound_kind_t : std::uint8_t {
    unspecified,
    stem,
    keysound,
    sample,
};

// What moving a bar line does to the content after it. Bar-line edits are presentational by
// default, so everything keeps its song time; propagation is an explicit choice (open question 19).
enum class bar_line_time_t { keep_song_time, propagate };

enum class editor_selection_object_kind_t {
    note,
    bgm_event,
    bpm_event,
    stop_event,
    delay_event,
    warp_event,
    scroll_event,
    speed_event,
    kiai_event,
    timing_anchor,
    bga_event,
    bookmark,
    section,
    volume_event,
    sample_set_event,
    // The bar line that starts a measure, keyed by that measure's ID. The first measure has none.
    bar_line,
};

struct editor_bga_lane_descriptor_t {
    visual_event_kind_t kind;
    std::string_view label;
    std::string_view visibility_help;
};

// This order determines the visibility-mask bits. Video shares the background lane.
inline constexpr std::array editor_bga_lanes{
    editor_bga_lane_descriptor_t{visual_event_kind_t::background, "BGA",
        "Show or hide the background image/video lane"},
    editor_bga_lane_descriptor_t{visual_event_kind_t::layer, "Layer",
        "Show or hide the first overlay lane"},
    editor_bga_lane_descriptor_t{visual_event_kind_t::layer2, "Layer 2",
        "Show or hide the second overlay lane (BMS channel 0A)"},
    editor_bga_lane_descriptor_t{visual_event_kind_t::poor, "Poor (miss)",
        "Show or hide the miss/Poor image lane (used on misses during preview)"},
};
inline constexpr auto editor_bga_lane_mask_all =
    static_cast<std::uint8_t>((1U << editor_bga_lanes.size()) - 1U);
[[nodiscard]] auto editor_bga_lane_index(visual_event_kind_t kind)
    -> std::optional<std::size_t>;

enum class format_family_t {
    native_project,
    bms,
    stepmania,
    osu_mania,
    bmson,
    midi,
    quaver,
};

enum class quantization_space_t {
    standard_measure,
    authored_measure,
};

enum class quantization_tie_t {
    earlier,
    later,
    reject,
};

enum class quantization_hold_t {
    start_only,
    both_endpoints,
};

enum class text_encoding_t {
    unknown,
    ascii,
    utf8,
    cp932,
    euc_kr,
    cp949,
    windows_1252,
};

struct bms_export_settings_t {
    // For the song's own folder, such as a sabun: the files the song has keep their names and are left out.
    bool is_chart_only{};
    // Unset writes UTF-8; a chart only, the encoding it was opened in.
    std::optional<text_encoding_t> encoding;
    auto operator==(const bms_export_settings_t&) const -> bool = default;
};

struct song_document_t;
struct chart_document_t;

// The osu! difficulty settings of one difficulty, as plain decimal text. They live in its osu! format
// fields; empty means the file does not say, and osu! uses 5.
struct osu_difficulty_t {
    std::string hp_drain;
    std::string overall_difficulty;
    // The difficulty's own fields, otherwise the song's.
    [[nodiscard]] static auto from(const song_document_t& song, const chart_document_t& chart) -> osu_difficulty_t;
    // Why a value cannot be stored, or nullopt.
    [[nodiscard]] auto problem() const -> std::optional<std::string>;
    auto operator==(const osu_difficulty_t&) const -> bool = default;
};

struct osu_difficulty_edit_t {
    chart_id_t chart;
    osu_difficulty_t value;
    auto operator==(const osu_difficulty_edit_t&) const -> bool = default;
};

enum class lane_role_t {
    playable,
    scratch,
    autoplay,
    invisible,
    mine,
    free_zone,
    foot_pedal,
};

// Color class a role defines; roles without one stay generic.
[[nodiscard]] constexpr auto lane_role_key_color(lane_role_t role) noexcept -> lane_key_color_t {
    switch (role) {
    case lane_role_t::scratch: return lane_key_color_t::scratch;
    case lane_role_t::foot_pedal: return lane_key_color_t::foot_pedal;
    case lane_role_t::free_zone: return lane_key_color_t::free_zone;
    case lane_role_t::playable:
    case lane_role_t::autoplay:
    case lane_role_t::invisible:
    case lane_role_t::mine: return lane_key_color_t::generic;
    }
    return lane_key_color_t::generic;
}

// The color a lane draws with: its own class, or the class its role defines when it is generic.
[[nodiscard]] constexpr auto resolved_lane_key_color(lane_key_color_t key_color, lane_role_t role) noexcept
    -> lane_key_color_t {
    return key_color != lane_key_color_t::generic ? key_color : lane_role_key_color(role);
}

// Common skin class names, independent of the original instrument's enum spelling.
// A playable special/red column keeps its authored role; only its visual class is red.
[[nodiscard]] constexpr auto field_skin_key_class(lane_key_color_t color) noexcept -> std::string_view {
    switch (color) {
    case lane_key_color_t::white:
    case lane_key_color_t::pms_white: return "white";
    case lane_key_color_t::black:
    case lane_key_color_t::pms_blue: return "blue";
    case lane_key_color_t::pms_green: return "green";
    case lane_key_color_t::pms_yellow: return "yellow";
    case lane_key_color_t::scratch:
    case lane_key_color_t::pms_red: return "red";
    case lane_key_color_t::foot_pedal: return "foot-pedal";
    case lane_key_color_t::free_zone: return "free-zone";
    case lane_key_color_t::generic: return "generic";
    }
    return "generic";
}

enum class lane_glyph_t {
    bar,
    square,
    arrow_left,
    arrow_down,
    arrow_up,
    arrow_right,
    // Appended after the cardinal arrows so stored values keep their meaning.
    arrow_up_left,
    arrow_up_right,
    arrow_down_left,
    arrow_down_right,
    arrow_center,
};

// Whether a bookmark or section stays on its beat or at its time in the song.
enum class marker_anchor_t {
    beat,
    audio_time,
};

enum class pause_unit_t {
    seconds,
    milliseconds,
    bms_stop_ticks,
    beats,
};

enum class existing_files_policy_t {
    ask,
    replace,
    keep,
};

enum class output_destination_kind_t {
    directory,
    file,
};

enum class stepmania_profile_t {
    sm,
    ssc,
};

enum class stepmania_timing_syntax_t {
    unspecified,
    native_warps,
    legacy_negative_bpm,
    legacy_negative_stop,
};

enum class stepmania_implementation_profile_t {
    unspecified,
    stepmania_5_1,
    etterna_0_75_1,
};

struct stepmania_export_policy_t {
    stepmania_profile_t file_profile{stepmania_profile_t::ssc};
    stepmania_timing_syntax_t timing_syntax{stepmania_timing_syntax_t::native_warps};
    stepmania_implementation_profile_t implementation_profile{
        stepmania_implementation_profile_t::unspecified};
    [[nodiscard]] auto has_known_settings() const -> bool;
    [[nodiscard]] auto validate() const -> result_t<void, error_t<failure_code_t>>;
    auto operator==(const stepmania_export_policy_t&) const -> bool = default;
};

// UI-independent tabs for the song workspace. Storyboard is intentionally
// present in the navigation model while its editor is not implemented yet.
enum class workspace_tab_t : std::uint8_t {
    setup,
    metadata,
    timing,
    compose,
    storyboard,
    audio_slices,
    compare_validate,
};

inline constexpr std::size_t workspace_tab_count = 7;

enum class notification_severity_t : std::uint8_t {
    hint,
    info,
    success,
    warning,
    error,
};

enum class notification_source_t : std::uint8_t {
    document,
    edit,
    audio,
    export_,
    import_,
    recovery,
    format,
    input,
    system,
};

enum class timing_lane_kind_t {
    bpm,
    scroll,
    speed,
    stop,
    delay,
    warp,
    kiai,
    anchor,
    volume,
    sample_set,
};

enum class editor_grid_line_kind_t {
    active_snap,
    beat,
    group,
    measure,
};

enum class editor_grid_emphasis_t {
    subtle,
    normal,
    strong,
    strongest,
};

enum class player_preview_skin_t : std::uint8_t {
    neutral,
    mania,
    arrows,
    // Appended so stored values keep their meaning: plain square-cornered note heads.
    squared,
};

// Where the preview is drawn and what it shows. Layout only changes the drawing rectangle: the
// scene itself (scroll, SV, direction) is the same in every layout.
enum class player_preview_layout_t : std::uint8_t {
    floating,
    full_screen,
    // The BGA fills the window and the note field is drawn centered over it.
    focus,
};

enum class player_preview_content_t : std::uint8_t {
    play,
    bga_only,
};

// What colors notes, as in Compose: the lane's key color, the semantic layer, or the snap class.
enum class player_preview_color_view_t : std::uint8_t {
    layout,
    layers,
    snap,
};

// Which side of the note field the BGA takes in the full-screen layout.
enum class player_preview_bga_side_t : std::uint8_t {
    left,
    right,
};

// What the person chose for the preview plus the scroll direction the caller resolved for the
// chart (editor preference, else the layout's default). Converts from a skin so call sites that
// only care about the skin stay terse.
struct player_preview_settings_t {
    player_preview_skin_t skin{player_preview_skin_t::neutral};
    player_preview_layout_t layout{player_preview_layout_t::floating};
    player_preview_content_t content{player_preview_content_t::play};
    player_preview_bga_side_t bga_side{player_preview_bga_side_t::right};
    player_preview_color_view_t color_view{player_preview_color_view_t::layout};
    // Scales how many beats fit on screen (pixels per beat); 1 is the default view.
    double zoom{1.0};
    bool downscroll{};
    // The miss (poor) image and storyboard Fail/Pass sprites: a player shows them only for a miss
    // or a gauge state, and over the BGA they hide everything else.
    bool show_state_layers{true};

    static constexpr double minimum_zoom = 0.4;
    static constexpr double maximum_zoom = 16.0;
    [[nodiscard]] static constexpr auto clamp_zoom(double value) -> double {
        return !(value >= minimum_zoom) ? minimum_zoom : value > maximum_zoom ? maximum_zoom : value;
    }

    constexpr player_preview_settings_t() = default;
    constexpr player_preview_settings_t(player_preview_skin_t value) : skin(value) {}

    auto operator==(const player_preview_settings_t&) const -> bool = default;
};

enum class native_project_recovery_action_t {
    inspect_read_only,
    recover_into_session,
    save_as_new_project,
    discard,
    quarantine,
};

inline constexpr std::size_t timing_lane_kind_count = static_cast<std::size_t>(timing_lane_kind_t::sample_set) + 1;
inline constexpr std::uint16_t all_timing_lane_mask = (1U << timing_lane_kind_count) - 1;
// Sample-control columns are opt-in, including in Timing focus.
inline constexpr std::uint16_t optional_timing_lane_mask =
    (1U << static_cast<unsigned>(timing_lane_kind_t::volume)) |
    (1U << static_cast<unsigned>(timing_lane_kind_t::sample_set));
inline constexpr std::uint16_t default_timing_lane_mask = all_timing_lane_mask & ~optional_timing_lane_mask;

enum class sound_usage_kind_t : std::uint8_t {
    note,
    bgm,
    sound_channel_event,
    sound_channel_source,
};

enum class sound_usage_scope_t : std::uint8_t { resource_reference, shared_asset_reference };

enum class stage_group_t {
    none,
    left,
    right,
};

// SV and scrolls are one family: both multiply the chart's scroll events. Stored value 1 was a
// separate `scrolls` output until schema 21 folded it into `sv`; the gap keeps `speeds` stable.
enum class sv_recipe_output_t {
    sv = 0,
    speeds = 2,
};

[[nodiscard]] constexpr auto is_known_sv_recipe_output(sv_recipe_output_t output) noexcept -> bool {
    return output == sv_recipe_output_t::sv || output == sv_recipe_output_t::speeds;
}

inline constexpr std::size_t maximum_sv_recipe_postprocess_stages = 32;
inline constexpr std::size_t maximum_sv_recipe_impulses = 256;
enum class sv_recipe_postprocess_kind_t { multiply, normalize, balance_bump };
enum class sv_recipe_normalization_t { preserve_displacement, preserve_distance, preserve_average };
enum class sv_recipe_bump_solve_t { y, x };

enum class sv_recipe_lua_mode_t { pure, ordered };

enum class sv_recipe_sampling_mode_t {
    fixed,
    adaptive,
};

// What makes a recipe's curve start over. `none` runs it once across the whole range; `beats` every
// fixed length; `note_to_note` fills each gap between notes; `each_note` runs for a fixed length
// from every note.
enum class sv_recipe_repeat_kind_t { none, beats, note_to_note, each_note };

// What the speed does once a recipe's range is over. `chart_sv` returns to the chart's own value.
// `keep_last` stays at the recipe's last value until another recipe of the same output starts, the
// chart changes the speed itself, or the chart ends.
enum class sv_recipe_after_end_t { chart_sv, keep_last };

enum class sv_recipe_curve_t {
    constant,
    linear,
    exponential,
    bump,
    // The recipe's relative value is a Lua function of the position in the range, kept in
    // expression_source. Without a script backend, sampling and export report an
    // unsupported-feature diagnostic instead of guessing.
    lua_expression,
};

// Ready-made Lua curves (see sv_curve_presets.h). `custom` is the user's own source.
enum class sv_curve_preset_t { custom, wave, bounce, stutter, ramp, random, steady };

enum class note_move_conflict_t { none, occupied, out_of_lane, out_of_chart, other };

// Zoom of a chart field or a waveform.
inline constexpr double minimum_pixels_per_standard_measure = 24.0;
inline constexpr double maximum_pixels_per_standard_measure = 4096.0;
inline constexpr double default_pixels_per_standard_measure = 192.0;

} // namespace wormedit
