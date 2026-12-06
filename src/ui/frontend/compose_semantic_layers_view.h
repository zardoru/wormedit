#pragma once

#include <wormedit/core/vocabulary.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// A visible palette slot. The application retains stable IDs, names, and
// colors; the frontend must return the ID rather than a transient index.
namespace wormedit::ui {
struct compose_semantic_layer_view_t {
    wormedit::layer_id_t layer_id{};
    std::string name;
    uint8_t red{};
    uint8_t green{};
    uint8_t blue{};
    uint8_t alpha{};
    size_t assigned_note_count{};
    bool visible{};
    bool locked{};
    bool selected{};
    size_t assigned_bgm_count{};
    bool assist_tick_enabled{};
    // BGM events of the layer with a sound; "Delete notes in layer" keeps those.
    size_t assigned_bgm_with_sound_count{};
    // Position in the whole catalog (chart order), whatever the name filter shows.
    size_t catalog_index{};
    auto operator==(const compose_semantic_layer_view_t&) const -> bool = default;
};

// The Layers dock's inputs, the paint target the canvas and menus read, and the note menu's layer
// choices. Sys refills the rows in place; every answer describes this frame's catalog.
struct compose_semantic_layers_view_t {
    // The loaded window of the name-filtered list. `total_count` counts the matches only.
    std::vector<compose_semantic_layer_view_t> rows;
    size_t total_count{};
    size_t first_row{};
    // Whole catalog size and the active name filter.
    size_t catalog_count{};
    std::string filter;
    size_t page{};
    size_t page_count{};
    bool assist_available{};
    // An Alt/Option or armed gesture owns the canvas; layer edits wait for it.
    bool gesture_active{};

    // The paint target. `target_row` is its position in the filtered list.
    compose_semantic_layer_view_t target{};
    size_t target_row{};
    bool target_none{};
    bool target_locked{};
    bool target_visible{};
    bool target_required_filter{};
    bool target_excluded_filter{};
    bool paint_mode_active{};
    bool solo_active{};
    size_t unassigned_note_count{};
    size_t unassigned_bgm_count{};

    // "Unlink small layers" preview for the threshold being edited (zero = no dialog).
    struct unlink_preview_t {
        size_t threshold{};
        size_t layer_count{};
        size_t element_count{};
        size_t locked_skipped{};
        // Largest threshold the edit accepts; the preview is empty beyond it.
        size_t threshold_limit{};
    } unlink;

    // Answer to the last SELECT_SEMANTIC_LAYER_RANGE: the layers between the two ends within the
    // filtered list (empty when an end is missing or filtered out).
    struct range_answer_t {
        wormedit::layer_id_t anchor;
        wormedit::layer_id_t target;
        // Document revision the answer was computed at; an older answer is stale after any edit.
        uint64_t revision{};
        std::vector<wormedit::layer_id_t> ids;
    } range;

    // The note and area context menus' layer choices.
    struct note_menu_t {
        std::vector<compose_semantic_layer_view_t> rows;
        size_t first_row{};
        size_t total_count{};
    } note_menu;
};
} // namespace wormedit::ui
