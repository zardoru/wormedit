// The SV recipes of the Compose field and inspector: stored, or with unapplied edits and the drag under way.
#include "sys/compose/views/compose_view_internal.h"

#include "sys/compose/recipe_range_drag.h"
#include "sys/compose/views/compose_hover_timing.h"
#include "ui/compose_screen_axis.h"
#include "ui/frontend/compose_recipe_form_view.h"

#include <wormedit/core/editor_axis.h>
#include <wormedit/core/interaction_queries.h>
#include <wormedit/core/sv_recipe.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <utility>

namespace wormedit::sys::compose_projection_detail {
namespace {

using timing_recipe_state_t = decltype(application_command_state_t{}.project.timing_recipe);

auto find_recipe(const chart_document_t& chart, recipe_id_t id) -> const sv_recipe_t* {
    const auto found = std::ranges::find(chart.sv_recipes, id, &sv_recipe_t::id);
    return found == chart.sv_recipes.end() ? nullptr : &*found;
}

auto preview_report(const timing_recipe_state_t& state) -> const recipe_form_report_t* {
    return state.recipe_preview ? state.recipe_preview->report() : nullptr;
}

// The edited recipe, or the last version of it that could be evaluated.
auto preview_candidate(const recipe_form_report_t& report) -> const sv_recipe_t& {
    const auto evaluated = std::ranges::find_if(report.prepared, [&](const auto& prepared) {
        return prepared.recipe().id == report.candidate.id;
    });
    return evaluated != report.prepared.end() ? evaluated->recipe() : report.candidate;
}

auto build_live_recipe_areas(const chart_document_t& chart, const measure_index_t& measures,
                             const recipe_form_report_t* report, recipe_id_t dragged, position_span_t range)
    -> recipe_areas_view_t {
    auto edited = chart;
    for (auto& recipe : edited.sv_recipes) {
        if (report && recipe.id == report->candidate.id) recipe = preview_candidate(*report);
        if (recipe.id == dragged) recipe.range = range;
    }
    const sv_recipe_prepared_scope_t scope{report ? std::span{report->prepared}
                                                  : std::span<const sv_recipe_prepared_t>{}};
    return recipe_areas_view_t::from(edited, measures, edited.sv_recipes.size());
}

void populate_recipe_entries(const chart_document_t& chart, wormedit::ui::compose_view_t& view) {
    view.recipe_entries.clear();
    for (const auto& recipe : chart.sv_recipes) {
        auto label = std::to_string(view.recipe_entries.size() + 1) + ". " + recipe.name;
        view.recipe_entries.push_back({.id = recipe.id, .label = std::move(label), .enabled = recipe.enabled});
    }
}

auto is_overlapping(const recipe_area_t& left, const recipe_area_t& right) -> bool {
    return left.output == right.output && left.begin_row < right.end_row &&
        right.begin_row < left.end_row;
}

void mark_overlapping_entries(const recipe_areas_view_t& areas, const recipe_area_t* selected,
                              wormedit::ui::compose_view_t& view) {
    if (!selected) return;
    wormedit::ui::compose_recipe_entry_view_t* last_speeds{};
    for (auto& entry : view.recipe_entries) {
        const auto* area = areas.find(entry.id);
        entry.overlaps_selection = area && (area == selected || is_overlapping(*selected, *area));
        if (!entry.overlaps_selection) continue;
        entry.summary = area->summary;
        if (area->enabled && !area->is_stepped()) last_speeds = &entry;
    }
    if (last_speeds) last_speeds->sets_transition = true;
}

// Where the stack is read: under the pointer, else at the cursor, else at its start.
auto reading_row(const compose_scene_cache_t& cache, const chart_document_t& chart,
                 const editor_interaction_view_model_t& interaction_view, bool downscroll,
                 const recipe_stack_t& stack) -> std::uint64_t {
    const auto is_inside = [&](std::uint64_t row) { return row >= stack.begin_row && row < stack.end_row; };
    const auto& measures = cache.scene.index.value()->measures;
    if (const auto pointer_y = cache.frame.reading_y_pixels) {
        const auto pointed = editor_position_at_y_pixels(chart, measures, interaction_view,
            ui::compose_source_y(*pointer_y, interaction_view.viewport_height_pixels, downscroll));
        const auto row = pointed ? measures.row_of(*pointed) : std::nullopt;
        if (row && is_inside(*row)) return *row;
    }
    const auto cursor = measures.row_of(interaction_view.cursor);
    return cursor && is_inside(*cursor) ? *cursor : stack.begin_row;
}

void populate_recipe_reading(const recipe_areas_view_t& areas, const recipe_area_t& selected, std::uint64_t row,
                             std::string place, wormedit::ui::compose_view_t& view) {
    const auto* stack = areas.stack_of(selected);
    const auto point = stack ? stack->point_at(row) : std::nullopt;
    if (!point) return;
    auto& reading = view.recipe_form->reading.emplace();
    reading.place = std::move(place);
    reading.result = stack->points[*point].value;
    if (row >= selected.begin_row && row < selected.end_row)
        reading.position = static_cast<double>(row - selected.begin_row) /
                           static_cast<double>(selected.end_row - selected.begin_row);
    double product = 1.0;
    for (const auto& area : areas.areas)
        if (area.stack == selected.stack) product *= area.factors[*point];
    const auto chart_value = product != 0.0 ? reading.result / product : 1.0;
    if (!stack->has_impulses && std::abs(chart_value - 1.0) > 1e-6) reading.chart_value = chart_value;
    for (auto& entry : view.recipe_entries) {
        const auto* area = entry.overlaps_selection ? areas.find(entry.id) : nullptr;
        if (area && area->stack == selected.stack && area->has_effect_at(row)) entry.factor = area->factors[*point];
    }
}

// The selected recipe's whole span, independent of how much of it is scrolled into view, with the
// recipes it overlaps and the result behind and over it.
struct recipe_shape_builder_t {
    const recipe_areas_view_t& areas;
    const recipe_area_t& selected;
    recipe_graph_t& graph;
    wormedit::ui::compose_recipe_form_view_t& form;

