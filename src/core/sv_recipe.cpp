#include <wormedit/core/snap.h>
#include <wormedit/core/span_manipulation.h>
#include <wormedit/core/sv_recipe.h>
#include "id_ceiling.h"
#include "sv_recipe_bake.h"
#include "sv_recipe_composition.h"
#include "sv_recipe_curve.h"

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace wormedit {

using sv_recipe_detail::compile_sv_recipe_preview;
using sv_recipe_detail::materialize_sv_recipe;
using sv_recipe_detail::recipe_range;
using sv_recipe_detail::reject;

namespace {

struct sv_recipe_edit_t {
    const sv_recipe_edit_action_t& action;
    [[nodiscard]] auto apply(document_edit_scope_t& scope) const
        -> diagnosed_t<std::optional<std::string>>;
};

auto recipe_by_id(chart_document_t& chart, recipe_id_t id) -> sv_recipe_t* {
    const auto found = std::ranges::find(chart.sv_recipes, id, &sv_recipe_t::id);
    return found == chart.sv_recipes.end() ? nullptr : &*found;
}

auto recipe_by_id(const chart_document_t& chart, recipe_id_t id) -> const sv_recipe_t* {
    const auto found = std::ranges::find(chart.sv_recipes, id, &sv_recipe_t::id);
    return found == chart.sv_recipes.end() ? nullptr : &*found;
}

} // namespace

auto sv_recipe_draft_t::validate_target(const song_document_t& document, chart_id_t selected,
    proposal_operation_t) const -> result_t<const chart_document_t*, diagnostic_t> {
    const auto* chart = document.read_chart(selected);
    if (!chart)
        return std::unexpected(error(diagnostic_code_t::invalid_id,
            "SV recipe draft refers to an unknown chart"));
    if (existing_recipe && std::ranges::count(chart->sv_recipes, *existing_recipe, &sv_recipe_t::id) != 1)
        return std::unexpected(error(diagnostic_code_t::invalid_id,
            "SV recipe draft target is missing or ambiguous"));
    return chart;
}

auto sv_recipe_draft_t::preview_candidate() const -> sv_recipe_t {
    auto preview = candidate;
    preview.id = existing_recipe.value_or(recipe_id_t{1});
    return preview;
}

auto sv_recipe_draft_t::propose(const document_history_t& history, chart_id_t chart_id,
                           sv_recipe_t candidate, bool timing_locked) -> proposal_outcome_t<sv_recipe_draft_t> {
    proposal_outcome_t<sv_recipe_draft_t> outcome;
    auto pending = proposal_t<sv_recipe_draft_t>::from(chart_stamp_t::from(history, chart_id),
        sv_recipe_draft_t{.candidate = std::move(candidate)});
    auto& draft = pending.payload;
    if (timing_locked) {
        outcome.diagnostics.push_back(error(diagnostic_code_t::invalid_binding,
                     std::string(begin_locked_message)));
        return outcome;
    }
    const auto* chart = history.read_chart(chart_id);
    if (chart == nullptr || !chart_id) {
        outcome.diagnostics.push_back(error(diagnostic_code_t::invalid_id,
                     "SV recipe draft refers to an unknown chart"));
        return outcome;
    }
    if (chart->sv_recipes.size() >= maximum_sv_recipes_per_chart) {
        outcome.diagnostics.push_back(error(diagnostic_code_t::invalid_resolution,
                     "SV recipe insertion would exceed the per-chart cap"));
        return outcome;
    }
    // Stable IDs are assigned by the insert command only after the draft is
    // accepted. A caller-provided ID must not make a new draft look like an
    // update or reserve a durable ID during preview.
    draft.candidate.id = {};
    outcome.value = std::move(pending);
    return outcome;
}

auto sv_recipe_draft_t::propose(const document_history_t& history, chart_id_t chart_id,
                                    recipe_id_t recipe_id, bool timing_locked)
    -> proposal_outcome_t<sv_recipe_draft_t> {
    proposal_outcome_t<sv_recipe_draft_t> outcome;
    auto pending = proposal_t<sv_recipe_draft_t>::from(chart_stamp_t::from(history, chart_id),
        sv_recipe_draft_t{.existing_recipe = recipe_id});
    auto& draft = pending.payload;
    if (timing_locked) {
        outcome.diagnostics.push_back(error(diagnostic_code_t::invalid_binding,
                     std::string(begin_locked_message)));
        return outcome;
    }
    const auto* chart = history.read_chart(chart_id);
    if (chart == nullptr || !chart_id || !recipe_id) {
        outcome.diagnostics.push_back(error(diagnostic_code_t::invalid_id,
                     "SV recipe draft refers to an unknown chart or recipe"));
        return outcome;
    }
    const auto* recipe = recipe_by_id(*chart, recipe_id);
    if (recipe == nullptr ||
        std::ranges::count(chart->sv_recipes, recipe_id, &sv_recipe_t::id) != 1) {
        outcome.diagnostics.push_back(error(diagnostic_code_t::invalid_id,
                     "SV recipe draft target is missing or ambiguous"));
        return outcome;
    }
    draft.candidate = *recipe;
    outcome.value = std::move(pending);
    return outcome;
}

auto sv_recipe_draft_t::revise(proposal_revision_scope_t<chart_stamp_t>&,
    sv_recipe_t candidate) -> bool {
    auto& draft = *this;
    candidate.id = draft.existing_recipe.value_or(recipe_id_t{});
    draft.candidate = std::move(candidate);
    return true;
}

auto sv_recipe_draft_t::revise(proposal_revision_scope_t<chart_stamp_t>& scope,
    position_span_t pointer_hits, snap_grid_t snap)
    -> bool {
    auto& draft = *this;
    auto& diagnostics = scope.diagnostics();
    const auto* chart = scope.target();
    auto built_index = measure_index_t::from(*chart);
    if (!built_index) {
        diagnostics = std::move(built_index.error());
        return false;
    }
    const auto& index = *built_index;
    const auto snapped_begin = snap_span_position(*chart, index, pointer_hits.begin, snap);
    const auto snapped_end = snap_span_position(*chart, index, pointer_hits.end, snap);
    const auto begin_row = snapped_begin
        ? index.row_of(*snapped_begin, measure_chart_end_policy_t::allow) : std::nullopt;
    const auto end_row = snapped_end
        ? index.row_of(*snapped_end, measure_chart_end_policy_t::allow) : std::nullopt;
    if (!begin_row || !end_row) {
        diagnostics.push_back(error(diagnostic_code_t::invalid_resolution,
                     "SV recipe draft range cannot be represented on the active grid"));
        return false;
    }
    if (*begin_row == *end_row) {
        diagnostics.push_back(error(diagnostic_code_t::invalid_hold,
                     "SV recipe draft range must have a nonzero width"));
        return false;
    }
    const auto first_row = std::min(*begin_row, *end_row);
    const auto last_row = std::max(*begin_row, *end_row);
    const auto begin_position = index.position_at(first_row);
    const auto end_position = index.position_at(last_row, measure_chart_end_policy_t::allow);
    if (!begin_position || !end_position) {
        diagnostics.push_back(error(diagnostic_code_t::row_out_of_range,
                     "SV recipe draft range exceeds the chart grid"));
        return false;
    }
    draft.candidate.range = {*begin_position, *end_position};
    return true;
}

auto preview_sv_recipe_draft(const document_history_t& history, const proposal_t<sv_recipe_draft_t>& pending,
    std::span<const diagnostic_t> recent_diagnostics) -> sv_recipe_draft_preview_t {
    const auto& draft = pending.payload;
    sv_recipe_draft_preview_t preview{.effective_output = {.output = draft.candidate.output}};
    auto target = pending.inspect(history, recent_diagnostics);
    if (!target) {
        preview.diagnostics = std::move(target.error());
        return preview;
    }
    const auto* chart = *target;

    const auto candidate = draft.preview_candidate();
    const auto prepared = sv_recipe_prepared_t::from(*chart, candidate);
    preview.candidate_points = sv_recipe_sample_result_t::from(
        {.value = prepared.value.samples(), .diagnostics = prepared.diagnostics});
    if (!preview.candidate_points) {
        preview.diagnostics = preview.candidate_points.diagnostics;
        return preview;
    }
    preview.effective_output = sv_recipe_compilation_t::from(
        compile_sv_recipe_preview(*chart, prepared.value, draft.existing_recipe));
    preview.diagnostics = preview.effective_output.diagnostics;
    return preview;
}

auto sv_recipe_draft_t::apply(proposal_edit_scope_t<chart_stamp_t>& scope,
    const proposal_application_input_t&) -> diagnosed_t<std::optional<std::string>> {
    auto& draft = *this;
    const auto& stamp = scope.captured_stamp();
    auto candidate = draft.candidate;
    candidate.id = draft.existing_recipe.value_or(recipe_id_t{});
    const sv_recipe_edit_action_t action =
        draft.existing_recipe
            ? sv_recipe_edit_action_t{wormedit::update_edit_t<wormedit::sv_recipe_t>{
                  .chart = stamp.chart,
                  .id = *draft.existing_recipe,
                  .value = std::move(candidate)}}
            : sv_recipe_edit_action_t{wormedit::insert_edit_t<wormedit::sv_recipe_t>{
                  .chart = stamp.chart, .value = std::move(candidate)}};
    return sv_recipe_edit_t{.action = action}.apply(scope);
}

auto sv_recipe_range_drag_t::propose(const document_history_t& history, chart_id_t chart_id,
    recipe_id_t recipe_id, span_handle_t handle, local_position_t pointer_position,
    snap_grid_t snap, bool timing_locked)
    -> proposal_outcome_t<sv_recipe_range_drag_t> {
    proposal_outcome_t<sv_recipe_range_drag_t> outcome;
    proposal_t<sv_recipe_range_drag_t> pending{
        .stamp = chart_stamp_t::from(history, chart_id),
        .payload = {.recipe = recipe_id, .handle = handle,
                    .snap = snap}};
    auto& drag = pending.payload;
    if (timing_locked) {
        outcome.diagnostics.push_back(error(diagnostic_code_t::invalid_binding,
            "SV recipe range dragging is unavailable while timing is locked"));
        return outcome;
    }
    const auto* chart = history.read_chart(chart_id);
    if (!chart || !recipe_id) {
        outcome.diagnostics.push_back(error(diagnostic_code_t::invalid_id,
            "SV recipe range drag refers to an unknown chart or recipe"));
        return outcome;
    }
    const auto* recipe = recipe_by_id(*chart, recipe_id);
    if (!recipe || std::ranges::count(chart->sv_recipes, recipe_id, &sv_recipe_t::id) != 1) {
        outcome.diagnostics.push_back(error(diagnostic_code_t::invalid_id,
            "SV recipe range drag refers to a missing or ambiguous recipe"));
        return outcome;
    }
    auto built_index = measure_index_t::from(*chart);
    if (!built_index) {
        outcome.diagnostics = std::move(built_index.error());
        return outcome;
    }
    const auto& index = *built_index;
    const auto snapped = snap_span_position(*chart, index, pointer_position, snap);
    if (!snapped) {
        outcome.diagnostics.push_back(error(diagnostic_code_t::invalid_resolution,
            "SV recipe range drag pointer cannot be represented on the active grid"));
        return outcome;
    }
    drag.original_range = recipe->range;
    drag.preview_range = recipe->range;
    drag.snapped_pointer_anchor = *snapped;
    outcome.value = proposal_t<sv_recipe_range_drag_t>::from(pending.stamp, std::move(drag));
    return outcome;
}

namespace {
// The pointer row that makes the dragged edge, or either end of the dragged span, meet the nearest
// edge of another recipe. Nothing when none is close enough.
auto neighbour_target(const chart_document_t& chart, const sv_recipe_t& recipe, const measure_index_t& index,
    const sv_recipe_range_drag_t& drag, span_rows_t original, std::uint64_t anchor, std::uint64_t pointer)
    -> std::optional<std::uint64_t> {
    if (drag.magnet_rows == 0) return std::nullopt;
    std::vector<std::uint64_t> grabbed{anchor};  // an edge follows the pointer itself
    if (drag.handle == span_handle_t::body) grabbed = {original.begin, original.end};
    std::optional<std::uint64_t> nearest;
    auto nearest_distance = drag.magnet_rows;
    for (const auto& other : chart.sv_recipes) {
        const auto rows = recipe_range(other, index);
        if (!rows || !other.enabled || other.id == recipe.id || other.output != recipe.output) continue;
        for (const auto edge : {rows->begin, rows->end})
            for (const auto from : grabbed) {
                if (edge + anchor < from) continue;
                const auto target = edge + anchor - from;
                const auto distance = target < pointer ? pointer - target : target - pointer;
                if (distance > nearest_distance) continue;
                nearest = target;
                nearest_distance = distance;
            }
    }
    return nearest;
}

auto prepare_sv_recipe_range(const chart_document_t& chart, const sv_recipe_t& recipe,
    const measure_index_t& index, const sv_recipe_range_drag_t& drag,
    local_position_t pointer_position) -> diagnosed_t<std::optional<position_span_t>> {
    diagnosed_t<std::optional<position_span_t>> outcome;
    const auto snapped = snap_span_position(chart, index, pointer_position, drag.snap);
    const auto original_begin = index.row_of(drag.original_range.begin);
    const auto original_end = index.row_of(drag.original_range.end, measure_chart_end_policy_t::allow);
    const auto anchor = index.row_of(drag.snapped_pointer_anchor, measure_chart_end_policy_t::allow);
    const auto target = snapped
        ? index.row_of(*snapped, measure_chart_end_policy_t::allow) : std::nullopt;
    if (!snapped || !original_begin || !original_end || !anchor || !target) {
        outcome.diagnostics.push_back(error(diagnostic_code_t::row_out_of_range,
            "SV recipe range drag is outside the chart grid"));
        return outcome;
    }
    const span_rows_t original{*original_begin, *original_end};
    const auto pointer_row = index.row_of(pointer_position, measure_chart_end_policy_t::allow).value_or(*target);
    const auto pulled = neighbour_target(chart, recipe, index, drag, original, *anchor, pointer_row);
    auto destination = pulled.value_or(*target);
    // A whole recipe stops at the chart's ends instead of refusing to go further.
    if (drag.handle == span_handle_t::body && *anchor >= original.begin && original.end <= index.total_rows)
        destination = std::clamp(destination, *anchor - original.begin, *anchor + (index.total_rows - original.end));
    const auto manipulated = manipulate_span(original, drag.handle, *anchor, destination, index.total_rows);
    if (!manipulated) {
        outcome.diagnostics.push_back(error(diagnostic_code_t::invalid_hold,
            "SV recipe range drag cannot produce a valid interval"));
        return outcome;
    }
    const auto begin_position = index.position_at(manipulated->begin);
    const auto end_position = index.position_at(manipulated->end, measure_chart_end_policy_t::allow);
    if (!begin_position || !end_position) {
        outcome.diagnostics.push_back(error(diagnostic_code_t::row_out_of_range,
            "SV recipe range drag exceeds the chart grid"));
        return outcome;
    }
    auto replacement = recipe;
    replacement.range = {*begin_position, *end_position};
    outcome.diagnostics = validate_sv_recipe(chart, replacement);
    if (outcome.diagnostics.empty()) outcome.value = replacement.range;
    return outcome;
}
} // namespace

auto sv_recipe_range_drag_t::validate_target(const song_document_t& document, chart_id_t selected,
    proposal_operation_t operation) const -> result_t<const chart_document_t*, diagnostic_t> {
    // The numeric editor owns Apply target validation after the captured no-op check.
    if (operation == proposal_operation_t::apply) return nullptr;
    const auto* chart = document.read_chart(selected);
    if (!chart)
        return std::unexpected(error(diagnostic_code_t::invalid_id, std::string(invalid_target_message)));
    return chart;
}

auto sv_recipe_range_drag_t::is_unchanged() const noexcept -> bool {
    return preview_range == original_range;
}

auto sv_recipe_range_drag_t::revise(proposal_revision_scope_t<chart_stamp_t>& scope,
    local_position_t pointer_position) -> bool {
    auto& diagnostics = scope.diagnostics();
    const auto* chart = scope.target();
    const auto* target_recipe = recipe_by_id(*chart, recipe);
    if (!target_recipe) {
        scope.invalidate_target();
        diagnostics.push_back(error(diagnostic_code_t::invalid_id, std::string(invalid_target_message)));
        return false;
    }
    auto built_index = measure_index_t::from(*chart);
    if (!built_index) {
        diagnostics = std::move(built_index.error());
        scope.invalidate_target();
        return false;
    }
    auto prepared = prepare_sv_recipe_range(*chart, *target_recipe,
        *built_index, *this, pointer_position);
    diagnostics = std::move(prepared.diagnostics);
    if (!prepared.value) return false;
    preview_range = *prepared.value;
    return true;
}

auto sv_recipe_range_drag_t::apply(proposal_edit_scope_t<chart_stamp_t>& scope,
    const proposal_application_input_t&) -> diagnosed_t<std::optional<std::string>> {
    const sv_recipe_edit_action_t action =
        move_sv_recipe_range_action_t{scope.captured_stamp().chart, recipe, preview_range};
    return sv_recipe_edit_t{.action = action}.apply(scope);
}

namespace {

struct sv_recipe_edit_context_t {
    document_command_transaction_t& transaction;
    std::string label;
    bool changed{};

    template <typename Edit> void operator()(const Edit& edit);

};

auto editable_recipe_chart(sv_recipe_edit_context_t& context, chart_id_t id)
    -> const chart_document_t* {
    const auto chart = context.transaction.read_chart(id);
    if (!id || chart == nullptr) {
        reject(context.transaction.outcome().diagnostics, diagnostic_code_t::invalid_id,
               "SV recipe edit refers to an unknown chart");
        return nullptr;
    }
    if (chart->sv_recipes.size() > maximum_sv_recipes_per_chart) {
        reject(context.transaction.outcome().diagnostics, diagnostic_code_t::invalid_resolution,
               "selected chart exceeds the SV recipe cap");
        return nullptr;
    }
    return &*chart;
}

auto editable_recipe(sv_recipe_edit_context_t& context, const chart_document_t& chart,
                     recipe_id_t id) -> const sv_recipe_t* {
    if (!id) {
        reject(context.transaction.outcome().diagnostics, diagnostic_code_t::invalid_id,
               "SV recipe edit uses the reserved zero ID");
        return nullptr;
    }
    auto* recipe = recipe_by_id(chart, id);
    if (recipe == nullptr ||
        std::ranges::count(chart.sv_recipes, id, &sv_recipe_t::id) != 1) {
        reject(context.transaction.outcome().diagnostics, diagnostic_code_t::invalid_id,
               "SV recipe edit refers to a missing or ambiguous recipe");
        return nullptr;
    }
    return recipe;
}

auto append_recipe_validation(document_command_result_t& context,
                              const chart_document_t& chart,
                              const sv_recipe_t& recipe) -> bool {
    auto validation = validate_sv_recipe(chart, recipe);
    if (validation.empty())
        return true;
    context.diagnostics.insert(context.diagnostics.end(), validation.begin(),
                                      validation.end());
    return false;
}

void apply_recipe_operation(sv_recipe_edit_context_t& context,
                            const wormedit::insert_edit_t<wormedit::sv_recipe_t>& edit) {
    const auto* chart = editable_recipe_chart(context, edit.chart);
    if (!chart) return;
    if (chart->sv_recipes.size() >= maximum_sv_recipes_per_chart) {
        reject(context.transaction.outcome().diagnostics, diagnostic_code_t::invalid_resolution,
               "SV recipe insertion would exceed the per-chart cap");
        return;
    }
    auto recipe = edit.value;
    if (!recipe.id) {
        const auto id = context.transaction.next_recipe_id();
        if (!id) {
            reject(context.transaction.outcome().diagnostics, diagnostic_code_t::invalid_id,
                   "SV recipe ID sequence is exhausted");
            return;
        }
        recipe.id = *id;
    } else if (context.transaction.current_document().find_sv_recipe_definition(recipe.id) ||
               id_counter_t<recipe_id_t>::from(context.transaction.current_document(), recipe.id, 1).count != 0) {
        reject(context.transaction.outcome().diagnostics, diagnostic_code_t::duplicate_id,
               "SV recipe ID is already used or reserved by a shared definition");
        return;
    }
    if (!append_recipe_validation(context.transaction.outcome(), *chart, recipe)) return;
    auto* target = context.transaction.document().find_chart(edit.chart);
    target->sv_recipes.push_back(std::move(recipe));
    context.label = "Insert SV recipe";
    context.changed = true;
}

void apply_recipe_operation(sv_recipe_edit_context_t& context, chart_document_t& chart,
                            const duplicate_sv_recipe_action_t& edit) {
    const auto* source = recipe_by_id(chart, edit.id);
    const auto index = static_cast<std::size_t>(source - chart.sv_recipes.data());
    auto copy = *source;
    copy.id = {};
    copy.definition = {};
    apply_recipe_operation(context, insert_edit_t<sv_recipe_t>{.chart = edit.chart, .value = copy});
    if (!context.changed) return;
    auto& recipes = chart.sv_recipes;
    // Insert beside the source while retaining all existing recipes' relative order.
    std::rotate(recipes.begin() + static_cast<std::ptrdiff_t>(index + 1),
                recipes.end() - 1, recipes.end());
    context.label = "Duplicate SV recipe";
}

void apply_recipe_operation(sv_recipe_edit_context_t& context,
                            const wormedit::update_edit_t<wormedit::sv_recipe_t>& edit) {
    const auto* chart = editable_recipe_chart(context, edit.chart);
    if (!chart) return;
    const auto* recipe = editable_recipe(context, *chart, edit.id);
    if (!recipe) return;
    auto replacement = edit.value;
    replacement.id = edit.id;
    if (!append_recipe_validation(context.transaction.outcome(), *chart, replacement)) return;
    context.changed = *recipe != replacement;
    auto* target = context.transaction.document().find_chart(edit.chart);
    if (context.changed) {
        *recipe_by_id(*target, edit.id) = std::move(replacement);
        context.label = "Update SV recipe";
    }
}

void apply_recipe_operation(sv_recipe_edit_context_t& context, chart_document_t& chart,
                            const wormedit::delete_edit_t<wormedit::sv_recipe_t>& edit) {
    if (!recipe_by_id(chart, edit.id))
        return;
    std::erase_if(chart.sv_recipes, [&](const auto& item) { return item.id == edit.id; });
    context.label = "Delete SV recipe";
    context.changed = true;
}

void apply_recipe_operation(sv_recipe_edit_context_t& context,
                            chart_document_t& chart,
                            const reorder_sv_recipe_action_t& edit) {
    auto* recipe = recipe_by_id(chart, edit.id);
    if (!recipe)
        return;
    if (edit.new_index >= chart.sv_recipes.size()) {
        reject(context.transaction.outcome().diagnostics, diagnostic_code_t::invalid_resolution,
               "SV recipe reorder index is outside the recipe list");
        return;
    }
    const auto old_index = static_cast<std::size_t>(recipe - chart.sv_recipes.data());
    if (old_index == edit.new_index)
        return;
    auto moved = std::move(chart.sv_recipes[old_index]);
    chart.sv_recipes.erase(chart.sv_recipes.begin() + static_cast<std::ptrdiff_t>(old_index));
    chart.sv_recipes.insert(chart.sv_recipes.begin() +
                                static_cast<std::ptrdiff_t>(edit.new_index),
                            std::move(moved));
    context.label = "Reorder SV recipes";
    context.changed = true;
}

void apply_recipe_operation(sv_recipe_edit_context_t& context,
                            chart_document_t& chart,
                            const set_sv_recipe_enabled_action_t& edit) {
    auto* recipe = recipe_by_id(chart, edit.id);
    if (!recipe)
        return;
    context.changed = recipe->enabled != edit.enabled;
    if (context.changed) {
        recipe->enabled = edit.enabled;
        context.label = edit.enabled ? "Enable SV recipe" : "Disable SV recipe";
    }
}

void apply_recipe_operation(sv_recipe_edit_context_t& context,
                            const move_sv_recipe_range_action_t& edit) {
    const auto* chart = editable_recipe_chart(context, edit.chart);
    if (!chart) return;
    const auto* recipe = editable_recipe(context, *chart, edit.id);
    if (!recipe) return;
    auto replacement = *recipe;
    replacement.range = edit.range;
    if (!append_recipe_validation(context.transaction.outcome(), *chart, replacement)) return;
    context.changed = replacement.range != recipe->range;
    auto* target = context.transaction.document().find_chart(edit.chart);
    if (context.changed) {
        recipe_by_id(*target, edit.id)->range = edit.range;
        context.label = "Move SV recipe range";
    }
}

void apply_recipe_operation(sv_recipe_edit_context_t& context,
                            chart_document_t& chart,
                            const materialize_sv_recipe_action_t& edit) {
    const auto* recipe = recipe_by_id(chart, edit.id);
    if (!recipe)
        return;
    auto baked = materialize_sv_recipe(chart, *recipe);
    if (!baked.value) {
        auto& diagnostics = context.transaction.outcome().diagnostics;
        diagnostics.insert(diagnostics.end(), baked.diagnostics.begin(), baked.diagnostics.end());
        return;
    }
    chart.scrolls = std::move(baked.value->scrolls);
    chart.speeds = std::move(baked.value->speeds);
    std::erase_if(chart.sv_recipes, [&](const auto& item) { return item.id == edit.id; });
    context.label = "Materialize SV recipe";
    context.changed = true;
}

template <typename Edit>
void apply_recipe_operation(sv_recipe_edit_context_t& context, const Edit& edit) {
    const auto* source = editable_recipe_chart(context, edit.chart);
    if (!source || !editable_recipe(context, *source, edit.id)) return;
    auto* chart = context.transaction.document().find_chart(edit.chart);
    apply_recipe_operation(context, *chart, edit);
}

template <typename Edit>
void sv_recipe_edit_context_t::operator()(const Edit& edit) {
    apply_recipe_operation(*this, edit);
}

struct scoped_recipe_editor_t {
    document_command_transaction_t& transaction;

    auto change(chart_id_t chart, std::optional<object_id_t> existing, sv_recipe_t value)
        -> attempt_t<document_edit_effect_t> {
        const auto next = transaction.next_bms_program_item_id();
        value.id = recipe_id_t{existing ? existing->value : next.value_or(object_id_t{}).value};
        return transaction.stage_bms_native_edit(chart, existing,
            [&](chart_document_t& target) -> attempt_t<bms_native_edit_effect_t> {
                if (!existing && target.sv_recipes.size() >= maximum_sv_recipes_per_chart)
                    return {.diagnostics = {error(diagnostic_code_t::invalid_resolution, "Selected chart exceeds the SV recipe cap.")}};
                auto diagnostics = validate_sv_recipe(target, value);
                if (!diagnostics.empty()) return {.diagnostics = std::move(diagnostics)};
                attempt_t<bms_native_edit_effect_t> result{};
                auto& edited = result.value.emplace();
                edited.effect.changed = true;
                edited.effect.command_label = "Edit SV recipe";
                edited.event = value;
                return result;
            });
    }
    auto operator()(const insert_edit_t<sv_recipe_t>& edit) -> attempt_t<document_edit_effect_t> {
        return change(edit.chart, {}, edit.value);
    }
    auto operator()(const update_edit_t<sv_recipe_t>& edit) -> attempt_t<document_edit_effect_t> {
        return change(edit.chart, object_id_t{edit.id.value}, edit.value);
    }
    auto operator()(const delete_edit_t<sv_recipe_t>& edit) -> attempt_t<document_edit_effect_t> {
        return transaction.stage_bms_native_edit(edit.chart, object_id_t{edit.id.value},
            [](chart_document_t&) -> attempt_t<bms_native_edit_effect_t> {
                return {.value = bms_native_edit_effect_t{.effect = {.changed = true,
                    .command_label = "Delete SV recipe"}}};
            });
    }
    template<class Edit> auto operator()(const Edit& edit) -> attempt_t<document_edit_effect_t> {
        if constexpr (std::same_as<Edit, move_sv_recipe_range_action_t> ||
            std::same_as<Edit, set_sv_recipe_enabled_action_t>) {
            const auto* chart = transaction.read_chart(edit.chart);
            const auto* source = chart ? recipe_by_id(*chart, edit.id) : nullptr;
            if (!source) return {.diagnostics = {error(diagnostic_code_t::invalid_id, "Scoped recipe is unavailable.")}};
            auto value = *source;
            if constexpr (std::same_as<Edit, move_sv_recipe_range_action_t>) value.range = edit.range;
            else value.enabled = edit.enabled;
            return change(edit.chart, object_id_t{edit.id.value}, std::move(value));
        } else return {.diagnostics = {error(diagnostic_code_t::unsupported_feature,
            "Scoped recipe reorder, duplication and materialization require an explicit semantic operation.")}};
    }
};

auto sv_recipe_edit_t::apply(document_edit_scope_t& scope) const
    -> diagnosed_t<std::optional<std::string>> {
    auto& transaction = scope.transaction();
    auto& result = transaction.outcome();
    const auto chart = std::visit([](const auto& edit) { return edit.chart; }, action);
    if (transaction.has_bms_program(chart)) {
        auto staged = std::visit(scoped_recipe_editor_t{transaction}, action);
        if (!staged.value || !staged.ok()) return {.diagnostics = std::move(staged.diagnostics)};
        if (!staged.value->changed) return {};
        return {.value = std::move(staged.value->command_label)};
    }
    sv_recipe_edit_context_t context{.transaction = transaction, .label = {}, .changed = false};
    std::visit(context, action);
    if (!result.diagnostics.empty() || !context.changed) return {};
    return {.value = std::move(context.label)};
}

} // namespace

// Temporary: removed by T-637; native_chart_edit_action.h dispatches into existing transactions.
auto apply_sv_recipe_edit(document_command_transaction_t& transaction,
                          const sv_recipe_edit_action_t& action) -> document_command_result_t {
    document_edit_scope_t scope{transaction};
    return apply_proposal_edit(scope, sv_recipe_edit_t{.action = action});
}

auto apply_sv_recipe_edit(document_history_t& history,
                          const sv_recipe_edit_action_t& action) -> document_command_result_t {
    auto transaction = document_command_transaction_t(history);
    document_edit_scope_t scope{transaction};
    return apply_proposal_edit(scope, sv_recipe_edit_t{.action = action});
}

} // namespace wormedit
