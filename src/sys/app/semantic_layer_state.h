#pragma once
#include <wormedit/core/id.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace wormedit { struct chart_document_t; }

namespace wormedit::sys {

// Session state of the semantic-layer solo, target, filters, palette and Layers panel. It is held
// as indirect_t in application_command_state_t::project_t, so only its owners include this header.
struct semantic_layer_command_state_t {
    bool semantic_layer_solo_active{};
    std::optional<wormedit::layer_id_t> semantic_layer_target;
    bool semantic_layer_target_none{};
    [[nodiscard]] auto effective_solo_layer(const wormedit::chart_document_t& chart) const
        -> std::optional<wormedit::layer_id_t>;

    [[nodiscard]] auto has_assist_tick(chart_id_t chart, layer_id_t layer) const -> bool;
    std::optional<wormedit::chart_id_t> layer_assist_chart;
    std::vector<wormedit::layer_id_t> layer_assist_layers;
    // IDs are chart-local, so filters are stamped to their owning chart.
    std::optional<wormedit::chart_id_t> semantic_layer_filter_chart;
    std::vector<wormedit::layer_id_t> required_semantic_layer_filters;
    std::vector<wormedit::layer_id_t> excluded_semantic_layer_filters;
    void select_palette_chart(wormedit::chart_id_t chart);
    void select_shortcut_palette_chart(wormedit::chart_id_t chart);

    std::optional<wormedit::chart_id_t> semantic_layer_palette_chart;
    std::size_t semantic_layer_palette_page{};
    std::size_t semantic_layer_first_row{};
    std::size_t semantic_layer_row_count{32};
    // Layers panel name filter and "Unlink small layers" threshold; both belong to
    // semantic_layer_palette_chart and reset when the chart changes.
    std::string semantic_layer_name_filter;
    std::size_t semantic_layer_unlink_threshold{};
    // Last Shift-click range (answered through the view) for the same chart.
    wormedit::layer_id_t semantic_layer_range_anchor;
    wormedit::layer_id_t semantic_layer_range_target;
    std::uint64_t semantic_layer_range_revision{};
    std::vector<wormedit::layer_id_t> semantic_layer_range_ids;
    wormedit::chart_id_t note_layer_menu_chart{};
    std::uint64_t note_layer_menu_revision{};
    std::size_t note_layer_menu_first_row{};
    std::size_t note_layer_menu_row_count{};
};

} // namespace wormedit::sys