    void build() {
        const auto* stack = areas.stack_of(selected);
        if (!stack || !stack->is_combined()) return add_line(recipe_value_curve_t::from(selected), role_t::selected);
        const auto add_area = [&](const recipe_area_t& area, role_t role) {
            auto curve = recipe_value_curve_t::from(area);
            curve.scale = stack->scale;
            add_line(curve, role);
        };
        for (const auto& area : areas.areas)
            if (&area != &selected && area.stack == selected.stack) add_area(area, role_t::other);
        add_area(selected, role_t::selected);
        add_line(recipe_value_curve_t::from(*stack), role_t::result);
    }

  private:
    using role_t = wormedit::ui::compose_recipe_shape_role_t;
    void add_line(const recipe_value_curve_t& curve, role_t role) {
        const auto span = static_cast<double>(selected.end_row - selected.begin_row);
        build_recipe_graph(curve, selected.begin_row, selected.end_row, [&](std::uint64_t row) {
            return static_cast<double>(row - selected.begin_row) / span;
        }, graph);
        if (graph.points.empty()) return;
        form.shape_lines.push_back({.role = role, .first = form.shape_points.size(), .count = graph.points.size()});
        for (const auto& point : graph.points) form.shape_points.push_back({.position = point.y, .value = point.x});
        form.shape_minimum = graph.minimum;
        form.shape_maximum = graph.maximum;
    }
};

// Says what a drag newly overlaps, while it runs and after it until the selection changes.
void populate_overlap_note(const chart_document_t& chart, const measure_index_t& measures,
                           const sv_recipe_t& recipe, const std::optional<position_span_t>& dragged_range,
                           recipe_id_t dragged_over, wormedit::ui::compose_recipe_form_view_t& form) {
    std::optional<sv_recipe_overlap_t> overlap;
    if (dragged_range) {
        auto moved = recipe;
        moved.range = *dragged_range;
        overlap = new_recipe_overlap(chart, measures, recipe, moved);
    } else if (dragged_over) {
        const auto overlaps = sv_recipe_overlap_t::from(chart, measures, recipe);
        const auto found = std::ranges::find(overlaps, dragged_over, &sv_recipe_overlap_t::other);
        if (found != overlaps.end()) overlap = *found;
    }
    const auto* other = overlap ? find_recipe(chart, overlap->other) : nullptr;
    if (!other) return;
    form.overlap_note = "Multiplies with " + other->name + ", " +
        measure_beat_label(chart, measures, overlap->rows.begin) + " to " +
        measure_beat_label(chart, measures, overlap->rows.end);
    form.can_trim_overlap = overlap->trimmed.has_value() && !dragged_range;
}

// Draws the visible part of the areas and stacks into the Compose view.
struct recipe_lane_builder_t {
    frontend_workspace_view_t& flattened;
    wormedit::ui::compose_view_t& view;
    const recipe_areas_view_t& areas;
    recipe_id_t selected;
    recipe_id_t previewing;
    wormedit::editor_axis_projection_t axis;
    bool downscroll{};
    std::uint64_t first{}, last{};

