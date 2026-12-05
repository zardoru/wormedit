#include "sys/app/application_command_state.h"
#include <wormedit/core/timing.h>
#include "sys/compose/actions/compose_area_actions.h"
#include "core/timing_arithmetic.h"
#include "sys/compose/actions/compose_action_context.h"
#include "sys/compose/actions/compose_action_routes.h"
#include "sys/compose/actions/compose_quantize.h"
#include "sys/compose/actions/compose_quantize_request.h"
#include <algorithm>
#include <array>
#include <ranges>
#include <utility>
#include <wormedit/core/bpm_editor.h>
#include <wormedit/core/chart_clipboard.h>
#include <wormedit/core/command.h>
#include <wormedit/core/grid.h>
#include <wormedit/core/measure_editor.h>
#include <wormedit/core/scroll_speed_editor.h>
#include <wormedit/core/snap.h>
#include <wormedit/core/sv_recipe.h>
#include <wormedit/core/virtual_canvas.h>
#include <wormedit/core/interaction_cursor_pose.h>
#include <wormedit/core/interaction_dispatch.h>

namespace wormedit::sys {
using namespace compose_action_detail;

namespace {
void clear_compose_area_range(compose_action_context_t& context) {
    auto before = editor_selection_snapshot_t::from(context.state);
    context.state.retained_selection_range.reset();
    context.state.retained_canvas_selection_range.reset();
    auto& history = context.environment.document.history;
    history.selections.record(history, std::move(before), editor_selection_snapshot_t::from(context.state));
}

struct clear_compose_area_action_t {
    auto operator==(const clear_compose_area_action_t&) const -> bool = default;
    auto validate(compose_action_context_t&) const -> std::optional<compose_action_outcome_t> {
        return std::nullopt;
    }
    auto perform(compose_action_context_t& context) const -> compose_action_outcome_t {
        clear_compose_area_range(context);
        return compose_action_outcome_t::from(
            "Selected area cleared.", notification_severity_t::hint, notification_source_t::input);
    }
};
static_assert(compose_action<clear_compose_area_action_t, compose_action_context_t>);

struct quantize_compose_selection_action_t {
    std::optional<wormedit::quantize_request_t> request;
    static auto from(const compose_action_context_t& context)
        -> quantize_compose_selection_action_t {
        return {.request = quantize_request_from_action(context.action.compose.quantize, {})};
    }
    auto validate(compose_action_context_t&) const -> std::optional<compose_action_outcome_t> {
        if (!request)
            return compose_action_outcome_t::blocked(
                "Selection quantization has invalid settings.");
        return std::nullopt;
    }
    auto perform(compose_action_context_t& context) const -> compose_action_outcome_t {
        return apply_compose_quantize_selection(context.environment.document.history, context.state,
                                                context.environment.editor.commands, *request);
    }
};
static_assert(compose_action<quantize_compose_selection_action_t, compose_action_context_t>);

auto area_position_at_row(const wormedit::measure_index_t& index, std::uint64_t row)
    -> std::optional<wormedit::local_position_t> {
    for (const auto& entry : index.entries)
        if (row >= entry.absolute_begin_row && row - entry.absolute_begin_row < entry.row_capacity)
            return wormedit::local_position_t{entry.id, row - entry.absolute_begin_row};
    return std::nullopt;
}

// A new SV recipe over the retained area: linear 1x to 2x on the generic SV output, so it is
// visible and editable straight away. Its values and sampling are edited afterwards.
struct add_sv_recipe_over_area_action_t {
    const wormedit::chart_document_t* source_chart;
    auto operator==(const add_sv_recipe_over_area_action_t&) const -> bool = default;
    auto validate(compose_action_context_t& context) const -> std::optional<compose_action_outcome_t>;
    auto perform(compose_action_context_t& context) const -> compose_action_outcome_t;
};
static_assert(compose_action<add_sv_recipe_over_area_action_t, compose_action_context_t>);

auto add_sv_recipe_over_area_action_t::validate(compose_action_context_t& context) const
    -> std::optional<compose_action_outcome_t> {
    using namespace wormedit;
    if (!context.state.retained_selection_range)
        return compose_action_outcome_t::blocked("Select an area first.");
    return std::nullopt;
}

auto add_sv_recipe_over_area_action_t::perform(compose_action_context_t& context) const
    -> compose_action_outcome_t {
    using namespace wormedit;
    const auto& chart = *source_chart;
    const auto chart_id = chart.id;
    sv_recipe_t recipe{.name = "Recipe " + std::to_string(chart.sv_recipes.size() + 1),
                       .range = *context.state.retained_selection_range,
                       .output = sv_recipe_output_t::sv,
                       .curve = sv_recipe_curve_t::linear,
                       .parameters = {.value_from = {1, 1}, .value_to = {2, 1}}};
    auto inserted = apply_sv_recipe_edit(context.environment.document.history,
                                         wormedit::insert_edit_t<wormedit::sv_recipe_t>{
                                             .chart = chart.id, .value = std::move(recipe)});
    if (inserted.applied) {
        auto& timing = context.environment.editor.commands.project.timing_recipe;
        timing.recipe_selected = context.environment.document.history.read_chart(chart_id)->sv_recipes.back().id.value;
        timing.recipe_preview.reset();
        context.environment.editor.commands.project.compose_view.compose_timing_lane_visibility_mask |=
            static_cast<std::uint8_t>(1U << static_cast<unsigned>(timing_lane_kind_t::scroll));
        return compose_action_outcome_t::from(std::move(inserted), compose_action_description_t{.success = "SV recipe added over the selected area.", .unchanged = {}, .rebind_failure = "Area action applied, but workspace rebinding failed.", .source = notification_source_t::edit, .diagnostic_policy = compose_diagnostic_feedback_policy_t::rejected_only});
    }
    return inserted.diagnostics.empty()
               ? compose_action_outcome_t::blocked("SV recipe rejected.")
               : compose_action_outcome_t::from(std::move(inserted.diagnostics),
                                                notification_source_t::edit,
                                                compose_feedback_delivery_t::first_diagnostic);
}

// A new SPEEDS event at the area start. Its transition spans the area, measured in beats (four
// per standard measure, exact), and its multiplier starts neutral so it can be edited afterwards.
struct add_speed_span_over_area_action_t {
    const wormedit::chart_document_t* source_chart;
    const wormedit::measure_index_t* source_index;
    position_span_t span{};
    std::optional<rational_t> beats{};
    auto operator==(const add_speed_span_over_area_action_t&) const -> bool = default;
    auto validate(compose_action_context_t& context) -> std::optional<compose_action_outcome_t>;
    auto perform(compose_action_context_t& context) const -> compose_action_outcome_t;
};
static_assert(compose_action<add_speed_span_over_area_action_t, compose_action_context_t>);

auto add_speed_span_over_area_action_t::validate(compose_action_context_t& context)
    -> std::optional<compose_action_outcome_t> {
    const auto& chart = *source_chart;
    const auto& measures = *source_index;

    using namespace wormedit;
    if (!context.state.retained_selection_range)
        return compose_action_outcome_t::blocked("Select an area first.");
    span = *context.state.retained_selection_range;
    const auto begin = (measures).row_of( span.begin);
    const auto end = (measures).row_of( span.end);
    if (!begin || !end || *begin >= *end || chart.divisions_per_standard_measure == 0)
        return compose_action_outcome_t::blocked("The area must cover at least one row.");
    beats = timing_arithmetic::rows_to_beat_fraction<rational_t>(
        *end - *begin, chart.divisions_per_standard_measure);
    if (!beats)
        return compose_action_outcome_t::blocked("The area duration is too large.");
    return std::nullopt;
}

auto add_speed_span_over_area_action_t::perform(compose_action_context_t& context) const
    -> compose_action_outcome_t {
    using namespace wormedit;
    const auto& chart = *source_chart;
    auto inserted =
        apply_scroll_speed_edit(context.environment.document.history,
                                wormedit::insert_edit_t<wormedit::speed_edit_value_t>{
                                    .chart = chart.id,
                                    .value = {.position = span.begin,
                                              .settings = {.multiplier = {1, 1},
                                                           .transition_beats = *beats,
                                                           .transition_is_seconds = false}}});
    if (inserted.applied)
        return compose_action_outcome_t::from(std::move(inserted), compose_action_description_t{.success = "SPEEDS span added over the selected area.", .unchanged = {}, .rebind_failure = "Area action applied, but workspace rebinding failed.", .source = notification_source_t::edit, .diagnostic_policy = compose_diagnostic_feedback_policy_t::rejected_only});
    return inserted.diagnostics.empty()
               ? compose_action_outcome_t::blocked("SPEEDS span rejected.")
               : compose_action_outcome_t::from(std::move(inserted.diagnostics),
                                                notification_source_t::edit,
                                                compose_feedback_delivery_t::first_diagnostic);
}

auto select_compose_area_contents(wormedit::document_history_t& history,
                                  const wormedit::editor_interaction_state_t& state,
                                  const wormedit::measure_index_t& index)
    -> std::optional<wormedit::editor_interaction_state_t> {
    using namespace wormedit;
    const auto* measures = &index;
    if (!state.retained_selection_range)
        return std::nullopt;
    const auto span = *state.retained_selection_range;
    const auto begin = (*measures).row_of( span.begin);
    const auto end = (*measures).row_of( span.end);
    if (!begin || !end || *begin >= *end)
        return std::nullopt;
    auto temporary = state;
    temporary.clear_object_selection();
    place_cursor_at(temporary, span.begin);
    const space_range_selection_action_t selection{editor_area_selection_mode_t::replace,
                                                   {true, true, true, true}};
    const auto started = dispatch_editor_action(history, temporary, selection);
    if (!started.accepted)
        return std::nullopt;
    const auto last = area_position_at_row(*measures, *end);
    if (!last)
        return std::nullopt;
    place_cursor_at(temporary, *last);
    const auto selected = dispatch_editor_action(history, temporary, selection);
    if (!selected.accepted)
        return std::nullopt;
    return temporary;
}

bool supported_area_contents(const wormedit::editor_interaction_state_t& selected) {
    using kind = wormedit::editor_selection_object_kind_t;
    return std::ranges::all_of(selected.selected_object_ids(), [](const auto& object) {
        return object.kind == kind::note || object.kind == kind::bgm_event;
    });
}

struct delete_compose_area_contents_action_t {
    const wormedit::measure_index_t* source_index;
    // Keep the selector's existing interaction storage through publication.
    std::optional<editor_interaction_state_t> selected{};
    auto validate(compose_action_context_t& context) -> std::optional<compose_action_outcome_t>;
    auto perform(compose_action_context_t& context) -> compose_action_outcome_t;
};
static_assert(compose_action<delete_compose_area_contents_action_t, compose_action_context_t>);

auto delete_compose_area_contents_action_t::validate(compose_action_context_t& context)
    -> std::optional<compose_action_outcome_t> {
    const auto& index = *source_index;

    using namespace wormedit;
    selected =
        select_compose_area_contents(context.environment.document.history, context.state, index);
    if (!selected)
        return compose_action_outcome_t::blocked("Select an authored area first.");
    if (!supported_area_contents(*selected))
        return compose_action_outcome_t::blocked(
            "Area deletion supports notes and BGM only; the area contains other objects.");
    return std::nullopt;
}

auto delete_compose_area_contents_action_t::perform(compose_action_context_t& context)
    -> compose_action_outcome_t {
    using namespace wormedit;
    auto result = delete_selection_all(
        context.environment.document.history, *selected,
        {.timing_locked = context.environment.editor.commands.project.timing_recipe.timing_locked});
    if (result.accepted) {
        const auto canvas_measure = selected->selected_canvas_measure;
        context.state.set_selected_objects(std::vector<editor_selection_object_t>{
            selected->selected_object_ids().begin(), selected->selected_object_ids().end()});
        context.state.selected_canvas_measure = canvas_measure;
    }
    if (!result.accepted)
        return result.diagnostics.empty()
                   ? compose_action_outcome_t::blocked("Area action rejected.")
                   : compose_action_outcome_t::from(std::move(result.diagnostics),
                                                    notification_source_t::edit,
                                                    compose_feedback_delivery_t::first_diagnostic);
    auto outcome = compose_action_outcome_t::from(
        "Selected area contents deleted.",
        result.document_changed ? notification_severity_t::success : notification_severity_t::info,
        notification_source_t::edit, result.document_changed);
    outcome.rebind_failure = "Selected area contents deleted, but workspace rebinding failed.";
    return outcome;
}

struct resize_compose_area_action_t {
    const wormedit::chart_document_t* source_chart;
    const wormedit::measure_index_t* source_index;
    WormUiComposeActionKind kind{};
    std::uint64_t begin{};
    std::uint64_t end{};
    // The original first canvas stays alive while the second canvas is built.
    std::optional<std::variant<virtual_canvas_t, diagnostic_list_t>> bounds{};
    auto validate(compose_action_context_t& context) -> std::optional<compose_action_outcome_t>;
    auto perform(compose_action_context_t& context) const -> compose_action_outcome_t;
};
static_assert(compose_action<resize_compose_area_action_t, compose_action_context_t>);

auto resize_compose_area_action_t::validate(compose_action_context_t& context)
    -> std::optional<compose_action_outcome_t> {
    const auto& chart = *source_chart;
    const auto& measures = *source_index;

    using namespace wormedit;
    kind = context.action.compose.kind;
    begin = context.action.compose.area.begin_row;
    end = context.action.compose.area.end_row;
    bounds = context.action.compose.area.is_virtual
                 ? build_virtual_canvas(chart)
                 : std::variant<virtual_canvas_t, diagnostic_list_t>{virtual_canvas_t{}};
    const auto* virtual_geometry = std::get_if<virtual_canvas_t>(&*bounds);
    const auto total = context.action.compose.area.is_virtual && virtual_geometry
                           ? virtual_geometry->total_rows
                           : measures.total_rows;
    if (begin >= total || end >= total)
        return compose_action_outcome_t::blocked("The area is outside the chart geometry.");
    if (kind == WORM_UI_COMPOSE_ACTION_AREA_RANGE_SET) {
        auto& moving = context.action.compose.area.begin_edge ? begin : end;
        const auto snapped = wormedit::snap_absolute_row(chart, moving, wormedit::edit_snap_grid(chart, context.state));
        if (!snapped)
            return compose_action_outcome_t::blocked("The active grid cannot resize this area.");
        moving = *snapped;
        if (begin > end)
            std::swap(begin, end);
    }
    if (begin >= end)
        return compose_action_outcome_t::blocked("Area edges must retain a non-empty interval.");
    return std::nullopt;
}

auto resize_compose_area_action_t::perform(compose_action_context_t& context) const
    -> compose_action_outcome_t {
    using namespace wormedit;
    const auto& chart = *source_chart;
    const auto& measures = *source_index;
    if (context.action.compose.area.is_virtual) {
        const auto canvas = build_virtual_canvas(chart);
        const auto* geometry = std::get_if<virtual_canvas_t>(&canvas);
        if (!geometry || end >= geometry->total_rows)
            return compose_action_outcome_t::blocked("The area is outside the BMS canvas.");
        context.state.retained_selection_range.reset();
        context.state.retained_canvas_selection_range = canvas_row_span_t{begin, end};
    } else {
        const auto first = area_position_at_row(measures, begin);
        const auto last = area_position_at_row(measures, end);
        if (!first || !last)
            return compose_action_outcome_t::blocked("The area is outside the authored chart.");
        context.state.retained_selection_range = position_span_t{*first, *last};
        context.state.retained_canvas_selection_range = canvas_row_span_t{begin, end};
    }
    return compose_action_outcome_t::from(
        kind == WORM_UI_COMPOSE_ACTION_AREA_RANGE_RESTORE ? "Area resize canceled."
                                                          : "Selected area resized.",
        notification_severity_t::hint, notification_source_t::input);
}

struct warp_compose_area_timing_action_t {
    const wormedit::measure_index_t* source_index{};
    auto operator==(const warp_compose_area_timing_action_t&) const -> bool = default;
    auto validate(compose_action_context_t& context) const -> std::optional<compose_action_outcome_t>;
    auto perform(compose_action_context_t& context) const -> compose_action_outcome_t;
};
static_assert(compose_action<warp_compose_area_timing_action_t, compose_action_context_t>);

auto warp_compose_area_timing_action_t::validate(compose_action_context_t& context) const
    -> std::optional<compose_action_outcome_t> {
    if (context.environment.editor.commands.project.timing_recipe.timing_locked)
        return compose_action_outcome_t::blocked("Timing is locked.");
    if (auto blocked = context.require_no_gesture("Finish the current edit before warping the area."))
        return std::move(*blocked);
    const auto& range = context.state.retained_selection_range;
    const auto& request = context.action.compose.area;
    if (!range || source_index->row_of(range->begin) != request.begin_row ||
        source_index->row_of(range->end) != request.end_row)
        return compose_action_outcome_t::blocked("The selected timing range changed.");
    return std::nullopt;
}

auto warp_compose_area_timing_action_t::perform(compose_action_context_t& context) const
    -> compose_action_outcome_t {
    const auto& request = context.action.compose.area;
    auto result = apply_bpm_range_warp(context.environment.document.history, context.state.chart,
        *context.state.retained_selection_range,
        {request.bpm_multiplier_numerator, request.bpm_multiplier_denominator}, request.bpm_warp_resize_span);
    return compose_action_outcome_t::from(std::move(result), compose_action_description_t{
        .success = "Warped the selected timing range.",
        .unchanged = "Timing is unchanged.",
        .rebind_failure = "The timing warp was applied, but workspace rebinding failed.",
        .source = notification_source_t::edit,
        .diagnostic_policy = compose_diagnostic_feedback_policy_t::rejected_only});
}

struct convert_compose_area_to_pause_action_t {
    auto operator==(const convert_compose_area_to_pause_action_t&) const -> bool = default;
    auto validate(compose_action_context_t& context) const -> std::optional<compose_action_outcome_t>;
    auto perform(compose_action_context_t& context) const -> compose_action_outcome_t;
};
static_assert(compose_action<convert_compose_area_to_pause_action_t, compose_action_context_t>);

auto convert_compose_area_to_pause_action_t::validate(compose_action_context_t& context) const
    -> std::optional<compose_action_outcome_t> {
    using namespace wormedit;
    if (context.environment.editor.commands.project.timing_recipe.timing_locked)
        return compose_action_outcome_t::blocked("Timing is locked.");
    if (auto blocked =
            context.require_no_gesture("Finish the current edit before converting the area."))
        return std::move(*blocked);
    if (!context.state.retained_selection_range)
        return compose_action_outcome_t::blocked("Select a nonempty authored row range first.");
    return std::nullopt;
}

auto convert_compose_area_to_pause_action_t::perform(compose_action_context_t& context) const
    -> compose_action_outcome_t {
    using namespace wormedit;
    const auto kind = context.action.compose.kind;
    const bool delay = kind == WORM_UI_COMPOSE_ACTION_AREA_CONVERT_TO_DELAY ||
                       kind == WORM_UI_COMPOSE_ACTION_AREA_CONVERT_TO_DELAY_RESIZE;
    const bool resize = kind == WORM_UI_COMPOSE_ACTION_AREA_CONVERT_TO_STOP_RESIZE ||
                        kind == WORM_UI_COMPOSE_ACTION_AREA_CONVERT_TO_DELAY_RESIZE;
    auto result =
        apply_measure_edit(context.environment.document.history,
                           convert_range_to_pause_action_t{
                               context.state.chart, *context.state.retained_selection_range,
                               delay ? pause_kind_t::delay : pause_kind_t::stop, resize});
    if (!result.applied)
        return result.diagnostics.empty()
                   ? compose_action_outcome_t::blocked("Area conversion rejected.")
                   : compose_action_outcome_t::from(std::move(result.diagnostics),
                                                    notification_source_t::edit,
                                                    compose_feedback_delivery_t::first_diagnostic);
    const auto* chart =
        context.environment.document.history.read_chart(context.state.chart);
    place_cursor_at(context.state, chart->pauses.back().position);
    context.state.retained_selection_range.reset();
    context.state.retained_canvas_selection_range.reset();
    context.state.selected_canvas_measure.reset();
    return compose_action_outcome_t::from(std::move(result), compose_action_description_t{.success = delay ? "Selected rows converted to Delay." : "Selected rows converted to Stop.", .unchanged = {}, .rebind_failure = "Area conversion applied, but workspace rebinding failed.", .source = notification_source_t::edit, .diagnostic_policy = compose_diagnostic_feedback_policy_t::rejected_only});
}

} // namespace

auto compose_area_delete_supported(const wormedit::chart_document_t& chart,
                                   const wormedit::measure_index_t& index,
                                   const wormedit::editor_interaction_state_t& state) -> bool {
    using namespace wormedit;
    if (!state.retained_selection_range)
        return false;
    const auto begin = (index).row_of( state.retained_selection_range->begin);
    const auto end = (index).row_of( state.retained_selection_range->end);
    if (!begin || !end || *begin >= *end)
        return false;
    const auto point_inside = [&](local_position_t position) {
        const auto row = (index).row_of( position);
        return row && *row >= *begin && *row < *end;
    };
    const auto positioned = [&](const auto& values) {
        return std::ranges::any_of(values,
                                   [&](const auto& value) { return point_inside(value.position); });
    };
    const auto span_inside = [&](position_span_t span) {
        const auto first = (index).row_of( span.begin);
        const auto last = (index).row_of( span.end);
        return first && last && *first < *end && *last >= *begin;
    };
    const auto warp = std::ranges::any_of(
        chart.warps, [&](const auto& value) { return span_inside(value.span); });
    const auto bookmark = std::ranges::any_of(chart.bookmarks, [&](const auto& value) {
        return value.position && point_inside(*value.position);
    });
    const auto section = std::ranges::any_of(chart.sections, [&](const auto& value) {
        return value.beat_span && span_inside(*value.beat_span);
    });
    return !(positioned(chart.bpms) || positioned(chart.pauses) || positioned(chart.scrolls) ||
             positioned(chart.speeds) || positioned(chart.kiai) ||
             positioned(chart.timing_anchors) || positioned(chart.bga_events) || warp || bookmark ||
             section);
}

auto compose_area_delete_supported(wormedit::document_history_t& history,
                                   const wormedit::editor_interaction_state_t& state) -> bool {
    const auto* chart = history.read_chart(state.chart);
    if (chart == nullptr)
        return false;
    const auto& measures = history.indices(chart->id)->measures;
    const auto* index = measures ? &*measures : nullptr;
    if (!index)
        return false;
    const auto selected = select_compose_area_contents(history, state, *index);
    return selected && supported_area_contents(*selected);
}

namespace compose_action_detail {

auto process_compose_area_boundary(compose_action_context_t& context)
    -> std::optional<compose_action_outcome_t> {
    if (compose_area_timing_edit(context.action.compose.kind) &&
        context.environment.document.history.document.id.value !=
            context.action.stamp.project_id.value)
        return compose_action_outcome_t::blocked(stale_action_message("Area conversion"));
    if (context.action.compose.area.clear_requested) {
        clear_compose_area_range(context);
    }
    return std::nullopt;
}

template <class Action>
auto run_routed_area_action(compose_action_context_t& context) -> compose_action_outcome_t {
    const auto* chart =
        context.environment.document.history.read_chart(context.state.chart);
    if (!chart)
        return compose_action_outcome_t::blocked("The chart is no longer available.");
    const auto& indexed = context.environment.document.history.indices(chart->id)->measures;
    const auto* measures = indexed ? &*indexed : nullptr;
    if (!measures)
        return compose_action_outcome_t::blocked("The selected area has invalid measure geometry.");
    Action action{};
    if constexpr (requires { action.source_chart = chart; })
        action.source_chart = chart;
    if constexpr (requires { action.source_index = measures; })
        action.source_index = measures;
    return run_compose_action(std::move(action), context);
}

namespace {
constexpr auto area_route_entries = std::array{
    compose_action_route_t{
        .kind = WORM_UI_COMPOSE_ACTION_AREA_RANGE_CLEAR,
        .operation = run_routed_compose_action<clear_compose_area_action_t>,
    },
    compose_action_route_t{
        .kind = WORM_UI_COMPOSE_ACTION_AREA_QUANTIZE,
        .operation = run_routed_compose_action<quantize_compose_selection_action_t>,
    },
    compose_action_route_t{
        .kind = WORM_UI_COMPOSE_ACTION_AREA_RANGE_SET,
        .operation = run_routed_area_action<resize_compose_area_action_t>,
    },
    compose_action_route_t{
        .kind = WORM_UI_COMPOSE_ACTION_AREA_RANGE_RESTORE,
        .operation = run_routed_area_action<resize_compose_area_action_t>,
    },
    compose_action_route_t{
        .kind = WORM_UI_COMPOSE_ACTION_AREA_DELETE,
        .operation = run_routed_area_action<delete_compose_area_contents_action_t>,
    },
    compose_action_route_t{
        .kind = WORM_UI_COMPOSE_ACTION_AREA_ADD_SV_RECIPE,
        .operation = run_routed_area_action<add_sv_recipe_over_area_action_t>,
    },
    compose_action_route_t{
        .kind = WORM_UI_COMPOSE_ACTION_AREA_ADD_SPEED_SPAN,
        .operation = run_routed_area_action<add_speed_span_over_area_action_t>,
    },
    compose_action_route_t{
        .kind = WORM_UI_COMPOSE_ACTION_AREA_WARP_TIMING,
        .operation = run_routed_area_action<warp_compose_area_timing_action_t>,
    },
    compose_action_route_t{
        .kind = WORM_UI_COMPOSE_ACTION_AREA_CONVERT_TO_STOP,
        .operation = run_routed_area_action<convert_compose_area_to_pause_action_t>,
    },
    compose_action_route_t{
        .kind = WORM_UI_COMPOSE_ACTION_AREA_CONVERT_TO_DELAY,
        .operation = run_routed_area_action<convert_compose_area_to_pause_action_t>,
    },
    compose_action_route_t{
        .kind = WORM_UI_COMPOSE_ACTION_AREA_CONVERT_TO_STOP_RESIZE,
        .operation = run_routed_area_action<convert_compose_area_to_pause_action_t>,
    },
    compose_action_route_t{
        .kind = WORM_UI_COMPOSE_ACTION_AREA_CONVERT_TO_DELAY_RESIZE,
        .operation = run_routed_area_action<convert_compose_area_to_pause_action_t>,
    },
};
} // namespace
static_assert(is_valid_route_module(area_route_entries));
constinit const std::span<const compose_action_route_t> compose_area_routes{area_route_entries};
} // namespace compose_action_detail
} // namespace wormedit::sys
