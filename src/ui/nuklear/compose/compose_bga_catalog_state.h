#pragma once

#include "ui/nuklear/resources/keysound_list_state.h"
#include <wormedit/core/vocabulary.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

// The Draw chip opens the BGA dock and requests a row in the captured project and chart.
// The request survives until the filtered projection and its page contain the row.
struct compose_bga_chip_reveal_t {
    wormedit::song_id_t project;
    wormedit::chart_id_t chart;
    wormedit::resource_id_t resource;
};

struct compose_bga_catalog_state_t {
    bool find_uses_open{};
    worm_ui_keysound_selection_t bga_selection;
    std::array<char, 64> bga_search{};
    std::uint8_t bga_use_filter{};
    std::size_t bga_first_row{}, bga_row_limit{32};
    bool bga_sort_by_id{};
    bool bga_renumber_confirmation_open{};
    bool bga_renumber_release_pending{};
    std::uint64_t bga_renumber_project{}, bga_renumber_chart{};
    std::uint64_t bga_renumber_revision{};
    std::vector<std::uint64_t> bga_renumber_resources;
    std::uint64_t bga_project_id{}, bga_chart_id{}, bga_revision{};
    bool bga_auto_increment_on_place{};
    bool armed_from_bga_dock{};
    bool bga_reveal_primary{};
    std::optional<compose_bga_chip_reveal_t> chip_reveal;
    std::vector<std::uint64_t> bga_advance_ids;
    bool bga_list_valid{};
    float bga_list_x{}, bga_list_y{}, bga_list_width{}, bga_list_height{};
    // The BGA rows shown last frame, kept so Ctrl+A over the list can select them.
    std::vector<std::uint64_t> bga_shown;
    // Last slot the "Next free BMP slot" command reported; the next search starts after it.
    std::size_t free_slot_cursor{};
};

// The overlap picker the canvas opens over a stacked BGA lane row.
struct compose_bga_stack_state_t {
    std::uint8_t kind{};
    bool open{};
    bool release_pending{};
    std::uint64_t project_id{};
    std::uint64_t chart_id{};
    std::uint64_t revision{};
    std::uint64_t row{};
};