    void add_area(const recipe_area_t& area);
    void add_stack(const recipe_stack_t& stack);

  private:
    struct graph_range_t { std::size_t first{}, count{}; };
    static auto lane_of(sv_recipe_output_t output) -> wormedit::timing_lane_kind_t {
        return output == wormedit::sv_recipe_output_t::speeds ? wormedit::timing_lane_kind_t::speed
                                                              : wormedit::timing_lane_kind_t::scroll;
    }
    [[nodiscard]] auto y_of(std::uint64_t row) const -> double {
        return compose_project_y(static_cast<long double>(row), axis.pixels_per_row, axis.viewport_scroll_pixels,
                                 view.viewport_height_pixels, downscroll, view.cut_axis.get());
    }
    auto add_graph(const recipe_value_curve_t& curve) -> graph_range_t {
        auto& graph = flattened.compose.timing_geometry.recipe_graph;
        build_recipe_graph(curve, first, last, [&](std::uint64_t row) { return y_of(row); }, graph);
        const graph_range_t range{view.recipe_graph_points.size(), graph.points.size()};
        for (const auto& point : graph.points) view.recipe_graph_points.push_back({point.x, point.y});
        return range;
    }
    void add_kept_value(const recipe_area_t& area, wormedit::ui::compose_recipe_area_view_t& shown) const;
};

void recipe_lane_builder_t::add_kept_value(const recipe_area_t& area,
                                           wormedit::ui::compose_recipe_area_view_t& shown) const {
    if (!area.enabled || !area.keeps_value() || !area.evaluable) return;
    auto& graph = flattened.compose.timing_geometry.recipe_graph;
    auto curve = recipe_value_curve_t::from(area);
    if (const auto* stack = areas.stack_of(area); stack && stack->is_combined()) curve.scale = stack->scale;
    build_recipe_graph(curve, area.begin_row, area.end_row, [&](std::uint64_t row) { return y_of(row); }, graph);
    shown.kept_until_y = y_of(area.effect_end_row);
    shown.kept_fraction = graph.points.back().x;
}

void recipe_lane_builder_t::add_area(const recipe_area_t& area) {
    if (std::max(area.end_row, area.effect_end_row) <= first || area.begin_row >= last) return;
    const auto begin_y = y_of(area.begin_row);
    const auto end_y = y_of(area.end_row);
    const auto height = view.viewport_height_pixels;
    const auto* stack = areas.stack_of(area);
    const bool is_stacked = stack && stack->is_combined();
    auto curve = recipe_value_curve_t::from(area);
    if (is_stacked) curve.scale = stack->scale;
    const auto graph = add_graph(curve);
    auto& label = flattened.compose.recipe_area_labels[view.recipe_areas.size()];
    label.assign(area.name);
    if (area.curve == wormedit::sv_recipe_curve_t::lua_expression) label += " (Lua)";
    if (!area.enabled) label += " (off)";
    view.recipe_areas.push_back(
        {.bounds = {0.0, std::min(begin_y, end_y), 0.0, std::max(begin_y, end_y)},
         .recipe_id = area.recipe,
         .label = label,
         .lane = lane_of(area.output),
         .curve = area.curve,
         .enabled = area.enabled,
         .selected = area.recipe == selected,
         .evaluable = area.evaluable,
         .begin_visible = begin_y >= 0.0 && begin_y <= height,
         .end_visible = end_y >= 0.0 && end_y <= height,
         .previewing = area.recipe == previewing,
         .graph_first = graph.first,
         .graph_count = graph.count,
         .stacked = is_stacked});
    add_kept_value(area, view.recipe_areas.back());
}

void recipe_lane_builder_t::add_stack(const recipe_stack_t& stack) {
    if (!stack.is_combined() || stack.end_row <= first || stack.begin_row >= last) return;
    const auto graph = add_graph(recipe_value_curve_t::from(stack));
    const auto begin_y = y_of(stack.begin_row), end_y = y_of(stack.end_row);
    const auto [low, high] = stack.scale;
    view.recipe_stacks.push_back({.bounds = {0.0, std::min(begin_y, end_y), 0.0, std::max(begin_y, end_y)},
                                  .lane = lane_of(stack.output),
                                  .graph_first = graph.first,
                                  .graph_count = graph.count,
                                  .one_fraction = high > low ? (1.0 - low) / (high - low) : 0.5});
}

// The edge the dragged recipe shares with another one of its output.
auto shared_edge_row(const recipe_areas_view_t& areas, recipe_id_t dragged) -> std::optional<std::uint64_t> {
    const auto* moved = areas.find(dragged);
    if (!moved) return std::nullopt;
    for (const auto& area : areas.areas) {
        if (&area == moved || !area.enabled || area.output != moved->output) continue;
        for (const auto edge : {moved->begin_row, moved->end_row})
            if (edge == area.begin_row || edge == area.end_row) return edge;
    }
    return std::nullopt;
}

void clear_recipe_shape(wormedit::ui::compose_recipe_form_view_t& form) {
    form.shape_points.clear();
    form.shape_lines.clear();
    form.shape_minimum = form.shape_maximum = 0.0;
    form.previewing = false;
    form.reading.reset();
    form.overlap_note.clear();
    form.can_trim_overlap = false;
}

// The recipe whose shown values are not applied yet.
auto previewed_recipe(const chart_document_t& chart, const timing_recipe_state_t& state) -> recipe_id_t {
    const auto* report = preview_report(state);
    const auto* stored = report ? find_recipe(chart, report->candidate.id) : nullptr;
    return stored && *stored != report->candidate ? stored->id : recipe_id_t{};
}

} // namespace

void refresh_live_recipe_areas(compose_scene_cache_t& cache, const wormedit::document_history_t& history,
    const wormedit::editor_interaction_state_t& state,
    const wormedit::editor_interaction_view_model_t& interaction_view, bool downscroll,
    const application_command_state_t& application_state) {
    auto& timing = cache.timing;
    timing.live_recipes.reset();
    const auto& recipes = application_state.project.timing_recipe;
    const auto* chart = history.read_chart(interaction_view.chart);
    const auto* report = preview_report(recipes);
    if (!chart || !cache.scene.index.value() || (!report && !cache.frame.recipe_drag)) return;
    compose_scene_cache_t::timing_state_t::live_recipes_key_t key{
        .stamp = chart_stamp_t::from(history, chart->id),
        .preview = report ? recipes.recipe_preview->publication_generation() : 0};
    if (cache.frame.recipe_drag && find_recipe(*chart, cache.frame.recipe_drag->recipe)) {
        const recipe_range_drag_t drag{.history = history, .state = state, .view = interaction_view,
            .is_downscroll = downscroll, .is_timing_locked = recipes.timing_locked};
        if (const auto moved = drag.propose(*cache.frame.recipe_drag); moved.value) {
            key.dragged = moved.value->payload.recipe;
            key.range = moved.value->payload.preview_range;
        }
    }
    if (!report && !key.dragged) return;
    (void)timing.live_recipe_areas.get_or_build(key, [&] {
        return build_live_recipe_areas(*chart, cache.scene.index.value()->measures, report, key.dragged, key.range);
    });
    timing.live_recipes = key;
}

void populate_compose_recipe_areas(
    frontend_workspace_view_t& flattened, const wormedit::chart_document_t& chart,
    const compose_scene_cache_t& cache,
    const wormedit::editor_interaction_view_model_t& interaction_view, wormedit::ui::compose_view_t& view,
    bool downscroll, double pixels_per_row, std::uint64_t total_rows,
    const application_command_state_t& application_state) {
    view.recipe_areas.clear();
    view.recipe_stacks.clear();
    view.recipe_graph_points.clear();
    view.recipe_snap_y_pixels.reset();
    clear_recipe_shape(*view.recipe_form);
    populate_recipe_entries(chart, view);
    const auto* areas = cache.timing.shown_recipe_areas();
    if (!areas) return;
    const auto& state = application_state.project.timing_recipe;
    const recipe_id_t selected_id{state.recipe_selected};
    const auto* selected = areas->find(selected_id);
    mark_overlapping_entries(*areas, selected, view);
    if (!(pixels_per_row > 0.0)) return;

    const auto& measures = cache.scene.index.value()->measures;
    const auto previewing = previewed_recipe(chart, state);
    const auto& live = cache.timing.live_recipes;
    const auto dragged = live ? live->dragged : recipe_id_t{};
    if (selected) {
        recipe_shape_builder_t{.areas = *areas, .selected = *selected,
            .graph = flattened.compose.timing_geometry.recipe_graph, .form = *view.recipe_form}.build();
        view.recipe_form->previewing = previewing == selected_id;
        if (const auto* stack = areas->stack_of(*selected)) {
            const auto row = reading_row(cache, chart, interaction_view, downscroll, *stack);
            populate_recipe_reading(*areas, *selected, row, measure_beat_label(chart, measures, row), view);
        }
        populate_overlap_note(chart, measures, *find_recipe(chart, selected_id),
            dragged == selected_id ? std::optional{live->range} : std::nullopt, state.dragged_over,
            *view.recipe_form);
    }
    const auto axis = wormedit::editor_axis_projection_t::from(
        interaction_view, chart.divisions_per_standard_measure);
    recipe_lane_builder_t lanes{.flattened = flattened, .view = view, .areas = *areas,
        .selected = selected_id, .previewing = previewing,
        .axis = {.pixels_per_row = pixels_per_row, .viewport_scroll_pixels = interaction_view.viewport_scroll_pixels},
        .downscroll = downscroll,
        .first = static_cast<std::uint64_t>(std::clamp(std::floor(axis.row_at_y(0, true)),
            0.0L, static_cast<long double>(total_rows))),
        .last = static_cast<std::uint64_t>(std::clamp(std::ceil(axis.row_at_y(view.viewport_height_pixels)),
            0.0L, static_cast<long double>(total_rows)))};
    flattened.compose.recipe_area_labels.resize(areas->areas.size());
    for (const auto& area : areas->areas) lanes.add_area(area);
    for (const auto& stack : areas->stacks) lanes.add_stack(stack);
    if (dragged)
        if (const auto edge = shared_edge_row(*areas, dragged))
            view.recipe_snap_y_pixels = compose_project_y(static_cast<long double>(*edge), pixels_per_row,
                interaction_view.viewport_scroll_pixels, view.viewport_height_pixels, downscroll, view.cut_axis.get());
}

} // namespace wormedit::sys::compose_projection_detail
