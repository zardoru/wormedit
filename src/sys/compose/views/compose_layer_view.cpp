#include "sys/compose/views/compose_layer_view.h"

#include "sys/app/semantic_layer_state.h"
#include "sys/compose/views/compose_layer_caches.h"
#include "ui/frontend/compose_semantic_layers_view.h"

#include <algorithm>
#include <limits>
#include <span>
#include <utility>

namespace wormedit::sys {
namespace {

void refill_semantic_layer_target_state(ui::compose_semantic_layers_view_t& view,
                                       const semantic_layer_command_state_t& state,
                                       const semantic_layer_t& layer, bool selected) {
    view.target_locked =
        view.target_locked || (selected && layer.locked);
    view.target_visible =
        view.target_visible || (selected && layer.visible);
    view.target_required_filter =
        view.target_required_filter ||
        (selected &&
         std::ranges::find(state.required_semantic_layer_filters, layer.id) !=
             state.required_semantic_layer_filters.end());
    view.target_excluded_filter =
        view.target_excluded_filter ||
        (selected &&
         std::ranges::find(state.excluded_semantic_layer_filters, layer.id) !=
             state.excluded_semantic_layer_filters.end());
}

void refill_semantic_layer_row(ui::compose_semantic_layer_view_t& target,
    semantic_layer_membership_counts_t& membership, const semantic_layer_t& layer,
    bool selected, bool assist_tick) {
    target = {.layer_id = layer.id, .name = std::move(target.name),
        .red = layer.color.red, .green = layer.color.green,
        .blue = layer.color.blue, .alpha = layer.color.alpha,
        .assigned_note_count = membership.notes[layer.id.value],
        .visible = layer.visible, .locked = layer.locked, .selected = selected,
        .assigned_bgm_count = membership.bgm[layer.id.value],
        .assist_tick_enabled = assist_tick,
        .assigned_bgm_with_sound_count = membership.bgm_with_sound[layer.id.value]};
    target.name.assign(layer.name);
}

void count_semantic_bgm_membership(semantic_layer_membership_counts_t& membership,
                                   std::span<const bgm_event_t> events) {
    for (const auto& event : events) {
        if (event.semantic_layers.empty()) ++membership.bgm[0];
        for (const auto layer : event.semantic_layers) {
            auto& count = membership.bgm[layer.value];
            if (count != std::numeric_limits<std::size_t>::max()) ++count;
            if (event.sound) ++membership.bgm_with_sound[layer.value];
        }
    }
}

void refill_note_layer_menu(ui::compose_semantic_layers_view_t::note_menu_t& menu,
                           const chart_document_t& chart, std::uint64_t revision,
                           std::uint64_t query_session_generation,
                           semantic_layer_command_state_t& state,
                           semantic_layer_query_caches_t::window_cache_t& cache) {
    auto& rows = menu.rows;
    menu.total_count = chart.semantic_layers.size();
    if (state.note_layer_menu_chart != chart.id || state.note_layer_menu_revision != revision)
        state.note_layer_menu_row_count = 0;
    if (!state.note_layer_menu_row_count) {
        rows.clear();
        return;
    }
    const auto row_limit = std::min<std::size_t>(state.note_layer_menu_row_count,
        ui::note_layer_window_limit);
    const semantic_layer_window_query_t key{{{&chart, chart.id, revision, query_session_generation},
        state.note_layer_menu_first_row, row_limit}, {}};
    const auto& window = cache.get_or_build(key, [&] {
        return semantic_layer_palette_window_t::from(chart,
            state.note_layer_menu_first_row, row_limit);
    });
    if (!window) {
        rows.clear();
        return;
    }
    rows.resize(window->layer_indices.size());
    state.note_layer_menu_first_row = window->first_row;
    menu.first_row = window->first_row;
    for (std::size_t next = 0; next < rows.size(); ++next) {
        const auto& layer = chart.semantic_layers[window->layer_indices[next]];
        auto& target = rows[next];
        target = {.layer_id = layer.id, .name = std::move(target.name),
            .red = layer.color.red, .green = layer.color.green, .blue = layer.color.blue,
            .alpha = layer.color.alpha, .visible = layer.visible, .locked = layer.locked};
        target.name.assign(layer.name);
    }
}

void refill_unlink_preview(ui::compose_semantic_layers_view_t::unlink_preview_t& preview,
                           const chart_document_t& chart, std::uint64_t revision,
                           std::uint64_t query_session_generation, std::size_t threshold,
                           semantic_layer_query_caches_t::unlink_preview_cache_t& cache) {
    preview.threshold = threshold;
    preview.threshold_limit = semantic_layer_edit_limits_t{}.maximum_chart_objects;
    preview.layer_count = preview.element_count = preview.locked_skipped = 0;
    if (threshold == 0 || threshold > preview.threshold_limit) return;
    const semantic_layer_unlink_key_t key{{&chart, chart.id, revision, query_session_generation}, threshold};
    const auto& small = cache.get_or_build(key, [&] {
        return small_semantic_layers_t::from(chart, threshold);
    });
    preview.layer_count = small.layers.size();
    preview.element_count = small.elements;
    preview.locked_skipped = small.locked_skipped;
}

} // namespace

auto semantic_layer_command_state_t::has_assist_tick(chart_id_t chart, layer_id_t layer) const -> bool {
    return layer_assist_chart == chart &&
           std::ranges::find(layer_assist_layers, layer) != layer_assist_layers.end();
}

// Projection and shortcut navigation keep their existing chart-change resets.
void semantic_layer_command_state_t::select_palette_chart(chart_id_t chart) {
    if (semantic_layer_palette_chart == chart) return;
    semantic_layer_palette_chart = chart;
    semantic_layer_first_row = 0;
    semantic_layer_name_filter.clear();
    semantic_layer_unlink_threshold = 0;
    semantic_layer_range_anchor = {};
    semantic_layer_range_target = {};
    semantic_layer_range_revision = 0;
    semantic_layer_range_ids.clear();
}

void semantic_layer_command_state_t::select_shortcut_palette_chart(chart_id_t chart) {
    if (semantic_layer_palette_chart == chart) return;
    semantic_layer_palette_chart = chart;
    semantic_layer_palette_page = 0;
}

void semantic_layer_membership_counts_t::refill(const chart_document_t& chart) {
    notes.clear();
    bgm.clear();
    bgm_with_sound.clear();
    for (const auto& measure : chart.measures) {
        for (const auto& note : measure.notes) {
            if (note.semantic_layers.empty()) ++notes[0];
            for (const auto layer : note.semantic_layers) {
                auto& count = notes[layer.value];
                count += count != std::numeric_limits<std::size_t>::max();
            }
        }
        count_semantic_bgm_membership(*this, measure.bgm_events);
    }
}

auto refill_compose_semantic_layers(
    const chart_document_t& chart, ui::compose_semantic_layers_view_t& view,
    std::uint64_t revision, std::uint64_t query_session_generation,
    semantic_layer_command_state_t& state, semantic_layer_query_caches_t& queries,
    semantic_layer_membership_counts_t& membership,
    bool membership_is_current, bool assist_available) -> bool {
    if (state.semantic_layer_filter_chart != chart.id) {
        state.semantic_layer_filter_chart = chart.id;
        state.required_semantic_layer_filters.clear();
        state.excluded_semantic_layer_filters.clear();
    }
    view.solo_active = state.effective_solo_layer(chart).has_value();
    refill_note_layer_menu(view.note_menu, chart, revision, query_session_generation, state,
                           queries.note_menu);
    // The caller checks the current binding before advancing the scene key.
    if (!membership_is_current) membership.refill(chart);
    state.select_palette_chart(chart.id);
    view.assist_available = assist_available;
    view.target_none = state.semantic_layer_target_none;
    view.unassigned_note_count = membership.notes[0];
    view.unassigned_bgm_count = membership.bgm[0];
    const auto row_limit = std::clamp<std::size_t>(state.semantic_layer_row_count,
        1, ui::semantic_layer_window_limit);
    const semantic_layer_window_query_t key{{{&chart, chart.id, revision, query_session_generation},
        state.semantic_layer_first_row, row_limit}, state.semantic_layer_name_filter};
    const auto& palette = queries.palette.get_or_build(key, [&] {
        return semantic_layer_palette_window_t::from(chart,
            state.semantic_layer_first_row, row_limit,
            state.semantic_layer_name_filter);
    });
    if (!palette) return false;
    state.semantic_layer_first_row = palette->first_row;
    view.first_row = palette->first_row;
    view.total_count = palette->total_count;
    view.catalog_count = palette->catalog_count;
    view.filter = state.semantic_layer_name_filter;
    view.range.anchor = state.semantic_layer_range_anchor;
    view.range.target = state.semantic_layer_range_target;
    view.range.revision = state.semantic_layer_range_revision;
    view.range.ids = state.semantic_layer_range_ids;
    refill_unlink_preview(view.unlink, chart, revision, query_session_generation,
                          state.semantic_layer_unlink_threshold, queries.unlink_preview);
    const auto target = std::ranges::find(chart.semantic_layers,
        state.semantic_layer_target.value_or(layer_id_t{}),
        &semantic_layer_t::id);
    if (target != chart.semantic_layers.end()) {
        view.target_row = static_cast<std::size_t>(target - chart.semantic_layers.begin());
        refill_semantic_layer_row(view.target, membership, *target, true,
            state.has_assist_tick(chart.id, target->id));
        refill_semantic_layer_target_state(view, state, *target, true);
    }
    view.rows.resize(palette->layer_indices.size());
    for (std::size_t index = 0; index < view.rows.size(); ++index) {
        const auto& layer = chart.semantic_layers[palette->layer_indices[index]];
        const auto selected = state.semantic_layer_target == layer.id;
        refill_semantic_layer_row(view.rows[index], membership, layer, selected,
            state.has_assist_tick(chart.id, layer.id));
        view.rows[index].catalog_index = palette->layer_indices[index];
        refill_semantic_layer_target_state(view, state, layer, selected);
    }
    return true;
}

} // namespace wormedit::sys
