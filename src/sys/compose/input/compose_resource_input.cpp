#include "sys/compose/input/compose_input_internal.h"
#include "ui/frontend/runtime.h"

namespace wormedit::sys::compose_input_detail {

auto resource_pointer_spec_t::from(std::optional<resource_role_t> role,
                                   const ui::bga_lane_target_t& bga_lane)
    -> result_t<resource_pointer_spec_t, std::string> {
    if (role) {
        switch (*role) {
        case resource_role_t::sample:
            return resource_pointer_spec_t{.kind = resource_placement_kind_t::sample_note,
                                           .required_role = *role, .bga_kind = std::nullopt};
        case resource_role_t::bgm:
            return resource_pointer_spec_t{.kind = resource_placement_kind_t::bgm_event,
                                           .required_role = *role, .bga_kind = std::nullopt};
        case resource_role_t::bga: {
            if (std::holds_alternative<ui::bga_lane_miss_t>(bga_lane))
                return std::unexpected("Unsupported BGA destination lane.");
            const auto* hit_kind = std::get_if<visual_event_kind_t>(&bga_lane);
            const auto kind = hit_kind ? *hit_kind : visual_event_kind_t::background;
            if (!editor_bga_lane_index(kind) || kind == visual_event_kind_t::video)
                return std::unexpected("Unsupported BGA destination lane.");
            return resource_pointer_spec_t{.kind = resource_placement_kind_t::bga_background,
                                           .required_role = *role, .bga_kind = kind};
        }
        case resource_role_t::music:
        case resource_role_t::preview:
            break;
        }
    }
    return std::unexpected("Resource pointer placement used an unknown role.");
}

void advance_dock_after_placement(const wormedit::song_document_t& document,
                                  wormedit::resource_id_t placed,
                                  wormedit::resource_role_t required_role) {
    const auto next = wormedit::next_eligible_placement_resource(document, placed, required_role);
    worm_ui_frontend_resource_placed(placed.value, next.value_or(wormedit::resource_id_t{}).value);
}

namespace {

struct resource_pointer_target_t {
    std::optional<local_position_t> position;
    lane_id_t lane{};
    std::optional<object_id_t> note;
    bool handled_virtual{};
};

auto place_virtual_sample_resource(document_history_t& history, editor_interaction_state_t& state,
                                   const std::pair<std::uint64_t, lane_id_t>& hit,
                                   resource_id_t sample, bool audition_on_click)
    -> editor_interaction_result_t {
    const auto& [row, lane] = hit;
    auto result = dispatch_editor_action(
        history, state, place_virtual_bms_tap_action_t{.canvas_row = row, .lane = lane, .sample = sample});
    audition_created_note(audition_on_click, history, state, result);
    if (result.document_changed)
        advance_dock_after_placement(history.document, sample, resource_role_t::sample);
    return result;
}

auto place_virtual_source_resource(const wormedit::ui::compose_input_action_t& input,
                                   compose_input_context_t& context,
                                   const wormedit::chart_document_t& chart,
                                   const wormedit::editor_interaction_view_model_t& view,
                                   const resource_pointer_spec_t& spec,
                                   wormedit::editor_interaction_result_t& result,
                                   std::string_view& accepted) -> bool {
    using namespace wormedit;
    if (input.kind == WORM_UI_COMPOSE_INPUT_RESOURCE_POINTER_REPLACE)
        return false;
    const auto row = context.virtual_bms_row_at(chart, view, input.y_pixels);
    if (!row)
        return false;
    // Authoring the destination can author the measure under a virtual cursor too.
    const auto kept = kept_editor_cursor_t::from(context.environment.document.history, context.state);
    const auto resource = resource_id_t{input.object_id.value};
    const auto applied = apply_virtual_bms_resource_placement(
        context.environment.document.history,
        {.chart = context.state.chart,
         .resource = resource,
         .canvas_row = *row,
         .source_lane = spec.kind == resource_placement_kind_t::bgm_event
                            ? object_id_t{input.lane_id.value}
                            : object_id_t{},
         .kind = spec.kind,
         .snap = edit_snap_grid(chart, context.state),
         .semantic_layers = context.state.armed_note_layers,
         .bga_kind = spec.bga_kind});
    result.accepted = applied.applied;
    result.document_changed = applied.applied;
    result.diagnostics = applied.diagnostics;
    if (applied.applied) {
        settle_kept_editor_cursor(context.environment.document.history, context.state, kept);
        advance_dock_after_placement(context.environment.document.history.document, resource,
                                     spec.required_role);
    }
    accepted = spec.kind == resource_placement_kind_t::bgm_event ? "BGM placed in BMS measure."
                                                                 : "BGA placed in BMS measure.";
    return true;
}

auto resolve_resource_pointer_target(
    const wormedit::ui::compose_input_action_t& input, compose_input_context_t& context,
    const wormedit::chart_document_t& chart, const wormedit::editor_interaction_view_model_t& view,
    const resource_pointer_spec_t& spec, wormedit::editor_interaction_result_t& result,
    std::string_view& accepted) -> std::variant<resource_pointer_target_t, std::string> {
    using namespace wormedit;
    resource_pointer_target_t target{};
    if (spec.kind == resource_placement_kind_t::sample_note) {
        const auto hit = context.hit_target_at(chart, view, input.x_pixels, input.y_pixels);
        if (hit)
            return resource_pointer_target_t{.position = hit->position, .lane = hit->lane, .note = hit->note};
        if (input.kind != WORM_UI_COMPOSE_INPUT_RESOURCE_POINTER_REPLACE) {
            if (const auto virtual_hit = context.virtual_bms_hit_at(chart, view, input.x_pixels, input.y_pixels)) {
                result = place_virtual_sample_resource(
                    context.environment.document.history, context.state, *virtual_hit,
                    resource_id_t{input.object_id.value},
                    context.environment.commands.preferences.editor_preferences.audition_on_click);
                accepted = "Sample placed in BMS measure.";
                target.handled_virtual = true;
                return target;
            }
        }
        return "Click inside an editable playable lane to place a Sample.";
    }
    target.position = context.position_at_compose_y(chart, view, input.y_pixels);
    if (!target.position &&
        place_virtual_source_resource(input, context, chart, view, spec, result, accepted)) {
        target.handled_virtual = true;
        return target;
    }
    return target;
}

auto replacement_target_for_resource(const wormedit::ui::compose_input_action_t& input,
                                     const wormedit::chart_document_t& chart,
                                     const resource_pointer_spec_t& spec,
                                     wormedit::local_position_t position,
                                     const resource_pointer_target_t& pointer)
    -> std::variant<wormedit::editor_selection_object_t, std::string> {
    using namespace wormedit;
    if (spec.kind == resource_placement_kind_t::sample_note && pointer.note)
        return editor_selection_object_t{editor_selection_object_kind_t::note, *pointer.note};
    if (spec.kind == resource_placement_kind_t::bgm_event && input.lane_id.value != 0)
        return editor_selection_object_t{editor_selection_object_kind_t::bgm_event,
                                         object_id_t{input.lane_id.value}};
    std::optional<editor_selection_object_t> target;
    if (spec.kind == resource_placement_kind_t::bga_background) {
        if (input.lane_id.value != 0) {
            const auto event =
                std::ranges::find(chart.bga_events, object_id_t{input.lane_id.value}, &bga_event_t::id);
            if (event == chart.bga_events.end() ||
                editor_bga_lane_index(event->kind) !=
                    editor_bga_lane_index(*spec.bga_kind))
                return "The selected BGA event is stale or cannot be replaced in this lane.";
            return editor_selection_object_t{editor_selection_object_kind_t::bga_event, event->id};
        }
        for (const auto& event : chart.bga_events) {
            if (editor_bga_lane_index(event.kind) !=
                    editor_bga_lane_index(*spec.bga_kind) ||
                event.position != position)
                continue;
            if (target)
                return "More than one BGA background occupies this row.";
            target = editor_selection_object_t{editor_selection_object_kind_t::bga_event, event.id};
        }
    }
    if (!target)
        return "Click an existing object in the selected resource lane to replace it.";
    return *target;
}

} // namespace

auto dispatch_resource_pointer(const wormedit::ui::compose_input_action_t& input,
                               compose_input_context_t& context,
                               wormedit::editor_interaction_result_t& result,
                               std::string_view& accepted) -> compose_input_family_result_t {
    using namespace wormedit;
    auto& history = context.environment.document.history;
    auto& state = context.state;
    if (context.environment.commands.project.has_active_gesture(&state))
        return compose_input_family_result_t::from(
            "Finish or cancel the active Compose gesture before editing a resource.");
    const auto* chart = context.chart();
    const auto view = chart ? compose_view_for_state(history, state) : std::nullopt;
    const auto resource = resource_id_t{input.object_id.value};
    if (!view || !resource)
        return compose_input_family_result_t::from(
            "The selected chart or armed resource is no longer available.");
    const auto spec_result = resource_pointer_spec_t::from(input.resource_role, input.bga_lane);
    if (!spec_result)
        return compose_input_family_result_t::from(spec_result.error());
    const auto& spec = *spec_result;
    document_command_result_t validation{};
    if (!validate_resource_role(history.document, resource, spec.required_role, validation))
        return compose_input_family_result_t::from(validation.diagnostics.front().message);

    const auto target_result =
        resolve_resource_pointer_target(input, context, *chart, *view, spec, result, accepted);
    if (const auto* error = std::get_if<std::string>(&target_result))
        return compose_input_family_result_t::from(*error);
    const auto& pointer = std::get<resource_pointer_target_t>(target_result);
    if (pointer.handled_virtual)
        return compose_input_family_result_t::continue_with_result();
    if (!pointer.position)
        return compose_input_family_result_t::from(
            "Pointer placement could not snap to a valid chart row.");
    const auto position = resolve_resource_placement_position(
        *chart, *pointer.position, edit_snap_grid(*chart, state));
    if (!position)
        return compose_input_family_result_t::from(
            "Pointer placement could not snap to a valid chart row.");
    document_command_result_t applied;
    const auto replacing = input.kind == WORM_UI_COMPOSE_INPUT_RESOURCE_POINTER_REPLACE;
    if (replacing) {
        const auto replacement =
            replacement_target_for_resource(input, *chart, spec, *position, pointer);
        if (const auto* error = std::get_if<std::string>(&replacement))
            return compose_input_family_result_t::from(*error);
        applied = apply_resource_assignment(
            history,
            {.chart = state.chart,
             .resource = resource,
             .objects = {std::get<editor_selection_object_t>(replacement)}});
    } else {
        applied = apply_resource_placement(
            history,
            {.chart = state.chart,
             .resource = resource,
             .position = *position,
             .lane = pointer.lane,
             .source_lane = spec.kind == resource_placement_kind_t::bgm_event
                                ? object_id_t{input.lane_id.value}
                                : object_id_t{},
             .kind = spec.kind,
             .semantic_layers = state.armed_note_layers,
             .bga_kind = spec.bga_kind});
        if (applied.applied)
            advance_dock_after_placement(history.document, resource, spec.required_role);
    }
    const auto unchanged = replacing && !applied.applied && applied.diagnostics.empty();
    result.accepted = applied.applied || unchanged;
    result.document_changed = applied.applied;
    result.diagnostics = applied.diagnostics;
    // The cursor stays put; the clicked lane becomes active where it exists at the cursor.
    if (result.accepted && pointer.lane) {
        auto kept = kept_editor_cursor_t::from(history, state);
        kept.lane = pointer.lane;
        settle_kept_editor_cursor(history, state, kept);
    }
    accepted = unchanged   ? "Object already uses the armed resource."
               : replacing ? "Object resource replaced at the pointer."
                           : "Resource placed at the pointer.";
    return compose_input_family_result_t::continue_with_result();
}
} // namespace wormedit::sys::compose_input_detail
