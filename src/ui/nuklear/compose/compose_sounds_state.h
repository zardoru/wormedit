#pragma once

#include "ui/frontend/request_stamp.h"
#include "ui/nuklear/chrome/context_menu.h"
#include "ui/nuklear/resources/keysound_list_state.h"
#include "ui/nuklear/resources/sound_slot_batch.h"
#include <wormedit/core/bms_slot.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

// The Draw chip opens Sounds and requests a row in the captured project and chart.
// The request survives until the filtered projection and its page contain the row.
struct compose_sound_chip_reveal_t {
    wormedit::song_id_t project;
    wormedit::chart_id_t chart;
    wormedit::resource_id_t resource;
};

// The chooser result carries the WAV slot and document state captured at admission.
struct compose_sound_slot_file_t {
    wormedit::ui::request_stamp_t stamp;
    wormedit::bms_slot_t slot;
    wormedit::resource_id_t occupied_resource;
    std::string path;
};

struct compose_sounds_state_t {
    void reveal_slot(wormedit::bms_slot_t slot);

    struct keysound_filters_t {
        bool keysound_sort_by_id{};
        bool keysound_slots_mode{};
        std::uint64_t keysound_filter_project_id{};
        std::uint64_t keysound_filter_chart_id{};
        worm_ui_keysound_filter_state_t keysound_filters;
        std::unordered_map<std::uint64_t, worm_ui_keysound_filter_state_t>
            keysound_filter_states_by_project;
        std::size_t keysound_auto_first_row{};
        std::size_t keysound_auto_row_limit{64};
        std::size_t keysound_filter_layer_first{};
        auto is_popup_open() const -> bool {
            return keysound_filter_group_popup_open || keysound_layer_filter_popup_open;
        }
        bool keysound_filter_group_popup_open{};
        bool keysound_layer_filter_popup_open{};
        bool keysound_filter_release_pending{};
    } filters;

    struct keysound_slots_t {
        worm_ui_sound_slot_batch_t keysound_slot_batch;
        std::string keysound_slot_feedback;
        bool keysound_slot_confirmation_open{};
        std::uint64_t keysound_slot_confirmation_project{}, keysound_slot_confirmation_chart{};
        std::uint64_t keysound_slot_confirmation_revision{};
        std::uint64_t keysound_slot_confirmation_resource{};
        std::uint16_t keysound_slot_confirmation_number{};
        std::string keysound_slot_confirmation_path;
        bool keysound_slot_release_pending{};
        std::optional<compose_sound_slot_file_t> pending_file;
        bool keysound_renumber_confirmation_open{};
        bool keysound_renumber_release_pending{};
        std::uint64_t keysound_renumber_project{}, keysound_renumber_chart{};
        std::uint64_t keysound_renumber_revision{};
        std::vector<std::uint64_t> keysound_renumber_resources;
        [[nodiscard]] auto is_slot_review_active() const -> bool {
            return keysound_slot_confirmation_open || keysound_slot_release_pending ||
                keysound_slot_batch.open || keysound_slot_batch.commit_pending;
        }
        [[nodiscard]] auto has_pending_slot_review() const -> bool {
            return is_slot_review_active() || pending_file.has_value();
        }
        bool sound_layer_confirmation_open{};
        std::uint64_t sound_layer_confirmation_project{}, sound_layer_confirmation_chart{};
        std::uint64_t sound_layer_confirmation_revision{}, sound_layer_confirmation_layer{};
        std::vector<std::uint64_t> sound_layer_confirmation_resources;
    } slots;

    struct keysound_catalog_t {
        worm_ui_keysound_group_review_t keysound_group_review;
        // Stamp object id is the right-clicked sound. Group review dialogs also arm its
        // release latch so their closing gesture stays away from the list.
        wormedit::ui::chrome::ContextMenu keysound_group_menu{.title = "Sound group actions"};
        std::array<char, 64> keysound_slots_search{};
        std::size_t keysound_slots_first_row{};
        std::size_t keysound_slots_row_limit{64};
        std::uint16_t keysound_selected_slot{1};
        bool keysound_selected_slot_explicit{};
        std::uint64_t keysound_selected_slot_resource{};
        bool keysound_selected_slot_resource_known{};
        std::uint64_t keysound_slots_project{}, keysound_slots_chart{}, keysound_slots_revision{};
        std::uint64_t keysound_project_id{};
        worm_ui_keysound_selection_t keysound_selection;
        std::array<char, 64> keysound_search{};
        std::uint64_t keysound_chart_id{};
        std::uint64_t keysound_revision{std::numeric_limits<std::uint64_t>::max()};
        // Scratch reused across frames so a frame with thousands of rows does not allocate.
        std::vector<std::uint64_t> keysound_shown;
        std::vector<worm_ui_keysound_advance_row_t> keysound_advance_rows;
        bool armed_from_sounds_dock{};
        bool keysound_reveal_primary{};
        std::optional<compose_sound_chip_reveal_t> chip_reveal;
        std::vector<std::uint64_t> keysound_all_ids;
        std::vector<worm_ui_keysound_mask_t> keysound_masks;
    } catalog;

    struct dock_t {
        bool sounds_layers_open{};
        // The Sounds dock's selected tab; non-BMSON charts always show Sounds.
        bool sounds_dock_bmson_tab{};
        // Sounds-panel preview-on-click is distinct from editor placement audition.
        bool sounds_preview_on_click{true};
        // Window rectangle of the list (for dropped files); valid only on frames that draw it.
        bool sound_list_valid{};
        float sound_list_x{};
        float sound_list_y{};
        float sound_list_width{};
        float sound_list_height{};
    } dock;
};
