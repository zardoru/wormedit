#include "sys/compose/actions/compose_layer_actions.h"

#include "sys/app/semantic_layer_state.h"
#include "sys/compose/actions/compose_action_routes.h"
#include "sys/compose/compose_semantic_layer_commands.h"
#include "sys/compose/input/compose_input.h"

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <unordered_set>
#include <utility>
#include <vector>

namespace wormedit::sys::compose_action_detail {
namespace {

auto catalog_semantic_layer_by_id(const wormedit::chart_document_t& chart,
                                  wormedit::layer_id_t id)
    -> const wormedit::semantic_layer_t* {
    const auto found = std::ranges::find(chart.semantic_layers, id, &wormedit::semantic_layer_t::id);
    return found == chart.semantic_layers.end() ? nullptr : &*found;
}

struct assign_compose_layer_target_action_t {
    bool none{};
    layer_id_t target{};
    auto operator==(const assign_compose_layer_target_action_t&) const -> bool = default;
    auto validate(compose_action_context_t& context) const -> std::optional<compose_action_outcome_t>;
    auto perform(compose_action_context_t& context) const -> compose_action_outcome_t;
};
static_assert(compose_action<assign_compose_layer_target_action_t, compose_action_context_t>);

auto assign_compose_layer_target_action_t::validate(compose_action_context_t& context) const
    -> std::optional<compose_action_outcome_t> {
    if (auto blocked = context.require_no_gesture(
            "Finish or cancel the active Compose gesture before editing semantic layers.")) {
        blocked->source = notification_source_t::edit;
        return std::move(*blocked);
    }
    return std::nullopt;
}

auto assign_compose_layer_target_action_t::perform(compose_action_context_t& context) const
    -> compose_action_outcome_t {
    constexpr std::string_view rebind_failure =
        "Semantic-layer membership changed, but workspace rebinding failed.";
    auto& app = context.environment.editor.commands;
    auto applied = wormedit::sys::apply_compose_layer_assignment(
        context.environment.document.history, context.state,
        context.action.stamp.document_revision, none, target,
        app.project.semantic_layer->semantic_layer_target_none, app.project.semantic_layer->semantic_layer_target);
    if (!applied.applied && !applied.diagnostics.empty())
        return compose_action_outcome_t::from(
            std::move(applied),
            compose_action_description_t{.rebind_failure = rebind_failure,
                                         .source = notification_source_t::edit});
    if (none) app.project.semantic_layer->semantic_layer_solo_active = false;
    if (!applied.applied)
        return compose_action_outcome_t::from("Semantic-layer membership was unchanged.",
                                              notification_severity_t::info,
                                              notification_source_t::edit);
    auto outcome = compose_action_outcome_t::from(
        std::string{none ? "Selected objects assigned to No layer."
                         : "Semantic-layer membership updated."},
        notification_severity_t::success, notification_source_t::edit, applied.applied);
    outcome.rebind_failure = rebind_failure;
    outcome.rebind_failure_policy = compose_rebind_failure_policy_t::message_only;
    outcome.diagnostics = std::move(applied.diagnostics);
    return outcome;
}

struct set_semantic_layer_window_action_t {
    auto operator==(const set_semantic_layer_window_action_t&) const -> bool = default;
    auto validate(compose_action_context_t&) const -> std::optional<compose_action_outcome_t>;
    auto perform(compose_action_context_t& context) const -> compose_action_outcome_t;
};
static_assert(compose_action<set_semantic_layer_window_action_t, compose_action_context_t>);

auto set_semantic_layer_window_action_t::validate(compose_action_context_t&) const
    -> std::optional<compose_action_outcome_t> {
    return std::nullopt;
}

auto set_semantic_layer_window_action_t::perform(compose_action_context_t& context) const
    -> compose_action_outcome_t {
    using namespace wormedit;
    auto& application_state = context.environment.editor.commands;
    const auto& action = context.action;
    application_state.project.semantic_layer->semantic_layer_first_row = action.compose.layer.first_row;
    application_state.project.semantic_layer->semantic_layer_row_count =
        std::clamp<std::size_t>(action.compose.layer.row_count, 1,
                                wormedit::ui::semantic_layer_window_limit);
    return compose_action_outcome_t::from({}, notification_severity_t::hint);
}

struct select_semantic_layer_target_action_t {
    const semantic_layer_t* layer{};
    auto operator==(const select_semantic_layer_target_action_t&) const -> bool = default;
    auto validate(compose_action_context_t& context) -> std::optional<compose_action_outcome_t>;
    auto perform(compose_action_context_t& context) const -> compose_action_outcome_t;
};
static_assert(compose_action<select_semantic_layer_target_action_t, compose_action_context_t>);

auto select_semantic_layer_target_action_t::validate(compose_action_context_t& context)
    -> std::optional<compose_action_outcome_t> {
    auto& history = context.environment.document.history;
    auto& workspace = context.environment.document.workspace;
    const auto& action = context.action;
    const auto* chart = selected_chart(history, workspace);
    if (!chart || action.compose.layer.id.value == 0)
        return compose_action_outcome_t::blocked(
            "Choose a visible semantic layer from the current Compose palette.",
            notification_source_t::edit);
    layer = catalog_semantic_layer_by_id(
        *chart, action.compose.layer.id);
    if (!layer)
        return compose_action_outcome_t::blocked(
            "That semantic-layer palette entry is no longer visible.",
            notification_source_t::edit);
    return std::nullopt;
}

auto select_semantic_layer_target_action_t::perform(compose_action_context_t& context) const
    -> compose_action_outcome_t {
    using namespace wormedit;
    auto& application_state = context.environment.editor.commands;
    application_state.project.semantic_layer->semantic_layer_target = layer->id;
    application_state.project.semantic_layer->semantic_layer_target_none = false;
    return compose_action_outcome_t::from("Semantic-layer target: " + layer->name,
                                          notification_severity_t::info,
                                          notification_source_t::input);
}

struct step_semantic_layer_palette_action_t {
    const chart_document_t* chart{};
    auto operator==(const step_semantic_layer_palette_action_t&) const -> bool = default;
    auto validate(compose_action_context_t& context) -> std::optional<compose_action_outcome_t>;
    auto perform(compose_action_context_t& context) const -> compose_action_outcome_t;
};
static_assert(compose_action<step_semantic_layer_palette_action_t, compose_action_context_t>);

auto step_semantic_layer_palette_action_t::validate(compose_action_context_t& context)
    -> std::optional<compose_action_outcome_t> {
    auto& history = context.environment.document.history;
    auto& workspace = context.environment.document.workspace;
    chart = selected_chart(history, workspace);
    if (!chart)
        return compose_action_outcome_t::blocked(
            "Choose a chart before navigating semantic-layer pages.",
            notification_source_t::edit);
    return std::nullopt;
}

auto step_semantic_layer_palette_action_t::perform(compose_action_context_t& context) const
    -> compose_action_outcome_t {
    using namespace wormedit;
    auto& application_state = context.environment.editor.commands;
    const auto& action = context.action;
    application_state.project.semantic_layer->select_shortcut_palette_chart(chart->id);
    const auto palette = wormedit::semantic_layer_palette_window_t::from(
        *chart, application_state.project.semantic_layer->semantic_layer_target,
        application_state.project.semantic_layer->semantic_layer_palette_page, false,
        wormedit::ui::semantic_layer_shortcut_limit);
    if (!palette)
        return compose_action_outcome_t::blocked(
            "Semantic-layer palette navigation exceeded its bounded limit.",
            notification_source_t::edit);
    application_state.project.semantic_layer->semantic_layer_palette_page = palette->page;
    if (action.compose.kind == WORM_UI_COMPOSE_ACTION_PREVIOUS_SEMANTIC_LAYER_PAGE) {
        if (application_state.project.semantic_layer->semantic_layer_palette_page == 0)
            return compose_action_outcome_t::from(
                "Semantic-layer palette is already on its first page.",
                notification_severity_t::hint, notification_source_t::input);
        --application_state.project.semantic_layer->semantic_layer_palette_page;
    } else {
        if (palette->page_count == 0 ||
            application_state.project.semantic_layer->semantic_layer_palette_page + 1 >= palette->page_count)
            return compose_action_outcome_t::from(
                "Semantic-layer palette is already on its last page.",
                notification_severity_t::hint, notification_source_t::input);
        ++application_state.project.semantic_layer->semantic_layer_palette_page;
    }
    return compose_action_outcome_t::from(
        "Semantic-layer palette page " +
            std::to_string(
                application_state.project.semantic_layer->semantic_layer_palette_page + 1) +
            " of " + std::to_string(palette->page_count) + ".",
        notification_severity_t::hint, notification_source_t::input);
}

struct choose_no_semantic_layer_action_t {
    auto operator==(const choose_no_semantic_layer_action_t&) const -> bool = default;
    auto validate(compose_action_context_t& context) const -> std::optional<compose_action_outcome_t>;
    auto perform(compose_action_context_t& context) const -> compose_action_outcome_t;
};
static_assert(compose_action<choose_no_semantic_layer_action_t, compose_action_context_t>);

auto choose_no_semantic_layer_action_t::validate(compose_action_context_t& context) const
    -> std::optional<compose_action_outcome_t> {
    if (!selected_chart(context.environment.document.history, context.environment.document.workspace))
        return compose_action_outcome_t::blocked("Choose a Compose chart first.",
                                                 notification_source_t::edit);
    return std::nullopt;
}

auto choose_no_semantic_layer_action_t::perform(compose_action_context_t& context) const
    -> compose_action_outcome_t {
    if (!context.state.selected_note_ids().empty() ||
        !selected_compose_bgm_events(context.state).empty())
        return assign_compose_layer_membership(context, true, {});
    auto& app = context.environment.editor.commands;
    app.project.semantic_layer->semantic_layer_target.reset();
    app.project.semantic_layer->semantic_layer_target_none = true;
    app.project.semantic_layer->semantic_layer_solo_active = false;
    return compose_action_outcome_t::from("Semantic-layer target: No layer",
                                          notification_severity_t::info,
                                          notification_source_t::input);
}

compose_action_outcome_t
semantic_layer_edit_status(compose_action_context_t& context,
                           wormedit::semantic_layer_edit_action_t edit, std::string_view success,
                           std::string_view unchanged, std::string_view rebind_failure) {
    const bool inserting =
        std::holds_alternative<wormedit::insert_edit_t<wormedit::semantic_layer_edit_value_t>>(
            edit);
    auto applied =
        wormedit::apply_semantic_layer_edit(context.environment.document.history, std::move(edit));
    if (!applied.applied)
        return applied.diagnostics.empty()
                   ? compose_action_outcome_t::from(
                         std::string{unchanged}, notification_severity_t::info,
                         notification_source_t::edit)
                   : compose_action_outcome_t::from(std::move(applied.diagnostics), notification_source_t::edit, compose_feedback_delivery_t::message);
    if (inserting) {
        const auto* chart =
            selected_chart(context.environment.document.history, context.environment.document.workspace);
        if (chart && !chart->semantic_layers.empty()) {
            context.environment.editor.commands.project.semantic_layer->semantic_layer_target =
                chart->semantic_layers.back().id;
            context.environment.editor.commands.project.semantic_layer->semantic_layer_target_none = false;
        }
    }
    auto outcome =
        compose_action_outcome_t::from(std::string{success}, notification_severity_t::success,
                                       notification_source_t::edit, applied.applied);
    outcome.rebind_failure = rebind_failure;
    return outcome;
}

struct add_semantic_layer_action_t {
    const chart_document_t* chart{};
    auto operator==(const add_semantic_layer_action_t&) const -> bool = default;
    auto validate(compose_action_context_t& context) -> std::optional<compose_action_outcome_t>;
    auto perform(compose_action_context_t& context) const -> compose_action_outcome_t;
};
static_assert(compose_action<add_semantic_layer_action_t, compose_action_context_t>);

auto add_semantic_layer_action_t::validate(compose_action_context_t& context)
    -> std::optional<compose_action_outcome_t> {
    using namespace wormedit;
    if (auto blocked = context.require_no_gesture(
            "Finish or cancel the active Compose gesture before adding a semantic layer.")) {
        blocked->source = notification_source_t::edit;
        return std::move(*blocked);
    }
    chart =
        selected_chart(context.environment.document.history, context.environment.document.workspace);
    if (!chart)
        return compose_action_outcome_t::blocked("Choose a chart before adding a semantic layer.",
                                                 notification_source_t::edit);
    return std::nullopt;
}

auto add_semantic_layer_action_t::perform(compose_action_context_t& context) const
    -> compose_action_outcome_t {
    using namespace wormedit;
    std::string name = context.action.compose.layer.name;
    if (name.empty()) name = "Layer";
    for (std::size_t suffix = 2; !context.action.compose.layer.name[0] && std::ranges::any_of(
             chart->semantic_layers, [&](const auto& item) { return item.name == name; }); ++suffix)
        name = "Layer " + std::to_string(suffix);
    constexpr std::array<semantic_layer_rgba_t, 6> colors{{
        {0.91, 0.35, 0.31, 1.0}, {0.95, 0.67, 0.24, 1.0},
        {0.36, 0.74, 0.36, 1.0}, {0.25, 0.62, 0.91, 1.0},
        {0.58, 0.42, 0.84, 1.0}, {0.87, 0.38, 0.68, 1.0},
    }};
    return semantic_layer_edit_status(
        context,
        wormedit::insert_edit_t<wormedit::semantic_layer_edit_value_t>{
            .chart = context.state.chart,
            .value = {.name = std::move(name),
                      .color = colors[chart->semantic_layers.size() % colors.size()]}},
        "Semantic layer added.", "Semantic layer was not added.",
        "Semantic layer added, but workspace rebinding failed.");
}

auto selected_catalog_layer(compose_action_context_t& context)
    -> std::pair<const wormedit::chart_document_t*, const wormedit::semantic_layer_t*> {
    const auto* chart =
        selected_chart(context.environment.document.history, context.environment.document.workspace);
    if (!chart || !context.environment.editor.commands.project.semantic_layer->semantic_layer_target)
        return {chart, nullptr};
    return {chart,
            catalog_semantic_layer_by_id(
                *chart, *context.environment.editor.commands.project.semantic_layer->semantic_layer_target)};
}

struct update_semantic_layer_catalog_entry_action_t {
    std::pair<const chart_document_t*, const semantic_layer_t*> target{};
    bool recolor{};
    auto operator==(const update_semantic_layer_catalog_entry_action_t&) const -> bool = default;
    auto validate(compose_action_context_t& context) -> std::optional<compose_action_outcome_t>;
    auto perform(compose_action_context_t& context) const -> compose_action_outcome_t;
};
static_assert(compose_action<update_semantic_layer_catalog_entry_action_t, compose_action_context_t>);

auto update_semantic_layer_catalog_entry_action_t::validate(compose_action_context_t& context)
    -> std::optional<compose_action_outcome_t> {
    using namespace wormedit;
    recolor = context.action.compose.kind == WORM_UI_COMPOSE_ACTION_SET_SEMANTIC_LAYER_COLOR;
    if (auto blocked = context.require_no_gesture(
            recolor
                ? "Finish or cancel the active Compose gesture before recoloring a semantic layer."
                : "Finish or cancel the active Compose gesture before renaming a semantic "
                  "layer.")) {
        blocked->source = notification_source_t::edit;
        return std::move(*blocked);
    }
    target = selected_catalog_layer(context);
    const auto& [chart, layer] = target;
    if (!chart || !layer)
        return !chart || !context.environment.editor.commands.project.semantic_layer
                              ->semantic_layer_target
                   ? compose_action_outcome_t::blocked(
                         recolor ? "Choose a visible semantic layer before recoloring it."
                                 : "Choose a visible semantic layer before renaming it.",
                         notification_source_t::edit)
                   : compose_action_outcome_t::blocked(
                         "The selected semantic layer is no longer visible.",
                         notification_source_t::edit);
    return std::nullopt;
}

auto update_semantic_layer_catalog_entry_action_t::perform(compose_action_context_t& context) const
    -> compose_action_outcome_t {
    using namespace wormedit;
    const auto& [chart, layer] = target;
    const auto color = recolor
        ? semantic_layer_rgba_t{static_cast<double>(context.action.compose.layer.red) / 255.0,
                                static_cast<double>(context.action.compose.layer.green) / 255.0,
                                static_cast<double>(context.action.compose.layer.blue) / 255.0,
                                static_cast<double>(context.action.compose.layer.alpha) / 255.0}
        : semantic_layer_rgba_t{static_cast<double>(layer->color.red) / 255.0,
                                static_cast<double>(layer->color.green) / 255.0,
                                static_cast<double>(layer->color.blue) / 255.0,
                                static_cast<double>(layer->color.alpha) / 255.0};
    const auto name = recolor ? layer->name : context.action.compose.layer.name;
    return semantic_layer_edit_status(
        context,
        wormedit::update_edit_t<wormedit::semantic_layer_edit_value_t>{
            .chart = context.state.chart,
            .id = layer->id,
            .value =
                {.name = name, .color = color, .visible = layer->visible, .locked = layer->locked}},
        recolor ? "Semantic-layer color changed." : "Semantic layer renamed.",
        recolor ? "Semantic-layer color was unchanged." : "Semantic-layer name was unchanged.",
        recolor ? "Semantic-layer color changed, but workspace rebinding failed."
                : "Semantic layer renamed, but workspace rebinding failed.");
}

struct delete_semantic_layer_catalog_entry_action_t {
    std::pair<const chart_document_t*, const semantic_layer_t*> target{};
    auto operator==(const delete_semantic_layer_catalog_entry_action_t&) const -> bool = default;
    auto validate(compose_action_context_t& context) -> std::optional<compose_action_outcome_t>;
    auto perform(compose_action_context_t& context) const -> compose_action_outcome_t;
};
static_assert(compose_action<delete_semantic_layer_catalog_entry_action_t, compose_action_context_t>);

auto delete_semantic_layer_catalog_entry_action_t::validate(compose_action_context_t& context)
    -> std::optional<compose_action_outcome_t> {
    using namespace wormedit;
    if (auto blocked = context.require_no_gesture(
            "Finish or cancel the active Compose gesture before deleting a semantic layer.")) {
        blocked->source = notification_source_t::edit;
        return std::move(*blocked);
    }
    target = selected_catalog_layer(context);
    const auto& [chart, layer] = target;
    if (!chart || !context.environment.editor.commands.project.semantic_layer->semantic_layer_target)
        return compose_action_outcome_t::blocked(
            "Choose a visible semantic layer before deleting it.", notification_source_t::edit);
    if (!layer)
        return compose_action_outcome_t::blocked(
            "The selected semantic layer is no longer visible.", notification_source_t::edit);
    return std::nullopt;
}

auto delete_semantic_layer_catalog_entry_action_t::perform(compose_action_context_t& context) const
    -> compose_action_outcome_t {
    using namespace wormedit;
    const auto* layer = target.second;
    constexpr std::string_view rebind_failure =
        "Semantic layer deleted, but workspace rebinding failed.";
    const auto id = layer->id;
    auto applied = apply_semantic_layer_edit(
        context.environment.document.history,
        wormedit::delete_edit_t<wormedit::semantic_layer_edit_value_t>{
            .chart = context.state.chart,
            .id = id,
            .options = {.remove_from_notes =
                            context.action.compose.kind ==
                            WORM_UI_COMPOSE_ACTION_DELETE_SEMANTIC_LAYER_WITH_MEMBERSHIPS}});
    if (!applied.applied)
        return applied.diagnostics.empty()
                   ? compose_action_outcome_t::from("Semantic layer was not deleted.",
                                                    notification_severity_t::info,
                                                    notification_source_t::edit)
                   : compose_action_outcome_t::from(
                         std::move(applied),
                         compose_action_description_t{.rebind_failure = rebind_failure,
                                                      .source = notification_source_t::edit});
    auto& state = context.environment.editor.commands;
    std::erase(state.project.semantic_layer->required_semantic_layer_filters, id);
    std::erase(state.project.semantic_layer->excluded_semantic_layer_filters, id);
    state.project.semantic_layer->semantic_layer_target.reset();
    state.project.semantic_layer->semantic_layer_target_none = false;
    state.project.compose_gesture.clear_paint_tool(paint_tool_t::semantic_layer);
    state.project.semantic_layer->semantic_layer_solo_active = false;
    auto outcome = compose_action_outcome_t::from(std::string{"Semantic layer deleted."},
                                                  notification_severity_t::success,
                                                  notification_source_t::edit, applied.applied);
    outcome.rebind_failure = rebind_failure;
    outcome.diagnostics = std::move(applied.diagnostics);
    return outcome;
}

struct delete_semantic_layer_notes_action_t {
    std::pair<const chart_document_t*, const semantic_layer_t*> target{};
    auto operator==(const delete_semantic_layer_notes_action_t&) const -> bool = default;
    auto validate(compose_action_context_t& context) -> std::optional<compose_action_outcome_t>;
    auto perform(compose_action_context_t& context) const -> compose_action_outcome_t;
};
static_assert(compose_action<delete_semantic_layer_notes_action_t, compose_action_context_t>);

auto delete_semantic_layer_notes_action_t::validate(compose_action_context_t& context)
    -> std::optional<compose_action_outcome_t> {
    using namespace wormedit;
    if (auto blocked = context.require_no_gesture(
            "Finish or cancel the active Compose gesture before deleting a layer's notes.")) {
        blocked->source = notification_source_t::edit;
        return std::move(*blocked);
    }
    target = selected_catalog_layer(context);
    if (!target.first || !target.second)
        return compose_action_outcome_t::blocked("The selected semantic layer is no longer visible.",
                                                 notification_source_t::edit);
    return std::nullopt;
}

auto delete_semantic_layer_notes_action_t::perform(compose_action_context_t& context) const
    -> compose_action_outcome_t {
    using namespace wormedit;
    auto result = delete_semantic_layer_members(
        context.environment.document.history, context.state,
        {.chart = context.state.chart, .layer = target.second->id});
    if (result.accepted && !result.document_changed)
        return compose_action_outcome_t::from("The layer has no notes to delete.",
                                              notification_severity_t::info,
                                              notification_source_t::edit);
    auto outcome = compose_action_outcome_t::from(std::move(result), "Notes in the layer deleted.",
                                                  notification_source_t::edit);
    outcome.rebind_failure = "Layer notes deleted, but workspace rebinding failed.";
    return outcome;
}

struct set_semantic_layer_filter_action_t {
    auto operator==(const set_semantic_layer_filter_action_t&) const -> bool = default;
    auto validate(compose_action_context_t&) const -> std::optional<compose_action_outcome_t> {
        return std::nullopt;
    }
    auto perform(compose_action_context_t& context) const -> compose_action_outcome_t;
};
static_assert(compose_action<set_semantic_layer_filter_action_t, compose_action_context_t>);

auto set_semantic_layer_filter_action_t::perform(compose_action_context_t& context) const
    -> compose_action_outcome_t {
    auto& layers = *context.environment.editor.commands.project.semantic_layer;
    const auto& request = context.action.compose.layer;
    if (request.filter != layers.semantic_layer_name_filter) {
        layers.semantic_layer_name_filter = request.filter.substr(
            0, wormedit::semantic_layer_palette_window_t::maximum_layer_filter_bytes);
        layers.semantic_layer_first_row = 0;
        layers.semantic_layer_range_anchor = layers.semantic_layer_range_target = {};
        layers.semantic_layer_range_ids.clear();
    }
    return compose_action_outcome_t::from({}, notification_severity_t::hint);
}

struct select_semantic_layer_range_action_t {
    auto operator==(const select_semantic_layer_range_action_t&) const -> bool = default;
    auto validate(compose_action_context_t&) const -> std::optional<compose_action_outcome_t> {
        return std::nullopt;
    }
    auto perform(compose_action_context_t& context) const -> compose_action_outcome_t {
        auto& layers = *context.environment.editor.commands.project.semantic_layer;
        const auto& request = context.action.compose.layer;
        const auto* chart = selected_chart(context.environment.document.history,
                                           context.environment.document.workspace);
        layers.semantic_layer_range_anchor = request.range_anchor;
        layers.semantic_layer_range_target = request.range_target;
        layers.semantic_layer_range_revision = context.environment.document.history.document.revision;
        layers.semantic_layer_range_ids = chart
            ? wormedit::semantic_layer_filtered_range(*chart, layers.semantic_layer_name_filter,
                                                      request.range_anchor, request.range_target)
            : std::vector<wormedit::layer_id_t>{};
        return compose_action_outcome_t::from({}, notification_severity_t::hint);
    }
};
static_assert(compose_action<select_semantic_layer_range_action_t, compose_action_context_t>);

struct set_semantic_layer_unlink_threshold_action_t {
    auto operator==(const set_semantic_layer_unlink_threshold_action_t&) const -> bool = default;
    auto validate(compose_action_context_t&) const -> std::optional<compose_action_outcome_t> {
        return std::nullopt;
    }
    auto perform(compose_action_context_t& context) const -> compose_action_outcome_t {
        context.environment.editor.commands.project.semantic_layer->semantic_layer_unlink_threshold =
            context.action.compose.layer.minimum_elements;
        return compose_action_outcome_t::from({}, notification_severity_t::hint);
    }
};
static_assert(compose_action<set_semantic_layer_unlink_threshold_action_t, compose_action_context_t>);

struct unlink_small_layers_compose_action_t {
    auto operator==(const unlink_small_layers_compose_action_t&) const -> bool = default;
    auto validate(compose_action_context_t& context) const -> std::optional<compose_action_outcome_t>;
    auto perform(compose_action_context_t& context) const -> compose_action_outcome_t;
};
static_assert(compose_action<unlink_small_layers_compose_action_t, compose_action_context_t>);

auto unlink_small_layers_compose_action_t::validate(compose_action_context_t& context) const
    -> std::optional<compose_action_outcome_t> {
    if (auto blocked = context.require_no_gesture(
            "Finish or cancel the active Compose gesture before unlinking layers.")) {
        blocked->source = notification_source_t::edit;
        return std::move(*blocked);
    }
    return std::nullopt;
}

auto unlink_small_layers_compose_action_t::perform(compose_action_context_t& context) const
    -> compose_action_outcome_t {
    using namespace wormedit;
    auto& layers = *context.environment.editor.commands.project.semantic_layer;
    const auto minimum = context.action.compose.layer.minimum_elements;
    auto applied = apply_semantic_layer_edit(
        context.environment.document.history,
        wormedit::unlink_small_semantic_layers_action_t{.chart = context.state.chart,
                                                        .minimum_elements = minimum});
    layers.semantic_layer_unlink_threshold = 0;
    if (!applied.applied)
        return applied.diagnostics.empty()
                   ? compose_action_outcome_t::from("No layers had fewer than that many elements.",
                                                    notification_severity_t::info,
                                                    notification_source_t::edit)
                   : compose_action_outcome_t::from(std::move(applied.diagnostics),
                                                    notification_source_t::edit,
                                                    compose_feedback_delivery_t::message);
    const auto* chart = selected_chart(context.environment.document.history,
                                       context.environment.document.workspace);
    const auto exists = [&](layer_id_t id) {
        return chart && catalog_semantic_layer_by_id(*chart, id) != nullptr;
    };
    if (layers.semantic_layer_target && !exists(*layers.semantic_layer_target)) {
        layers.semantic_layer_target.reset();
        layers.semantic_layer_target_none = false;
        context.environment.editor.commands.project.compose_gesture.clear_paint_tool(paint_tool_t::semantic_layer);
        layers.semantic_layer_solo_active = false;
    }
    std::erase_if(layers.required_semantic_layer_filters, [&](layer_id_t id) { return !exists(id); });
    std::erase_if(layers.excluded_semantic_layer_filters, [&](layer_id_t id) { return !exists(id); });
    auto outcome = compose_action_outcome_t::from(std::string{"Small layers unlinked."},
                                                  notification_severity_t::success,
                                                  notification_source_t::edit, applied.applied);
    outcome.rebind_failure = "Small layers unlinked, but workspace rebinding failed.";
    outcome.diagnostics = std::move(applied.diagnostics);
    return outcome;
}

struct merge_layers_compose_action_t {
    auto operator==(const merge_layers_compose_action_t&) const -> bool = default;
    auto validate(compose_action_context_t& context) const -> std::optional<compose_action_outcome_t>;
    auto perform(compose_action_context_t& context) const -> compose_action_outcome_t;
};
static_assert(compose_action<merge_layers_compose_action_t, compose_action_context_t>);

auto merge_layers_compose_action_t::validate(compose_action_context_t& context) const
    -> std::optional<compose_action_outcome_t> {
    if (auto blocked = context.require_no_gesture(
            "Finish or cancel the active Compose gesture before merging layers.")) {
        blocked->source = notification_source_t::edit;
        return std::move(*blocked);
    }
    return std::nullopt;
}

auto merge_layers_compose_action_t::perform(compose_action_context_t& context) const
    -> compose_action_outcome_t {
    using namespace wormedit;
    const auto* chart = selected_chart(context.environment.document.history,
                                       context.environment.document.workspace);
    const auto& request = context.action.compose.layer;
    // Selected rows that were deleted meanwhile just drop out of the merge.
    // They are kept in chart order, so the default destination is the first selected layer there.
    // A hash set keeps this linear even when the range covers the whole 100k-layer catalog.
    std::unordered_set<std::uint64_t> requested;
    requested.reserve(request.merge_ids.size());
    for (const auto id : request.merge_ids) requested.insert(id.value);
    std::vector<layer_id_t> layers;
    std::unordered_set<std::uint64_t> present;
    if (chart)
        for (const auto& layer : chart->semantic_layers)
            if (requested.contains(layer.id.value)) {
                layers.push_back(layer.id);
                present.insert(layer.id.value);
            }
    if (layers.size() < 2)
        return compose_action_outcome_t::blocked("Select at least two layers to merge.",
                                                 notification_source_t::edit);
    auto destination = request.merge_destination;
    if (!present.contains(destination.value)) destination = layers.front();
    auto applied = apply_semantic_layer_edit(
        context.environment.document.history,
        wormedit::merge_semantic_layers_action_t{.chart = context.state.chart, .layers = layers,
                                                 .destination = destination});
    if (!applied.applied)
        return applied.diagnostics.empty()
                   ? compose_action_outcome_t::from("The layers were not merged.",
                                                    notification_severity_t::info,
                                                    notification_source_t::edit)
                   : compose_action_outcome_t::from(std::move(applied.diagnostics),
                                                    notification_source_t::edit,
                                                    compose_feedback_delivery_t::message);
    auto& state = *context.environment.editor.commands.project.semantic_layer;
    const auto merged_away = [&](layer_id_t id) {
        return id != destination && present.contains(id.value);
    };
    if (state.semantic_layer_target && merged_away(*state.semantic_layer_target))
        state.semantic_layer_target = destination;
    std::erase_if(state.required_semantic_layer_filters, merged_away);
    std::erase_if(state.excluded_semantic_layer_filters, merged_away);
    std::erase_if(state.layer_assist_layers, merged_away);
    auto outcome = compose_action_outcome_t::from(std::string{"Layers merged."},
                                                  notification_severity_t::success,
                                                  notification_source_t::edit, applied.applied);
    outcome.rebind_failure = "Layers merged, but workspace rebinding failed.";
    outcome.diagnostics = std::move(applied.diagnostics);
    return outcome;
}

struct move_semantic_layer_catalog_entry_action_t {
    std::pair<const chart_document_t*, const semantic_layer_t*> target{};
    std::size_t index{};
    bool up{};
    auto operator==(const move_semantic_layer_catalog_entry_action_t&) const -> bool = default;
    auto validate(compose_action_context_t& context) -> std::optional<compose_action_outcome_t>;
    auto perform(compose_action_context_t& context) const -> compose_action_outcome_t;
};
static_assert(compose_action<move_semantic_layer_catalog_entry_action_t, compose_action_context_t>);

auto move_semantic_layer_catalog_entry_action_t::validate(compose_action_context_t& context)
    -> std::optional<compose_action_outcome_t> {
    using namespace wormedit;
    if (auto blocked = context.require_no_gesture(
            "Finish or cancel the active Compose gesture before reordering semantic layers.")) {
        blocked->source = notification_source_t::edit;
        return std::move(*blocked);
    }
    target = selected_catalog_layer(context);
    const auto& [chart, layer] = target;
    if (!chart || !layer)
        return !chart || !context.environment.editor.commands.project.semantic_layer
                              ->semantic_layer_target
                   ? compose_action_outcome_t::blocked(
                         "Choose a visible semantic layer before reordering it.",
                         notification_source_t::edit)
                   : compose_action_outcome_t::blocked(
                         "The selected semantic layer is no longer available.",
                         notification_source_t::edit);
    const auto found = std::ranges::find(chart->semantic_layers, layer->id, &semantic_layer_t::id);
    index = static_cast<std::size_t>(std::distance(chart->semantic_layers.begin(), found));
    up = context.action.compose.kind == WORM_UI_COMPOSE_ACTION_MOVE_SEMANTIC_LAYER_UP;
    if ((up && index == 0) || (!up && index + 1 == chart->semantic_layers.size()))
        return compose_action_outcome_t::from("Semantic layer is already at that palette boundary.",
                                              notification_severity_t::info,
                                              notification_source_t::edit);
    return std::nullopt;
}

auto move_semantic_layer_catalog_entry_action_t::perform(compose_action_context_t& context) const
    -> compose_action_outcome_t {
    using namespace wormedit;
    const auto* chart = target.first;
    std::vector<layer_id_t> order;
    order.reserve(chart->semantic_layers.size());
    for (const auto& item : chart->semantic_layers) order.push_back(item.id);
    std::swap(order[index], order[up ? index - 1 : index + 1]);
    return semantic_layer_edit_status(
        context, reorder_semantic_layers_action_t{context.state.chart, std::move(order)},
        "Semantic-layer order updated.", "Semantic-layer order was unchanged.",
        "Semantic-layer order updated, but workspace rebinding failed.");
}

void clear_semantic_layer_selection(application_command_state_t& app, bool clear_modes) {
    app.project.semantic_layer->semantic_layer_target.reset();
    app.project.semantic_layer->semantic_layer_target_none = false;
    if (!clear_modes) return;
    app.project.compose_gesture.clear_paint_tool(paint_tool_t::semantic_layer);
    app.project.semantic_layer->semantic_layer_solo_active = false;
}

auto target_semantic_layer_action_row(compose_action_context_t& context) -> bool {
    using namespace wormedit;
    if (context.action.compose.layer.id.value == 0) return true;
    const auto* chart =
        selected_chart(context.environment.document.history, context.environment.document.workspace);
    const auto* layer = chart ? catalog_semantic_layer_by_id(
        *chart, context.action.compose.layer.id) : nullptr;
    if (!layer) return false;
    context.environment.editor.commands.project.semantic_layer->semantic_layer_target = layer->id;
    context.environment.editor.commands.project.semantic_layer->semantic_layer_target_none = false;
    return true;
}

auto missing_semantic_layer_toggle_target(compose_action_context_t& context, bool toggle_lock)
    -> std::optional<compose_action_outcome_t> {
    const auto [chart, layer] = selected_catalog_layer(context);
    if (!chart || !context.environment.editor.commands.project.semantic_layer->semantic_layer_target)
        return toggle_lock ? compose_action_outcome_t::blocked(
                                 "Choose a semantic layer before changing its lock state.",
                                 notification_source_t::edit)
                           : compose_action_outcome_t::blocked(
                                 "Choose a semantic layer before changing its visibility.",
                                 notification_source_t::edit);
    if (!layer) {
        clear_semantic_layer_selection(context.environment.editor.commands,
                                       toggle_lock);
        return compose_action_outcome_t::blocked(
            "The selected semantic layer is no longer available.", notification_source_t::edit);
    }
    return std::nullopt;
}

auto semantic_layer_toggle_status(bool toggle_lock, bool previous) -> std::string {
    if (toggle_lock) return previous ? "Semantic layer unlocked." : "Semantic layer locked.";
    return previous ? "Semantic layer hidden." : "Semantic layer shown.";
}

struct toggle_semantic_layer_visibility_or_lock_action_t {
    bool toggle_lock{};
    auto operator==(const toggle_semantic_layer_visibility_or_lock_action_t&) const -> bool = default;
    auto validate(compose_action_context_t& context) const -> std::optional<compose_action_outcome_t>;
    auto perform(compose_action_context_t& context) const -> compose_action_outcome_t;
};
static_assert(compose_action<toggle_semantic_layer_visibility_or_lock_action_t, compose_action_context_t>);

auto toggle_semantic_layer_visibility_or_lock_action_t::validate(compose_action_context_t& context) const
    -> std::optional<compose_action_outcome_t> {
    using namespace wormedit;
    if (auto blocked = context.require_no_gesture(
            toggle_lock
                ? "Finish or cancel the active Compose gesture before changing layer lock state."
                : "Finish or cancel the active Compose gesture before changing layer "
                  "visibility.")) {
        blocked->source = notification_source_t::edit;
        return std::move(*blocked);
    }
    return std::nullopt;
}

auto toggle_semantic_layer_visibility_or_lock_action_t::perform(compose_action_context_t& context) const
    -> compose_action_outcome_t {
    using namespace wormedit;
    auto& app = context.environment.editor.commands;
    constexpr std::string_view rebind_failure =
        "Semantic-layer state changed, but workspace rebinding failed.";
    if (!target_semantic_layer_action_row(context))
        return compose_action_outcome_t::blocked(
            "The selected semantic layer is no longer available.", notification_source_t::edit);
    if (auto missing = missing_semantic_layer_toggle_target(context, toggle_lock))
        return std::move(*missing);
    const auto [chart, layer] = selected_catalog_layer(context);
    const bool previous = toggle_lock ? layer->locked : layer->visible;
    const auto color = semantic_layer_rgba_t{
        static_cast<double>(layer->color.red) / 255.0,
        static_cast<double>(layer->color.green) / 255.0,
        static_cast<double>(layer->color.blue) / 255.0,
        static_cast<double>(layer->color.alpha) / 255.0};
    auto applied = apply_semantic_layer_edit(
        context.environment.document.history,
        wormedit::update_edit_t<wormedit::semantic_layer_edit_value_t>{
            .chart = context.state.chart,
            .id = layer->id,
            .value = {.name = layer->name,
                      .color = color,
                      .visible = toggle_lock ? layer->visible : !previous,
                      .locked = toggle_lock ? !previous : layer->locked}});
    if (!applied.applied)
        return applied.diagnostics.empty()
                   ? compose_action_outcome_t::from("Semantic-layer state was unchanged.",
                                                    notification_severity_t::info,
                                                    notification_source_t::edit)
                   : compose_action_outcome_t::from(
                         std::move(applied),
                         compose_action_description_t{.rebind_failure = rebind_failure,
                                                      .source = notification_source_t::edit});
    if (!toggle_lock && previous) {
        app.project.compose_gesture.clear_paint_tool(paint_tool_t::semantic_layer);
        app.project.semantic_layer->semantic_layer_solo_active = false;
    }
    auto outcome = compose_action_outcome_t::from(
        std::string{semantic_layer_toggle_status(toggle_lock, previous)},
        notification_severity_t::info, notification_source_t::edit, applied.applied);
    outcome.rebind_failure = rebind_failure;
    outcome.clear_semantic_layer_paint_after_rebind = toggle_lock && !previous;
    outcome.diagnostics = std::move(applied.diagnostics);
    return outcome;
}

struct toggle_semantic_layer_filter_action_t {
    std::pair<const chart_document_t*, const semantic_layer_t*> target{};
    auto operator==(const toggle_semantic_layer_filter_action_t&) const -> bool = default;
    auto validate(compose_action_context_t& context) -> std::optional<compose_action_outcome_t>;
    auto perform(compose_action_context_t& context) const -> compose_action_outcome_t;
};
static_assert(compose_action<toggle_semantic_layer_filter_action_t, compose_action_context_t>);

auto toggle_semantic_layer_filter_action_t::validate(compose_action_context_t& context)
    -> std::optional<compose_action_outcome_t> {
    using namespace wormedit;
    target = selected_catalog_layer(context);
    const auto& [chart, layer] = target;
    if (!chart || !layer)
        return compose_action_outcome_t::blocked(
            "Choose a visible semantic layer before filtering by it.", notification_source_t::edit);
    return std::nullopt;
}

auto toggle_semantic_layer_filter_action_t::perform(compose_action_context_t& context) const
    -> compose_action_outcome_t {
    using namespace wormedit;
    const auto& [chart, layer] = target;
    auto& app = context.environment.editor.commands;
    if (app.project.semantic_layer->semantic_layer_filter_chart != chart->id) {
        app.project.semantic_layer->semantic_layer_filter_chart = chart->id;
        app.project.semantic_layer->required_semantic_layer_filters.clear();
        app.project.semantic_layer->excluded_semantic_layer_filters.clear();
    }
    const bool require =
        context.action.compose.kind == WORM_UI_COMPOSE_ACTION_TOGGLE_SEMANTIC_LAYER_REQUIRE_FILTER;
    auto& enabled = require ? app.project.semantic_layer->required_semantic_layer_filters : app.project.semantic_layer->excluded_semantic_layer_filters;
    auto& opposite = require ? app.project.semantic_layer->excluded_semantic_layer_filters : app.project.semantic_layer->required_semantic_layer_filters;
    if (const auto found = std::ranges::find(enabled, layer->id); found != enabled.end()) {
        enabled.erase(found);
        return compose_action_outcome_t::from(require ? "Required semantic-layer filter removed."
                                                      : "Excluded semantic-layer filter removed.",
                                              notification_severity_t::info,
                                              notification_source_t::input);
    }
    std::erase(opposite, layer->id);
    enabled.push_back(layer->id);
    return compose_action_outcome_t::from(require ? "Semantic layer required in the view filter."
                                                  : "Semantic layer excluded from the view filter.",
                                          notification_severity_t::info,
                                          notification_source_t::input);
}

struct toggle_semantic_layer_paint_mode_action_t {
    auto operator==(const toggle_semantic_layer_paint_mode_action_t&) const -> bool = default;
    auto validate(compose_action_context_t& context) const -> std::optional<compose_action_outcome_t>;
    auto perform(compose_action_context_t& context) const -> compose_action_outcome_t;
};
static_assert(compose_action<toggle_semantic_layer_paint_mode_action_t, compose_action_context_t>);

auto toggle_semantic_layer_paint_mode_action_t::validate(compose_action_context_t&) const
    -> std::optional<compose_action_outcome_t> {
    return std::nullopt;
}

auto toggle_semantic_layer_paint_mode_action_t::perform(compose_action_context_t& context) const
    -> compose_action_outcome_t {
    using namespace wormedit;
    auto& state = context.state;
    auto& app = context.environment.editor.commands;
    if (state.is_pending()) {
        auto result = dispatch_editor_action(context.environment.document.history, state,
                                                   cancel_editor_gesture_action_t{});
        if (!result.accepted)
            return compose_action_outcome_t::from(std::move(result), "Compose gesture canceled.");
    }
    const auto [chart, layer] = selected_catalog_layer(context);
    if (!chart || (!app.project.semantic_layer->semantic_layer_target_none && (!layer || layer->locked))) {
        app.project.compose_gesture.clear_paint_tool(paint_tool_t::semantic_layer);
        return compose_action_outcome_t::blocked(
            "Choose an unlocked visible semantic layer before painting note membership.",
            notification_source_t::edit);
    }
    auto& gesture = app.project.compose_gesture;
    const auto enable = !gesture.is_paint_tool(paint_tool_t::semantic_layer);
    gesture.set_paint_tool(enable ? paint_tool_t::semantic_layer : paint_tool_t::none);
    return compose_action_outcome_t::from(
        enable
            ? "Semantic-layer paint mode enabled."
            : "Semantic-layer paint mode disabled.",
        notification_severity_t::info, notification_source_t::input);
}

struct toggle_semantic_layer_solo_action_t {
    std::pair<const chart_document_t*, const semantic_layer_t*> target{};
    auto operator==(const toggle_semantic_layer_solo_action_t&) const -> bool = default;
    auto validate(compose_action_context_t& context) -> std::optional<compose_action_outcome_t>;
    auto perform(compose_action_context_t& context) const -> compose_action_outcome_t;
};
static_assert(compose_action<toggle_semantic_layer_solo_action_t, compose_action_context_t>);

auto toggle_semantic_layer_solo_action_t::validate(compose_action_context_t& context)
    -> std::optional<compose_action_outcome_t> {
    using namespace wormedit;
    target = selected_catalog_layer(context);
    const auto& [chart, layer] = target;
    if (!chart || !context.environment.editor.commands.project.semantic_layer->semantic_layer_target)
        return compose_action_outcome_t::blocked(
            "Choose a visible semantic layer before soloing it.", notification_source_t::edit);
    return std::nullopt;
}

auto toggle_semantic_layer_solo_action_t::perform(compose_action_context_t& context) const
    -> compose_action_outcome_t {
    using namespace wormedit;
    const auto* layer = target.second;
    if (!layer) {
        context.environment.editor.commands.project.semantic_layer->semantic_layer_solo_active = false;
        return compose_action_outcome_t::blocked(
            "The selected semantic layer is no longer visible.", notification_source_t::edit);
    }
    auto& solo = context.environment.editor.commands.project.semantic_layer->semantic_layer_solo_active;
    solo = !solo;
    return compose_action_outcome_t::from(
        solo ? "Semantic-layer solo enabled." : "Semantic-layer solo disabled.",
        notification_severity_t::info, notification_source_t::input);
}

struct select_semantic_layer_notes_action_t {
    std::pair<const chart_document_t*, const semantic_layer_t*> target{};
    auto operator==(const select_semantic_layer_notes_action_t&) const -> bool = default;
    auto validate(compose_action_context_t& context) -> std::optional<compose_action_outcome_t>;
    auto perform(compose_action_context_t& context) const -> compose_action_outcome_t;
};
static_assert(compose_action<select_semantic_layer_notes_action_t, compose_action_context_t>);

auto select_semantic_layer_notes_action_t::validate(compose_action_context_t& context)
    -> std::optional<compose_action_outcome_t> {
    using namespace wormedit;
    if (auto blocked = context.require_no_gesture(
            "Finish or cancel the active Compose gesture before selecting by layer.")) {
        blocked->source = notification_source_t::edit;
        return std::move(*blocked);
    }
    target = selected_catalog_layer(context);
    const auto& [chart, layer] = target;
    if (!chart || !context.environment.editor.commands.project.semantic_layer->semantic_layer_target)
        return compose_action_outcome_t::blocked(
            "Choose a visible semantic layer before selecting its notes.",
            notification_source_t::edit);
    return std::nullopt;
}

auto select_semantic_layer_notes_action_t::perform(compose_action_context_t& context) const
    -> compose_action_outcome_t {
    using namespace wormedit;
    const auto& [chart, layer] = target;
    if (!layer) {
        context.environment.editor.commands.project.semantic_layer->semantic_layer_target.reset();
        context.environment.editor.commands.project.semantic_layer->semantic_layer_target_none = false;
        context.environment.editor.commands.project.compose_gesture.clear_paint_tool(paint_tool_t::semantic_layer);
        context.environment.editor.commands.project.semantic_layer->semantic_layer_solo_active = false;
        return compose_action_outcome_t::blocked(
            "The selected semantic layer is no longer visible.", notification_source_t::edit);
    }
    std::vector<object_id_t> notes;
    for (const auto& measure : chart->measures)
        for (const auto& note : measure.notes)
            if (std::ranges::find(note.semantic_layers, layer->id) != note.semantic_layers.end())
                notes.push_back(note.id);
    auto result = dispatch_editor_action(context.environment.document.history, context.state,
                                               select_editor_notes_action_t{std::move(notes)});
    return compose_action_outcome_t::from(std::move(result), "Semantic-layer notes selected.");
}

struct edit_semantic_layer_membership_action_t {
    auto operator==(const edit_semantic_layer_membership_action_t&) const -> bool = default;
    auto validate(compose_action_context_t& context) const -> std::optional<compose_action_outcome_t>;
    auto perform(compose_action_context_t& context) const -> compose_action_outcome_t;
};
static_assert(compose_action<edit_semantic_layer_membership_action_t, compose_action_context_t>);

auto edit_semantic_layer_membership_action_t::validate(compose_action_context_t& context) const
    -> std::optional<compose_action_outcome_t> {
    using namespace wormedit;
    if (auto blocked = context.require_no_gesture(
            "Finish or cancel the active Compose gesture before editing semantic layers.")) {
        blocked->source = notification_source_t::edit;
        return std::move(*blocked);
    }
    return std::nullopt;
}

auto edit_semantic_layer_membership_action_t::perform(compose_action_context_t& context) const
    -> compose_action_outcome_t {
    using namespace wormedit;
    auto& state = context.state;
    auto& app = context.environment.editor.commands;
    const auto apply = context.action.compose.kind == WORM_UI_COMPOSE_ACTION_APPLY_SEMANTIC_LAYER;
    const auto explicit_id = context.action.compose.layer.id.value;
    const auto candidate_none = explicit_id == 0 && app.project.semantic_layer->semantic_layer_target_none;
    if (candidate_none) {
        if (!apply)
            return compose_action_outcome_t::from("No layer only assigns",
                                                  notification_severity_t::info,
                                                  notification_source_t::input);
        return assign_compose_layer_membership(context, true, {});
    }
    const auto* chart =
        selected_chart(context.environment.document.history, context.environment.document.workspace);
    const auto candidate = explicit_id ? layer_id_t{explicit_id} : app.project.semantic_layer->semantic_layer_target.value_or(layer_id_t{});
    const auto* layer = chart ? catalog_semantic_layer_by_id(*chart, candidate) : nullptr;
    if (!chart || !layer ||
        (state.selected_note_ids().empty() && selected_compose_bgm_events(state).empty()))
        return compose_action_outcome_t::blocked(
            "Choose a semantic layer and select notes or BGM events first.",
            notification_source_t::edit);
    if (apply) return assign_compose_layer_membership(context, false, candidate);
    return semantic_layer_edit_status(context,
        replace_notes_semantic_layer_action_t{
            state.chart, candidate, state.selected_note_ids(), true,
            selected_compose_bgm_events(state)},
        "Semantic-layer membership updated.", "Semantic-layer membership was unchanged.",
        "Semantic-layer membership changed, but workspace rebinding failed.");
}

struct toggle_layer_assist_tick_action_t {
    const chart_document_t* chart{};
    layer_id_t id{};
    auto operator==(const toggle_layer_assist_tick_action_t&) const -> bool = default;
    auto validate(compose_action_context_t& context) -> std::optional<compose_action_outcome_t>;
    auto perform(compose_action_context_t& context) const -> compose_action_outcome_t;
};
static_assert(compose_action<toggle_layer_assist_tick_action_t, compose_action_context_t>);

auto toggle_layer_assist_tick_action_t::validate(compose_action_context_t& context)
    -> std::optional<compose_action_outcome_t> {
    if (context.action.stamp.project_id.value !=
        context.environment.document.history.document.id.value)
        return compose_action_outcome_t::blocked(
            "Layer assist tick request belongs to a different project.",
            notification_source_t::edit);
    if (auto blocked = context.require_no_gesture(
            "Finish or cancel the active Compose gesture before changing assist ticks.")) {
        blocked->source = notification_source_t::edit;
        return std::move(*blocked);
    }
    auto& app = context.environment.editor.commands;
    chart =
        selected_chart(context.environment.document.history, context.environment.document.workspace);
    id = context.action.compose.layer.id;
    if (!chart || !catalog_semantic_layer_by_id(*chart, id))
        return compose_action_outcome_t::blocked(
            "The selected semantic layer is no longer available.", notification_source_t::edit);
    if (!app.metronome_settings().available || !app.has_transport())
        return compose_action_outcome_t::blocked(
            "Layer assist ticks need an available audio preview.", notification_source_t::edit);
    return std::nullopt;
}

auto toggle_layer_assist_tick_action_t::perform(compose_action_context_t& context) const
    -> compose_action_outcome_t {
    auto& app = context.environment.editor.commands;
    auto layers = app.project.semantic_layer->layer_assist_chart == chart->id ? app.project.semantic_layer->layer_assist_layers : std::vector<layer_id_t>{};
    const auto existing = std::ranges::find(layers, id);
    const bool enabled = existing == layers.end();
    if (enabled) layers.push_back(id);
    else layers.erase(existing);
    if (!app.transport().set_layer_assist(chart->id, layers))
        return compose_action_outcome_t::blocked("Layer assist ticks could not be updated.",
                                                 notification_source_t::edit);
    app.project.semantic_layer->layer_assist_chart = chart->id;
    app.project.semantic_layer->layer_assist_layers = std::move(layers);
    return compose_action_outcome_t::from(
        enabled ? "Layer assist ticks enabled." : "Layer assist ticks disabled.",
        notification_severity_t::info, notification_source_t::input);
}

struct clear_semantic_layer_target_action_t {
    auto operator==(const clear_semantic_layer_target_action_t&) const -> bool = default;
    auto validate(compose_action_context_t&) const -> std::optional<compose_action_outcome_t> {
        return std::nullopt;
    }
    auto perform(compose_action_context_t& context) const -> compose_action_outcome_t {
        context.environment.editor.commands.project.semantic_layer->semantic_layer_target.reset();
        context.environment.editor.commands.project.semantic_layer->semantic_layer_target_none = false;
        context.environment.editor.commands.project.compose_gesture.clear_paint_tool(paint_tool_t::semantic_layer);
        context.environment.editor.commands.project.semantic_layer->semantic_layer_solo_active = false;
        return compose_action_outcome_t::from("Semantic-layer target cleared.",
                                              notification_severity_t::info,
                                              notification_source_t::input);
    }
};
static_assert(compose_action<clear_semantic_layer_target_action_t, compose_action_context_t>);

constexpr auto layer_route_entries = std::array{
    compose_action_route_t{.kind = WORM_UI_COMPOSE_ACTION_SET_SEMANTIC_LAYER_WINDOW,
                           .operation =
                               run_routed_compose_action<set_semantic_layer_window_action_t>},
    compose_action_route_t{.kind = WORM_UI_COMPOSE_ACTION_SELECT_NO_SEMANTIC_LAYER,
                           .operation =
                               run_routed_compose_action<choose_no_semantic_layer_action_t>},
    compose_action_route_t{.kind = WORM_UI_COMPOSE_ACTION_SELECT_SEMANTIC_LAYER,
                           .operation =
                               run_routed_compose_action<select_semantic_layer_target_action_t>},
    compose_action_route_t{.kind = WORM_UI_COMPOSE_ACTION_PREVIOUS_SEMANTIC_LAYER_PAGE,
                           .operation =
                               run_routed_compose_action<step_semantic_layer_palette_action_t>},
    compose_action_route_t{.kind = WORM_UI_COMPOSE_ACTION_NEXT_SEMANTIC_LAYER_PAGE,
                           .operation =
                               run_routed_compose_action<step_semantic_layer_palette_action_t>},
    compose_action_route_t{.kind = WORM_UI_COMPOSE_ACTION_ADD_SEMANTIC_LAYER,
                           .operation = run_routed_compose_action<add_semantic_layer_action_t>},
    compose_action_route_t{
        .kind = WORM_UI_COMPOSE_ACTION_RENAME_SEMANTIC_LAYER,
        .operation = run_routed_compose_action<update_semantic_layer_catalog_entry_action_t>,
        .captures_semantic_target = true,
        .rejects_locked_target = true},
    compose_action_route_t{
        .kind = WORM_UI_COMPOSE_ACTION_SET_SEMANTIC_LAYER_COLOR,
        .operation = run_routed_compose_action<update_semantic_layer_catalog_entry_action_t>,
        .captures_semantic_target = true,
        .rejects_locked_target = true},
    compose_action_route_t{
        .kind = WORM_UI_COMPOSE_ACTION_DELETE_SEMANTIC_LAYER,
        .operation = run_routed_compose_action<delete_semantic_layer_catalog_entry_action_t>,
        .captures_semantic_target = true,
        .rejects_locked_target = true},
    compose_action_route_t{
        .kind = WORM_UI_COMPOSE_ACTION_DELETE_SEMANTIC_LAYER_WITH_MEMBERSHIPS,
        .operation = run_routed_compose_action<delete_semantic_layer_catalog_entry_action_t>,
        .captures_semantic_target = true,
        .rejects_locked_target = true},
    compose_action_route_t{
        .kind = WORM_UI_COMPOSE_ACTION_DELETE_SEMANTIC_LAYER_NOTES,
        .operation = run_routed_compose_action<delete_semantic_layer_notes_action_t>,
        .captures_semantic_target = true,
        .rejects_locked_target = true},
    compose_action_route_t{.kind = WORM_UI_COMPOSE_ACTION_SET_SEMANTIC_LAYER_FILTER,
                           .operation = run_routed_compose_action<set_semantic_layer_filter_action_t>},
    compose_action_route_t{.kind = WORM_UI_COMPOSE_ACTION_SELECT_SEMANTIC_LAYER_RANGE,
                           .operation = run_routed_compose_action<select_semantic_layer_range_action_t>},
    compose_action_route_t{
        .kind = WORM_UI_COMPOSE_ACTION_SET_SEMANTIC_LAYER_UNLINK_THRESHOLD,
        .operation = run_routed_compose_action<set_semantic_layer_unlink_threshold_action_t>},
    compose_action_route_t{.kind = WORM_UI_COMPOSE_ACTION_UNLINK_SMALL_SEMANTIC_LAYERS,
                           .operation = run_routed_compose_action<unlink_small_layers_compose_action_t>},
    compose_action_route_t{.kind = WORM_UI_COMPOSE_ACTION_MERGE_SEMANTIC_LAYERS,
                           .operation = run_routed_compose_action<merge_layers_compose_action_t>},
    compose_action_route_t{
        .kind = WORM_UI_COMPOSE_ACTION_MOVE_SEMANTIC_LAYER_UP,
        .operation = run_routed_compose_action<move_semantic_layer_catalog_entry_action_t>,
        .captures_semantic_target = true,
        .rejects_locked_target = true},
    compose_action_route_t{
        .kind = WORM_UI_COMPOSE_ACTION_MOVE_SEMANTIC_LAYER_DOWN,
        .operation = run_routed_compose_action<move_semantic_layer_catalog_entry_action_t>,
        .captures_semantic_target = true,
        .rejects_locked_target = true},
    compose_action_route_t{
        .kind = WORM_UI_COMPOSE_ACTION_TOGGLE_SEMANTIC_LAYER_VISIBILITY,
        .operation =
            run_routed_compose_action<toggle_semantic_layer_visibility_or_lock_action_t, false>,
        .captures_semantic_target = true},
    compose_action_route_t{
        .kind = WORM_UI_COMPOSE_ACTION_TOGGLE_SEMANTIC_LAYER_LOCK,
        .operation =
            run_routed_compose_action<toggle_semantic_layer_visibility_or_lock_action_t, true>,
        .captures_semantic_target = true},
    compose_action_route_t{.kind = WORM_UI_COMPOSE_ACTION_TOGGLE_SEMANTIC_LAYER_REQUIRE_FILTER,
                           .operation =
                               run_routed_compose_action<toggle_semantic_layer_filter_action_t>,
                           .captures_semantic_target = true,
                           .rejects_locked_target = true},
    compose_action_route_t{.kind = WORM_UI_COMPOSE_ACTION_TOGGLE_SEMANTIC_LAYER_EXCLUDE_FILTER,
                           .operation =
                               run_routed_compose_action<toggle_semantic_layer_filter_action_t>,
                           .captures_semantic_target = true,
                           .rejects_locked_target = true},
    compose_action_route_t{.kind = WORM_UI_COMPOSE_ACTION_CLEAR_SEMANTIC_LAYER,
                           .operation =
                               run_routed_compose_action<clear_semantic_layer_target_action_t>},
    compose_action_route_t{
        .kind = WORM_UI_COMPOSE_ACTION_TOGGLE_SEMANTIC_LAYER_PAINT_MODE,
        .operation = run_routed_compose_action<toggle_semantic_layer_paint_mode_action_t>},
    compose_action_route_t{.kind = WORM_UI_COMPOSE_ACTION_TOGGLE_SEMANTIC_LAYER_SOLO,
                           .operation =
                               run_routed_compose_action<toggle_semantic_layer_solo_action_t>,
                           .captures_semantic_target = true},
    compose_action_route_t{.kind = WORM_UI_COMPOSE_ACTION_SELECT_SEMANTIC_LAYER_NOTES,
                           .operation =
                               run_routed_compose_action<select_semantic_layer_notes_action_t>,
                           .captures_semantic_target = true},
    compose_action_route_t{.kind = WORM_UI_COMPOSE_ACTION_APPLY_SEMANTIC_LAYER,
                           .operation =
                               run_routed_compose_action<edit_semantic_layer_membership_action_t>},
    compose_action_route_t{.kind = WORM_UI_COMPOSE_ACTION_TOGGLE_SEMANTIC_LAYER,
                           .operation =
                               run_routed_compose_action<edit_semantic_layer_membership_action_t>},
    compose_action_route_t{.kind = WORM_UI_COMPOSE_ACTION_TOGGLE_LAYER_ASSIST_TICK,
                           .operation =
                               run_routed_compose_action<toggle_layer_assist_tick_action_t>},
};
static_assert(is_valid_route_module(layer_route_entries));

} // namespace

constinit const std::span<const compose_action_route_t> compose_layer_routes{layer_route_entries};

auto assign_compose_layer_membership(compose_action_context_t& context, bool none, layer_id_t target)
    -> compose_action_outcome_t {
    return run_compose_action(assign_compose_layer_target_action_t{.none = none, .target = target},
                              context);
}

auto target_captured_semantic_layer_action(compose_action_context_t& context,
                                           bool rejects_locked_target)
    -> std::optional<compose_action_outcome_t> {
    if (context.action.compose.layer.id.value == 0)
        return std::nullopt;
    const auto* chart =
        selected_chart(context.environment.document.history, context.environment.document.workspace);
    const auto* layer = chart ? catalog_semantic_layer_by_id(
        *chart, context.action.compose.layer.id) : nullptr;
    if (!layer)
        return compose_action_outcome_t::blocked(
            "The selected semantic layer is no longer available.", notification_source_t::edit);
    if (layer->locked && rejects_locked_target)
        return compose_action_outcome_t::blocked("Layer is locked", notification_source_t::edit);
    (void)target_semantic_layer_action_row(context);
    return std::nullopt;
}

} // namespace wormedit::sys::compose_action_detail
