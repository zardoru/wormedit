#pragma once

#include "request_stamp.h"
#include <wormedit/core/resource_vocabulary.h>
#include <wormedit/core/vocabulary.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace wormedit::ui {
struct compose_sound_group_view_t {
    wormedit::sound_group_id_t group_id{};
    std::string name;
    auto operator==(const compose_sound_group_view_t&) const -> bool = default;
};

/* A missing sound's BMS audio fallback outcome (docs/references/bms-audio-fallback.md). */
struct keysound_fallback_view_t {
    wormedit::resource_id_t resource_id{};
    wormedit::audio_fallback_outcome_t outcome{};
    std::vector<std::string> candidates;
    auto operator==(const keysound_fallback_view_t&) const -> bool = default;
};

struct compose_keysound_row_view_t {
    wormedit::resource_id_t resource_id{};
    /* BMS #WAV index such as "01", or an empty string. */
    std::string slot;
    std::string name;
    bool missing{};
    /* Bit i is set when the sound's default layers include keysound_layers[i]. */
    std::uint64_t layer_mask{};
    /* Bit i means adding keysound_layers[i] conflicts with existing note layers. */
    std::uint64_t note_layer_conflict_mask{};
    wormedit::sound_group_id_t sound_group_id{};
    wormedit::object_id_t stem_source_lane_id{};
    std::string stem_lane_name;
    std::uint64_t use_count{};
    std::string source_path;
    bool is_exported{true};
    [[nodiscard]] auto status_label(bool armed, bool typed_armed) const -> std::string_view {
        if (missing) return "missing";
        if (typed_armed) return stem_source_lane_id ? "armed stem" : "armed note";
        if (armed) return "armed";
        if (!is_exported) return "local";
        return use_count ? "ok" : "unused";
    }
    auto operator==(const compose_keysound_row_view_t&) const -> bool = default;
};
} // namespace wormedit::ui

typedef enum WormUiComposeKeysoundDisplayRowKind {
    WORM_UI_COMPOSE_KEYSOUND_GROUP_HEADER = 0,
    WORM_UI_COMPOSE_KEYSOUND_SOUND_ROW = 1,
} WormUiComposeKeysoundDisplayRowKind;

namespace wormedit::ui {
struct compose_keysound_display_row_view_t {
    WormUiComposeKeysoundDisplayRowKind kind;
    wormedit::sound_group_id_t group_id{};
    std::string group_name;
    std::size_t group_sound_count{};
    bool expanded{};
    wormedit::resource_id_t resource_id{};
    auto operator==(const compose_keysound_display_row_view_t&) const -> bool = default;
};

struct compose_keysound_advance_row_view_t {
    wormedit::resource_id_t resource_id{};
    bool missing{};
    // The section the sound is listed under (0 = Ungrouped), collapsed or not.
    wormedit::sound_group_id_t group_id{};
    auto operator==(const compose_keysound_advance_row_view_t&) const -> bool = default;
};

struct compose_keysound_selection_view_t {
    wormedit::resource_id_t resource_id{};
    wormedit::sound_group_id_t group_id{};
    std::uint64_t layer_mask{};
    std::uint64_t note_layer_conflict_mask{};
    std::string slot;
    bool missing{};
    auto operator==(const compose_keysound_selection_view_t&) const -> bool = default;
};

struct compose_sound_slot_row_view_t {
    std::uint16_t number{};
    std::string slot;
    wormedit::resource_id_t resource_id{};
    std::string name;
    std::uint64_t use_count{};
    bool missing{}, placeable{};
    std::string source_path;
    auto operator==(const compose_sound_slot_row_view_t&) const -> bool = default;
};

struct compose_keysound_layer_view_t {
    wormedit::layer_id_t layer_id{};
    std::string name;
    std::uint8_t red{};
    std::uint8_t green{};
    std::uint8_t blue{};
    std::uint8_t alpha{};
    bool locked{};
    auto operator==(const compose_keysound_layer_view_t&) const -> bool = default;
};

// The screens that show the sound list. Only Compose has a canvas to place sounds on.
enum class sound_list_host_t : std::uint8_t { compose, audio_slices };

// Sys refills the owned rows in place. The answers describe this frame's Sounds dock.
struct compose_sounds_view_t {
    request_stamp_t stamp{};
    sound_list_host_t host{sound_list_host_t::compose};
    [[nodiscard]] auto can_place() const -> bool { return host == sound_list_host_t::compose; }
    bool show_bmson_tools{};
    bool can_drag_stems{};
    // The current draw source, when it is a sound that can be revealed in the catalog.
    std::optional<resource_id_t> draw_sound_resource;

    /* Keysound listbox: every placeable sample, plus the chart layers its masks index. */
    std::vector<compose_keysound_row_view_t> keysounds;
    std::vector<compose_keysound_row_view_t> keysound_selected_rows;
    std::vector<keysound_fallback_view_t> keysound_fallbacks;
    std::vector<compose_keysound_selection_view_t> keysound_selection_rows;
    std::vector<compose_keysound_display_row_view_t> keysound_display_rows;
    /* True when section/filter projection was used, including legitimate empty windows. */
    bool keysound_section_projection_available{};
    std::size_t keysound_display_total_count{};
    std::size_t keysound_display_first_row{};
    bool keysound_primary_display_index_valid{};
    std::size_t keysound_primary_display_index{};
    wormedit::resource_id_t keysound_projected_primary_resource_id{};
    bool keysound_projected_filters_unrestricted{};
    std::vector<std::uint64_t> keysound_listed_resource_ids;
    std::vector<compose_keysound_advance_row_view_t> keysound_advance_rows;
    std::vector<std::uint64_t> keysound_all_resource_ids;
    std::vector<compose_sound_group_view_t> compose_sound_groups;
    std::size_t keysound_total_count{};
    bool keysounds_truncated{};
    std::vector<compose_keysound_layer_view_t> keysound_layers;
    std::vector<compose_keysound_layer_view_t> keysound_filter_layers;
    std::size_t keysound_filter_layer_first{};
    std::size_t keysound_filter_layer_total{};
    std::string keysound_filter_selected_layer_name;
    bool keysound_filter_selected_layer_valid{};
    bool keysounds_available{};
    std::size_t keysound_ids_used{}, keysound_ids_total{}, keysound_largest_free_run{};
    bool keysound_ids_available{};
    std::vector<compose_sound_slot_row_view_t> sound_slots;
    std::size_t sound_slot_first_row{}, sound_slot_total_matching{};
    bool sound_slots_projected{};
    std::uint16_t sound_slot_selected_number{};
    std::size_t sound_slot_selected_row{};

    void reset();
};

} // namespace wormedit::ui
